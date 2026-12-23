#pragma once
// Turns raw language-model output into cues the mascot can perform. Works on a
// live stream: text may arrive in arbitrary pieces and the resulting cues do
// not depend on where the pieces were cut. Pure logic, no GTK/GL/network.

#include <string>
#include <string_view>
#include <vector>

namespace cm {

struct Cue {
    enum class Kind { Say, Emotion, Action, Look };
    Kind kind = Kind::Say;
    std::string value; // bubble text, or a canonical name from the lists below

    bool operator==(const Cue&) const = default;
};

// Canonical vocabulary. Actions map onto clips or head gestures in Animator.
const std::vector<std::string>& actionNames();
const std::vector<std::string>& emotionNames();
const std::vector<std::string>& lookNames();

// Resolve a loose word ("waves", "Waving", "joyful") to a canonical name, or "".
std::string resolveAction(std::string_view word);
std::string resolveEmotion(std::string_view word);
std::string resolveLook(std::string_view word);

class ReplyParser {
public:
    // Appends stream text; returns cues that became complete.
    std::vector<Cue> feed(std::string_view chunk);
    // Flushes whatever is left at the end of the stream.
    std::vector<Cue> finish();

    int droppedTags() const { return dropped_; }

private:
    void consume(std::vector<Cue>& out, bool final);
    bool consumeMarkup(std::vector<Cue>& out, bool final, bool* wait);
    void handleTag(std::string_view body, std::vector<Cue>& out);
    void handleStarred(std::string_view body, std::vector<Cue>& out);
    void push(std::vector<Cue>& out, Cue cue);
    void appendText(std::string_view text, std::vector<Cue>& out);
    void flushSentence(std::vector<Cue>& out);
    void parseJson(std::vector<Cue>& out);

    std::string buffer_;   // raw text not consumed yet
    std::string sentence_; // clean text of the bubble being built
    bool started_ = false; // saw the first non-space character
    bool json_ = false;    // the whole reply is one JSON object
    bool thinking_ = false;
    int spoken_ = 0;
    int gestures_ = 0;
    int dropped_ = 0;
};

} // namespace cm
