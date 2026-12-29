#pragma once
// Procedural body language for a rigged person (see tools/family). A rig without
// leg joints is seated: hips stay put and the hands rest in the lap.
// There are no motion clips: every joint chases a target through a spring, so
// breathing, balance, gaze, gestures and speech blend without seams. Main
// thread only; makes no GL calls.

#include <memory>
#include <string>
#include <vector>

#include <glm/glm.hpp>

#include "model.h"

namespace cm {

enum class Gesture { None, Explain, Open, Point, Cheer, Think, Shrug, Wave, Clasp, HandsOnHips, Twirl, Reach };
enum class Mood { Calm, Happy, Curious, Proud, Shy, Worried, Sleepy, Laughing };

struct HumanStyle {
    bool child = false;   // quicker, bouncier, fidgets more
    float yaw = 0.0f;     // starting heading, radians, + turns towards +x
    unsigned seed = 1;
};

class Human {
public:
    Human();
    ~Human();
    Human(const Human&) = delete;
    Human& operator=(const Human&) = delete;

    // The model must outlive this object. Fails when a needed joint is missing.
    bool init(const Model& model, const HumanStyle& style, std::string* error);

    // Turns the whole body, with small steps when she stands.
    void setHeading(float yaw);
    // How fast the floor passes below her, metres per second: 0 stands, about
    // 0.5 walks, 1.5 and more runs. The caller moves her; the feet match it.
    void setSpeed(float metresPerSecond);
    void setWings(bool wings); // run with the arms spread
    void hop(double now, int times);

    // Where the eyes rest from now on, in world space.
    void lookAt(const glm::vec3& point);
    void gesture(Gesture gesture, double now, double seconds);
    void mood(Mood mood, double now, double seconds);
    void nod(double now, int times = 2);
    // Moves the mouth along `text`; the head and hands stress its words.
    void speak(const std::string& text, double now, double seconds);
    bool speaking(double now) const;

    void update(double now, float dt);

    const std::vector<glm::mat4>& skinMatrices() const;
    const std::vector<float>& faceWeights() const;
    glm::mat4 modelMatrix() const;
    glm::vec3 headTop() const; // world space, for the bubble
    glm::vec3 eyes() const;    // world space, for the other one's gaze

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace cm
