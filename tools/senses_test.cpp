// CLI harness for the senses unit: global keys, sink-monitor audio, reactions.
#include "audio.h"
#include "keys.h"
#include "react.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

double sinceSeconds(Clock::time_point t0) {
    return std::chrono::duration<double>(Clock::now() - t0).count();
}

const char* kindName(cm::ReactionKind k) {
    switch (k) {
    case cm::ReactionKind::None: return "None";
    case cm::ReactionKind::Quip: return "Quip";
    case cm::ReactionKind::Dance: return "Dance";
    case cm::ReactionKind::Sing: return "Sing";
    case cm::ReactionKind::Sleep: return "Sleep";
    case cm::ReactionKind::Wake: return "Wake";
    case cm::ReactionKind::Jump: return "Jump";
    case cm::ReactionKind::Walk: return "Walk";
    case cm::ReactionKind::Laugh: return "Laugh";
    case cm::ReactionKind::Purr: return "Purr";
    case cm::ReactionKind::Oops: return "Oops";
    }
    return "?";
}

void usage(const char* argv0) {
    std::printf(
        "catmascot senses test\n"
        "\n"
        "usage:\n"
        "  %s --keys [--seconds N]      watch /dev/input, print every key event\n"
        "  %s --audio [--seconds N]     watch the sink monitor, print audio state\n"
        "  %s --react \"<text>\"          feed text and print the reactions\n"
        "  %s --react-selftest          deterministic reaction table, PASS/FAIL\n"
        "\n"
        "notes: --seconds defaults to 5. Typing needs the udev uaccess rule\n"
        "(scripts/enable-typing-sense.sh); without it --keys exits 2.\n",
        argv0, argv0, argv0, argv0);
}

int runKeys(double seconds) {
    cm::KeyListener keys;
    std::string error;
    if (!keys.start(&error)) {
        std::fprintf(stderr, "keys: %s\n", error.c_str());
        return 2;
    }
    std::printf("keys: %s\n", keys.status().c_str());

    int presses = 0, releases = 0, repeats = 0;
    Clock::time_point t0 = Clock::now();
    while (sinceSeconds(t0) < seconds) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        for (const cm::KeyEvent& e : keys.drain()) {
            if (e.repeat) ++repeats;
            else if (e.pressed) ++presses;
            else ++releases;
            std::printf("%7.3f key=%3d %-7s repeat=%d mods=%s%s%s%s text=\"%s\"\n", e.time,
                        e.key, e.pressed ? "press" : "release", e.repeat ? 1 : 0,
                        e.shift ? "S" : "", e.ctrl ? "C" : "", e.alt ? "A" : "",
                        e.super ? "M" : "", e.text.c_str());
        }
    }
    std::printf("summary: %d presses, %d releases, %d repeats, %d devices\n", presses,
                releases, repeats, keys.deviceCount());
    keys.stop();
    return 0;
}

int runAudio(double seconds) {
    cm::AudioMonitor audio;
    std::string error;
    if (!audio.start(&error)) {
        std::fprintf(stderr, "audio: %s\n", error.c_str());
        return 2;
    }
    std::printf("audio: listening to %s\n", audio.status().device.c_str());

    float maxRms = -90.0f;
    float maxBass = 0.0f;
    bool musicSeen = false;
    std::uint64_t beatsSeen = 0;
    float lastBpm = 0.0f;
    Clock::time_point t0 = Clock::now();
    Clock::time_point next = t0;
    while (sinceSeconds(t0) < seconds) {
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
        if (Clock::now() < next) continue;
        next += std::chrono::milliseconds(250);
        cm::AudioStatus s = audio.status();
        if (s.rmsDb > maxRms) maxRms = s.rmsDb;
        if (s.bass > maxBass) maxBass = s.bass;
        if (s.music) musicSeen = true;
        if (s.beats > beatsSeen) beatsSeen = s.beats;
        if (s.bpm > 0.0f) lastBpm = s.bpm;
        std::printf(
            "t=%5.2f run=%d rms=%7.2fdb level=%.2f bass=%.2f music=%d bpm=%5.1f beats=%llu "
            "pulse=%.2f for=%4.1fs\n",
            sinceSeconds(t0), s.running ? 1 : 0, s.rmsDb, s.level, s.bass, s.music ? 1 : 0,
            s.bpm, static_cast<unsigned long long>(s.beats), s.beatPulse, s.musicForSeconds);
        std::fflush(stdout);
    }
    std::printf("summary: maxrms=%.2fdb maxbass=%.2f music=%d beats=%llu bpm=%.1f\n", maxRms,
                maxBass, musicSeen ? 1 : 0, static_cast<unsigned long long>(beatsSeen), lastBpm);
    audio.stop();
    return 0;
}

int runReact(const std::string& text) {
    cm::Reactor reactor;
    reactor.feedText(text, 0.0);
    double now = 1.0;
    int count = 0;
    while (auto r = reactor.poll(now)) {
        std::printf("%s|%s\n", kindName(r->kind), r->text.c_str());
        ++count;
        now += 10.0; // drain past the 9 s quip throttle
    }
    if (count == 0) std::printf("(no reaction)\n");
    return 0;
}

struct Case {
    const char* input;
    cm::ReactionKind kind;
    const char* text; // "" = kind is enough
};

