#include "rhythm.h"

#include <algorithm>
#include <cmath>

namespace cm {
namespace {

constexpr double kWindow = 8.0;      // seconds of onsets used for the tempo
constexpr double kMusicWindow = 4.0; // seconds used to judge music or speech
constexpr float kMinBpm = 62.0f;
constexpr float kMaxBpm = 184.0f;
constexpr float kQuietDb = -50.0f;
constexpr int kCombTeeth = 4;
constexpr double kLead = 0.06;
constexpr std::size_t kSpectraKept = 9; // about 130 ms apart when compared

float clamp01(float v) { return std::clamp(v, 0.0f, 1.0f); }

} // namespace

Rhythm::Rhythm(double framesPerSecond, int bins)
    : rate_(framesPerSecond), bins_(bins), previous_(static_cast<std::size_t>(bins), 0.0f),
      spectra_(kSpectraKept, std::vector<float>(static_cast<std::size_t>(bins), 0.0f)) {
    const auto size = static_cast<std::size_t>(kWindow * rate_);
    onset_.assign(size, 0.0f);
    power_.assign(size, 0.0f);
    similar_.assign(size, 0.0f);
}

void Rhythm::reset() {
    head_ = filled_ = 0;
    bpm_ = candidate_ = 0.0f;
    agreement_ = 0;
    periodicity_ = gaps_ = sustain_ = hiss_ = score_ = 0.0f;
    yesSince_ = noSince_ = -1.0;
    music_ = false;
}

float Rhythm::at(const std::vector<float>& ring, double framesAgo) const {
    const auto whole = static_cast<std::size_t>(framesAgo);
    if (whole + 2 > filled_) return 0.0f;
    const auto fraction = static_cast<float>(framesAgo - static_cast<double>(whole));
    const std::size_t size = ring.size();
    const float a = ring[(head_ + size - 1 - whole) % size];
    const float b = ring[(head_ + 2 * size - 2 - whole) % size];
    return a + (b - a) * fraction;
}

void Rhythm::push(const float* magnitudes, float db, double now) {
    // Log compression makes quiet hi-hats and loud drums count alike.
    std::vector<float>& current = spectra_[head_ % kSpectraKept];
    const std::vector<float>& older = spectra_[(head_ + 1) % kSpectraKept];
    float rise = 0.0f;
    double dot = 0.0;
    double lengthA = 0.0;
    double lengthB = 0.0;
    double logSum = 0.0;
    double sum = 0.0;
    for (int k = 1; k < bins_; ++k) {
        const auto i = static_cast<std::size_t>(k);
        const float value = std::log1p(1000.0f * magnitudes[k]);
        // The low bins carry kick and bass, which mark the beat best.
        const float weight = k < 12 ? 4.0f : 1.0f;
        logSum += std::log(static_cast<double>(magnitudes[k]) + 1.0e-9);
        sum += static_cast<double>(magnitudes[k]) + 1.0e-9;
        rise += weight * std::max(0.0f, value - previous_[i]);
        previous_[i] = value;
        dot += static_cast<double>(value) * older[i];
        lengthA += static_cast<double>(value) * value;
        lengthB += static_cast<double>(older[i]) * older[i];
        current[i] = value;
    }
    const std::size_t size = onset_.size();
    onset_[head_ % size] = rise / static_cast<float>(bins_);
    power_[head_ % size] = db > -89.0f ? std::pow(10.0f, db / 20.0f) : 0.0f;
    similar_[head_ % size] =
        static_cast<float>(dot / std::max(std::sqrt(lengthA * lengthB), 1.0e-9));
    // Spectral flatness: near 1 for a fan or static, low for anything with notes.
    if (db > kQuietDb) {
        const double flat = std::exp(logSum / (bins_ - 1)) / (sum / (bins_ - 1));
        hiss_ += (static_cast<float>(flat) - hiss_) * 0.01f;
    }
    // Keep head_ below the common period of both rings.
    head_ = (head_ + 1) % (size * kSpectraKept);
    filled_ = std::min(filled_ + 1, size);

    if (++sinceAnalysis_ >= static_cast<int>(rate_ * 0.4)) {
        sinceAnalysis_ = 0;
        analyse(now);
    }
    if (bpm_ > 0.0f && now >= nextBeat_) {
        lastBeat_ = now;
        ++beats_;
        const double period = 60.0 / static_cast<double>(bpm_);
        nextBeat_ += period;
        if (nextBeat_ <= now) nextBeat_ = now + period;
    }
}

void Rhythm::analyse(double now) {
    // Music or not: speech is full of short gaps and never holds a note.
    const std::size_t recent =
        std::min(filled_, static_cast<std::size_t>(kMusicWindow * rate_));
    if (static_cast<double>(recent) < rate_) return;
    double mean = 0.0;
    for (std::size_t i = 0; i < recent; ++i) mean += at(power_, static_cast<double>(i));
    mean /= static_cast<double>(recent);
    int low = 0;
    int voiced = 0;
    double held = 0.0;
    for (std::size_t i = 0; i + 1 < recent; ++i) {
        const float level = at(power_, static_cast<double>(i));
        if (level < 0.30 * mean) {
            ++low;
        } else {
            ++voiced;
            held += at(similar_, static_cast<double>(i));
        }
    }
    gaps_ = static_cast<float>(low) / static_cast<float>(recent);
    sustain_ = voiced > 0 ? static_cast<float>(held / voiced) : 0.0f;
    const bool quiet = 20.0 * std::log10(std::max(mean, 1.0e-6)) < static_cast<double>(kQuietDb);

    // Tempo: autocorrelation of the onsets, scored at 1, 2, 3 and 4 beats.
    const auto count = static_cast<int>(filled_);
    work_.resize(filled_);
    float average = 0.0f;
    for (int i = 0; i < count; ++i) {
        work_[static_cast<std::size_t>(i)] = at(onset_, i);
        average += work_[static_cast<std::size_t>(i)];
    }
    average /= static_cast<float>(count);
    for (float& v : work_) v -= average;
    const int maxLag = std::min(count * 2 / 3, static_cast<int>(rate_ * 60.0 / kMinBpm * kCombTeeth) + 2);
    correlation_.assign(static_cast<std::size_t>(maxLag + 1), 0.0f);
    for (int lag = 0; lag <= maxLag; ++lag) {
        double sum = 0.0;
        for (int i = 0; i + lag < count; ++i) {
            sum += static_cast<double>(work_[static_cast<std::size_t>(i)]) *
                   work_[static_cast<std::size_t>(i + lag)];
        }
        correlation_[static_cast<std::size_t>(lag)] = static_cast<float>(sum / (count - lag));
    }
    const float zero = std::max(correlation_[0], 1.0e-9f);
    float best = 0.0f;
    float bestBpm = 0.0f;
    for (float tempo = kMinBpm; tempo <= kMaxBpm; tempo += 0.5f) {
        const double lag = rate_ * 60.0 / static_cast<double>(tempo);
        float sum = 0.0f;
        int teeth = 0;
        for (int k = 1; k <= kCombTeeth; ++k) {
            const double position = lag * k;
            if (position + 1.0 >= maxLag) break;
            const auto base = static_cast<std::size_t>(position);
            const auto fraction = static_cast<float>(position - static_cast<double>(base));
            sum += correlation_[base] + (correlation_[base + 1] - correlation_[base]) * fraction;
            ++teeth;
        }
        if (teeth < 2) continue;
        const float octaves = std::log2(tempo / 118.0f);
        const float score = sum / static_cast<float>(teeth) / zero *
                            std::exp(-0.5f * octaves * octaves / (0.75f * 0.75f));
        if (score > best) {
            best = score;
            bestBpm = tempo;
        }
    }
    periodicity_ += (clamp01(best) - periodicity_) * 0.5f;

    // Follow small drifts at once; a new tempo must be seen three times.
    const auto close = [](float a, float b) { return std::abs(a - b) < 0.035f * b; };
    if (best < 0.10f || quiet) {
        if (++agreement_ > 8 || quiet) bpm_ = 0.0f;
    } else if (bpm_ > 0.0f && close(bestBpm, bpm_)) {
        bpm_ += (bestBpm - bpm_) * 0.3f;
        agreement_ = 0;
    } else {
        agreement_ = candidate_ > 0.0f && close(bestBpm, candidate_) ? agreement_ + 1 : 1;
        candidate_ = bestBpm;
        if (agreement_ >= 3) {
            bpm_ = bestBpm;
            agreement_ = 0;
            nextBeat_ = now;
        }
    }

    // Phase: slide a grid of beats over the onsets and keep the best fit.
    if (bpm_ > 0.0f) {
        const double period = rate_ * 60.0 / static_cast<double>(bpm_);
        double bestOffset = 0.0;
        float bestSum = -1.0f;
        for (double offset = 0.0; offset < period; offset += 0.5) {
            float sum = 0.0f;
            float weight = 1.0f;
            for (double p = offset; p < static_cast<double>(count) - 2.0; p += period) {
                sum += weight * at(onset_, p);
                weight *= 0.92f;
            }
            if (sum > bestSum) {
                bestSum = sum;
                bestOffset = offset;
            }
        }
        const double seconds = period / rate_;
        // Lead a little: capture and drawing are late by about this much.
        const double expected = now - bestOffset / rate_ + seconds - kLead;
        double error = expected - nextBeat_;
        error -= std::round(error / seconds) * seconds;
        nextBeat_ += std::abs(error) > 0.25 * seconds ? error : error * 0.4;
    }

    const float smoothness = clamp01((0.42f - gaps_) / 0.30f);
    const float holding = clamp01((sustain_ - 0.80f) / 0.14f);
    const float beat = clamp01((periodicity_ - 0.12f) / 0.25f);
    score_ = quiet ? 0.0f : 0.40f * smoothness + 0.25f * holding + 0.35f * beat -
                                 clamp01((hiss_ - 0.55f) / 0.15f) * 0.5f;

    if (score_ > 0.52f) {
        if (yesSince_ < 0.0) yesSince_ = now;
        noSince_ = -1.0;
        if (now - yesSince_ > 1.5) music_ = true;
    } else if (score_ < 0.40f) {
        if (noSince_ < 0.0) noSince_ = now;
        yesSince_ = -1.0;
        if (now - noSince_ > 2.8) music_ = false;
    }
}

} // namespace cm
