#pragma once
// Motion and expression engine. Main-thread only. Picks a body clip from what
// is going on (held, petted, performing, talking, typing, music, idle), blends
// between clips, and layers the live parts on top: gaze, blinking, head
// gestures, ear twitches, emotion and lip-sync.

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <glm/glm.hpp>

#include "model.h"

namespace cm {

enum class MascotMode {
    Idle, Typing, Dance, Sing, Sleep, Walk, Run, Jump, // long-standing CLI names
    Act, Listen, Think, Talk, Petted, Held
};

enum class AnimCommand { Dance, Sing, Sleep, Wake, Jump, Walk, Run, Wave, Happy, Surprised };

// What a conversation needs from the body between explicit gestures.
enum class Attention { None, Listening, Thinking, Talking };

struct AnimInputs {
    double now = 0.0;
    float dt = 1.0f / 60.0f;
    bool typing = false;
    bool music = false;
    float level = 0.0f;          // 0..1 smoothed audio level
    float bass = 0.0f;           // 0..1 low-band energy
    float brightness = 0.4f;     // 0 soft and tonal .. 1 percussive
    float beatPulse = 0.0f;      // 1 on a beat, decaying
    float bpm = 0.0f;            // 0 when unknown
    bool pointerValid = false;
    glm::vec2 pointerNdc{0.0f};  // -1..1 around the window centre, +y up
    bool paused = false;         // freeze time, keep last pose
};

class Animator {
public:
    Animator();
    ~Animator();
    Animator(const Animator&) = delete;
    Animator& operator=(const Animator&) = delete;

    bool init(const Model& model, std::string* error);
    void update(const AnimInputs& inputs);

    void command(AnimCommand command, double now);
    // Performs a canonical action name (see actionNames()). seconds <= 0 uses a
    // natural length. False when the name is unknown.
    bool act(std::string_view action, double now, double seconds = 0.0);
    // Holds a canonical emotion on the face, then relaxes back to neutral.
    bool setEmotion(std::string_view emotion, double now, double holdSeconds);
    void look(std::string_view where, double now, double holdSeconds);
    void setAttention(Attention attention);
    // Moves the mouth along `text` for `seconds`, starting now.
    void speak(const std::string& text, double now, double seconds);
    void setPetted(bool petted);
    void setHeld(bool held);
    // Walks for real: the app moves the window by travel() every frame.
    void walk(float direction, bool run, double now, double seconds);

    MascotMode mode() const;
    bool busy() const;             // an explicit performance is running
    std::string emotion() const;
    const std::vector<glm::mat4>& skinMatrices() const;
    const std::vector<float>& faceWeights() const; // Model::morphTargets() order
    glm::mat4 modelMatrix() const;
    glm::vec3 headWorld() const;   // top of the head, for bubble anchoring
    float travel() const;          // metres walked in the last update, +x right
    std::string debugState() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace cm
