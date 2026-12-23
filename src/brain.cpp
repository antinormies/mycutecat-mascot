#include "brain.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <thread>

#include <curl/curl.h>
#include <json-glib/json-glib.h>

namespace cm {
namespace {

constexpr std::size_t kMaxTextBytes = 15000; // gateway limit is 16,000
constexpr std::size_t kMaxErrorBody = 8192;
constexpr long kConnectTimeoutMs = 8000;
constexpr long kStallSeconds = 40; // the gateway pings about every 15 s
constexpr long kTotalTimeoutMs = 90000;
constexpr int kAttempts = 3;

struct Request {
    int id = 0;
    std::vector<ChatMessage> messages;
    int maxOutputTokens = 0;
};

std::string uuid4() {
    gchar* raw = g_uuid_string_random();
    std::string out = raw;
    g_free(raw);
    return out;
}

std::string buildBody(const Request& request) {
    // Drop the oldest exchanges first; system messages always stay.
    std::vector<ChatMessage> messages = request.messages;
    const auto total = [&messages] {
        std::size_t bytes = 0;
        for (const ChatMessage& m : messages) bytes += m.text.size();
        return bytes;
    };
    while (total() > kMaxTextBytes && messages.size() > 1) {
        const auto oldest = std::find_if(messages.begin(), messages.end() - 1,
                                         [](const ChatMessage& m) { return m.role != "system"; });
        if (oldest == messages.end() - 1) break;
        messages.erase(oldest);
    }

    JsonBuilder* builder = json_builder_new();
    json_builder_begin_object(builder);
    json_builder_set_member_name(builder, "requestId");
    json_builder_add_string_value(builder, uuid4().c_str());
    json_builder_set_member_name(builder, "capability");
    json_builder_add_string_value(builder, "llm");
    json_builder_set_member_name(builder, "messages");
    json_builder_begin_array(builder);
    for (const ChatMessage& message : messages) {
        json_builder_begin_object(builder);
        json_builder_set_member_name(builder, "role");
        json_builder_add_string_value(builder, message.role.c_str());
        json_builder_set_member_name(builder, "text");
        json_builder_add_string_value(builder, message.text.c_str());
        json_builder_end_object(builder);
    }
    json_builder_end_array(builder);
    json_builder_set_member_name(builder, "reasoning");
    json_builder_add_boolean_value(builder, FALSE);
    json_builder_set_member_name(builder, "maxOutputTokens");
    json_builder_add_int_value(builder, request.maxOutputTokens);
    json_builder_end_object(builder);
    JsonNode* root = json_builder_get_root(builder);
    gchar* text = json_to_string(root, FALSE);
    std::string body = text;
    g_free(text);
    json_node_unref(root);
    g_object_unref(builder);
    return body;
}

// Calls visit(object) when `text` is a JSON object.
template <typename Visit>
void withObject(const std::string& text, Visit visit) {
    JsonParser* parser = json_parser_new();
    if (json_parser_load_from_data(parser, text.data(), static_cast<gssize>(text.size()),
                                   nullptr)) {
        JsonNode* root = json_parser_get_root(parser);
        if (root && JSON_NODE_HOLDS_OBJECT(root)) visit(json_node_get_object(root));
    }
    g_object_unref(parser);
}

std::string stringMember(JsonObject* object, const char* key) {
    JsonNode* node = json_object_get_member(object, key);
    if (!node || !JSON_NODE_HOLDS_VALUE(node) || json_node_get_value_type(node) != G_TYPE_STRING) {
        return {};
    }
    return json_node_get_string(node);
}

bool allowedUrl(const std::string& url) {
    CURLU* parsed = curl_url();
    char* scheme = nullptr;
    char* host = nullptr;
    bool ok = false;
    if (curl_url_set(parsed, CURLUPART_URL, url.c_str(), 0) == CURLUE_OK &&
        curl_url_get(parsed, CURLUPART_SCHEME, &scheme, 0) == CURLUE_OK &&
        curl_url_get(parsed, CURLUPART_HOST, &host, 0) == CURLUE_OK) {
        const std::string s = scheme;
        const std::string h = host;
        ok = s == "https" || (s == "http" && (h == "127.0.0.1" || h == "localhost"));
    }
    curl_free(scheme);
    curl_free(host);
    curl_url_cleanup(parsed);
    return ok;
}

} // namespace

void SseReader::feed(std::string_view bytes, const Handler& handler) {
    for (const char c : bytes) {
        if (c != '\n') {
            line_.push_back(c);
            continue;
        }
        if (!line_.empty() && line_.back() == '\r') line_.pop_back();
        if (line_.empty()) {
            if (hasData_) handler(event_, data_);
            event_.clear();
            data_.clear();
            hasData_ = false;
        } else if (line_[0] != ':') { // ':' lines are heartbeats
            const std::size_t colon = line_.find(':');
            const std::string field = line_.substr(0, colon);
            std::string value = colon == std::string::npos ? std::string() : line_.substr(colon + 1);
            if (!value.empty() && value[0] == ' ') value.erase(0, 1);
            if (field == "event") {
                event_ = value;
            } else if (field == "data") {
                if (hasData_) data_.push_back('\n');
                data_ += value;
                hasData_ = true;
            }
        }
        line_.clear();
    }
}

struct Brain::Impl {
    BrainConfig config;
    std::thread thread;
    mutable std::mutex mutex;
    std::condition_variable wake;
    bool quit = false;
    bool check = false;
    std::optional<Request> pending;
    std::vector<BrainEvent> events;
    int nextId = 1;
    std::atomic<int> current{0};      // newest request id; older ones abort
    std::atomic<bool> aborting{false}; // shutdown

