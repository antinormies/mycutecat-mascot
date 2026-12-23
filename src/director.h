#pragma once
// Decides what the mascot does and says. Connects the chat brain, the audio
// monitor and touch to the animator and speech bubbles, and performs model
// replies cue by cue. Main-thread only.
//
// Privacy: only text the person sends her, her own state, music tempo/energy
// and time of day ever reach the gateway. Never keystrokes, window titles,
// screen contents or track names.

#include <memory>
#include <string>

#include "anim.h"
#include "audio.h"
#include "config.h"
#include "overlay.h"

namespace cm {

class Director {
public:
    Director(Animator& animator, Overlay& overlay, const Config& config);
    ~Director();
    Director(const Director&) = delete;
    Director& operator=(const Director&) = delete;

    // Connects or disconnects the gateway to match the config.
    void applyConfig();
    void stop();

    void ask(const std::string& text, double now);  // the person said something
    void poke(double now);                          // a click
    void setPetting(bool petting, double now);
    void setHeld(bool held, double now);
    void setComposing(bool composing);              // typing in the chat box

    // Once per frame, before Animator::update().
    void update(double now, const AudioStatus& audio, bool audioOn);

    bool conversing() const;   // waiting for, or performing, a reply
    std::string status() const; // "online", "off", or why chat is unavailable

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace cm
