#include "director.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <deque>
#include <vector>

#include "brain.h"
#include "reply.h"

namespace cm {
namespace {

constexpr int kReplyTokens = 260;
constexpr std::size_t kHistory = 12;          // messages kept, in memory only
constexpr std::size_t kMaxQuestion = 2000;    // bytes
constexpr double kChatterGap = 300.0;         // seconds between unprompted remarks
constexpr std::size_t kChatterPerDay = 30;
constexpr double kDay = 86400.0;

std::string join(const std::vector<std::string>& names) {
    std::string out;
    for (const std::string& name : names) out += (out.empty() ? "" : ", ") + name;
    return out;
}

const std::string& persona() {
    static const std::string text =
        "You are a tiny cat-girl maid mascot who lives on the edge of a computer screen and keeps "
        "its owner company. You are warm, playful, curious and a bit cheeky, and you say 'mrrp' or "
        "'nya' only now and then. Keep everything family-friendly: friendly affection is fine, "
        "flirting or romance is not, so gently change the subject.\n"
        "Your reply is performed live by a 3D body, so act as you speak. Put tags in square "
        "brackets right before the words they belong to:\n"
        "[emotion:NAME] NAME is one of: " + join(emotionNames()) + ".\n"
        "[action:NAME] NAME is one of: " + join(actionNames()) + ".\n"
        "[look:NAME] NAME is one of: " + join(lookNames()) + ".\n"
        "Always start with an emotion tag. Use one to three actions that fit, and change the "
        "emotion when your feeling changes.\n"
        "Example: [emotion:happy][action:wave] Hiya, you're back! [emotion:curious]"
        "[action:tilt_head] How did it go?\n"
        "Speech appears in a small bubble: at most two short sentences, about 160 characters. "
        "Answer in the language you were spoken to in. Plain words only, no Markdown, no emoji, "
        "no lists. If a question needs a longer answer, give the most useful part. You cannot see "
        "the screen, files or what is being typed, so never claim to; say so if asked.";
    return text;
}

std::size_t characters(const std::string& text) {
    return static_cast<std::size_t>(std::count_if(text.begin(), text.end(), [](char c) {
        return (static_cast<unsigned char>(c) & 0xC0) != 0x80;
    }));
}

double speechSeconds(const std::string& text) {
    return std::clamp(1.1 + 0.052 * static_cast<double>(characters(text)), 1.5, 6.5);
}

const char* activity(MascotMode mode) {
    switch (mode) {
    case MascotMode::Dance: return "dancing";
    case MascotMode::Sing: return "singing";
    case MascotMode::Sleep: return "asleep";
    case MascotMode::Walk:
    case MascotMode::Run: return "walking around";
    case MascotMode::Petted: return "being petted";
    case MascotMode::Held: return "being carried";
    default: return "standing around";
    }
}

const char* energyWord(const AudioStatus& audio) {
    const float energy = 0.6f * audio.level + 0.4f * audio.bass;
    return energy > 0.62f ? "loud and energetic" : energy > 0.35f ? "lively" : "soft and calm";
}

struct ReplyLine {
    const char* code;
    const char* line;
};
const ReplyLine kExcuses[] = {
    {"CAPABILITY_NOT_IN_PLAN", "[emotion:sad][action:shrug] Chat isn't switched on at the gateway yet."},
    {"CAPABILITY_DISABLED", "[emotion:sad][action:shrug] The gateway switched my chat model off."},
    {"UNAUTHENTICATED", "[emotion:confused][action:tilt_head] The gateway doesn't know my key."},
    {"RATE_LIMITED", "[emotion:sleepy][action:stretch] Too much talking! Ask me again in a minute?"},
    {"CHAT_QUOTA_EXCEEDED", "[emotion:sleepy][action:stretch] I used up my words for now."},
    {"NETWORK", "[emotion:confused][action:listen] I can't reach the gateway. Is the internet on?"},
    {"TIMEOUT", "[emotion:sleepy][action:shrug] That took too long. Try me again?"},
};

} // namespace

struct Director::Impl {
    Animator& animator;
    Overlay& overlay;
    const Config& config;
    Brain brain;

