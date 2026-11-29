// Sink-monitor audio analysis through parec. Local only: never the microphone.
#include "audio.h"

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/eventfd.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <numbers>
#include <thread>
#include <vector>

namespace cm {
namespace {

constexpr int kRate = 16000;
constexpr int kFrameSamples = 320;                     // 20 ms
constexpr int kFrameBytes = kFrameSamples * 2;
constexpr int kN = 512;                                // FFT size
constexpr int kHop = 256;
constexpr int kBins = kN / 2 + 1;
constexpr double kFluxHistorySeconds = 1.5;
constexpr size_t kFluxHistoryMax = size_t(kFluxHistorySeconds * kRate / kHop) + 2; // ~94
constexpr double kBeatRefractory = 0.22;
constexpr float kSilenceDb = -55.0f;

double monoSeconds() {
    struct timespec ts {};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return double(ts.tv_sec) + double(ts.tv_nsec) * 1e-9;
}

float clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }

bool execOnPath(const char* name) {
    const char* path = std::getenv("PATH");
    if (!path || !*path) path = "/usr/local/bin:/usr/bin:/bin";
    std::string p(path);
    size_t start = 0;
    while (start <= p.size()) {
        size_t end = p.find(':', start);
        if (end == std::string::npos) end = p.size();
        std::string dir = p.substr(start, end - start);
        if (!dir.empty() && access((dir + "/" + name).c_str(), X_OK) == 0) return true;
        start = end + 1;
    }
    return false;
}

struct Analyzer {
    // 2nd order lowpass (RBJ), 120 Hz, Q = 0.707 -> bass band.
    float b0 = 0, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
    float lx1 = 0, lx2 = 0, ly1 = 0, ly2 = 0;

    float win[kN] {};
    float cosT[kN / 2] {};
    float sinT[kN / 2] {};
    int rev[kN] {};
    float re[kN] {};
    float im[kN] {};
    float prevMag[kBins] {};
    bool havePrev = false;

    std::vector<float> pend; // samples not yet consumed by a 512 window

    std::deque<float> fluxHist;
    float threshold = 0.0f;
    float frameDb = -90.0f; // instantaneous level of the frame being analysed

    // smoothed values
    float rmsDb = -90.0f;
    float level = 0.0f;
    float bass = 0.0f;

    // beats
    std::uint64_t beats = 0;
    double lastBeat = -1e9;
    double prevBeat = -1e9;
    std::deque<double> intervals;
    float bpm = 0.0f;

    // music detection
    bool music = false;
    double loudSince = -1.0;
    double quietSince = -1.0;
    double musicFor = 0.0;

    Analyzer() {
        const double fc = 120.0;
        const double q = 0.70710678;
        const double w0 = 2.0 * std::numbers::pi * fc / double(kRate);
        const double cw = std::cos(w0);
        const double alpha = std::sin(w0) / (2.0 * q);
        const double a0 = 1.0 + alpha;
        b0 = float(((1.0 - cw) / 2.0) / a0);
        b1 = float((1.0 - cw) / a0);
        b2 = b0;
        a1 = float((-2.0 * cw) / a0);
        a2 = float((1.0 - alpha) / a0);

        for (int i = 0; i < kN; ++i) {
            win[i] = float(0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * i / double(kN - 1)));
        }
        for (int i = 0; i < kN / 2; ++i) {
            cosT[i] = float(std::cos(2.0 * std::numbers::pi * i / double(kN)));
            sinT[i] = float(std::sin(2.0 * std::numbers::pi * i / double(kN)));
        }
        int bits = 0;
        while ((1 << bits) < kN) ++bits;
        for (int i = 0; i < kN; ++i) {
            int r = 0;
            for (int b = 0; b < bits; ++b) {
                if (i & (1 << b)) r |= 1 << (bits - 1 - b);
            }
            rev[i] = r;
        }
        for (size_t i = 0; i < kFluxHistoryMax; ++i) fluxHist.push_back(0.0f);
    }

    void fft() {
        for (int i = 0; i < kN; ++i) {
            if (i < rev[i]) {
                std::swap(re[i], re[rev[i]]);
                std::swap(im[i], im[rev[i]]);
            }
        }
        for (int len = 2; len <= kN; len <<= 1) {
            int half = len >> 1;
            int step = kN / len;
            for (int i = 0; i < kN; i += len) {
                for (int j = 0; j < half; ++j) {
                    float wr = cosT[j * step];
                    float wi = -sinT[j * step];
                    int a = i + j;
                    int b = a + half;
                    float tr = re[b] * wr - im[b] * wi;
                    float ti = re[b] * wi + im[b] * wr;
                    re[b] = re[a] - tr;
                    im[b] = im[a] - ti;
                    re[a] += tr;
                    im[a] += ti;
                }
            }
        }
    }

