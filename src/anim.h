#pragma once
// Animation state machine for the mascot. Main-thread only. It owns clip
// playback, pose blending, procedural sitting/typing layers and IK, and the
// model transform. Contract: do not change signatures unilaterally.

#include <memory>
#include <string>
#include <vector>

#include <glm/glm.hpp>

#include "model.h"

namespace cm {

enum class MascotMode { Sit, Typing, Dance, Sing, Sleep, Walk, Run, Jump };

enum class AnimCommand { Dance, Sing, Sleep, Wake, Jump, Walk, Run, Wave, Happy, Surprised };

struct AnimInputs {
    double now = 0.0;
    float dt = 1.0f / 60.0f;
    bool typing = false;
    float typingSpeed = 0.0f;    // keys per second
    float burst = 0.0f;          // 0..1 fast typing
    bool music = false;
    float level = 0.0f;          // 0..1 smoothed audio level
    float beatPulse = 0.0f;      // 0..1 decaying on beat
    float bpm = 0.0f;
    bool pointerValid = false;
    glm::vec2 pointerNdc{0.0f};  // -1..1 in window space, +y up
    float worldHalfWidth = 0.70f;// visible half width at the cat plane (m)
    bool paused = false;         // freeze time, keep last pose
};

class Animator {
public:
    Animator();
    ~Animator();
    Animator(const Animator&) = delete;
    Animator& operator=(const Animator&) = delete;

    bool init(const Model& model, std::string* error);

    // Advances state and recomputes the pose. Cheap; once per frame.
    void update(const AnimInputs& inputs);

    // Explicit user/typing commands. Explicit performance commands override
    // idle behaviour for their duration (dance ~20 s, sing ~9 s, jump ~3 s,
    // walk/run ~4 s, sleep until woken).
    void command(AnimCommand command, double nowSeconds);

    MascotMode mode() const;
    const std::vector<glm::mat4>& skinMatrices() const;

    // Model transform: horizontal offset (walk/run), jump hop, facing yaw.
    glm::mat4 modelMatrix() const;

    // World-space top-of-head position *after* modelMatrix, for bubble anchoring.
    glm::vec3 headWorld() const;

    float modelX() const;          // current horizontal offset in metres
    std::string debugState() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace cm