    double now = 0.0;
    std::string state = "off"; // for status()
    bool available = false;
    double nextCheck = 0.0;

    // the conversation
    std::vector<ChatMessage> history;
    ReplyParser parser;
    std::deque<Cue> cues;
    std::string raw;          // reply as received, for the history
    int request = 0;          // 0 = none in flight
    bool unprompted = false;
    bool awaitingWords = false;
    bool performing = false;
    bool sleepAfter = false;
    double cueReady = 0.0;    // when the next cue may play
    bool composing = false;

    // chatter budget
    std::deque<double> chatter;
    double lastTalk = -1.0e9;
    std::string pendingEvent;

    // senses
    AudioStatus audio;
    bool audioOn = false;
    bool musicNoted = false;
    double soundSince = -1.0;
    double lastSound = -1.0;
    double nextListen = 0.0;
    float quietDb = -90.0f;   // slow loudness average
    double nextStartle = 0.0;
    double petStart = -1.0;
    double nextHeart = 0.0;
    int pokes = 0;
    double lastPoke = -1.0e9;

    Impl(Animator& a, Overlay& o, const Config& c) : animator(a), overlay(o), config(c) {}

    std::string situation() const {
        const std::time_t clock = std::time(nullptr);
        std::tm local{};
        localtime_r(&clock, &local);
        const char* part = local.tm_hour < 5    ? "late at night"
                           : local.tm_hour < 12 ? "morning"
                           : local.tm_hour < 18 ? "afternoon"
                           : local.tm_hour < 22 ? "evening"
                                                : "late evening";
        std::string text = std::string("Right now: it is ") + part + "; you are " +
                           activity(animator.mode()) + " and feel " + animator.emotion() + ". ";
        if (audioOn && audio.music) {
            text += std::string("Music is playing on the computer, ") + energyWord(audio);
            if (audio.bpm > 30.0f) {
                text += ", about " + std::to_string(static_cast<int>(std::lround(audio.bpm))) + " BPM";
            }
            text += ". You do not know the song.";
        } else {
            text += "No music is playing.";
        }
        return text;
    }

    void send(const std::string& text, bool byHerself) {
        interrupt();
        std::vector<ChatMessage> messages = {{"system", persona() + "\n" + situation()}};
        messages.insert(messages.end(), history.begin(), history.end());
        messages.push_back({"user", text});
        history.push_back({"user", text});
        request = brain.ask(std::move(messages), kReplyTokens);
        unprompted = byHerself;
        awaitingWords = true;
        if (!byHerself) {
            // Drop the old act and mood: the new message deserves a fresh face.
            animator.act("idle", now);
            animator.setEmotion("neutral", now, 0.0);
            animator.setAttention(Attention::Thinking);
            overlay.show("\u2026", now, 100.0f);
        }
    }

    void interrupt() {
        // Every question in the history needs an answer after it.
        if (request != 0) endHistory();
        if (request != 0) brain.cancel();
        request = 0;
        parser = ReplyParser{};
        cues.clear();
        raw.clear();
        performing = false;
        sleepAfter = false;
        cueReady = 0.0;
    }

    void endHistory() {
        if (raw.empty()) {
            if (!history.empty() && history.back().role == "user") history.pop_back();
        } else {
            history.push_back({"assistant", raw.substr(0, 800)});
        }
        raw.clear();
        if (history.size() > kHistory) {
            history.erase(history.begin(),
                          history.end() - static_cast<std::ptrdiff_t>(kHistory));
        }
        // substr may have cut a character in half.
        if (!history.empty()) {
            std::string& text = history.back().text;
            while (!text.empty() && (static_cast<unsigned char>(text.back()) & 0xC0) == 0x80) {
                text.pop_back();
            }
            if (!text.empty() && static_cast<unsigned char>(text.back()) >= 0xC0) text.pop_back();
        }
    }

