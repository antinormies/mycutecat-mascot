// Local reaction engine: keyword/cadence heuristics over typed keys. No network.
#include "react.h"

#include <linux/input.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <deque>
#include <utility>

namespace cm {
namespace {

struct WordRule {
    const char* word;
    ReactionKind kind;
    const char* text;
    bool important;
};

struct PhraseRule {
    const char* phrase;
    ReactionKind kind;
    const char* text;
};

// Kept ASCII plus ♥ / ♪ only: no emoji font is guaranteed.
constexpr const char* kHeart = "purrr \u2665";
constexpr const char* kNote = "\u266a la la la";

const WordRule kWords[] = {
    {"hello", ReactionKind::Wake, "mrrp! hiya", false},
    {"hi", ReactionKind::Wake, "mrrp! hiya", false},
    {"hey", ReactionKind::Wake, "mrrp! hiya", false},
    {"yo", ReactionKind::Wake, "mrrp! hiya", false},
    {"thanks", ReactionKind::Purr, "purr. anytime", false},
    {"thank", ReactionKind::Purr, "purr. anytime", false},
    {"bye", ReactionKind::Quip, "see ya, human", false},
    {"love", ReactionKind::Purr, kHeart, false},
    {"nice", ReactionKind::Purr, kHeart, false},
    {"cool", ReactionKind::Purr, kHeart, false},
    {"great", ReactionKind::Purr, kHeart, false},
    {"awesome", ReactionKind::Purr, kHeart, false},
    {"haha", ReactionKind::Laugh, "hehehe", false},
    {"hahaha", ReactionKind::Laugh, "hehehe", false},
    {"lol", ReactionKind::Laugh, "hehehe", false},
    {"lmao", ReactionKind::Laugh, "hehehe", false},
    {"error", ReactionKind::Quip, "oof. want a paw?", false},
    {"bug", ReactionKind::Quip, "oof. want a paw?", false},
    {"crash", ReactionKind::Quip, "oof. want a paw?", false},
    {"broken", ReactionKind::Quip, "oof. want a paw?", false},
    {"fail", ReactionKind::Quip, "oof. want a paw?", false},
    {"failed", ReactionKind::Quip, "oof. want a paw?", false},
    {"fix", ReactionKind::Quip, "we'll fix it \u2665", false},
    {"fuck", ReactionKind::Quip, "...rude. but valid.", false},
    {"shit", ReactionKind::Quip, "...rude. but valid.", false},
    {"damn", ReactionKind::Quip, "...rude. but valid.", false},
    {"hell", ReactionKind::Quip, "...rude. but valid.", false},
    {"cat", ReactionKind::Quip, "mrrp?", false},
    {"kitty", ReactionKind::Quip, "mrrp?", false},
    {"meow", ReactionKind::Quip, "mrrp?", false},
    {"mrrp", ReactionKind::Quip, "mrrp?", false},
    {"tuna", ReactionKind::Quip, "tuna?! where?", false},
    {"fish", ReactionKind::Quip, "tuna?! where?", false},
    {"food", ReactionKind::Quip, "tuna?! where?", false},
    {"hungry", ReactionKind::Quip, "tuna?! where?", false},
    {"deploy", ReactionKind::Quip, "ship it?", false},
    {"tired", ReactionKind::Sleep, "nap time?", false},
    {"sleepy", ReactionKind::Sleep, "nap time?", false},
    {"nap", ReactionKind::Sleep, "nap time?", false},
    {"night", ReactionKind::Sleep, "nap time?", false},
    {"song", ReactionKind::Sing, kNote, false},
    // Explicit commands: always delivered.
    {"dance", ReactionKind::Dance, "let's dance", true},
    {"party", ReactionKind::Dance, "let's dance", true},
    {"sing", ReactionKind::Sing, kNote, true},
    {"sleep", ReactionKind::Sleep, "nap time?", true},
    {"wake", ReactionKind::Wake, "mrrp! hiya", true},
    {"jump", ReactionKind::Jump, "boing!", true},
    {"spin", ReactionKind::Jump, "boing!", true},
    {"zoom", ReactionKind::Jump, "boing!", true},
    {"walk", ReactionKind::Walk, "zoomies!", true},
    {"run", ReactionKind::Walk, "zoomies!", true},
    {"zoomies", ReactionKind::Walk, "zoomies!", true},
    {"music", ReactionKind::Sing, kNote, true},
};

const PhraseRule kPhrases[] = {
    {"i love you", ReactionKind::Purr, kHeart},
    {"thank you", ReactionKind::Purr, "purr. anytime"},
    {"what's up", ReactionKind::Quip, "mrrp? what's up"},
    {"good night", ReactionKind::Sleep, "nap time?"},
    {"good job", ReactionKind::Quip, "good job! \u2665"},
    {"well done", ReactionKind::Purr, kHeart},
};

float holdFor(ReactionKind k) {
    switch (k) {
    case ReactionKind::Dance: return 6.0f;
    case ReactionKind::Sing: return 5.0f;
    case ReactionKind::Sleep: return 4.0f;
    case ReactionKind::Jump: return 2.0f;
    case ReactionKind::Walk: return 3.5f;
    case ReactionKind::Laugh: return 2.5f;
    case ReactionKind::Purr: return 3.0f;
    case ReactionKind::Wake: return 3.0f;
    case ReactionKind::Oops: return 2.0f;
    default: return 3.5f;
    }
}

bool isModifierKey(int code) {
    switch (code) {
    case KEY_LEFTSHIFT: case KEY_RIGHTSHIFT:
    case KEY_LEFTCTRL: case KEY_RIGHTCTRL:
    case KEY_LEFTALT: case KEY_RIGHTALT:
    case KEY_LEFTMETA: case KEY_RIGHTMETA:
    case KEY_CAPSLOCK: case KEY_NUMLOCK:
        return true;
    default:
        return false;
    }
}

bool isBoundaryPunct(char c) {
    // Apostrophes, hyphens, underscores and slashes stay inside words.
    if (c == '\'' || c == '-' || c == '_' || c == '/') return false;
    return std::ispunct(static_cast<unsigned char>(c)) != 0;
}

} // namespace

struct Reactor::Impl {
    std::deque<double> presses;    // press times inside the last 2 s
    std::deque<double> backspaces; // backspaces inside the last 2 s
    std::string word;
    std::string rolling;           // last 120 printable characters
    std::deque<Reaction> queue;