    void stftFrame(float* mag) {
        for (int i = 0; i < kN; ++i) {
            re[i] = pend[size_t(i)] * win[i];
            im[i] = 0.0f;
        }
        fft();
        for (int k = 0; k < kBins; ++k) {
            mag[k] = std::sqrt(re[k] * re[k] + im[k] * im[k]) / float(kN);
        }
        pend.erase(pend.begin(), pend.begin() + kHop);
    }

    void spectralFlux(const float* mag) {
        if (!havePrev) {
            std::copy(mag, mag + kBins, prevMag);
            havePrev = true;
            return;
        }
        float flux = 0.0f;
        for (int k = 1; k < kBins; ++k) {
            float d = mag[k] - prevMag[k];
            if (d > 0.0f) flux += d;
        }
        flux /= float(kBins - 1);
        float energy = 0.0f;
        for (int k = 1; k < kBins; ++k) energy += mag[k];
        energy /= float(kBins - 1);
        std::copy(mag, mag + kBins, prevMag);

        // adaptive threshold: mean + 1.3 * std over the recent history
        double sum = 0.0, sum2 = 0.0;
        for (float v : fluxHist) {
            sum += v;
            sum2 += double(v) * double(v);
        }
        double n = double(std::max<size_t>(1, fluxHist.size()));
        double mean = sum / n;
        double var = std::max(0.0, sum2 / n - mean * mean);
        double th = mean + 1.3 * std::sqrt(var);
        th = std::max(th, mean * 1.6);
        th = std::max(th, 1e-6);
        threshold = float(th);

        fluxHist.push_back(flux);
        while (fluxHist.size() > kFluxHistoryMax) fluxHist.pop_front();

        double now = monoSeconds();
        if (flux > threshold && flux > 0.03f * energy && frameDb > kSilenceDb &&
            now - lastBeat > kBeatRefractory) {
            prevBeat = lastBeat;
            lastBeat = now;
            ++beats;
            if (prevBeat > -1e8) {
                double iv = now - prevBeat;
                if (iv > 0.2 && iv < 3.0) {
                    intervals.push_back(iv);
                    while (intervals.size() > 9) intervals.pop_front();
                }
            }
            if (!intervals.empty()) {
                std::vector<double> v(intervals.begin(), intervals.end());
                std::sort(v.begin(), v.end());
                double med = v[v.size() / 2];
                if (med > 1e-3) {
                    float b = float(60.0 / med);
                    bpm = std::min(180.0f, std::max(60.0f, b));
                }
            }
        }
    }

    void frame(const std::int16_t* samples, int n, double now) {
        // raw level
        double acc = 0.0;
        for (int i = 0; i < n; ++i) {
            double v = double(samples[i]) / 32768.0;
            acc += v * v;
        }
        double rms = std::sqrt(acc / double(n));
        float db = rms > 1e-7 ? float(20.0 * std::log10(rms)) : -90.0f;

        // attack / release smoothing (50 frames per second)
        float tau = db > rmsDb ? 0.060f : 0.400f;
        float coeff = 1.0f - std::exp(-0.020f / tau);
        rmsDb += (db - rmsDb) * coeff;

        // bass band
        double lacc = 0.0;
        for (int i = 0; i < n; ++i) {
            float x = float(samples[i]) / 32768.0f;
            float y = b0 * x + b1 * lx1 + b2 * lx2 - a1 * ly1 - a2 * ly2;
            lx2 = lx1;
            lx1 = x;
            ly2 = ly1;
            ly1 = y;
            lacc += double(y) * double(y);
        }
        float bassNow = clamp01(float(std::sqrt(lacc / double(n)) / 0.25));
        bass += (bassNow - bass) * (bassNow > bass ? 0.25f : 0.06f);

        frameDb = db;
        level = clamp01((rmsDb + 60.0f) / 50.0f);

        // spectrum
        pend.reserve(pend.size() + size_t(n));
        for (int i = 0; i < n; ++i) pend.push_back(float(samples[i]) / 32768.0f);
        float mag[kBins];
        while (pend.size() >= size_t(kN)) {
            stftFrame(mag);
            spectralFlux(mag);
        }

        // music with hysteresis
        if (rmsDb > -42.0f) {
            if (loudSince < 0.0) loudSince = now;
            quietSince = -1.0;
            if (!music && now - loudSince >= 1.2) {
                music = true;
                musicFor = 0.0f;
            }
        } else if (rmsDb < -48.0f) {
            if (quietSince < 0.0) quietSince = now;
            loudSince = -1.0;
            if (music && now - quietSince >= 3.0) {
                music = false;
                musicFor = 0.0f;
                bpm = 0.0f;
                intervals.clear();
            }
        } else {
            // in between: hold both timers
        }
        if (music) musicFor += 0.020;
    }
};

} // namespace

