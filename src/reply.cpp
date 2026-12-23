#include "reply.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <map>

#include <json-glib/json-glib.h>

namespace cm {
namespace {

constexpr std::size_t kBubbleBytes = 110;   // longest single bubble
constexpr std::size_t kMergeBytes = 28;     // very short sentences share a bubble
constexpr int kMaxBubbles = 6;              // a mascot does not give lectures
constexpr int kMaxGestures = 10;
constexpr std::size_t kMaxTag = 48;         // an unclosed '[' is text after this
constexpr std::size_t kMaxStarred = 80;
constexpr std::size_t kMaxJson = 16384;

struct Synonyms {
    const char* name;
    const char* words; // space separated; '_' joins multi-word phrases
};

const Synonyms kActions[] = {
    {"wave", "waves waving hello hi greet greets greeting bye goodbye"},
    {"nod", "nods nodding yes agree agrees agreeing"},
    {"shake_head", "shakes_head shaking_head headshake no disagree disagrees"},
    {"dance", "dances dancing cute_dance"},
    {"hiphop", "hip_hop hip-hop breakdance street_dance"},
    {"idol", "idol_pop idol_dance kpop jpop"},
    {"ballet", "ballet_twirl ballet_dance twirl twirls twirling pirouette spin spins spinning"},
    {"groove", "grooves grooving paw_groove"},
    {"headbang", "headbangs headbanging rock_out rocks_out"},
    {"sway", "sways swaying vibe vibes vibing"},
    {"sing", "sings singing hum hums humming"},
    {"jump", "jumps jumping hop hops hopping bounce bounces bouncing"},
    {"cheer", "cheers cheering celebrate celebrates celebrating hooray yay"},
    {"clap", "claps clapping applaud applauds applause"},
    {"laugh", "laughs laughing giggle giggles giggling chuckle chuckles"},
    {"heart", "hearts heart_hands love_heart"},
    {"think", "thinks thinking ponder ponders pondering hmm"},
    {"idea", "ideas aha eureka lightbulb point_up points_up"},
    {"listen", "listens listening hear hears"},
    {"shrug", "shrugs shrugging dunno"},
    {"facepalm", "facepalms facepalming"},
    {"surprised", "gasp gasps gasping startle startled jump_scare"},
    {"shy", "fidget fidgets fidgeting blush blushes blushing"},
    {"pout", "pouts pouting stomp stomps huff huffs"},
    {"cry", "cries crying sob sobs sobbing sniffle sniffles sad"},
    {"bow", "bows bowing curtsy curtsies thank_you"},
    {"nyan", "paw paws meow meows nyan_pose cat_pose"},
    {"stretch", "stretches stretching yawn yawns yawning"},
    {"bored", "sigh sighs sighing"},
    {"walk", "walks walking stroll strolls wander"},
    {"run", "runs running zoomies dash dashes"},
    {"sleep", "sleeps sleeping nap naps doze dozes"},
    {"wake", "wakes wake_up wakes_up"},
    {"type", "types typing"},
    {"ear_twitch", "twitch twitches ear_wiggle ears wiggle_ears wiggles_ears"},
    {"tilt_head", "tilts_head head_tilt tilt tilts tilting_head"},
    {"idle", "none stand stop rest relax"},
};

const Synonyms kEmotions[] = {
    {"neutral", "calm normal default none serious"},
    {"happy", "joy joyful glad cheerful content smile smiles smiling pleased grateful warm"},
    {"excited", "thrilled ecstatic hyped energetic delighted"},
    {"laughing", "amused lol funny"},
    {"sad", "unhappy down sorry disappointed lonely melancholy"},
    {"angry", "mad furious annoyed grumpy irritated frustrated"},
    {"surprised", "shocked amazed astonished wow"},
    {"scared", "afraid nervous worried anxious fearful"},
    {"shy", "embarrassed bashful blushing flustered"},
    {"affectionate", "love loving caring sweet fond tender"},
    {"smug", "proud confident sly mischievous"},
    {"playful", "wink winks winking teasing silly cheeky"},
    {"curious", "interested intrigued attentive"},
    {"confused", "puzzled unsure uncertain skeptical"},
    {"thinking", "thoughtful pensive focused"},
    {"sleepy", "tired drowsy exhausted bored"},
};

const Synonyms kLooks[] = {
    {"user", "you viewer camera forward ahead center"},
    {"mouse", "cursor pointer"},
    {"left", ""},
    {"right", ""},
    {"up", "sky ceiling"},
    {"down", "floor ground"},
    {"away", "aside"},
};

std::string normalise(std::string_view word) {
    std::string out;
    for (const char raw : word) {
        const auto c = static_cast<unsigned char>(raw);
        if (std::isalnum(c)) {
            out.push_back(static_cast<char>(std::tolower(c)));
        } else if ((raw == ' ' || raw == '_' || raw == '-') && !out.empty() &&
                   out.back() != '_') {
            out.push_back('_');
        }
    }
    while (!out.empty() && out.back() == '_') out.pop_back();
    return out;
}

template <std::size_t N>
std::string resolve(const Synonyms (&table)[N], std::string_view word) {
    static const std::map<std::string, std::string, std::less<>> index = [&table] {
        std::map<std::string, std::string, std::less<>> result;
        for (const Synonyms& entry : table) {
            result.emplace(entry.name, entry.name);
        }
        for (const Synonyms& entry : table) {
            std::string_view words = entry.words;
            while (!words.empty()) {
                const std::size_t space = words.find(' ');
                result.emplace(words.substr(0, space), entry.name);
                words = space == std::string_view::npos ? std::string_view()
                                                        : words.substr(space + 1);
            }
        }
        return result;
    }();
    const auto found = index.find(normalise(word));
    return found == index.end() ? std::string() : found->second;
}

template <std::size_t N>
std::vector<std::string> namesOf(const Synonyms (&table)[N]) {
    std::vector<std::string> names;
    for (const Synonyms& entry : table) names.emplace_back(entry.name);
    return names;
}

bool isSpace(char c) { return std::isspace(static_cast<unsigned char>(c)) != 0; }
bool isDigit(char c) { return std::isdigit(static_cast<unsigned char>(c)) != 0; }

bool startsWith(std::string_view text, std::string_view prefix) {
    return text.substr(0, prefix.size()) == prefix;
}

// True while `text` could still grow into `token`.
bool isPartial(std::string_view text, std::string_view token) {
    return text.size() < token.size() && token.substr(0, text.size()) == text;
}

} // namespace

const std::vector<std::string>& actionNames() {
    static const std::vector<std::string> names = namesOf(kActions);
    return names;
}
const std::vector<std::string>& emotionNames() {
    static const std::vector<std::string> names = namesOf(kEmotions);
    return names;
}
const std::vector<std::string>& lookNames() {
    static const std::vector<std::string> names = namesOf(kLooks);
    return names;
}

std::string resolveAction(std::string_view word) { return resolve(kActions, word); }
std::string resolveEmotion(std::string_view word) { return resolve(kEmotions, word); }
std::string resolveLook(std::string_view word) { return resolve(kLooks, word); }

void ReplyParser::push(std::vector<Cue>& out, Cue cue) {
    if (cue.kind != Cue::Kind::Say) {
        // A gesture belongs to the words after it, so close the bubble first.
        flushSentence(out);
        if (gestures_ >= kMaxGestures) {
            ++dropped_;
            return;
        }
        ++gestures_;
    }
    out.push_back(std::move(cue));
}

void ReplyParser::flushSentence(std::vector<Cue>& out) {
    std::string text;
    text.swap(sentence_);
    while (!text.empty() && isSpace(text.back())) text.pop_back();
    // Leftover punctuation from removed markup is not worth a bubble.
    const bool visible = std::any_of(text.begin(), text.end(), [](char c) {
        const auto u = static_cast<unsigned char>(c);
        return u >= 0x80 || std::isalnum(u) || c == '?' || c == '!';
    });
    if (!visible || spoken_ >= kMaxBubbles) return;
    if (!g_utf8_validate(text.data(), static_cast<gssize>(text.size()), nullptr)) {
        gchar* valid = g_utf8_make_valid(text.data(), static_cast<gssize>(text.size()));
        text = valid;
        g_free(valid);
    }
    ++spoken_;
    push(out, {Cue::Kind::Say, std::move(text)});
}

void ReplyParser::appendText(std::string_view text, std::vector<Cue>& out) {
    for (const char c : text) {
        const auto u = static_cast<unsigned char>(c);
        if (isSpace(c)) {
            if (!sentence_.empty() && sentence_.back() != ' ') sentence_.push_back(' ');
            continue;
        }
        if (u < 0x20 || u == 0x7f) continue;
        // The previous sentence ended and a new word starts: close the bubble.
        if (sentence_.size() > kMergeBytes && sentence_.back() == ' ') {
            const char end = sentence_[sentence_.size() - 2];
            if (end == '.' || end == '!' || end == '?') flushSentence(out);
        }
        sentence_.push_back(c);
        if (sentence_.size() >= kBubbleBytes) {
            std::size_t cut = sentence_.find_last_of(' ');
            if (cut == std::string::npos || cut < kBubbleBytes / 3) {
                if ((u & 0xC0) != 0 && u >= 0x80) continue; // inside a UTF-8 sequence
                cut = sentence_.size() - 1;
                while (cut > 0 && (static_cast<unsigned char>(sentence_[cut]) & 0xC0) == 0x80) {
                    --cut;
                }
            }
            std::string rest = sentence_.substr(cut);
            sentence_.resize(cut);
            flushSentence(out);
            rest.erase(0, rest.find_first_not_of(' '));
            sentence_ = std::move(rest);
        }
    }
}

void ReplyParser::handleTag(std::string_view body, std::vector<Cue>& out) {
    // "action: wave", "happy", "happy, wave" and "emotion=happy action=wave".
    std::string key;
    std::size_t at = 0;
    while (at <= body.size()) {
        std::size_t end = body.find_first_of(",;|", at);
        if (end == std::string_view::npos) end = body.size();
        std::string_view part = body.substr(at, end - at);
        at = end + 1;
        const std::size_t colon = part.find_first_of(":=");
        if (colon != std::string_view::npos) {
            key = normalise(part.substr(0, colon));
            part = part.substr(colon + 1);
        }
        if (normalise(part).empty()) continue;
        const bool wantEmotion = startsWith(key, "emo") || startsWith(key, "mood") ||
                                 startsWith(key, "expr") || startsWith(key, "face") ||
                                 startsWith(key, "feel");
        const bool wantLook = startsWith(key, "look") || startsWith(key, "gaze") ||
                              startsWith(key, "eye");
        const bool wantAction = !key.empty() && !wantEmotion && !wantLook;
        const std::string emotion = resolveEmotion(part);
        const std::string action = resolveAction(part);
        const std::string look = resolveLook(part);
        if (wantLook && !look.empty()) {
            push(out, {Cue::Kind::Look, look});
        } else if (wantAction && !action.empty()) {
            push(out, {Cue::Kind::Action, action});
        } else if (!emotion.empty()) {
            push(out, {Cue::Kind::Emotion, emotion});
        } else if (!action.empty()) {
            push(out, {Cue::Kind::Action, action});
        } else {
            ++dropped_;
        }
    }
}

void ReplyParser::handleStarred(std::string_view body, std::vector<Cue>& out) {
    // "*waves*" is a gesture, "*really*" is emphasis, "*slowly waves her paw*"
    // is narration: perform the gesture in it, never read it out.
    std::string found = resolveAction(body);
    const bool single = body.find_first_of(" \t\n") == std::string_view::npos;
    if (found.empty() && single) {
        appendText(body, out);
        return;
    }
    std::vector<std::string_view> words;
    for (std::size_t at = 0; at < body.size();) {
        std::size_t end = body.find(' ', at);
        if (end == std::string_view::npos) end = body.size();
        if (end > at) words.push_back(body.substr(at, end - at));
        at = end + 1;
    }
    for (std::size_t i = 0; found.empty() && i + 1 < words.size(); ++i) {
        found = resolveAction(std::string(words[i]) + "_" + std::string(words[i + 1]));
    }
    for (std::size_t i = 0; found.empty() && i < words.size(); ++i) {
        found = resolveAction(words[i]);
    }
    if (found.empty()) {
        ++dropped_;
    } else {
        push(out, {Cue::Kind::Action, found});
    }
}

// Handles markup at the front of buffer_. Returns true when it consumed input;
// sets *wait when more input is needed to decide.
bool ReplyParser::consumeMarkup(std::vector<Cue>& out, bool final, bool* wait) {
    const std::string_view text = buffer_;
    const auto drop = [this](std::size_t n) {
        buffer_.erase(0, n);
        return true;
    };

    for (const std::string_view open : {"<think>", "<thinking>"}) {
        if (startsWith(text, open)) {
            thinking_ = true;
            return drop(open.size());
        }
        if (!final && isPartial(text, open)) {
            *wait = true;
            return false;
        }
    }

    const char c = text[0];
    if (c == '[' || c == '<') {
        // "<3" and "a < b" are text.
        if (c == '<' && text.size() > 1 && !std::isalpha(static_cast<unsigned char>(text[1])) &&
            text[1] != '/') {
            return false;
        }
        const char close = c == '[' ? ']' : '>';
        const std::size_t end = text.find(close);
        if (end == std::string_view::npos) {
            *wait = !final && text.size() <= kMaxTag;
            if (final && text.size() <= kMaxTag) return drop(text.size()); // cut-off tag
            return false;
        }
        if (end > kMaxTag) return false;
        const std::string body(text.substr(1, end - 1));
        if (c == '[') {
            // A Markdown link: keep the label only.
            if (end + 1 >= text.size() && !final) {
                *wait = true;
                return false;
            }
            if (end + 1 < text.size() && text[end + 1] == '(') {
                const std::size_t paren = text.find(')', end);
                if (paren == std::string_view::npos) {
                    if (!final && text.size() < 400) {
                        *wait = true;
                        return false;
                    }
                    return drop(text.size());
                }
                drop(paren + 1);
                appendText(body, out);
                return true;
            }
        }
        drop(end + 1);
        if (!body.empty() && body[0] != '/') handleTag(body, out);
        return true;
    }
    if (c == '*') {
        std::size_t stars = text.find_first_not_of('*');
        if (stars == std::string_view::npos) {
            if (!final) {
                *wait = true;
                return false;
            }
            return drop(text.size());
        }
        if (stars >= 2) return drop(stars); // bold marker
        if (isSpace(text[1])) return drop(1); // list bullet
        const std::size_t end = text.find('*', 1);
        if (end == std::string_view::npos || end > kMaxStarred) {
            if (end == std::string_view::npos && !final && text.size() <= kMaxStarred) {
                *wait = true;
                return false;
            }
            return drop(1);
        }
        const std::string body(text.substr(1, end - 1));
        drop(end + 1);
        handleStarred(body, out);
        return true;
    }
    if (c == '`' || c == '#' || c == '~') {
        // Code marks and headings. "#1" keeps its hash.
        const std::size_t end = text.find_first_not_of(c);
        if (end == std::string_view::npos && !final) {
            *wait = true;
            return false;
        }
        if (c == '#' && end == 1 && isDigit(text[1])) return false;
        if (c == '~' && end == 1) return false; // "nya~"
        return drop(end == std::string_view::npos ? text.size() : end);
    }
    if (c == 'h') {
        for (const std::string_view scheme : {"https://", "http://"}) {
            if (startsWith(text, scheme)) {
                const std::size_t end = text.find_first_of(" \t\r\n");
                if (end == std::string_view::npos && !final) {
                    *wait = true;
                    return false;
                }
                return drop(end == std::string_view::npos ? text.size() : end);
            }
            if (!final && isPartial(text, scheme)) {
                *wait = true;
                return false;
            }
        }
    }
    return false;
}

void ReplyParser::consume(std::vector<Cue>& out, bool final) {
    while (!buffer_.empty()) {
        if (!started_) {
            const std::size_t first = buffer_.find_first_not_of(" \t\r\n");
            if (first == std::string::npos) {
                buffer_.clear();
                return;
            }
            buffer_.erase(0, first);
            // A fenced or bare JSON object is handled whole, at the end.
            constexpr std::string_view kFence = "```json";
            if (!final && isPartial(buffer_, kFence)) return;
            if (startsWith(buffer_, kFence)) {
                buffer_.erase(0, kFence.size());
                continue;
            }
            started_ = true;
            json_ = buffer_[0] == '{';
        }
        if (json_) {
            if (buffer_.size() > kMaxJson) buffer_.resize(kMaxJson);
            if (final) parseJson(out);
            return;
        }
        if (thinking_) {
            const std::size_t close = buffer_.find("</think");
            if (close == std::string::npos) {
                if (final) buffer_.clear();
                return;
            }
            const std::size_t end = buffer_.find('>', close);
            if (end == std::string::npos) {
                if (final) buffer_.clear();
                return;
            }
            buffer_.erase(0, end + 1);
            thinking_ = false;
            started_ = false;
            continue;
        }
        bool wait = false;
        if (consumeMarkup(out, final, &wait)) continue;
        if (wait) return;
        // Plain text up to the next character that could start markup.
        std::size_t next = buffer_.find_first_of("[<*`#~h", 1);
        // 'h' only matters at the start of a word.
        while (next != std::string::npos && buffer_[next] == 'h' && !isSpace(buffer_[next - 1])) {
            next = buffer_.find_first_of("[<*`#~h", next + 1);
        }
        const std::string text = buffer_.substr(0, next);
        buffer_.erase(0, text.size());
        appendText(text, out);
    }
}

void ReplyParser::parseJson(std::vector<Cue>& out) {
    std::string body;
    body.swap(buffer_);
    const std::size_t end = body.rfind('}');
    if (end != std::string::npos) body.resize(end + 1);
    json_ = false;

    JsonParser* parser = json_parser_new();
    JsonNode* root = json_parser_load_from_data(parser, body.data(),
                                                static_cast<gssize>(body.size()), nullptr)
                         ? json_parser_get_root(parser)
                         : nullptr;
    if (!root || !JSON_NODE_HOLDS_OBJECT(root)) {
        g_object_unref(parser);
        return; // broken JSON must never be read out loud
    }
    JsonObject* object = json_node_get_object(root);
    const auto strings = [object](std::initializer_list<const char*> keys) {
        std::vector<std::string> values;
        for (const char* key : keys) {
            JsonNode* node = json_object_get_member(object, key);
            if (!node) continue;
            if (JSON_NODE_HOLDS_VALUE(node) && json_node_get_value_type(node) == G_TYPE_STRING) {
                values.emplace_back(json_node_get_string(node));
            } else if (JSON_NODE_HOLDS_ARRAY(node)) {
                JsonArray* array = json_node_get_array(node);
                for (guint i = 0; i < json_array_get_length(array); ++i) {
                    JsonNode* item = json_array_get_element(array, i);
                    if (JSON_NODE_HOLDS_VALUE(item) &&
                        json_node_get_value_type(item) == G_TYPE_STRING) {
                        values.emplace_back(json_node_get_string(item));
                    }
                }
            }
        }
        return values;
    };
    for (const std::string& value : strings({"emotion", "mood", "expression"})) {
        handleTag("emotion:" + value, out);
    }
    for (const std::string& value : strings({"look", "gaze"})) handleTag("look:" + value, out);
    for (const std::string& value : strings({"action", "actions", "animation", "gesture"})) {
        handleTag("action:" + value, out);
    }
    const std::vector<std::string> texts = strings({"text", "reply", "say", "message"});
    g_object_unref(parser);
    if (!texts.empty()) {
        started_ = true;
        buffer_ = texts.front();
        consume(out, true);
    }
}

std::vector<Cue> ReplyParser::feed(std::string_view chunk) {
    std::vector<Cue> out;
    buffer_.append(chunk);
    consume(out, false);
    return out;
}

std::vector<Cue> ReplyParser::finish() {
    std::vector<Cue> out;
    consume(out, true);
    flushSentence(out);
    *this = ReplyParser{};
    return out;
}

} // namespace cm
