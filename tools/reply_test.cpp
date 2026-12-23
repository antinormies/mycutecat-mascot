// Tests for the reply cleaner: what the mascot says and does for raw model text.
#include <cstdio>
#include <random>
#include <string>
#include <vector>

#include "reply.h"

namespace {

std::string show(const std::vector<cm::Cue>& cues) {
    std::string out;
    for (const cm::Cue& cue : cues) {
        const char* kind = cue.kind == cm::Cue::Kind::Say       ? "say"
                           : cue.kind == cm::Cue::Kind::Emotion ? "emo"
                           : cue.kind == cm::Cue::Kind::Action  ? "act"
                                                                : "look";
        out += std::string(out.empty() ? "" : " | ") + kind + ":" + cue.value;
    }
    return out;
}

template <typename Cut>
std::string run(const std::string& text, Cut cut) {
    cm::ReplyParser parser;
    std::vector<cm::Cue> cues;
    for (std::size_t at = 0; at < text.size();) {
        const std::size_t n = cut();
        for (cm::Cue& cue : parser.feed(text.substr(at, n))) cues.push_back(cue);
        at += n;
    }
    for (cm::Cue& cue : parser.finish()) cues.push_back(cue);
    return show(cues);
}

struct Case {
    const char* name;
    std::string input;
    std::string expected;
};

} // namespace

int main() {
    const std::string longText(400, 'x');
    const std::vector<Case> cases = {
        {"tags", "[emotion:happy][action:wave] Hi there!", "emo:happy | act:wave | say:Hi there!"},
        {"bare tags", "[happy] [wave] Hi!", "emo:happy | act:wave | say:Hi!"},
        {"angle tags", "<emotion=sad> Oh no.", "emo:sad | say:Oh no."},
        {"mid-sentence gesture", "I know! [action:idea] Let's sing.",
         "say:I know! | act:idea | say:Let's sing."},
        {"list in one tag", "[happy, wave] Yo", "emo:happy | act:wave | say:Yo"},
        {"look", "[look:mouse] What's that?", "look:mouse | say:What's that?"},
        {"synonyms", "[mood: joyful][action: giggles] Hehe", "emo:happy | act:laugh | say:Hehe"},
        {"unknown tag dropped", "[action:explode] Boo", "say:Boo"},
        {"starred gesture", "*waves* Hello", "act:wave | say:Hello"},
        {"starred narration", "*slowly tilts head to the side* Hm?", "act:tilt_head | say:Hm?"},
        {"unknown narration hidden", "*the room goes quiet* Hm?", "say:Hm?"},
        {"emphasis kept", "That is *really* nice", "say:That is really nice"},
        {"bold", "That is **very** nice", "say:That is very nice"},
        {"heading and code", "# Title\nUse `ls` now", "say:Title Use ls now"},
        {"number sign", "You are #1!", "say:You are #1!"},
        {"tilde", "Nya~ hi", "say:Nya~ hi"},
        {"heart text", "I <3 you", "say:I <3 you"},
        {"link", "See [the docs](https://a.b/c) ok", "say:See the docs ok"},
        {"bare url", "Go https://a.b/c?d=1 now", "say:Go now"},
        {"thinking hidden", "<think>secret [wave] plan</think>[happy] Hi", "emo:happy | say:Hi"},
        {"unfinished thinking hidden", "<think>secret plan", ""},
        {"json", R"({"emotion":"happy","actions":["wave","nod"],"text":"Hi *there*"})",
         "emo:happy | act:wave | act:nod | say:Hi there"},
        {"fenced json", "```json\n{\"reply\":\"Hi\",\"emotion\":\"sad\"}\n```", "emo:sad | say:Hi"},
        {"broken json hidden", R"({"text": "Hi)", ""},
        {"two sentences", "This is my first long sentence here. And here is the second one!",
         "say:This is my first long sentence here. | say:And here is the second one!"},
        {"short ones merge", "Hi! Yay! Ok.", "say:Hi! Yay! Ok."},
        {"decimal", "The value of pi is close to 3.14159 I think", 
         "say:The value of pi is close to 3.14159 I think"},
        {"unicode", "Halo \u2665 caf\u00e9 \u3053\u3093\u306b\u3061\u306f", 
         "say:Halo \u2665 caf\u00e9 \u3053\u3093\u306b\u3061\u306f"},
        {"cut-off tag", "Hello [action:wa", "say:Hello"},
        {"only markup", "** ** ` `", ""},
        {"empty", "", ""},
        {"newlines", "a\n\n\nb", "say:a b"},
        {"bracketed text is not spoken", "[whispers softly] hey", "say:hey"},
    };

    int failed = 0;
    std::mt19937 rng(7);
    for (const Case& test : cases) {
        const std::string whole = run(test.input, [&] { return test.input.size() + 1; });
        bool ok = whole == test.expected;
        if (!ok) {
            std::printf("FAIL %s\n  want: %s\n  got:  %s\n", test.name, test.expected.c_str(),
                        whole.c_str());
        }
        // The stream may be cut anywhere, including inside tags and UTF-8.
        const std::string bytes = run(test.input, [] { return std::size_t{1}; });
        if (bytes != whole) {
            ok = false;
            std::printf("FAIL %s depends on chunking\n  1 byte: %s\n", test.name, bytes.c_str());
        }
        for (int i = 0; i < 200; ++i) {
            const std::string random = run(test.input, [&] { return std::size_t{1 + rng() % 9}; });
            if (random != whole) {
                ok = false;
                std::printf("FAIL %s depends on chunking\n  random: %s\n", test.name,
                            random.c_str());
                break;
            }
        }
        failed += ok ? 0 : 1;
    }

    // Limits: no bubble is too long and a rambling model is cut short.
    {
        std::string rant;
        for (int i = 0; i < 80; ++i) rant += "Sentence number " + std::to_string(i) + " goes on. ";
        for (const std::string& text : {rant, longText, std::string(300, '['),
                                        std::string("\xff\xfe broken \xc3")}) {
            cm::ReplyParser parser;
            std::vector<cm::Cue> cues = parser.feed(text);
            for (cm::Cue& cue : parser.finish()) cues.push_back(cue);
            for (const cm::Cue& cue : cues) {
                if (cue.value.size() > 114 || cues.size() > 6) {
                    std::printf("FAIL limits: %zu cues, %zu bytes\n", cues.size(),
                                cue.value.size());
                    ++failed;
                    break;
                }
            }
        }
    }
    std::printf("%s: %zu cases, %d failed\n", failed ? "FAILED" : "OK", cases.size(), failed);
    return failed ? 1 : 0;
}