    struct Transfer {
        Impl* owner = nullptr;
        CURL* curl = nullptr;
        int id = 0;
        SseReader sse;
        std::string errorBody;
        bool sawText = false;
        bool finished = false; // done or error event arrived
        std::string failCode;
        std::string failText;
    };

    void emit(BrainEvent event) {
        const std::lock_guard<std::mutex> lock(mutex);
        if (cancelled(event.request)) return; // a newer question took over
        events.push_back(std::move(event));
    }

    bool cancelled(int id) const { return aborting.load() || (id != 0 && current.load() != id); }

    static int onProgress(void* data, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
        const auto* transfer = static_cast<Transfer*>(data);
        return transfer->owner->cancelled(transfer->id) ? 1 : 0;
    }

    static std::size_t onBody(char* bytes, std::size_t size, std::size_t count, void* data) {
        auto& transfer = *static_cast<Transfer*>(data);
        const std::size_t n = size * count;
        long status = 0;
        curl_easy_getinfo(transfer.curl, CURLINFO_RESPONSE_CODE, &status);
        if (status != 200 || transfer.id == 0) {
            const std::size_t room = kMaxErrorBody * 8 - std::min(transfer.errorBody.size(),
                                                                  kMaxErrorBody * 8);
            transfer.errorBody.append(bytes, std::min(n, room));
            return n;
        }
        transfer.sse.feed({bytes, n}, [&transfer](const std::string& event,
                                                  const std::string& body) {
            if (transfer.finished) return;
            if (event == "delta") {
                withObject(body, [&transfer](JsonObject* object) {
                    std::string text = stringMember(object, "text");
                    if (text.empty()) return;
                    transfer.sawText = true;
                    transfer.owner->emit(
                        {BrainEvent::Kind::Delta, transfer.id, std::move(text), {}});
                });
            } else if (event == "error") {
                transfer.finished = true;
                transfer.failCode = "UPSTREAM_ERROR";
                withObject(body, [&transfer](JsonObject* object) {
                    const std::string code = stringMember(object, "code");
                    if (!code.empty()) transfer.failCode = code;
                    transfer.failText = stringMember(object, "message");
                });
            } else if (event == "done") {
                transfer.finished = true;
            }
        });
        return n;
    }