struct AudioMonitor::Impl {
    std::atomic<bool> stopFlag {false};
    std::atomic<bool> runningFlag {false};
    std::thread th;
    int wakeFd = -1;
    int pipeFd = -1;
    pid_t child = -1;

    mutable std::mutex mu;
    AudioStatus snap;
    double lastBeatMono = -1e9;

    ~Impl() {
        if (wakeFd >= 0) close(wakeFd);
    }

    void publish(const Analyzer& an, std::uint64_t beats) {
        std::lock_guard<std::mutex> lk(mu);
        snap.rmsDb = an.rmsDb;
        snap.level = an.level;
        snap.bass = an.bass;
        snap.music = an.music;
        snap.bpm = an.bpm;
        snap.beats = beats;
        snap.musicForSeconds = float(an.musicFor);
        snap.device = "@DEFAULT_MONITOR@";
        snap.running = runningFlag.load(std::memory_order_relaxed);
        lastBeatMono = an.lastBeat;
    }

    bool spawnChild() {
        int fds[2];
        if (pipe2(fds, O_CLOEXEC) != 0) return false;
        pid_t pid = fork();
        if (pid < 0) {
            close(fds[0]);
            close(fds[1]);
            return false;
        }
        if (pid == 0) {
            dup2(fds[1], STDOUT_FILENO);
            int dn = open("/dev/null", O_WRONLY);
            if (dn >= 0) dup2(dn, STDERR_FILENO);
            execlp("parec", "parec", "--device=@DEFAULT_MONITOR@", "--format=s16le",
                   "--rate=16000", "--channels=1", "--latency-msec=40", "--raw",
                   static_cast<char*>(nullptr));
            _exit(127);
        }
        close(fds[1]);
        int fl = fcntl(fds[0], F_GETFL, 0);
        if (fl >= 0) fcntl(fds[0], F_SETFL, fl | O_NONBLOCK);
        pipeFd = fds[0];
        child = pid;
        return true;
    }

    void closeChild() {
        if (pipeFd >= 0) {
            close(pipeFd);
            pipeFd = -1;
        }
        if (child > 0) {
            kill(child, SIGTERM);
            int status = 0;
            bool reaped = false;
            for (int i = 0; i < 100; ++i) {
                pid_t r = waitpid(child, &status, WNOHANG);
                if (r == child || (r < 0 && errno == ECHILD)) {
                    reaped = true;
                    break;
                }
                usleep(5000);
            }
            if (!reaped) {
                kill(child, SIGKILL);
                waitpid(child, &status, 0);
            }
            child = -1;
        }
        runningFlag = false;
    }

    void waitRetry(int ms) {
        while (ms > 0 && !stopFlag.load(std::memory_order_relaxed)) {
            struct pollfd p {wakeFd, POLLIN, 0};
            int r = poll(&p, 1, 100);
            if (r > 0 && (p.revents & POLLIN)) {
                std::uint64_t v = 0;
                (void)!read(wakeFd, &v, sizeof v);
            }
            ms -= 100;
        }
    }