const Case kCases[] = {
    {"hello there", cm::ReactionKind::Wake, "mrrp! hiya"},
    {"hi", cm::ReactionKind::Wake, ""},
    {"hey cat", cm::ReactionKind::Wake, ""},
    {"yo", cm::ReactionKind::Wake, ""},
    {"thanks", cm::ReactionKind::Purr, "purr. anytime"},
    {"thank you so much", cm::ReactionKind::Purr, ""},
    {"i love you", cm::ReactionKind::Purr, ""},
    {"this is nice", cm::ReactionKind::Purr, ""},
    {"haha", cm::ReactionKind::Laugh, "hehehe"},
    {"lol", cm::ReactionKind::Laugh, ""},
    {"what is this?", cm::ReactionKind::Quip, "hmm... maybe?"},
    {"this build is broken", cm::ReactionKind::Quip, "oof. want a paw?"},
    {"bug on line 5", cm::ReactionKind::Quip, "oof. want a paw?"},
    {"we will fix it", cm::ReactionKind::Quip, "we'll fix it \u2665"},
    {"damn", cm::ReactionKind::Quip, "...rude. but valid."},
    {"meow", cm::ReactionKind::Quip, "mrrp?"},
    {"kitty", cm::ReactionKind::Quip, "mrrp?"},
    {"i want tuna", cm::ReactionKind::Quip, "tuna?! where?"},
    {"compile it", cm::ReactionKind::None, ""},
    {"i am so tired", cm::ReactionKind::Sleep, "nap time?"},
    {"good night", cm::ReactionKind::Sleep, ""},
    {"la la song", cm::ReactionKind::Sing, ""},
    {"let's dance", cm::ReactionKind::Dance, "let's dance"},
    {"party time", cm::ReactionKind::Dance, ""},
    {"do a jump", cm::ReactionKind::Jump, "boing!"},
    {"spin", cm::ReactionKind::Jump, ""},
    {"walk", cm::ReactionKind::Walk, "zoomies!"},
    {"run", cm::ReactionKind::Walk, ""},
    {"zoomies", cm::ReactionKind::Walk, ""},
    {"wake", cm::ReactionKind::Wake, ""},
    {"sing", cm::ReactionKind::Sing, "\u266a la la la"},
    {"sleep", cm::ReactionKind::Sleep, ""},
    {"music", cm::ReactionKind::Sing, ""},
    {"what's up", cm::ReactionKind::Quip, "mrrp? what's up"},
    {"good job", cm::ReactionKind::Quip, ""},
    {"well done", cm::ReactionKind::Purr, ""},
    {"int main() { return 0; }", cm::ReactionKind::None, ""},
    {"git status", cm::ReactionKind::None, ""},
};

int runSelfTest() {
    int pass = 0;
    int fail = 0;
    double base = 100.0;
    for (const Case& c : kCases) {
        cm::Reactor reactor;
        reactor.feedText(c.input, base);
        std::vector<cm::Reaction> got;
        double now = base + 1.0;
        while (auto r = reactor.poll(now)) {
            got.push_back(*r);
            now += 10.0;
        }

        bool ok;
        if (c.kind == cm::ReactionKind::None) {
            ok = got.empty();
        } else if (got.empty()) {
            ok = false;
        } else if (got.front().kind != c.kind) {
            ok = false;
        } else if (c.text[0] != '\0') {
            ok = false;
            for (const cm::Reaction& r : got) {
                if (r.text == c.text) ok = true;
            }
        } else {
            ok = true;
        }

        if (got.empty()) {
            std::printf("%-26s => (none)\n", c.input);
        } else {
            std::printf("%-26s => %s|%s\n", c.input, kindName(got.front().kind),
                        got.front().text.c_str());
        }
        if (ok) {
            ++pass;
        } else {
            ++fail;
            if (c.kind == cm::ReactionKind::None) {
                std::printf("  FAIL: expected no reaction, got %zu\n", got.size());
            } else {
                std::printf("  FAIL: expected %s|%s\n", kindName(c.kind), c.text);
            }
        }
        base += 30.0;
    }
    std::printf("\nreact-selftest: %d passed, %d failed, %d cases\n", pass, fail,
                int(sizeof(kCases) / sizeof(kCases[0])));
    return fail == 0 ? 0 : 1;
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        usage(argv[0]);
        return 1;
    }
    std::string mode = argv[1];
    double seconds = 5.0;
    std::string text;

    for (int i = 2; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--seconds" && i + 1 < argc) {
            seconds = std::atof(argv[++i]);
            if (seconds <= 0.0) seconds = 1.0;
        } else if (a.rfind("--seconds=", 0) == 0) {
            seconds = std::atof(a.c_str() + 10);
            if (seconds <= 0.0) seconds = 1.0;
        } else if (!a.empty() && a[0] != '-' && text.empty()) {
            text = a;
        }
    }

    if (mode == "--keys") return runKeys(seconds);
    if (mode == "--audio") return runAudio(seconds);
    if (mode == "--react") {
        size_t first = 2;
        while (first < size_t(argc) && std::strcmp(argv[first], "--seconds") == 0) first += 2;
        if (first < size_t(argc)) text = argv[first];
        if (text.empty()) {
            std::fprintf(stderr, "react: needs some text\n");
            return 1;
        }
        return runReact(text);
    }
    if (mode == "--react-selftest") return runSelfTest();

    usage(argv[0]);
    return 1;
}