    // Runs one HTTP exchange. Returns the HTTP status, or 0 on network failure
    // (failCode/failText say why).
    long perform(const std::string& path, const std::string* body, Transfer& transfer) {
        CURL* curl = curl_easy_init();
        transfer.owner = this;
        transfer.curl = curl;
        curl_slist* headers = nullptr;
        headers = curl_slist_append(headers, ("X-App-Client-Key: " + config.key).c_str());
        if (body) {
            headers = curl_slist_append(headers, "Content-Type: application/json");
            headers = curl_slist_append(headers, "Accept: text/event-stream");
            headers = curl_slist_append(headers, "Expect:");
            curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body->c_str());
            curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(body->size()));
        }
        char message[CURL_ERROR_SIZE] = {0};
        const std::string url = config.baseUrl + path;
        curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
        curl_easy_setopt(curl, CURLOPT_USERAGENT, "catmascot/2");
        curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L); // never replay the key elsewhere
        curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, kConnectTimeoutMs);
        curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, body ? kTotalTimeoutMs : 15000L);
        curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1L);
        curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, kStallSeconds);
        curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, message);
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, &Impl::onBody);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &transfer);
        curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, &Impl::onProgress);
        curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &transfer);

        const CURLcode result = curl_easy_perform(curl);
        long status = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
        curl_slist_free_all(headers);
        curl_easy_cleanup(curl);
        if (result != CURLE_OK) {
            transfer.failCode = result == CURLE_OPERATION_TIMEDOUT ? "TIMEOUT" : "NETWORK";
            transfer.failText = message[0] ? message : curl_easy_strerror(result);
            return 0;
        }
        if (status != 200) {
            transfer.failCode = "HTTP_" + std::to_string(status);
            withObject(transfer.errorBody, [&transfer](JsonObject* object) {
                const std::string code = stringMember(object, "code");
                if (!code.empty()) transfer.failCode = code;
                transfer.failText = stringMember(object, "message");
            });
        }
        return status;
    }

    void runRequest(const Request& request) {
        const std::string body = buildBody(request);
        for (int attempt = 1;; ++attempt) {
            Transfer transfer;
            transfer.id = request.id;
            const long status = perform("/v1/chat/stream", &body, transfer);
            if (cancelled(request.id)) return; // superseded: say nothing
            if (status == 200 && transfer.finished && transfer.failCode.empty()) {
                emit({BrainEvent::Kind::Done, request.id, {}, {}});
                return;
            }
            if (status == 200 && transfer.failCode.empty()) {
                transfer.failCode = "INCOMPLETE";
                transfer.failText = "the reply ended early";
            }
            // Only failures before any text may be retried, per the API docs.
            const bool retry = !transfer.sawText && attempt < kAttempts &&
                               (status == 502 || status == 503 || (status == 500 && attempt == 1) ||
                                (status == 0 && transfer.failCode == "NETWORK"));
            if (!retry || transfer.failCode == "CAPABILITY_DISABLED") {
                emit({BrainEvent::Kind::Error, request.id, transfer.failText, transfer.failCode});
                return;
            }
            std::unique_lock<std::mutex> lock(mutex);
            wake.wait_for(lock, std::chrono::milliseconds(500 * attempt * attempt),
                          [this, &request] { return quit || cancelled(request.id); });
            if (quit || cancelled(request.id)) return;
        }
    }

    void runCheck() {
        Transfer transfer;
        const long status = perform("/v1/capabilities", nullptr, transfer);
        if (aborting.load()) return;
        if (status != 200) {
            emit({BrainEvent::Kind::Unavailable, 0, transfer.failText, transfer.failCode});
            return;
        }
        bool enabled = false;
        withObject(transfer.errorBody, [&enabled](JsonObject* object) {
            JsonNode* node = json_object_get_member(object, "abilities");
            if (!node || !JSON_NODE_HOLDS_ARRAY(node)) return;
            JsonArray* abilities = json_node_get_array(node);
            for (guint i = 0; i < json_array_get_length(abilities); ++i) {
                JsonNode* item = json_array_get_element(abilities, i);
                if (JSON_NODE_HOLDS_OBJECT(item) &&
                    stringMember(json_node_get_object(item), "id") == "llm") {
                    enabled = true;
                }
            }
        });
        if (enabled) {
            emit({BrainEvent::Kind::Available, 0, {}, {}});
        } else {
            emit({BrainEvent::Kind::Unavailable, 0, "chat is not enabled for this app client",
                  "CAPABILITY_NOT_IN_PLAN"});
        }
    }

    void loop() {
        for (;;) {
            std::optional<Request> request;
            bool wantCheck = false;
            {
                std::unique_lock<std::mutex> lock(mutex);
                wake.wait(lock, [this] { return quit || pending || check; });
                if (quit) return;
                request.swap(pending);
                if (!request) {
                    wantCheck = check;
                    check = false;
                }
            }
            if (request) runRequest(*request);
            if (wantCheck) runCheck();
        }
    }
};

