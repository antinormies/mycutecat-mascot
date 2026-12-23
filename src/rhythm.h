#pragma once
// Finds the tempo and beat positions in a stream of spectra, and tells music
// from speech and other sounds. No I/O, no clock: time comes from the caller.

#include <cstdint>
#include <vector>

namespace cm {

class Rhythm {
public:
    // framesPerSecond: how often push() is called; bins: spectrum size.
    Rhythm(double framesPerSecond, int bins);

    // One spectrum frame, its level in dBFS, and its time in seconds.
    void push(const float* magnitudes, float db, double now);
    void reset();

    float bpm() const { return bpm_; }              // 0 when there is no clear beat
    std::uint64_t beats() const { return beats_; }  // counts tracked beats
    double lastBeat() const { return lastBeat_; }
    bool music() const { return music_; }

    // For tuning: the measurements behind music().
    float periodicity() const { return periodicity_; } // 0..1, how regular
    float gaps() const { return gaps_; }               // 0..1, share of near-silent frames
    float sustain() const { return sustain_; }         // 0..1, how long notes hold
    float hiss() const { return hiss_; }               // 0..1, how noise-like
    float score() const { return score_; }

private:
    void analyse(double now);
    float at(const std::vector<float>& ring, double framesAgo) const;

    double rate_;
    int bins_;
    std::vector<float> previous_;             // compressed spectrum
    std::vector<std::vector<float>> spectra_; // recent compressed spectra
    std::vector<float> onset_, power_, similar_;
    std::vector<float> work_, correlation_;
    std::size_t head_ = 0;   // next write position
    std::size_t filled_ = 0;
    int sinceAnalysis_ = 0;

    float bpm_ = 0.0f;
    float candidate_ = 0.0f;
    int agreement_ = 0;
    double nextBeat_ = 0.0;
    double lastBeat_ = -1.0e9;
    std::uint64_t beats_ = 0;

    float periodicity_ = 0.0f;
    float gaps_ = 0.0f;
    float sustain_ = 0.0f;
    float hiss_ = 0.0f;
    float score_ = 0.0f;
    double yesSince_ = -1.0;
    double noSince_ = -1.0;
    bool music_ = false;
};

} // namespace cm
