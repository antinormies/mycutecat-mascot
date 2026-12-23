#pragma once
// Streaming chat client for the Dream Team gateway (POST /v1/chat/stream).
// One worker thread owns all network I/O; the main thread only posts requests
// and drains plain events. Opt-out via config; nothing is sent unless asked.

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace cm {

struct ChatMessage {
    std::string role; // system | user | assistant
    std::string text;
};

struct BrainEvent {
    enum class Kind {
        Delta,     // text: next piece of the reply
        Done,      // reply complete
        Error,     // code + text; the reply is over
        Available, // chat is routed for this key
        Unavailable // code + text: chat cannot work right now
    };
    Kind kind = Kind::Delta;
    int request = 0; // id returned by ask(); 0 for availability events
    std::string text;
    std::string code; // gateway code, or NETWORK / TIMEOUT / NO_KEY
};

// Incremental server-sent-events reader (exposed for tests).
class SseReader {
public:
    using Handler = std::function<void(const std::string& event, const std::string& data)>;
    void feed(std::string_view bytes, const Handler& handler);

private:
    std::string line_;
    std::string event_;
    std::string data_;
    bool hasData_ = false;
};

struct BrainConfig {
    std::string baseUrl; // https only, except loopback for tests
    std::string key;     // app-client key; never logged
};

class Brain {
public:
    Brain();
    ~Brain();
    Brain(const Brain&) = delete;
    Brain& operator=(const Brain&) = delete;

    // Returns false and fills *error when the configuration is unusable.
    bool start(const BrainConfig& config, std::string* error);
    void stop();
    bool running() const;

    // Queues a request, cancelling any reply still in flight. Returns its id.
    int ask(std::vector<ChatMessage> messages, int maxOutputTokens);
    void cancel();

    // Asks the capability manifest whether chat is enabled. Costs nothing.
    void checkAvailability();

    // Thread-safe, non-blocking. Returns and clears queued events.
    std::vector<BrainEvent> drain();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace cm