    void run() {
        Analyzer an;
        std::vector<std::uint8_t> frame(static_cast<size_t>(kFrameBytes));
        size_t fill = 0;

        while (!stopFlag.load(std::memory_order_relaxed)) {
            if (pipeFd < 0) {
                if (!spawnChild()) {
                    waitRetry(2000);
                    continue;
                }
            }
            runningFlag = true;

            struct pollfd pf[2] = {{pipeFd, POLLIN, 0}, {wakeFd, POLLIN, 0}};
            int r = poll(pf, 2, 200);
            if (stopFlag.load(std::memory_order_relaxed)) break;
            if (r < 0) {
                if (errno == EINTR) continue;
                closeChild();
                continue;
            }
            if (pf[1].revents & POLLIN) {
                std::uint64_t v = 0;
                (void)!read(wakeFd, &v, sizeof v);
            }
            if (pf[0].revents & (POLLERR | POLLHUP | POLLNVAL)) {
                closeChild();
                continue;
            }
            if (!(pf[0].revents & POLLIN)) continue;

            std::uint8_t buf[4096];
            ssize_t n = 0;
            bool eof = false;
            while ((n = read(pipeFd, buf, sizeof buf)) > 0) {
                size_t off = 0;
                while (size_t(n) - off >= size_t(kFrameBytes - fill)) {
                    size_t take = size_t(kFrameBytes) - fill;
                    std::memcpy(frame.data() + fill, buf + off, take);
                    off += take;
                    fill = 0;
                    std::int16_t samples[kFrameSamples];
                    std::memcpy(samples, frame.data(), size_t(kFrameBytes));
                    an.frame(samples, kFrameSamples, monoSeconds());
                }
                if (off < size_t(n)) {
                    std::memcpy(frame.data() + fill, buf + off, size_t(n) - off);
                    fill += size_t(n) - off;
                }
                publish(an, an.beats);
            }
            if (n == 0) eof = true;
            else if (n < 0 && errno != EAGAIN && errno != EINTR) eof = true;
            if (eof) {
                publish(an, an.beats);
                closeChild();
                waitRetry(2000);
            }
        }
        publish(an, an.beats);
        closeChild();
    }
};

AudioMonitor::AudioMonitor() : impl_(std::make_unique<Impl>()) {}
AudioMonitor::~AudioMonitor() { stop(); }

bool AudioMonitor::start(std::string* error) {
    stop();
    Impl& d = *impl_;
    d.stopFlag = false;
    d.child = -1;
    d.pipeFd = -1;
    {
        std::lock_guard<std::mutex> lk(d.mu);
        d.snap = AudioStatus {};
        d.snap.device = "@DEFAULT_MONITOR@";
    }

    if (!execOnPath("parec")) {
        if (error) *error = "parec not found on PATH (needs PipeWire/PulseAudio tools)";
        return false;
    }
    if (!d.spawnChild()) {
        if (error) *error = "failed to spawn parec";
        return false;
    }

    // Wait for the first bytes so a broken device/parec is reported synchronously.
    bool ok = false;
    for (int i = 0; i < 12 && !ok; ++i) {
        struct pollfd p {d.pipeFd, POLLIN, 0};
        int r = poll(&p, 1, 100);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) continue;
        if (p.revents & (POLLERR | POLLNVAL)) break;
        if (p.revents & POLLIN) {
            ok = true;
            break;
        }
        if (p.revents & POLLHUP) break;
    }
    if (!ok) {
        d.closeChild();
        if (error) *error = "parec produced no data (is the default sink monitor available?)";
        return false;
    }

    d.wakeFd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (d.wakeFd < 0) {
        d.closeChild();
        if (error) *error = std::string("eventfd failed: ") + std::strerror(errno);
        return false;
    }
    d.runningFlag = true;
    d.th = std::thread([&d] { d.run(); });
    return true;
}

void AudioMonitor::stop() {
    Impl& d = *impl_;
    if (!d.th.joinable() && d.wakeFd < 0 && d.pipeFd < 0 && d.child < 0) {
        d.runningFlag = false;
        return;
    }
    d.stopFlag = true;
    if (d.wakeFd >= 0) {
        std::uint64_t one = 1;
        (void)!write(d.wakeFd, &one, sizeof one);
    }
    if (d.th.joinable()) d.th.join();
    if (d.wakeFd >= 0) {
        close(d.wakeFd);
        d.wakeFd = -1;
    }
    d.closeChild();
    d.runningFlag = false;
}

bool AudioMonitor::running() const {
    return impl_->runningFlag.load(std::memory_order_relaxed);
}

AudioStatus AudioMonitor::status() const {
    Impl& d = *impl_;
    AudioStatus s;
    {
        std::lock_guard<std::mutex> lk(d.mu);
        s = d.snap;
        double now = monoSeconds();
        if (d.lastBeatMono > -1e8) {
            float pulse = float(std::exp(-(now - d.lastBeatMono) / 0.18));
            s.beatPulse = pulse < 0.01f ? 0.0f : pulse;
        } else {
            s.beatPulse = 0.0f;
        }
    }
    s.running = d.runningFlag.load(std::memory_order_relaxed);
    return s;
}

} // namespace cm
