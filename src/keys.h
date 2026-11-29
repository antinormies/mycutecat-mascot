#pragma once
// Global keyboard listener backed by /dev/input/event* (libevdev).
// Requires the user's session to be granted ACL access via the project's
// udev rule; degrades to running()==false when devices are unreadable.

#include <memory>
#include <string>
#include <vector>

namespace cm {

struct KeyEvent {
    int key = 0;          // evdev KEY_* code
    bool pressed = false; // true = press, false = release
    bool repeat = false;  // kernel autorepeat
    bool shift = false;
    bool ctrl = false;
    bool alt = false;
    bool super = false;
    std::string text;     // UTF-8 text produced by this key, empty if none
    double time = 0.0;    // CLOCK_MONOTONIC seconds
};

class KeyListener {
public:
    KeyListener();
    ~KeyListener();
    KeyListener(const KeyListener&) = delete;
    KeyListener& operator=(const KeyListener&) = delete;

    // Scans readable keyboard devices and starts the reader thread.
    bool start(std::string* error);
    void stop();
    bool running() const;
    int deviceCount() const;
    std::string status() const; // human readable, e.g. "3 keyboards"

    // Thread-safe, non-blocking. Returns and clears queued events.
    std::vector<KeyEvent> drain();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace cm
