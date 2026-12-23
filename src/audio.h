#pragma once
// Listens to the default sink monitor through parec (PipeWire/PulseAudio).
// Fully local; never touches the microphone.

#include <cstdint>
#include <memory>
#include <string>

namespace cm {

struct AudioStatus {
    bool running = false;   // parec child alive
    bool music = false;     // sustained, rhythmic program audio
    float rmsDb = -90.0f;   // smoothed level, dBFS
    float level = 0.0f;     // smoothed 0..1 (perceptual-ish)
    float bass = 0.0f;      // 0..1 low-band energy
    float brightness = 0.0f; // 0 soft and tonal .. 1 drums and hiss
    float beatPulse = 0.0f; // 1.0 right after a beat, decays
    float bpm = 0.0f;       // 0 when unknown
    std::uint64_t beats = 0;
    float musicForSeconds = 0.0f;
    std::string device;     // monitor source name
};

class AudioMonitor {
public:
    AudioMonitor();
    ~AudioMonitor();
    AudioMonitor(const AudioMonitor&) = delete;
    AudioMonitor& operator=(const AudioMonitor&) = delete;

    bool start(std::string* error);
    void stop();
    bool running() const;

    // Cheap, thread-safe snapshot for the UI thread.
    AudioStatus status() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace cm