Brain::Brain() : impl_(std::make_unique<Impl>()) {}
Brain::~Brain() { stop(); }

bool Brain::start(const BrainConfig& config, std::string* error) {
    if (running()) return true;
    const bool keyOk = config.key.size() == 40 &&
                       config.key.find_first_not_of("0123456789abcdef") == std::string::npos;
    if (!keyOk || !allowedUrl(config.baseUrl)) {
        if (error) {
            *error = !keyOk ? "no valid gateway key (expected 40 hex characters)"
                            : "the gateway address must use https";
        }
        return false;
    }
    static const bool ready = curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK;
    if (!ready) {
        if (error) *error = "libcurl could not start";
        return false;
    }
    impl_ = std::make_unique<Impl>();
    impl_->config = config;
    while (!impl_->config.baseUrl.empty() && impl_->config.baseUrl.back() == '/') {
        impl_->config.baseUrl.pop_back();
    }
    impl_->thread = std::thread([impl = impl_.get()] { impl->loop(); });
    return true;
}

void Brain::stop() {
    if (!running()) return;
    {
        const std::lock_guard<std::mutex> lock(impl_->mutex);
        impl_->quit = true;
        impl_->aborting = true;
    }
    impl_->wake.notify_all();
    impl_->thread.join();
}

bool Brain::running() const { return impl_->thread.joinable(); }

int Brain::ask(std::vector<ChatMessage> messages, int maxOutputTokens) {
    int id = 0;
    {
        const std::lock_guard<std::mutex> lock(impl_->mutex);
        id = impl_->nextId++;
        impl_->current = id;
        impl_->pending = Request{id, std::move(messages), maxOutputTokens};
        std::erase_if(impl_->events, [](const BrainEvent& event) { return event.request != 0; });
    }
    impl_->wake.notify_all();
    return id;
}

void Brain::cancel() {
    {
        const std::lock_guard<std::mutex> lock(impl_->mutex);
        impl_->pending.reset();
        impl_->current = impl_->nextId++;
        std::erase_if(impl_->events, [](const BrainEvent& event) { return event.request != 0; });
    }
    impl_->wake.notify_all();
}

void Brain::checkAvailability() {
    {
        const std::lock_guard<std::mutex> lock(impl_->mutex);
        impl_->check = true;
    }
    impl_->wake.notify_all();
}

std::vector<BrainEvent> Brain::drain() {
    const std::lock_guard<std::mutex> lock(impl_->mutex);
    std::vector<BrainEvent> events;
    events.swap(impl_->events);
    return events;
}

} // namespace cm