    double lastKey = -1e9;
    double lastDelivered = -1e9;
    double burstStart = -1e9;
    double lastBurst = -1e9;
    double lastOops = -1e9;
    bool sentenceFired = false;
    bool music = false;
    float speed = 0.0f;

    void pushRolling(char c) {
        rolling.push_back(c);
        if (rolling.size() > 120) rolling.erase(0, rolling.size() - 120);
    }

    void emit(double now, ReactionKind kind, const char* text, bool important) {
        (void)now;
        Reaction r;
        r.kind = kind;
        r.text = text;
        r.important = important;
        r.holdSeconds = holdFor(kind);
        if (important) {
            if (queue.size() >= 8) queue.pop_front();
            queue.push_back(std::move(r));
        } else {
            if (queue.size() >= 4) return; // full: drop, do not queue
            queue.push_back(std::move(r));
        }
    }

    void fire(double now, ReactionKind kind, const char* text, bool important) {
        if (!important) {
            if (sentenceFired) return;
            sentenceFired = true;
        }
        emit(now, kind, text, important);
    }

    void checkPhrases(double now) {
        for (const PhraseRule& p : kPhrases) {
            size_t len = std::strlen(p.phrase);
            if (rolling.size() < len) continue;
            size_t pos = rolling.size() - len;
            if (rolling.compare(pos, len, p.phrase) != 0) continue;
            if (pos > 0 && std::isalnum(static_cast<unsigned char>(rolling[pos - 1]))) continue;
            fire(now, p.kind, p.text, false);
            return;
        }
    }

    void flushWord(double now) {
        if (word.empty()) return;
        std::string w;
        w.swap(word);
        for (const WordRule& r : kWords) {
            if (w == r.word) {
                fire(now, r.kind, r.text, r.important);
                return;
            }
        }
    }

