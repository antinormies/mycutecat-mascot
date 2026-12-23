// Exercises the gateway client. With no arguments it needs tools/mock_gateway.py
// on 127.0.0.1:8917. `brain_test --live-check` only asks the configured gateway
// whether chat is enabled (free; sends no text).
#include <chrono>
#include <cstdio>
#include <string>
#include <thread>

#include "brain.h"
#include "config.h"

namespace {

using Clock = std::chrono::steady_clock;

struct Outcome {
    std::string text;
    std::string end; // "done" or the error code
    double seconds = 0.0;
};

Outcome wait(cm::Brain& brain, int id, double limit = 20.0) {
    Outcome outcome;
    const auto start = Clock::now();
    const auto elapsed = [&] {
        return std::chrono::duration<double>(Clock::now() - start).count();
    };
    while (elapsed() < limit) {
        for (const cm::BrainEvent& event : brain.drain()) {
            if (event.request != id) {
                outcome.text += "<stale>";
                continue;
            }
            switch (event.kind) {
            case cm::BrainEvent::Kind::Delta: outcome.text += event.text; break;
            case cm::BrainEvent::Kind::Done: outcome.end = "done"; break;
            case cm::BrainEvent::Kind::Available: outcome.end = "available"; break;
            default: outcome.end = event.code; break;
            }
        }
        if (!outcome.end.empty()) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    outcome.seconds = elapsed();
    return outcome;
}

int failures = 0;
void expect(const char* name, bool ok, const Outcome& got) {
    std::printf("%s %-26s end=%s %.2fs text=%.60s\n", ok ? "ok  " : "FAIL", name, got.end.c_str(),
                got.seconds, got.text.c_str());
    failures += ok ? 0 : 1;
}

int ask(cm::Brain& brain, const std::string& text) {
    return brain.ask({{"system", "test"}, {"user", text}}, 200);
}

} // namespace

int main(int argc, char** argv) {
    cm::Brain brain;
    std::string error;
    if (argc > 1 && std::string(argv[1]) == "--live-check") {
        cm::Config config;
        config.load(nullptr);
        if (!brain.start({config.gatewayUrl, cm::Config::gatewayKey()}, &error)) {
            std::printf("cannot start: %s\n", error.c_str());
            return 1;
        }
        brain.checkAvailability();
        std::printf("gateway says: %s\n", wait(brain, 0).end.c_str());
        return 0;
    }

    const std::string key(40, '0');
    const std::string url = "http://127.0.0.1:8917";
    Outcome none;
    expect("rejects a bad key", !brain.start({url, "nope"}, &error), none);
    expect("rejects plain http", !brain.start({"http://example.com", key}, &error), none);
    expect("rejects lookalike host", !brain.start({"http://127.0.0.1.example.com", key}, &error),
           none);
    if (!brain.start({url, key}, &error)) {
        std::printf("FAIL start: %s\n", error.c_str());
        return 1;
    }
    brain.checkAvailability();
    Outcome got = wait(brain, 0);
    expect("availability", got.end == "available", got);
    got = wait(brain, ask(brain, "hello"));
    expect("full reply", got.end == "done" && got.text.ends_with("company?"), got);
    got = wait(brain, ask(brain, "caf\u00e9 \"quotes\" \\ \n tab\t"));
    expect("escaping", got.end == "done", got);
    got = wait(brain, ask(brain, "!403"));
    expect("403 is not retried", got.end == "CAPABILITY_NOT_IN_PLAN" && got.seconds < 0.4, got);
    got = wait(brain, ask(brain, "!flaky"));
    expect("502 twice, then works", got.end == "done", got);
    got = wait(brain, ask(brain, "!502"));
    expect("502 gives up", got.end == "UPSTREAM_ERROR" && got.seconds < 6.0, got);
    got = wait(brain, ask(brain, "!midfail"));
    expect("failure mid-reply", got.end == "UPSTREAM_ERROR" && !got.text.empty(), got);
    got = wait(brain, ask(brain, "!drop"));
    expect("dropped connection", got.end != "done" && !got.end.empty() && !got.text.empty(), got);
    got = wait(brain, ask(brain, std::string(20000, 'a')));
    expect("oversized question", got.end == "PAYLOAD_TOO_LARGE", got);
    {
        std::vector<cm::ChatMessage> history = {{"system", "rules"}};
        for (int i = 0; i < 30; ++i) history.push_back({i % 2 ? "assistant" : "user",
                                                        std::string(1000, 'b')});
        history.push_back({"user", "hello"});
        got = wait(brain, brain.ask(history, 200));
        expect("long history is trimmed", got.end == "done", got);
    }
    {
        ask(brain, "!slow");
        std::this_thread::sleep_for(std::chrono::milliseconds(1300));
        got = wait(brain, ask(brain, "hello"));
        expect("new question interrupts", got.end == "done" && got.seconds < 3.0 &&
                                              got.text.find("<stale>") == std::string::npos,
               got);
    }
    {
        ask(brain, "!slow");
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        const auto start = Clock::now();
        brain.stop();
        got = {};
        got.seconds = std::chrono::duration<double>(Clock::now() - start).count();
        expect("quits during a reply", got.seconds < 1.6, got);
    }
    std::printf("%s\n", failures ? "FAILED" : "OK");
    return failures ? 1 : 0;
}
