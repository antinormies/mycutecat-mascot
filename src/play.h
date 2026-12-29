#pragma once
// What the daughter does all day: she runs around the bottom of the desktop and
// plays with whoever else stands there, the cat and her mother. She never
// reacts to the person at the computer; nothing in here even knows about the
// mouse or the keyboard. Plain logic: no GTK, no GL.

#include <deque>
#include <random>
#include <string>
#include <vector>

#include "human.h"
#include "smalltalk.h"

namespace cm {

// The cat as the others see her. Positions are physical pixels on the desktop.
struct CatView {
    bool present = false;
    float x = 0.0f;       // centre
    float headY = 0.0f;   // above the floor
    float metre = 258.0f; // pixels per metre of hers
    bool busy = false;    // with the person: leave her alone
    bool asleep = false;
    bool dancing = false;
};

enum class CatCue { Look, Petted, Startled, Cheer, Laugh, Dance, Flee };

struct CatRequest {
    CatCue cue = CatCue::Look;
    float side = 1.0f;    // where the daughter is: -1 left of the cat, +1 right
    double seconds = 2.0;
    std::string say;      // may be empty
};

struct PlayWorld {
    double now = 0.0;
    float dt = 0.0f;
    float left = 0.0f;    // how far she may go, physical pixels
    float right = 0.0f;
    float metre = 258.0f; // pixels per metre of hers
    CatView cat;
    bool motherPresent = false;
    float motherX = 0.0f;
    float motherMetre = 258.0f;
    float motherSide = 1.0f; // which side of her is open: +1 right
    bool chatting = false; // a conversation is running
};

class Play {
public:
    explicit Play(unsigned seed);

    enum class Focus { Ahead, Cat, Mother };

    // What she wants this frame; the family carries it out.
    struct Wish {
        const TalkLine* say = nullptr;
        double seconds = 0.0;
        const Talk* chat = nullptr; // hold this conversation with her mother
        bool anyChat = false;       // or a random one
        std::vector<CatRequest> cat;
    };

    // Moves *x and drives the body.
    void update(const PlayWorld& world, Human& body, float* x, Wish* wish);

    void interrupt();           // picked up, or someone vanished: drop the plan
    void goChat();              // run to her mother and talk next
    bool start(const std::string& activity, const PlayWorld& world); // by name, for tests
    static std::vector<std::string> activities();

    Focus focus() const { return focus_; }
    float facing() const { return facing_; } // -1 left, +1 right
    const std::string& activity() const { return activity_; }

private:
    struct Step {
        enum class Kind { Go, Do, Cue, Chat, Chase } kind = Kind::Do;
        enum class To { Cat, Mother, Left, Right, Anywhere, AwayFromCat } to = To::Anywhere;
        float speed = 0.0f;      // metres per second
        bool wings = false;
        TalkLine line;           // Do: gesture and mood, and words unless empty
        double seconds = 0.0;
        int hops = 0;
        CatRequest cat;
        const Talk* talk = nullptr;
        Focus focus = Focus::Ahead;
        bool needsCat = false;   // give up when the cat turns to the person
    };

    void choose(const PlayWorld& world);
    void plan(int index, const PlayWorld& world);
    void begin(const PlayWorld& world, Human& body, float x, Wish* wish);
    float spotNear(float x, float other, float gap, const PlayWorld& world) const;
    void travel(const PlayWorld& world, Human& body, float* x, float target, float speed);
    void rest(Human& body, float heading);
    float random(float a, float b) { return std::uniform_real_distribution<float>(a, b)(rng_); }

    static Step go(Step::To to, float speed, Focus focus = Focus::Ahead, bool wings = false);
    static Step act(Gesture gesture, Mood mood, double seconds, const char* text, Focus focus,
                    int hops = 0);
    static Step cue(CatCue cue, double seconds, const char* say = "");
    static Step chat(const Talk* talk);

    std::mt19937 rng_;
    std::deque<Step> steps_;
    std::string activity_;
    std::vector<int> recent_;
    bool begun_ = false;
    double stepEnds_ = 0.0;
    double nextPlan_ = 0.0;
    float target_ = 0.0f;
    float velocity_ = 0.0f; // pixels per second, + right
    float facing_ = 1.0f;
    Focus focus_ = Focus::Ahead;
    bool wantChat_ = false;
};

} // namespace cm
