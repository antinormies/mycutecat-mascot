#pragma once
// Local reaction engine: turns recent typing into short cat reactions.
// No network, no model inference, no external services.

#include <memory>
#include <optional>
#include <string>

#include "keys.h"

namespace cm {

enum class ReactionKind {
    None,
    Quip,    // text bubble only
    Dance,   // command / music mood
    Sing,
    Sleep,
    Wake,
    Jump,
    Walk,
    Laugh,
    Purr,
    Oops
};

struct Reaction {
    ReactionKind kind = ReactionKind::None;
    std::string text;       // UTF-8, <= 32 chars
    float holdSeconds = 3.5f;
    bool important = false; // always delivered (explicit command), not throttled
};

class Reactor {
public:
    Reactor();
    ~Reactor();
    Reactor(const Reactor&) = delete;
    Reactor& operator=(const Reactor&) = delete;

    void feedKey(const KeyEvent& event, double nowSeconds);

    // Returns at most one queued reaction. Non-command quips are throttled here.
    std::optional<Reaction> poll(double nowSeconds);

    bool typingActive(double nowSeconds) const; // key within last 3.0 s
    float typingSpeed() const;                  // keys/second over last 2 s
    float burstLevel() const;                   // 0..1 fast-typing indicator

    // Called when the audio monitor changes music state.
    void notifyMusic(bool playing);

    // CLI/tests: feed plain text as if typed.
    void feedText(const std::string& utf8, double nowSeconds);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace cm