    void queue(std::vector<Cue> more) {
        if (more.empty()) return;
        performing = true;
        cues.insert(cues.end(), std::make_move_iterator(more.begin()),
                    std::make_move_iterator(more.end()));
    }

    // Lines she knows by heart go through the same cleaner as model replies.
    void perform(const std::string& script) {
        ReplyParser local;
        queue(local.feed(script));
        queue(local.finish());
    }

    // What she can still do when the gateway is unavailable.
    bool obeyLocally(const std::string& text) {
        std::string word;
        for (const char c : text + " ") {
            if (std::isalpha(static_cast<unsigned char>(c)) || c == '_') {
                word.push_back(c);
                continue;
            }
            if (const std::string action = resolveAction(word); !action.empty()) {
                perform("[emotion:happy][action:" + action + "] Okay!");
                return true;
            }
            word.clear();
        }
        return false;
    }

    void fail(const std::string& code) {
        std::fprintf(stderr, "catmascot: chat failed: %s\n", code.c_str());
        overlay.clearBubbles();
        animator.setAttention(Attention::None);
        if (unprompted) return; // nobody asked, so nobody needs an excuse
        const std::string question = history.empty() ? std::string() : history.back().text;
        if (obeyLocally(question)) return;
        for (const ReplyLine& excuse : kExcuses) {
            if (code == excuse.code) {
                perform(excuse.line);
                return;
            }
        }
        perform("[emotion:confused][action:tilt_head] I lost my train of thought. Say that again?");
    }

    void handleBrain() {
        for (BrainEvent& event : brain.drain()) {
            switch (event.kind) {
            case BrainEvent::Kind::Available:
                available = true;
                state = "online";
                break;
            case BrainEvent::Kind::Unavailable:
                available = false;
                state = event.code;
                break;
            case BrainEvent::Kind::Delta:
                if (event.request != request) break;
                raw += event.text;
                queue(parser.feed(event.text));
                break;
            case BrainEvent::Kind::Done:
                if (event.request != request) break;
                queue(parser.finish());
                available = true;
                state = "online";
                if (!performing) fail("EMPTY"); // nothing performable survived cleaning
                endHistory();
                request = 0;
                break;
            case BrainEvent::Kind::Error: {
                if (event.request != request) break;
                queue(parser.finish());
                if (event.code == "CAPABILITY_NOT_IN_PLAN" || event.code == "UNAUTHENTICATED" ||
                    event.code == "CAPABILITY_DISABLED") {
                    available = false;
                    state = event.code;
                }
                // Half a reply is still a reply; only excuse complete silence.
                if (!performing) fail(event.code);
                endHistory();
                request = 0;
                break;
            }
            }
        }
    }

    void playCues() {
        while (!cues.empty() && now >= cueReady) {
            const Cue cue = std::move(cues.front());
            cues.pop_front();
            if (awaitingWords) {
                awaitingWords = false;
                overlay.clearBubbles(); // the "..." bubble
                animator.setAttention(Attention::Talking);
                animator.look("user", now, 4.0);
            }
            switch (cue.kind) {
            case Cue::Kind::Emotion:
                animator.setEmotion(cue.value, now, 9.0);
                break;
            case Cue::Kind::Look:
                animator.look(cue.value, now, 3.0);
                break;
            case Cue::Kind::Action:
                if (cue.value == "sleep") {
                    sleepAfter = true; // finish talking first
                    break;
                }
                animator.act(cue.value, now);
                if (cue.value == "heart") overlay.emit(OverlayGlyph::Heart, now, 2);
                if (cue.value == "sing") overlay.emit(OverlayGlyph::Note, now, 3);
                if (cue.value == "surprised" || cue.value == "idea") {
                    overlay.emit(OverlayGlyph::Bang, now, 1);
                }
                // Let a gesture be seen before another one replaces it.
                if (!cues.empty() && cues.front().kind == Cue::Kind::Action) cueReady = now + 1.1;
                break;
            case Cue::Kind::Say: {
                const double seconds = speechSeconds(cue.value);
                overlay.show(cue.value, now, static_cast<float>(seconds + 0.8));
                animator.setAttention(Attention::Talking);
                animator.speak(cue.value, now, seconds * 0.9);
                cueReady = now + seconds;
                lastTalk = now;
                break;
            }
            }
        }
        if (performing && cues.empty() && request == 0 && now >= cueReady) {
            performing = false;
            animator.setAttention(composing ? Attention::Listening : Attention::None);
            if (sleepAfter) animator.act("sleep", now);
            sleepAfter = false;
        }
    }

