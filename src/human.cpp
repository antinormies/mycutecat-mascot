#include "human.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <random>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

namespace cm {
namespace {

constexpr float kPi = 3.14159265f;

// Damped spring towards a moving target. damping 1 settles without overshoot,
// below 1 swings through a little, which reads as follow-through.
template <typename T>
struct Spring {
    T x{};
    T v{};
    void step(const T& target, float omega, float damping, float dt) {
        v += (omega * omega * (target - x) - 2.0f * damping * omega * v) * dt;
        x += v * dt;
    }
};

float smooth(float edge0, float edge1, float x) {
    const float t = glm::clamp((x - edge0) / (edge1 - edge0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// Slow aimless drift in -1..1.
float drift(double t, float rate, float phase) {
    const auto a = static_cast<float>(std::fmod(t * static_cast<double>(rate), 1000.0));
    return 0.6f * std::sin(a * 2.0f + phase) + 0.4f * std::sin(a * 3.17f + phase * 2.3f);
}

glm::quat between(const glm::vec3& from, const glm::vec3& to) {
    const glm::vec3 a = glm::normalize(from);
    const glm::vec3 b = glm::normalize(to);
    const float d = glm::dot(a, b);
    if (d < -0.9999f) {
        return glm::angleAxis(kPi, glm::vec3(0.0f, 1.0f, 0.0f));
    }
    const glm::vec3 c = glm::cross(a, b);
    return glm::normalize(glm::quat(1.0f + d, c.x, c.y, c.z));
}

// yaw about Y, pitch about X (+ looks down), roll about Z.
glm::quat turn(float yaw, float pitch, float roll) {
    return glm::angleAxis(yaw, glm::vec3(0, 1, 0)) * glm::angleAxis(pitch, glm::vec3(1, 0, 0)) *
           glm::angleAxis(roll, glm::vec3(0, 0, 1));
}

struct Mouth {
    float open = 0.0f;
    float narrow = 0.0f;
};

Mouth mouthFor(char c) {
    switch (std::tolower(static_cast<unsigned char>(c))) {
    case 'a': return {0.80f, 0.0f};
    case 'e': return {0.50f, 0.0f};
    case 'i': case 'y': return {0.35f, 0.0f};
    case 'o': return {0.65f, 0.75f};
    case 'u': case 'w': return {0.35f, 1.0f};
    case 'm': case 'b': case 'p': return {0.0f, 0.1f};
    case 'f': case 'v': return {0.12f, 0.1f};
    case ' ': return {0.12f, 0.0f};
    case '.': case ',': case '!': case '?': case '~': return {0.02f, 0.0f};
    default: return {0.28f, 0.1f};
    }
}

// Arm directions as (outwards, up, forwards); mirrored for the right side.
struct ArmPose {
    glm::vec3 upper{0.4f, -0.9f, 0.05f};
    glm::vec3 fore{0.25f, -0.92f, 0.25f};
};

struct Limb {
    int upper = -1;
    int lower = -1;
    int end = -1;
    Spring<glm::vec3> upperDir;
    Spring<glm::vec3> foreDir;
    glm::vec3 step{0.0f};    // legs: gait offset of the ankle from `planted`
    float toe = 0.0f;        // legs: foot pitch, + points the toe down
    glm::vec3 planted{0.0f}; // where the ankle, or a resting wrist, stays
};

} // namespace

struct Human::Impl {
    const Model* model = nullptr;
    HumanStyle style;
    std::mt19937 rng;
    float height = 1.0f; // limb and sway sizes scale with it
    bool seated = false;

    int hips = -1, spine = -1, chest = -1, neck = -1, head = -1, skirt = -1, tail = -1;
    std::array<int, 3> hair{-1, -1, -1};
    std::array<Limb, 2> arms; // left, right
    std::array<Limb, 2> legs;
    std::vector<glm::vec3> rest; // joint positions in model space

    std::vector<LocalTRS> locals;
    std::vector<glm::mat4> globals;
    std::vector<glm::mat4> skin;
    std::vector<float> face;
    int blinkL = -1, blinkR = -1, happyEyes = -1, mouthNarrow = -1;
    int mouthClose = -1; // a sculpt with an open mouth
    int mouthOpen = -1;  // a sculpt with a closed one

    glm::vec3 gazePoint{0.0f, 1.0f, 5.0f};
    glm::vec2 glance{0.0f};
    double nextGlance = 0.0;
    double glanceEnd = 0.0;

    Gesture gestureNow = Gesture::None;
    double gestureStart = 0.0;
    double gestureEnd = 0.0;
    int gestureArm = 0;
    Mood moodNow = Mood::Calm;
    double moodEnd = 0.0;
    double nodStart = -100.0;
    int nodCount = 0;

    std::string text;
    double textStart = 0.0;
    double textSeconds = 0.0;
    std::size_t lastChar = 0;

    double nextBlink = 0.0;
    double blinkAt = -10.0;
    double nextShift = 0.0;
    double fidgetAt = 0.0;
    double fidgetEnd = 0.0;
    int fidgetKind = 0;
    glm::vec2 stance{0.0f}; // where the weight rests, -1..1

    Spring<glm::vec3> hipOffset;
    Spring<glm::vec3> hipTurn;   // yaw, pitch, roll
    Spring<glm::vec3> chestTurn;
    Spring<glm::vec3> headTurn;
    Spring<glm::vec3> hairSwing;
    Spring<glm::vec3> skirtSwing;
    Spring<float> stress;        // follows the stressed syllables
    Spring<float> shoulders;
    float stressTarget = 0.0f;
    float eyesHappy = 0.0f;
    float wag = 0.0f; // 0 idle .. 1 merry
    float wagPhase = 0.0f;
    Mouth mouth;
    float phase = 0.0f;
    float headingTarget = 0.0f;
    Spring<float> heading;
    float speedTarget = 0.0f;
    float speed = 0.0f;
    float stride = 0.0f; // 0..1 through one left-right cycle
    bool wings = false;
    float wingsNow = 0.0f;
    double hopStart = -100.0;
    int hops = 0;
    bool started = false;

    float random(float a, float b) { return std::uniform_real_distribution<float>(a, b)(rng); }

    glm::quat rotationOf(int node) const {
        return glm::quat_cast(glm::mat3(globals[static_cast<std::size_t>(node)]));
    }
    glm::vec3 positionOf(int node) const {
        return glm::vec3(globals[static_cast<std::size_t>(node)][3]);
    }
    glm::vec3 restOf(int node) const { return rest[static_cast<std::size_t>(node)]; }
    void setTurn(int node, const glm::quat& q) {
        if (node >= 0) locals[static_cast<std::size_t>(node)].rotation = glm::normalize(q);
    }

    ArmPose restPose() const {
        return style.child ? ArmPose{{0.66f, -0.74f, 0.08f}, {0.50f, -0.80f, 0.32f}}
                           : ArmPose{{0.30f, -0.95f, 0.02f}, {0.12f, -0.93f, 0.34f}};
    }

    ArmPose armTarget(int side, double now) const {
        ArmPose pose = restPose();
        const bool lead = side == gestureArm;
        const auto t = static_cast<float>(now - gestureStart);
        if (now >= gestureEnd) return pose;
        switch (gestureNow) {
        case Gesture::None:
        case Gesture::Twirl: break;
        case Gesture::Explain:
            if (lead) pose = {{0.48f, -0.70f, 0.50f}, {0.42f, 0.22f, 0.88f}};
            break;
        case Gesture::Open: pose = {{0.70f, -0.55f, 0.40f}, {0.68f, 0.18f, 0.70f}}; break;
        case Gesture::Point:
            if (lead) pose = {{0.45f, -0.15f, 0.85f}, {0.20f, 0.60f, 0.75f}};
            break;
        case Gesture::Cheer:
            pose = {{0.85f, 0.35f, 0.30f}, {0.45f, 0.88f, 0.15f}};
            pose.fore.x += 0.18f * std::sin(t * 11.0f);
            break;
        case Gesture::Think:
            if (lead) pose = {{0.38f, -0.45f, 0.80f}, {-0.35f, 0.72f, 0.60f}};
            break;
        case Gesture::Shrug: pose = {{0.62f, -0.70f, 0.25f}, {0.85f, 0.25f, 0.45f}}; break;
        case Gesture::Wave:
            if (lead) {
                pose = {{0.90f, 0.20f, 0.30f}, {0.35f, 0.92f, 0.15f}};
                pose.fore.x += 0.45f * std::sin(t * 9.0f);
            }
            break;
        case Gesture::Clasp: pose = {{0.42f, -0.72f, 0.55f}, {-0.50f, -0.12f, 0.86f}}; break;
        case Gesture::Reach: // stroking something in front of her
            if (lead) {
                pose = {{0.30f, -0.05f, 0.95f}, {0.05f, 0.12f, 0.98f}};
                pose.fore.x += 0.30f * std::sin(t * 5.0f);
                pose.fore.y += 0.12f * std::cos(t * 5.0f);
            }
            break;
        case Gesture::HandsOnHips: pose = {{0.90f, -0.42f, -0.10f}, {-0.45f, -0.85f, 0.30f}}; break;
        }
        return pose;
    }

    void updateSpeech(double now, float dt) {
        const double at = now - textStart;
        const bool talking = !text.empty() && at >= 0.0 && at < textSeconds;
        Mouth want{moodNow == Mood::Laughing ? 0.75f : moodNow == Mood::Happy ? 0.25f : 0.0f, 0.0f};
        stressTarget = 0.0f;
        if (talking) {
            const auto i = std::min(text.size() - 1, static_cast<std::size_t>(
                                        at / textSeconds * static_cast<double>(text.size())));
            want = mouthFor(text[i]);
            // A new word: long words and the ones before punctuation get a beat.
            if (i != lastChar && (i == 0 || text[i - 1] == ' ')) {
                const std::size_t end = std::min(text.find(' ', i), text.size());
                const bool strong = end - i >= 5 || std::ispunct(static_cast<unsigned char>(text[end - 1]));
                stress.v += strong ? 7.0f : 2.0f;
            }
            lastChar = i;
        }
        const float k = 1.0f - std::exp(-dt / 0.045f);
        mouth.open += (want.open - mouth.open) * k;
        mouth.narrow += (want.narrow - mouth.narrow) * k;
        stress.step(stressTarget, 13.0f, 0.75f, dt);
    }

    void plan(double now) {
        if (now >= nextShift) {
            // Shift the weight to the other leg, sometimes just settle.
            const float side = stance.x > 0.0f ? -1.0f : 1.0f;
            stance = {side * random(0.35f, 1.0f), random(-0.6f, 0.6f)};
            nextShift = now + static_cast<double>(style.child ? random(2.2f, 5.0f) : random(4.0f, 9.0f));
        }
        if (now >= nextGlance) {
            const bool away = random(0.0f, 1.0f) < (text.empty() ? 0.45f : 0.25f);
            glance = away ? glm::vec2(random(-0.45f, 0.45f), random(-0.12f, 0.16f))
                          : glm::vec2(random(-0.05f, 0.05f), random(-0.04f, 0.04f));
            glanceEnd = now + static_cast<double>(away ? random(0.6f, 1.8f) : random(1.5f, 4.0f));
            nextGlance = glanceEnd + static_cast<double>(random(0.8f, 3.5f));
            if (away && random(0.0f, 1.0f) < 0.6f) nextBlink = std::min(nextBlink, now + 0.03);
        }
        if (now >= nextBlink) {
            blinkAt = now;
            nextBlink = now + static_cast<double>(random(0.0f, 1.0f) < 0.15f ? 0.30f : random(1.8f, 5.5f));
        }
        if (now >= fidgetAt) {
            fidgetKind = static_cast<int>(random(0.0f, 3.999f));
            fidgetEnd = now + static_cast<double>(random(1.4f, 2.8f));
            fidgetAt = fidgetEnd + static_cast<double>(style.child ? random(3.0f, 9.0f) : random(9.0f, 20.0f));
        }
    }

    // Two-bone leg: keeps the shoe where it was planted while the hips move.
    void solveLeg(int side) {
        Limb& leg = legs[static_cast<std::size_t>(side)];
        const glm::vec3 hip = positionOf(leg.upper);
        const glm::vec3 restThigh = restOf(leg.lower) - restOf(leg.upper);
        const glm::vec3 restShin = restOf(leg.end) - restOf(leg.lower);
        const float a = glm::length(restThigh);
        const float b = glm::length(restShin);
        const glm::vec3 reach = leg.planted + leg.step - hip;
        const float d = glm::clamp(glm::length(reach), 0.2f * (a + b), 0.999f * (a + b));
        const glm::vec3 axis = glm::normalize(reach);
        glm::vec3 pole = glm::normalize(glm::vec3(side == 0 ? 0.18f : -0.18f, 0.0f, 1.0f));
        pole = glm::normalize(pole - axis * glm::dot(pole, axis));
        const float along = (a * a - b * b + d * d) / (2.0f * d);
        const float out = std::sqrt(std::max(0.0f, a * a - along * along));
        const glm::vec3 knee = axis * along + pole * out;
        const glm::quat thigh = between(restThigh, knee);
        const glm::quat shin = between(restShin, axis * d - knee);
        const glm::quat parent = rotationOf(hips);
        setTurn(leg.upper, glm::inverse(parent) * thigh);
        setTurn(leg.lower, glm::inverse(thigh) * shin);
        setTurn(leg.end, glm::inverse(shin) * turn(0.0f, leg.toe, 0.0f)); // else the sole is flat
    }

    static constexpr double kHopSeconds = 0.62;

    // Height of the feet above the floor (metres) during a hop, and how deep
    // the knees bend before and after it (0..1).
    float hopHeight(double now, float* bend) const {
        const double t = now - hopStart;
        *bend = 0.0f;
        if (t < 0.0 || t >= kHopSeconds * hops) return 0.0f;
        const auto u = static_cast<float>(std::fmod(t, kHopSeconds));
        if (u < 0.15f) *bend = std::sin(u / 0.15f * kPi * 0.5f);
        else if (u < 0.20f) *bend = 1.0f - (u - 0.15f) / 0.05f;
        else if (u > 0.50f) *bend = 0.8f * std::sin((u - 0.50f) / 0.12f * kPi);
        if (u <= 0.18f || u >= 0.50f) return 0.0f;
        const float air = (u - 0.18f) / 0.32f;
        return 0.13f * height * 4.0f * air * (1.0f - air);
    }

    // Feet for walking, running and turning on the spot. Returns how much she
    // is moving (0..1), *run how much of that is running.
    float walkCycle(float dt, float* run, float* duty) {
        speed += (speedTarget - speed) * (1.0f - std::exp(-dt / 0.10f));
        const float turning = std::min(std::abs(heading.v), 4.0f) * 0.10f;
        const float moving = smooth(0.03f, 0.22f, std::max(speed, turning));
        const float size = height / 1.12f;
        const float v = speed / size; // strides scale with the legs
        *run = smooth(0.55f, 1.2f, v);
        *duty = glm::mix(0.62f, 0.36f, *run);
        const float rate = glm::clamp(1.6f + 0.85f * v, 1.6f, 3.6f);
        const float length = std::min(v * *duty / rate, 0.27f) * size;
        if (moving > 0.001f) stride = std::fmod(stride + rate * dt, 1.0f);
        const float lift = (0.030f + 0.055f * *run) * size * moving;
        for (std::size_t side = 0; side < 2; ++side) {
            Limb& leg = legs[side];
            const float p = std::fmod(stride + 0.5f * static_cast<float>(side), 1.0f);
            if (p < *duty) { // on the floor: travels back exactly as fast as she moves
                leg.step = {0.0f, 0.0f, length * (0.5f - p / *duty)};
                leg.toe = 0.0f;
            } else {
                const float t = (p - *duty) / (1.0f - *duty);
                leg.step = {0.0f, lift * std::sin(t * kPi), length * (smooth(0.0f, 1.0f, t) - 0.5f)};
                leg.toe = (0.75f * *run + 0.2f) * moving * std::sin(t * kPi) * (1.0f - t);
                if (*run > 0.0f) leg.step.z -= 0.05f * size * *run * std::sin(t * kPi) * (1.0f - t);
            }
        }
        return moving;
    }

    // Seated: the wrist rests in the lap while the shoulder moves with the
    // breath and the trunk; the elbow keeps the side it was sculpted on.
    void solveRestingArm(int side) {
        Limb& arm = arms[static_cast<std::size_t>(side)];
        const glm::vec3 shoulder = positionOf(arm.upper);
        const glm::vec3 restUpper = restOf(arm.lower) - restOf(arm.upper);
        const glm::vec3 restFore = restOf(arm.end) - restOf(arm.lower);
        const float a = glm::length(restUpper);
        const float b = glm::length(restFore);
        const glm::vec3 reach = arm.planted - shoulder;
        const float d = glm::clamp(glm::length(reach), 0.2f * (a + b), 0.999f * (a + b));
        const glm::vec3 axis = glm::normalize(reach);
        const glm::vec3 restAxis = glm::normalize(restOf(arm.end) - restOf(arm.upper));
        glm::vec3 pole = between(restAxis, axis) * (restUpper - restAxis * glm::dot(restUpper, restAxis));
        pole = glm::normalize(pole);
        const float along = (a * a - b * b + d * d) / (2.0f * d);
        const float out = std::sqrt(std::max(0.0f, a * a - along * along));
        const glm::vec3 elbow = axis * along + pole * out;
        const glm::quat upper = between(restUpper, elbow);
        const glm::quat fore = between(restFore, axis * d - elbow);
        setTurn(arm.upper, glm::inverse(rotationOf(chest)) * upper);
        setTurn(arm.lower, glm::inverse(upper) * fore);
        setTurn(arm.end, glm::inverse(fore)); // the hand itself lies still
    }

    void step(double now, float dt) {
        plan(now);
        updateSpeech(now, dt);
        if (now >= moodEnd) moodNow = Mood::Calm;
        const bool talking = now < textStart + textSeconds && !text.empty();
        const bool gesturing = now < gestureEnd;
        const float energy = style.child ? 1.0f : 0.55f;
        const float breath = std::sin(static_cast<float>(std::fmod(now, 1000.0)) *
                                          (style.child ? 2.1f : 1.6f) + phase);

        // --- balance -------------------------------------------------------
        glm::vec3 offset(stance.x * 0.016f, 0.0f, stance.y * 0.008f);
        offset.x += 0.004f * drift(now, 0.45f, phase);
        offset.z += 0.004f * drift(now, 0.38f, phase + 2.0f);
        glm::vec3 pelvis(0.05f * drift(now, 0.21f, phase + 1.0f), 0.0f, -stance.x * 0.045f);
        glm::vec3 torso(0.0f, 0.012f * breath, stance.x * 0.055f);
        float lift = 0.0f;
        glm::vec3 headMood(0.0f); // yaw, pitch, roll
        float bounce = 0.0f;
        const auto clock = static_cast<float>(std::fmod(now, 1000.0));

        heading.step(headingTarget, 9.0f, 0.9f, dt);
        float run = 0.0f;
        float duty = 0.6f;
        const float moving = seated ? 0.0f : walkCycle(dt, &run, &duty);
        const float cycle = stride * 2.0f * kPi;
        wingsNow += ((wings ? run : 0.0f) - wingsNow) * (1.0f - std::exp(-dt / 0.12f));
        if (moving > 0.0f) {
            // Lean into it; hips and shoulders twist against each other.
            offset.x *= 1.0f - moving;
            offset.y -= 0.018f * run;
            pelvis = glm::mix(pelvis, glm::vec3(0.0f), moving);
            pelvis.x += moving * (0.07f + 0.13f * run) * std::cos(cycle);
            torso.x -= moving * (0.10f + 0.20f * run) * std::cos(cycle);
            torso.y += 0.20f * run;
            torso.z += 0.10f * wingsNow * std::sin(static_cast<float>(std::fmod(now, 1000.0)) * 2.3f);
            headMood.y -= 0.10f * run;
        }

        const bool fidget = now < fidgetEnd && !gesturing && !talking && moving < 0.05f;
        if (fidget) {
            const float in = smooth(0.0f, 0.4f, static_cast<float>(fidgetEnd - now));
            if (fidgetKind == 0) pelvis.x += 0.30f * energy * in * std::sin(clock * 3.6f);
            if (fidgetKind == 1) bounce = 0.35f * energy * in;
            if (fidgetKind == 2) headMood.z += 0.16f * in;
            if (fidgetKind == 3) torso.y -= 0.07f * in; // a small stretch
        }
        switch (moodNow) {
        case Mood::Calm: break;
        case Mood::Happy: bounce = std::max(bounce, 0.45f * energy); headMood.z += 0.07f; break;
        case Mood::Curious: headMood.z += 0.20f; torso.y += 0.05f; break;
        case Mood::Proud: torso.y -= 0.08f; headMood.y -= 0.12f; break;
        case Mood::Shy: headMood += glm::vec3(0.18f, 0.18f, 0.12f); torso.y += 0.03f; break;
        case Mood::Worried: headMood.z -= 0.13f; headMood.y += 0.05f; torso.y += 0.03f; break;
        case Mood::Sleepy:
            headMood.y += 0.16f + 0.08f * std::sin(clock * 0.9f);
            torso.y += 0.05f;
            break;
        case Mood::Laughing:
            torso.y += 0.05f + 0.025f * std::sin(clock * 17.0f);
            headMood.y -= 0.10f;
            lift += 0.25f + 0.25f * std::sin(clock * 17.0f);
            break;
        }
        if (gesturing) {
            if (gestureNow == Gesture::Cheer) bounce = 1.0f * energy;
            if (gestureNow == Gesture::Shrug) { lift += 0.9f; headMood.z += 0.12f; }
            if (gestureNow == Gesture::Think) { headMood.y -= 0.10f; headMood.z += 0.14f; }
            if (gestureNow == Gesture::Twirl) pelvis.x += 0.42f * std::sin(clock * 4.2f);
        }
        offset.y -= 0.006f + 0.020f * bounce * (0.5f - 0.5f * std::cos(clock * 11.0f));
        offset.y -= 0.004f * std::abs(stance.x);
        offset *= height;

        if (seated) {
            // What the legs and arms cannot show goes into the trunk.
            torso.x += pelvis.x * 0.35f;
            torso.y += 0.03f * drift(now, 0.17f, phase) - 0.35f * (offset.y / height);
            torso.z += stance.x * 0.02f;
            if (gesturing) {
                const float in = smooth(0.0f, 0.4f, static_cast<float>(now - gestureStart)) *
                                 smooth(0.0f, 0.4f, static_cast<float>(gestureEnd - now));
                if (gestureNow == Gesture::Explain || gestureNow == Gesture::Point) torso.y += 0.07f * in;
                if (gestureNow == Gesture::Open) { torso.y -= 0.03f * in; lift += 0.5f * in; }
                if (gestureNow == Gesture::Clasp) { torso.y += 0.04f * in; headMood.z += 0.10f * in; }
                if (gestureNow == Gesture::HandsOnHips) { torso.y -= 0.07f * in; headMood.y += 0.08f * in; }
            }
            offset = glm::vec3(0.0f);
            pelvis = glm::vec3(0.0f);
        }
        hipOffset.step(offset, bounce > 0.1f ? 22.0f : 4.5f + 6.0f * moving, 0.9f, dt);
        hipTurn.step(pelvis, 6.0f + 16.0f * moving, 0.8f, dt);

        // --- gaze: eyes lead, chest follows late --------------------------------
        const glm::vec3 eye = glm::vec3(modelMatrix() * glm::vec4(eyesLocal(), 1.0f));
        const glm::vec3 to = gazePoint - eye;
        float yaw = std::atan2(to.x, to.z) - heading.x;
        yaw = std::remainder(yaw, 2.0f * kPi);
        float pitch = -std::atan2(to.y, std::max(0.05f, std::hypot(to.x, to.z)));
        if (now < glanceEnd) {
            yaw += glance.x;
            pitch += glance.y;
        }
        yaw = glm::clamp(yaw, -1.0f, 1.0f);
        pitch = glm::clamp(pitch, -0.38f, 0.35f);
        torso.x += yaw * 0.24f - hipTurn.x.x * 0.6f;
        torso.y += pitch * 0.10f + 0.03f * stress.x;
        chestTurn.step(torso, (style.child ? 5.5f : 4.2f) + 14.0f * moving, 0.85f, dt);

        const auto nodding = static_cast<float>(now - nodStart);
        const float nodSpan = 0.34f * static_cast<float>(nodCount);
        if (nodding >= 0.0f && nodding < nodSpan) {
            headMood.y += 0.15f * std::sin(nodding / 0.34f * 2.0f * kPi) * (1.0f - 0.5f * nodding / nodSpan);
        }
        glm::vec3 look(yaw * 0.72f, pitch * 0.85f, 0.0f);
        look += headMood;
        look.y += 0.10f * stress.x - 0.010f * breath;
        look.z += 0.03f * drift(now, 0.5f, phase + 4.0f) + (talking ? 0.05f * drift(now, 1.9f, phase) : 0.0f);
        look.x += talking ? 0.05f * drift(now, 1.5f, phase + 3.0f) : 0.0f;
        headTurn.step(look, style.child ? 10.0f : 8.0f, 0.82f, dt);
        shoulders.step(lift + 0.18f * breath, 11.0f, 0.8f, dt);

        // --- pose the trunk ---------------------------------------------------
        model->restPose(locals);
        const auto shift = [this](int node, const glm::vec3& by) {
            locals[static_cast<std::size_t>(node)].translation += by;
        };
        // Running and hopping are exact curves; springs would blunt them.
        float bend = 0.0f;
        const float air = hopHeight(now, &bend);
        const float bob = 0.016f * run * std::cos(2.0f * (cycle - (duty + 0.5f) * kPi));
        shift(hips, hipOffset.x + glm::vec3(0.0f, air + height * (bob - 0.035f * bend), 0.0f));
        for (Limb& leg : legs) {
            leg.step.y += air;
            if (air > 0.0f) leg.toe = std::max(leg.toe, 0.5f * std::min(1.0f, air / (0.08f * height)));
        }
        setTurn(hips, turn(hipTurn.x.x, hipTurn.x.y, hipTurn.x.z));
        setTurn(spine, turn(chestTurn.x.x * 0.4f, chestTurn.x.y * 0.5f, chestTurn.x.z * 0.6f));
        setTurn(chest, turn(chestTurn.x.x * 0.6f, chestTurn.x.y * 0.5f, chestTurn.x.z * 0.4f));
        setTurn(neck, turn(headTurn.x.x * 0.35f, headTurn.x.y * 0.35f, headTurn.x.z * 0.35f));
        setTurn(head, turn(headTurn.x.x * 0.65f, headTurn.x.y * 0.65f, headTurn.x.z * 0.65f));

        // --- arms ------------------------------------------------------------
        for (int side = 0; side < 2; ++side) {
            Limb& arm = arms[static_cast<std::size_t>(side)];
            const float mirror = side == 0 ? 1.0f : -1.0f;
            const bool lead = side == gestureArm;
            ArmPose pose = armTarget(side, now);
            const float beat = talking && (lead || gestureNow == Gesture::Open) ? stress.x : 0.35f * stress.x;
            pose.fore.y += 0.32f * energy * beat + 0.05f * drift(now, 0.7f, phase + mirror);
            pose.fore.x += 0.05f * drift(now, 0.55f, phase - mirror);
            pose.upper.z += 0.05f * drift(now, 0.42f, phase + 2.0f * mirror) + 0.03f * breath;
            pose.upper.x += 0.02f * breath;
            if (moving > 0.0f && !gesturing) {
                // Arms swing against the legs: loosely walking, bent running.
                const float swing = -mirror * std::cos(cycle);
                ArmPose pump{{0.45f, -0.80f + 0.12f * run, 0.05f + (0.30f + 0.45f * run) * swing},
                             {0.32f - 0.10f * run, glm::mix(-0.80f, 0.10f + 0.35f * swing, run), 0.45f + 0.45f * run}};
                const ArmPose spread{{0.95f, 0.10f, -0.22f}, {0.95f, 0.22f, -0.18f}};
                pump.upper = glm::mix(pump.upper, spread.upper, wingsNow);
                pump.fore = glm::mix(pump.fore, spread.fore, wingsNow);
                pose.upper = glm::mix(pose.upper, pump.upper, moving);
                pose.fore = glm::mix(pose.fore, pump.fore, moving);
            }
            const float up = air / (0.13f * height);
            pose.upper += glm::vec3(0.25f, 0.75f, 0.0f) * up;
            pose.fore += glm::vec3(0.25f, 0.60f, 0.0f) * up;
            const float quick = 1.0f + 1.2f * run * moving + 0.8f * up;
            const glm::vec3 flip(mirror, 1.0f, 1.0f);
            // The hand trails the elbow.
            arm.upperDir.step(glm::normalize(pose.upper) * flip, (style.child ? 9.0f : 7.0f) * quick, 0.80f, dt);
            arm.foreDir.step(glm::normalize(pose.fore) * flip, (style.child ? 8.0f : 6.2f) * quick, 0.68f, dt);
            const glm::quat upper =
                between(restOf(arm.lower) - restOf(arm.upper), arm.upperDir.x);
            const glm::quat fore = between(restOf(arm.end) - restOf(arm.lower), arm.foreDir.x);
            setTurn(arm.upper, upper);
            setTurn(arm.lower, glm::inverse(upper) * fore);
            const glm::vec3 lag = -0.05f * arm.foreDir.v;
            setTurn(arm.end, turn(glm::clamp(lag.x, -0.4f, 0.4f), glm::clamp(lag.y, -0.4f, 0.4f), 0.0f));
            shift(arm.upper, glm::vec3(0.0f, (seated ? 0.007f : 0.012f) * height * shoulders.x, 0.0f));
        }

        // --- hair, skirt and tail trail behind --------------------------------
        const glm::vec3 headSpeed = headTurn.v + chestTurn.v + hipTurn.v;
        const glm::vec3 upright(0.0f, -0.55f * headTurn.x.y, -0.65f * headTurn.x.z);
        glm::vec3 swing = upright - 0.075f * headSpeed;
        swing.x += hipOffset.v.z / height * 0.3f;
        swing.y += -hipOffset.v.y / height * 0.35f + 0.30f * run + 0.10f * run * std::sin(2.0f * cycle) -
                   0.25f * bend + 1.2f * air / height;
        swing.z += hipOffset.v.x / height * 0.8f;
        hairSwing.step(glm::clamp(swing, -0.45f, 0.45f), 9.0f, 0.32f, dt);
        for (std::size_t i = 0; i < hair.size(); ++i) {
            const float air = 0.022f * drift(now, 0.8f, phase + static_cast<float>(i) * 1.7f);
            setTurn(hair[i], turn(hairSwing.x.x * 0.6f, hairSwing.x.y + air, hairSwing.x.z + air));
        }
        skirtSwing.step(-0.10f * hipTurn.v + glm::vec3(0.0f, -hipOffset.v.z, hipOffset.v.x) * (0.7f / height),
                        8.0f, 0.35f, dt);
        setTurn(skirt, turn(skirtSwing.x.x, skirtSwing.x.y - hipTurn.x.y * 0.5f,
                            skirtSwing.x.z - hipTurn.x.z * 0.7f));
        const bool merry = moodNow == Mood::Happy || moodNow == Mood::Laughing;
        wag += ((merry ? 1.0f : 0.0f) - wag) * (1.0f - std::exp(-dt / 0.35f));
        wagPhase = std::fmod(wagPhase + (1.7f + 4.8f * wag) * dt, 2.0f * kPi);
        setTurn(tail, turn((0.10f + 0.22f * wag) * std::sin(wagPhase) - hipTurn.x.x * 0.4f,
                           0.06f * std::sin(clock * 1.3f), 0.0f));

        model->computeGlobals(locals, globals);
        for (int side = 0; side < 2; ++side) {
            if (seated) {
                solveRestingArm(side);
            } else {
                solveLeg(side);
            }
        }
    }

    glm::vec3 eyesLocal() const {
        const glm::vec3 pivot = restOf(head);
        return glm::vec3(pivot.x, glm::mix(pivot.y, height, 0.35f), pivot.z);
    }

    glm::mat4 modelMatrix() const {
        return glm::rotate(glm::mat4(1.0f), heading.x, glm::vec3(0.0f, 1.0f, 0.0f));
    }

    void updateFace(double now, float dt) {
        std::fill(face.begin(), face.end(), 0.0f);
        const auto put = [this](int index, float value) {
            if (index >= 0) face[static_cast<std::size_t>(index)] = glm::clamp(value, 0.0f, 1.0f);
        };
        const auto age = static_cast<float>(now - blinkAt);
        float lid = age < 0.06f ? age / 0.06f : age < 0.09f ? 1.0f : 1.0f - (age - 0.09f) / 0.12f;
        lid = glm::clamp(lid, 0.0f, 1.0f);
        if (moodNow == Mood::Sleepy) lid = std::max(lid, 0.45f);
        const float smile = moodNow == Mood::Laughing ? 1.0f : 0.0f;
        eyesHappy += (smile - eyesHappy) * (1.0f - std::exp(-dt / 0.06f));
        put(happyEyes, eyesHappy);
        put(blinkL, lid * (1.0f - eyesHappy));
        put(blinkR, lid * (1.0f - eyesHappy));
        put(mouthClose, 1.0f - mouth.open);
        put(mouthOpen, mouth.open);
        put(mouthNarrow, mouth.narrow);
    }
};

Human::Human() : impl_(std::make_unique<Impl>()) {}
Human::~Human() = default;

bool Human::init(const Model& model, const HumanStyle& style, std::string* error) {
    impl_ = std::make_unique<Impl>();
    Impl& s = *impl_;
    s.model = &model;
    s.style = style;
    s.rng.seed(style.seed);
    s.heading.x = s.headingTarget = style.yaw;
    s.phase = static_cast<float>(style.seed % 97u);

    std::string missing;
    const auto need = [&](const char* name) {
        const int node = model.findNode(name);
        if (node < 0) missing += std::string(missing.empty() ? "" : ", ") + name;
        return node;
    };
    s.hips = need("Hips");
    s.spine = need("Spine");
    s.chest = need("Chest");
    s.neck = need("Neck");
    s.head = need("Head");
    s.arms[0].upper = need("ArmL");
    s.arms[0].lower = need("ForearmL");
    s.arms[0].end = need("HandL");
    s.arms[1].upper = need("ArmR");
    s.arms[1].lower = need("ForearmR");
    s.arms[1].end = need("HandR");
    s.seated = model.findNode("LegL") < 0;
    if (!s.seated) {
        s.legs[0].upper = need("LegL");
        s.legs[0].lower = need("ShinL");
        s.legs[0].end = need("FootL");
        s.legs[1].upper = need("LegR");
        s.legs[1].lower = need("ShinR");
        s.legs[1].end = need("FootR");
    }
    if (!missing.empty()) {
        if (error) *error = "the rig lacks " + missing;
        return false;
    }
    s.skirt = model.findNode("Skirt");
    s.tail = model.findNode("Tail");
    s.hair = {model.findNode("HairL"), model.findNode("HairR"), model.findNode("HairBack")};
    s.blinkL = model.findMorph("eyeBlink_L");
    s.blinkR = model.findMorph("eyeBlink_R");
    s.happyEyes = model.findMorph("eyeHappy");
    s.mouthClose = model.findMorph("mouthClose");
    s.mouthOpen = model.findMorph("mouthOpen");
    s.mouthNarrow = model.findMorph("mouthNarrow");
    s.face.assign(model.morphTargets().size(), 0.0f);

    s.height = model.boundsMax().y - model.boundsMin().y;
    model.restPose(s.locals);
    model.computeGlobals(s.locals, s.globals);
    s.rest.clear();
    for (const glm::mat4& global : s.globals) s.rest.push_back(glm::vec3(global[3]));

    // The sculpt may be mid-step; stand her on both feet below the hips.
    for (std::size_t side = 0; side < 2; ++side) {
        if (s.seated) {
            s.arms[side].planted = s.restOf(s.arms[side].end);
            continue;
        }
        Limb& leg = s.legs[side];
        const glm::vec3 hip = s.restOf(leg.upper);
        const glm::vec3 ankle = s.restOf(leg.end);
        const float outward = (side == 0 ? 1.0f : -1.0f) * 0.022f * s.height;
        leg.planted = {hip.x + outward, ankle.y,
                       0.5f * (s.restOf(s.legs[0].upper).z + s.restOf(s.legs[1].upper).z)};
        const ArmPose pose = s.restPose();
        const glm::vec3 flip(side == 0 ? 1.0f : -1.0f, 1.0f, 1.0f);
        s.arms[side].upperDir.x = glm::normalize(pose.upper) * flip;
        s.arms[side].foreDir.x = glm::normalize(pose.fore) * flip;
    }
    return true;
}

void Human::setHeading(float yaw) { impl_->headingTarget = yaw; }
void Human::setSpeed(float metresPerSecond) { impl_->speedTarget = std::max(metresPerSecond, 0.0f); }
void Human::setWings(bool wings) { impl_->wings = wings; }

void Human::hop(double now, int times) {
    impl_->hopStart = now;
    impl_->hops = std::max(times, 1);
}

void Human::lookAt(const glm::vec3& point) { impl_->gazePoint = point; }

void Human::gesture(Gesture gesture, double now, double seconds) {
    Impl& s = *impl_;
    s.gestureNow = gesture;
    s.gestureStart = now;
    s.gestureEnd = now + seconds;
    s.gestureArm = s.random(0.0f, 1.0f) < 0.5f ? 0 : 1;
}

void Human::mood(Mood mood, double now, double seconds) {
    impl_->moodNow = mood;
    impl_->moodEnd = now + seconds;
}

void Human::nod(double now, int times) {
    impl_->nodStart = now;
    impl_->nodCount = std::max(times, 1);
}

void Human::speak(const std::string& text, double now, double seconds) {
    Impl& s = *impl_;
    s.text = text;
    s.textStart = now;
    s.textSeconds = std::max(seconds, 0.1);
    s.lastChar = text.size();
}

bool Human::speaking(double now) const {
    return !impl_->text.empty() && now < impl_->textStart + impl_->textSeconds;
}

void Human::update(double now, float dt) {
    Impl& s = *impl_;
    if (!s.model) return;
    if (!s.started) {
        s.started = true;
        s.nextBlink = now + 1.0;
        s.nextShift = now;
        s.nextGlance = now + 1.0;
        s.fidgetAt = now + 3.0;
    }
    // Springs are stiff enough to want small steps when frames are slow.
    const int steps = glm::clamp(static_cast<int>(std::ceil(dt / 0.009f)), 1, 8);
    const float slice = std::min(dt, 0.07f) / static_cast<float>(steps);
    for (int i = 0; i < steps; ++i) {
        s.step(now - static_cast<double>(slice) * (steps - 1 - i), slice);
    }
    s.updateFace(now, dt);
    s.model->computeGlobals(s.locals, s.globals);
    s.model->computeSkinMatrices(s.globals, s.skin);
}

const std::vector<glm::mat4>& Human::skinMatrices() const { return impl_->skin; }
const std::vector<float>& Human::faceWeights() const { return impl_->face; }
glm::mat4 Human::modelMatrix() const { return impl_->modelMatrix(); }

glm::vec3 Human::headTop() const {
    const Impl& s = *impl_;
    const glm::vec3 pivot = s.restOf(s.head);
    const glm::vec4 top(0.0f, s.height - pivot.y, 0.0f, 1.0f);
    return glm::vec3(s.modelMatrix() * s.globals[static_cast<std::size_t>(s.head)] * top);
}

glm::vec3 Human::eyes() const {
    const Impl& s = *impl_;
    const glm::vec4 local(s.eyesLocal() - s.restOf(s.head), 1.0f);
    return glm::vec3(s.modelMatrix() * s.globals[static_cast<std::size_t>(s.head)] * local);
}

} // namespace cm