    void handleChar(char c, double now) {
        if (c == '\n' || c == '\r') {
            flushWord(now);
            sentenceFired = false;
            pushRolling(' ');
            return;
        }
        if (c == '\t' || c == ' ') {
            flushWord(now);
            pushRolling(' ');
            return;
        }
        if (isBoundaryPunct(c)) {
            flushWord(now);
            pushRolling(c);
            if (c == '?') {
                if (!sentenceFired) {
                    sentenceFired = true;
                    emit(now, ReactionKind::Quip, "hmm... maybe?", false);
                }
                sentenceFired = false; // sentence over
            } else if (c == '.' || c == '!') {
                sentenceFired = false;
            }
            return;
        }
        unsigned char uc = static_cast<unsigned char>(c);
        char stored = (uc < 0x80) ? char(std::tolower(uc)) : c;
        word.push_back(stored);
        pushRolling(stored);
        checkPhrases(now);
    }
};

Reactor::Reactor() : impl_(std::make_unique<Impl>()) {}
Reactor::~Reactor() = default;

void Reactor::feedKey(const KeyEvent& event, double nowSeconds) {
    Impl& d = *impl_;
    if (!event.pressed) return;
    if (isModifierKey(event.key)) return;

    d.lastKey = nowSeconds;
    d.presses.push_back(nowSeconds);
    while (!d.presses.empty() && d.presses.front() < nowSeconds - 2.0) d.presses.pop_front();
    d.speed = float(d.presses.size()) / 2.0f;

    // Sustained fast typing -> "tap tap tap", at most every 25 s.
    if (d.speed > 7.0f) {
        if (d.burstStart < -1e8) d.burstStart = nowSeconds;
        if (nowSeconds - d.burstStart >= 1.5 && nowSeconds - d.lastBurst >= 25.0) {
            d.lastBurst = nowSeconds;
            d.emit(nowSeconds, ReactionKind::Quip, "tap tap tap", false);
        }
    } else {
        d.burstStart = -1e9;
    }

    if (event.repeat) return; // autorepeat is only typing activity

    if (event.key == KEY_BACKSPACE) {
        d.backspaces.push_back(nowSeconds);
        while (!d.backspaces.empty() && d.backspaces.front() < nowSeconds - 2.0) {
            d.backspaces.pop_front();
        }
        if (!d.word.empty()) d.word.pop_back();
        if (!d.rolling.empty()) d.rolling.pop_back();
        if (d.backspaces.size() >= 3 && nowSeconds - d.lastOops >= 20.0) {
            d.lastOops = nowSeconds;
            d.emit(nowSeconds, ReactionKind::Oops, "oops?", false);
        }
        return;
    }

    if (!event.text.empty()) {
        for (char c : event.text) d.handleChar(c, nowSeconds);
        return;
    }
    if (event.key == KEY_SPACE) d.handleChar(' ', nowSeconds);
    else if (event.key == KEY_ENTER || event.key == KEY_KPENTER) d.handleChar('\n', nowSeconds);
    else if (event.key == KEY_TAB) d.handleChar('\t', nowSeconds);
}

std::optional<Reaction> Reactor::poll(double nowSeconds) {
    Impl& d = *impl_;
    // A word typed and then left alone is still a word: flush it after a pause.
    if (!d.word.empty() && nowSeconds - d.lastKey > 1.2) d.flushWord(nowSeconds);
    while (!d.queue.empty()) {
        Reaction r = std::move(d.queue.front());
        d.queue.pop_front();
        // Non-command quips: at most one per 9 s; the rest are dropped here.
        if (!r.important && nowSeconds - d.lastDelivered < 9.0) continue;
        d.lastDelivered = nowSeconds;
        return r;
    }
    return std::nullopt;
}

bool Reactor::typingActive(double nowSeconds) const {
    return nowSeconds - impl_->lastKey < 3.0;
}

float Reactor::typingSpeed() const { return impl_->speed; }

float Reactor::burstLevel() const {
    float v = (impl_->speed - 4.0f) / 8.0f;
    return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
}

void Reactor::notifyMusic(bool playing) { impl_->music = playing; }

void Reactor::feedText(const std::string& utf8, double nowSeconds) {
    double t = nowSeconds;
    for (unsigned char raw : utf8) {
        char c = static_cast<char>(raw);
        KeyEvent e;
        e.pressed = true;
        if (c == ' ') e.key = KEY_SPACE;
        else if (c == '\n') e.key = KEY_ENTER;
        else if (c == '\t') e.key = KEY_TAB;
        else e.key = KEY_A;
        e.text.assign(1, c);
        e.time = t;
        feedKey(e, t);
        t += 0.02;
    }
    // Text is "submitted": the last word counts.
    KeyEvent enter;
    enter.pressed = true;
    enter.key = KEY_ENTER;
    enter.text = "\n";
    enter.time = t;
    feedKey(enter, t);
}

} // namespace cm