    void remark(const std::string& event) {
        if (pendingEvent.empty()) pendingEvent = event;
    }

    void maybeChatter() {
        if (pendingEvent.empty()) return;
        while (!chatter.empty() && now - chatter.front() > kDay) chatter.pop_front();
        const bool idle = request == 0 && !performing && !composing;
        const bool budget = chatter.size() < kChatterPerDay &&
                            (chatter.empty() || now - chatter.back() > kChatterGap);
        if (config.chatEnabled && config.chatterEnabled && available && idle && budget &&
            now - lastTalk > 45.0) {
            chatter.push_back(now);
            send("(This is an event, not the person speaking: " + pendingEvent +
                     " React in one short sentence.)",
                 true);
        }
        pendingEvent.clear(); // stale reactions are worse than none
    }

    void listenToRoom() {
        if (!audioOn || !audio.running) {
            soundSince = -1.0;
            musicNoted = false;
            return;
        }
        // A sudden loud sound after quiet makes her jump.
        if (audio.rmsDb > -14.0f && audio.rmsDb - quietDb > 30.0f && now >= nextStartle &&
            !performing && request == 0 && animator.mode() != MascotMode::Held) {
            nextStartle = now + 30.0;
            animator.act("surprised", now);
            animator.setEmotion("surprised", now, 2.0);
            overlay.emit(OverlayGlyph::Bang, now, 1);
        }
        quietDb += (audio.rmsDb - quietDb) * 0.02f;

        if (audio.music) {
            soundSince = -1.0;
            if (!musicNoted && audio.musicForSeconds > 8.0f) {
                musicNoted = true;
                remark(std::string("music just started playing, ") + energyWord(audio) + ".");
            }
            return;
        }
        musicNoted = false;
        // Sound that is not music (a video, a call): prick up her ears sometimes.
        if (audio.rmsDb > -46.0f) {
            lastSound = now;
            if (soundSince < 0.0) soundSince = now;
            if (now - soundSince > 5.0 && now >= nextListen && !animator.busy() && !performing &&
                request == 0) {
                nextListen = now + 70.0;
                animator.act("listen", now, 6.0);
                animator.setEmotion("curious", now, 6.0);
            }
        } else if (now - lastSound > 1.5) {
            soundSince = -1.0; // longer than a pause between sentences
        }
    }
};

Director::Director(Animator& animator, Overlay& overlay, const Config& config)
    : impl_(std::make_unique<Impl>(animator, overlay, config)) {}
Director::~Director() { stop(); }

void Director::applyConfig() {
    Impl& s = *impl_;
    if (!s.config.chatEnabled) {
        s.interrupt();
        s.animator.setAttention(Attention::None);
        s.brain.stop();
        s.available = false;
        s.state = "off";
        return;
    }
    if (s.brain.running()) return;
    std::string error;
    if (!s.brain.start({s.config.gatewayUrl, Config::gatewayKey()}, &error)) {
        s.state = error;
        std::fprintf(stderr, "catmascot: chat unavailable: %s\n", error.c_str());
        return;
    }
    s.state = "connecting";
    s.nextCheck = 0.0;
}

void Director::stop() { impl_->brain.stop(); }

void Director::ask(const std::string& text, double now) {
    Impl& s = *impl_;
    s.now = now;
    s.lastTalk = now;
    s.composing = false;
    if (!s.brain.running()) {
        s.interrupt();
        if (!s.obeyLocally(text)) {
            s.perform(s.config.chatEnabled
                          ? "[emotion:confused][action:shrug] I have no gateway key, so I can't chat."
                          : "[emotion:shy][action:shrug] Chat is switched off in my menu.");
        }
        return;
    }
    std::string question = text;
    if (question.size() > kMaxQuestion) {
        question.resize(kMaxQuestion);
        while (!question.empty() && (static_cast<unsigned char>(question.back()) & 0xC0) == 0x80) {
            question.pop_back();
        }
        if (!question.empty() && static_cast<unsigned char>(question.back()) >= 0xC0) {
            question.pop_back();
        }
    }
    s.send(question, false);
}

void Director::poke(double now) {
    Impl& s = *impl_;
    s.now = now;
    if (s.performing || s.request != 0) {
        s.animator.act("ear_twitch", now);
        return;
    }
    s.pokes = now - s.lastPoke < 2.5 ? s.pokes + 1 : 1;
    s.lastPoke = now;
    static const char* const kLines[] = {
        "[emotion:happy][action:wave] hiya!",
        "[emotion:playful][action:nyan] mrrp!",
        "[emotion:curious][action:tilt_head] hm?",
        "[emotion:happy][action:clap] hehe",
    };
    if (s.animator.mode() == MascotMode::Sleep) {
        s.perform("[emotion:sleepy][action:stretch] mm... five more minutes");
    } else if (s.pokes >= 5) {
        s.pokes = 0;
        s.perform("[emotion:angry][action:pout] Hey! Stop poking me!");
    } else {
        s.perform(kLines[static_cast<std::size_t>(s.pokes - 1) % std::size(kLines)]);
    }
}

void Director::setPetting(bool petting, double now) {
    Impl& s = *impl_;
    if (petting == (s.petStart >= 0.0)) return;
    s.animator.setPetted(petting);
    if (petting) {
        s.petStart = now;
        s.nextHeart = now + 0.8;
    } else {
        const double length = now - s.petStart;
        s.petStart = -1.0;
        s.animator.setEmotion("affectionate", now, 5.0);
        if (length > 3.5) s.remark("the person just petted your head for a while.");
    }
}

void Director::setHeld(bool held, double now) {
    Impl& s = *impl_;
    s.animator.setHeld(held);
    s.animator.setEmotion(held ? "surprised" : "happy", now, held ? 1.5 : 2.5);
}

void Director::setComposing(bool composing) {
    Impl& s = *impl_;
    if (composing == s.composing) return;
    s.composing = composing;
    if (s.request == 0 && !s.performing) {
        s.animator.setAttention(composing ? Attention::Listening : Attention::None);
    }
}

void Director::update(double now, const AudioStatus& audio, bool audioOn) {
    Impl& s = *impl_;
    s.now = now;
    s.audio = audio;
    s.audioOn = audioOn;
    if (s.brain.running() && !s.available && now >= s.nextCheck) {
        s.nextCheck = now + 120.0;
        s.brain.checkAvailability();
    }
    s.handleBrain();
    s.playCues();
    s.listenToRoom();
    if (s.petStart >= 0.0 && now >= s.nextHeart) {
        s.nextHeart = now + 1.3;
        s.overlay.emit(OverlayGlyph::Heart, now, 1);
    }
    s.maybeChatter();
}

bool Director::conversing() const { return impl_->request != 0 || impl_->performing; }

std::string Director::status() const { return impl_->state; }

} // namespace cm
