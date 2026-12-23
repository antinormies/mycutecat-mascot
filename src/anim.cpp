#include "anim.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <random>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

namespace cm {
namespace {

constexpr float kPi = 3.14159265f;
constexpr float kDeg = kPi / 180.0f;
constexpr double kBoredAfter = 75.0;   // idle seconds before she gets bored
constexpr double kSleepAfter = 180.0;
constexpr float kCameraYaw = 18.0f;    // the camera stands this far to her left

float approach(float current, float target, float tau, float dt) {
    return current + (target - current) * (1.0f - std::exp(-dt / tau));
}

float smooth(float x) {
    x = glm::clamp(x, 0.0f, 1.0f);
    return x * x * (3.0f - 2.0f * x);
}

glm::quat turn(float pitch, float yaw, float roll) {
    return glm::angleAxis(yaw * kDeg, glm::vec3(0.0f, 1.0f, 0.0f)) *
           glm::angleAxis(pitch * kDeg, glm::vec3(1.0f, 0.0f, 0.0f)) *
           glm::angleAxis(roll * kDeg, glm::vec3(0.0f, 0.0f, 1.0f));
}

// Everything the engine needs to know about one body clip.
struct ClipSpec {
    const char* clip;
    float look;     // how much the head may turn towards what she looks at
    float seconds;  // natural length of a performance
    float beats;    // beats per loop when danced to music, 0 = not a dance
    float beatAt;   // phase of the accent inside a beat, 0..1
};

const ClipSpec kSpecs[] = {
    {"Idle", 1.0f, 3.0f, 0.0f, 0.0f},
    {"Bored", 0.35f, 8.0f, 0.0f, 0.0f},
    {"Typing", 0.0f, 6.0f, 0.0f, 0.0f},
    {"Listen", 0.6f, 6.0f, 0.0f, 0.0f},
    {"Think", 0.15f, 4.0f, 0.0f, 0.0f},
    {"Talk", 0.9f, 4.0f, 0.0f, 0.0f},
    {"Cute_Dance", 0.3f, 12.0f, 8.0f, 0.5f},
    {"Paw_Groove", 0.3f, 12.0f, 8.0f, 0.0f},
    {"Hip_Hop", 0.15f, 12.0f, 8.0f, 0.0f},
    {"Idol_Pop", 0.15f, 12.0f, 8.0f, 0.0f},
    {"Ballet_Twirl", 0.0f, 16.0f, 16.0f, 0.0f},
    {"Headbang", 0.1f, 8.0f, 4.0f, 0.0f},
    {"Sway", 0.2f, 12.0f, 4.0f, 0.0f},
    {"Sing", 0.3f, 12.0f, 8.0f, 0.0f},
    {"Wave", 0.7f, 3.0f, 0.0f, 0.0f},
    {"Cheer", 0.3f, 4.0f, 0.0f, 0.0f},
    {"Clap", 0.4f, 3.0f, 0.0f, 0.0f},
    {"Laugh", 0.2f, 3.0f, 0.0f, 0.0f},
    {"Heart", 0.6f, 3.0f, 0.0f, 0.0f},
    {"Idea", 0.5f, 2.4f, 0.0f, 0.0f},
    {"Shrug", 0.5f, 2.2f, 0.0f, 0.0f},
    {"Facepalm", 0.0f, 2.8f, 0.0f, 0.0f},
    {"Surprised", 0.5f, 1.6f, 0.0f, 0.0f},
    {"Shy", 0.0f, 4.0f, 0.0f, 0.0f},
    {"Pout", 0.0f, 4.0f, 0.0f, 0.0f},
    {"Sad", 0.0f, 4.0f, 0.0f, 0.0f},
    {"Bow", 0.0f, 3.2f, 0.0f, 0.0f},
    {"Nyan_Pose", 0.3f, 3.0f, 0.0f, 0.0f},
    {"Yawn_Stretch", 0.0f, 6.0f, 0.0f, 0.0f},
    {"Petted", 0.0f, 3.0f, 0.0f, 0.0f},
    {"Held", 0.4f, 2.0f, 0.0f, 0.0f},
    {"Sleep", 0.0f, 0.0f, 0.0f, 0.0f},
    {"Walk", 0.2f, 3.0f, 0.0f, 0.0f},
};
constexpr std::size_t kSpecCount = std::size(kSpecs);

int specOf(std::string_view clip) {
    for (std::size_t i = 0; i < kSpecCount; ++i) {
        if (clip == kSpecs[i].clip) return static_cast<int>(i);
    }
    return 0;
}

struct ActionClip {
    const char* action;
    const char* clip;
};
const ActionClip kActionClips[] = {
    {"wave", "Wave"},       {"dance", "Cute_Dance"}, {"groove", "Paw_Groove"},
    {"hiphop", "Hip_Hop"},   {"idol", "Idol_Pop"},    {"ballet", "Ballet_Twirl"},
    {"headbang", "Headbang"}, {"sway", "Sway"},      {"sing", "Sing"},
    {"jump", "Cheer"},      {"cheer", "Cheer"},      {"clap", "Clap"},
    {"laugh", "Laugh"},     {"heart", "Heart"},      {"think", "Think"},
    {"idea", "Idea"},       {"listen", "Listen"},    {"shrug", "Shrug"},
    {"facepalm", "Facepalm"}, {"surprised", "Surprised"}, {"shy", "Shy"},
    {"pout", "Pout"},       {"cry", "Sad"},          {"bow", "Bow"},
    {"nyan", "Nyan_Pose"},  {"stretch", "Yawn_Stretch"}, {"bored", "Bored"},
    {"type", "Typing"},
};

struct Shape {
    const char* name; // "_B" sets both the _L and _R shape
    float value;
};
struct EmotionSpec {
    const char* name;
    std::vector<Shape> shapes;
    float ears; // degrees, + perks up, - folds down
};

const std::vector<EmotionSpec>& emotionSpecs() {
    static const std::vector<EmotionSpec> specs = {
        {"neutral", {{"mouthSmile_B", 0.25f}}, 0.0f},
        {"happy", {{"mouthSmile_B", 0.95f}, {"cheekSquint_B", 0.35f}, {"browInnerUp", 0.35f},
                   {"eyeSquint_B", 0.15f}}, 3.0f},
        {"excited", {{"mouthSmile_B", 1.0f}, {"jawOpen", 0.45f}, {"eyeWide_B", 0.55f},
                     {"browInnerUp", 0.7f}, {"browOuterUp_B", 0.6f}}, 9.0f},
        {"laughing", {{"mouthSmile_B", 1.0f}, {"jawOpen", 0.6f}, {"eyeBlink_B", 1.0f},
                      {"cheekSquint_B", 0.7f}, {"browInnerUp", 0.5f}}, -4.0f},
        {"sad", {{"browInnerUp", 1.0f}, {"mouthFrown_B", 0.9f}, {"eyeSquint_B", 0.3f},
                 {"eyeLookDown_B", 0.45f}, {"mouthShrugLower", 0.4f}}, -32.0f},
        {"angry", {{"browDown_B", 1.0f}, {"eyeSquint_B", 0.55f}, {"mouthFrown_B", 0.7f},
                   {"noseSneer_B", 0.4f}}, -24.0f},
        {"surprised", {{"eyeWide_B", 1.0f}, {"browInnerUp", 1.0f}, {"browOuterUp_B", 1.0f},
                       {"jawOpen", 0.5f}, {"mouthFunnel", 0.4f}}, 12.0f},
        {"scared", {{"eyeWide_B", 0.8f}, {"browInnerUp", 1.0f}, {"mouthFrown_B", 0.4f},
                    {"mouthStretch_B", 0.5f}, {"jawOpen", 0.12f}}, -30.0f},
        {"shy", {{"browInnerUp", 0.8f}, {"mouthSmile_B", 0.45f}, {"mouthPucker", 0.25f},
                 {"eyeLookDown_B", 0.5f}, {"cheekSquint_B", 0.4f}}, -18.0f},
        {"affectionate", {{"mouthSmile_B", 0.9f}, {"eyeSquint_B", 0.45f}, {"browInnerUp", 0.7f},
                          {"cheekSquint_B", 0.45f}}, -6.0f},
        {"smug", {{"mouthSmile_L", 0.95f}, {"mouthSmile_R", 0.35f}, {"eyeSquint_B", 0.55f},
                  {"browOuterUp_L", 0.6f}, {"browDown_R", 0.35f}}, 2.0f},
        {"playful", {{"eyeBlink_L", 1.0f}, {"mouthSmile_L", 1.0f}, {"mouthSmile_R", 0.7f},
                     {"browOuterUp_R", 0.6f}, {"jawOpen", 0.18f}}, 6.0f},
        {"curious", {{"browOuterUp_L", 0.8f}, {"browInnerUp", 0.4f}, {"eyeWide_B", 0.35f},
                     {"mouthSmile_B", 0.3f}}, 10.0f},
        {"confused", {{"browDown_L", 0.6f}, {"browOuterUp_R", 0.8f}, {"mouthPucker", 0.3f},
                      {"mouthLeft", 0.35f}, {"eyeSquint_L", 0.35f}}, -8.0f},
        {"thinking", {{"browInnerUp", 0.3f}, {"browOuterUp_L", 0.55f}, {"mouthPucker", 0.35f},
                      {"mouthLeft", 0.3f}, {"eyeLookUp_B", 0.5f}}, 2.0f},
        {"sleepy", {{"eyeBlink_B", 0.55f}, {"browInnerUp", 0.5f}, {"mouthSmile_B", 0.15f}}, -16.0f},
    };
    return specs;
}

// One mouth shape on the speech timeline.
struct Viseme {
    float open = 0.0f;
    float funnel = 0.0f;
    float pucker = 0.0f;
    float stretch = 0.0f;
    float close = 0.0f;
};

Viseme visemeFor(char32_t c) {
    switch (c) {
    case 'a': return {0.62f, 0.0f, 0.0f, 0.10f, 0.0f};
    case 'e': return {0.36f, 0.0f, 0.0f, 0.35f, 0.0f};
    case 'i': case 'y': return {0.22f, 0.0f, 0.0f, 0.45f, 0.0f};
    case 'o': return {0.46f, 0.55f, 0.10f, 0.0f, 0.0f};
    case 'u': case 'w': return {0.24f, 0.25f, 0.55f, 0.0f, 0.0f};
    case 'm': case 'b': case 'p': return {0.0f, 0.0f, 0.10f, 0.0f, 0.6f};
    case 'f': case 'v': return {0.08f, 0.0f, 0.0f, 0.15f, 0.2f};
    case ' ': return {0.08f, 0.0f, 0.0f, 0.0f, 0.0f};
    case '.': case ',': case '!': case '?': case '~': case '\n': return {};
    default: break;
    }
    // Scripts without Latin letters: open and close with every character.
    if (c >= 0x80) return {c % 3 == 0 ? 0.5f : (c % 3 == 1 ? 0.3f : 0.4f), 0.0f, 0.0f, 0.1f, 0.0f};
    return {0.20f, 0.0f, 0.0f, 0.08f, 0.0f};
}

std::vector<Viseme> mouthTrack(const std::string& text) {
    std::vector<Viseme> track;
    for (std::size_t i = 0; i < text.size();) {
        const auto lead = static_cast<unsigned char>(text[i]);
        const std::size_t length = lead < 0x80 ? 1 : lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : 4;
        char32_t code = lead;
        if (length > 1) {
            code = lead & (0xFFu >> (length + 1));
            for (std::size_t k = 1; k < length && i + k < text.size(); ++k) {
                code = (code << 6) | (static_cast<unsigned char>(text[i + k]) & 0x3Fu);
            }
        } else {
            code = static_cast<char32_t>(std::tolower(lead));
        }
        track.push_back(visemeFor(code));
        i += length;
    }
    return track;
}

struct Layer {
    int spec = 0;
    float time = 0.0f;
    float weight = 0.0f;
};

} // namespace

struct Animator::Impl {
    const Model* model = nullptr;
    bool ready = false;
    bool started = false;
    std::mt19937 rng{std::random_device{}()};

    std::array<int, kSpecCount> clips{}; // model clip index per spec
    int hips = -1, chest = -1, neck = -1, head = -1, earL = -1, earR = -1;
    std::array<int, 6> tail{};

    // what is going on
    double now = 0.0;
    double lastActivity = 0.0;
    bool sleeping = false;
    bool petted = false;
    bool held = false;
    Attention attention = Attention::None;
    int actSpec = -1;
    double actUntil = 0.0;
    float walkDir = 0.0f;
    bool walkRun = false;
    double walkUntil = 0.0;
    double lastTyping = -1.0e9;

    // music
    int danceSpec = 0;
    double danceUntil = 0.0;
    double danceSince = 0.0;
    float danceEnergy = 0.0f;
    std::size_t showDance = 0;
    float soundAmount = 0.0f; // how much the sound moves her right now
    float thump = 0.0f;       // eased beat pulse
    float tailPhase = 0.0f;
    bool hadMusic = false;
    double nextSing = 0.0;
    bool beatHigh = false;
    float beatError = 0.0f;
    float energy = 0.0f;

    // idle life
    double nextFidget = 0.0;
    double nextGlance = 0.0;
    glm::vec2 glance{0.0f};
    double nextBlink = 0.0;
    double blinkAt = -10.0;
    bool blinkTwice = false;
    double nextTwitch = 0.0;
    double twitchAt = -10.0;
    int twitchEar = 0;

    // head and eyes
    std::string lookAt;
    double lookUntil = 0.0;
    glm::vec2 headLook{0.0f}; // degrees: yaw, pitch
    glm::vec2 eyeLook{0.0f};
    double nodAt = -10.0, shakeAt = -10.0, tiltAt = -10.0;

    // face
    const EmotionSpec* emotion = nullptr;
    double emotionUntil = 0.0;
    std::vector<float> emotionNow; // eased shape weights
    float emotionWeight = 0.0f;
    float earNow = 0.0f;
    std::vector<Viseme> mouth;
    double mouthStart = 0.0;
    double mouthSeconds = 0.0;
    Viseme mouthNow;

    // blending
    std::vector<Layer> layers;
    int current = 0;
    std::vector<LocalTRS> pose, sample;
    std::vector<float> face, faceSample;
    std::vector<glm::mat4> globals, skin;
    float yaw = 0.0f;
    float travelled = 0.0f;
    glm::mat4 matrix{1.0f};
    glm::vec3 headTop{0.0f, 1.7f, 0.0f};
    std::string debug;

    float random(float lo, float hi) {
        return std::uniform_real_distribution<float>(lo, hi)(rng);
    }

    void addShape(std::vector<float>& weights, std::string_view name, float value) const {
        if (name.size() > 2 && name.substr(name.size() - 2) == "_B") {
            const std::string stem(name.substr(0, name.size() - 2));
            addShape(weights, stem + "_L", value);
            addShape(weights, stem + "_R", value);
            return;
        }
        const int index = model->findMorph(name);
        if (index >= 0) weights[static_cast<std::size_t>(index)] += value;
    }

    void startAct(int spec, double seconds) {
        actSpec = spec;
        actUntil = now + seconds;
        sleeping = false;
        walkUntil = 0.0;
        // A repeated gesture starts from its beginning.
        for (Layer& layer : layers) {
            if (layer.spec == spec && spec != current) layer.time = 0.0f;
        }
    }

    // Every style has the energy it suits best; the nearest ones are likeliest.
    int pickDance() {
        struct Style {
            const char* clip;
            float energy;
        };
        static const Style kStyles[] = {
            {"Sway", 0.12f},      {"Ballet_Twirl", 0.20f}, {"Cute_Dance", 0.45f},
            {"Paw_Groove", 0.55f}, {"Idol_Pop", 0.62f},    {"Hip_Hop", 0.75f},
            {"Headbang", 0.95f},
        };
        std::array<float, std::size(kStyles)> weight{};
        float total = 0.0f;
        for (std::size_t i = 0; i < weight.size(); ++i) {
            const float miss = (energy - kStyles[i].energy) / 0.20f;
            weight[i] = specOf(kStyles[i].clip) == danceSpec ? 0.0f
                                                             : std::exp(-0.5f * miss * miss) + 0.01f;
            total += weight[i];
        }
        float roll = random(0.0f, total);
        for (std::size_t i = 0; i < weight.size(); ++i) {
            roll -= weight[i];
            if (roll <= 0.0f && weight[i] > 0.0f) return specOf(kStyles[i].clip);
        }
        return specOf("Cute_Dance");
    }

    int chooseClip(const AnimInputs& in) {
        static const int idle = specOf("Idle");
        static const int walkSpec = specOf("Walk");
        if (held) return specOf("Held");
        if (petted) return specOf("Petted");
        if (now < walkUntil) return walkSpec;
        if (actSpec >= 0 && now < actUntil) return actSpec;
        actSpec = -1;
        if (attention == Attention::Talking) return specOf("Talk");
        if (attention == Attention::Thinking) return specOf("Think");
        if (attention == Attention::Listening) return specOf("Listen");
        if (now - lastTyping < 0.45) return specOf("Typing");
        if (in.music) {
            if (now >= nextSing) {
                nextSing = now + random(50.0f, 90.0f);
                danceSpec = specOf("Sing");
                danceUntil = now + 10.0;
            } else if (now >= danceUntil ||
                       (now > danceSince + 5.0 && danceSpec != specOf("Sing") &&
                        std::abs(energy - danceEnergy) > 0.22f)) {
                danceSpec = pickDance();
                danceEnergy = energy;
                danceSince = now;
                danceUntil = now + random(12.0f, 20.0f);
            }
            return danceSpec;
        }
        danceUntil = 0.0;
        if (sleeping) return specOf("Sleep");
        return idle;
    }

    void idleLife(const AnimInputs& in) {
        const bool quiet = current == specOf("Idle");
        if (!quiet) nextFidget = std::max(nextFidget, now + 4.0);
        if (quiet && now >= nextFidget) {
            const double still = now - lastActivity;
            if (still > kBoredAfter) {
                startAct(specOf(random(0.0f, 1.0f) < 0.55f ? "Bored" : "Yawn_Stretch"), 0.0);
            } else {
                static const char* const kFidgets[] = {"Nyan_Pose", "Yawn_Stretch", "Shy", "Sway"};
                startAct(specOf(kFidgets[rng() % std::size(kFidgets)]), 0.0);
            }
            actUntil = now + kSpecs[static_cast<std::size_t>(actSpec)].seconds;
            nextFidget = actUntil + random(14.0f, 28.0f);
        }
        if (now >= nextGlance) {
            const bool away = random(0.0f, 1.0f) < 0.6f;
            glance = away ? glm::vec2(random(-24.0f, 24.0f), random(-7.0f, 7.0f)) : glm::vec2(0.0f);
            nextGlance = now + random(1.6f, 4.0f);
        }
        if (now >= nextBlink) {
            blinkAt = now;
            nextBlink = now + (blinkTwice ? 0.32 : static_cast<double>(random(2.2f, 5.5f)));
            blinkTwice = !blinkTwice && random(0.0f, 1.0f) < 0.18f;
        }
        if (now >= nextTwitch) {
            twitchAt = now;
            twitchEar = static_cast<int>(rng() % 3u);
            nextTwitch = now + random(3.0f, 9.0f);
        }
        (void)in;
    }

    void advanceLayers(const AnimInputs& in, float dt) {
        const auto active = std::find_if(layers.begin(), layers.end(), [this](const Layer& l) {
            return l.spec == current;
        });
        if (active == layers.end()) layers.push_back({current, 0.0f, 0.0f});

        // Fast reactions snap in quicker than mood changes.
        const bool quick = current == specOf("Surprised") || current == specOf("Held") ||
                           current == specOf("Typing");
        const float tauIn = quick ? 0.09f : (current == specOf("Sleep") ? 0.55f : 0.20f);
        float total = 0.0f;
        for (Layer& layer : layers) {
            layer.weight = approach(layer.weight, layer.spec == current ? 1.0f : 0.0f, tauIn, dt);
            total += layer.weight;

            const ClipSpec& spec = kSpecs[static_cast<std::size_t>(layer.spec)];
            const float duration = model->clip(clips[static_cast<std::size_t>(layer.spec)]).duration;
            float rate = 1.0f;
            if (layer.spec == specOf("Walk")) rate = walkRun ? 1.75f : 1.0f;
            if (spec.beats > 0.0f && in.music && in.bpm > 30.0f) {
                // Dance on the beat: match the tempo, then pull the accents onto
                // the beats that were actually heard.
                const float beatLength = duration / spec.beats;
                rate = in.bpm / 60.0f * beatLength;
                while (rate > 1.45f) rate *= 0.5f;
                while (rate < 0.70f) rate *= 2.0f;
                if (layer.spec == current && in.beatPulse > 0.6f && !beatHigh) {
                    const float phase = layer.time / beatLength - spec.beatAt;
                    beatError = phase - std::round(phase);
                }
                if (layer.spec == current) {
                    const float fix = glm::clamp(beatError, -0.5f, 0.5f) * dt * 2.5f;
                    layer.time -= fix * beatLength;
                    beatError -= fix;
                }
            }
            layer.time = std::fmod(layer.time + dt * rate + duration, duration);
        }
        beatHigh = in.beatPulse > 0.6f || (beatHigh && in.beatPulse > 0.3f);
        std::erase_if(layers, [this](const Layer& l) {
            return l.spec != current && l.weight < 0.004f;
        });
        for (Layer& layer : layers) layer.weight /= std::max(total, 1.0e-4f);
    }

    void blendLayers() {
        model->restPose(pose);
        face.assign(model->morphTargets().size(), 0.0f);
        float sum = 0.0f;
        for (const Layer& layer : layers) {
            const int clip = clips[static_cast<std::size_t>(layer.spec)];
            model->restPose(sample);
            model->sampleClip(clip, layer.time, sample);
            model->sampleClipMorphs(clip, layer.time, faceSample);
            sum += layer.weight;
            const float k = sum > 0.0f ? layer.weight / sum : 1.0f;
            for (std::size_t i = 0; i < pose.size(); ++i) {
                glm::quat q = sample[i].rotation;
                if (glm::dot(q, pose[i].rotation) < 0.0f) q = -q;
                pose[i].rotation = glm::normalize(pose[i].rotation * (1.0f - k) + q * k);
                pose[i].translation = glm::mix(pose[i].translation, sample[i].translation, k);
            }
            for (std::size_t i = 0; i < face.size(); ++i) face[i] += layer.weight * faceSample[i];
        }
    }

    float lookAmount() const {
        float amount = 0.0f;
        for (const Layer& layer : layers) {
            amount += layer.weight * kSpecs[static_cast<std::size_t>(layer.spec)].look;
        }
        return amount;
    }

    // Where she wants to look, in degrees (yaw to her left is +, pitch down is +).
    glm::vec2 lookTarget(const AnimInputs& in) const {
        const glm::vec2 user(kCameraYaw, 0.0f);
        const glm::vec2 pointer(glm::clamp(in.pointerNdc.x, -1.6f, 1.6f) * 32.0f + kCameraYaw,
                                glm::clamp(-in.pointerNdc.y, -1.6f, 1.6f) * 18.0f);
        if (now < lookUntil) {
            if (lookAt == "user") return user;
            if (lookAt == "mouse") return in.pointerValid ? pointer : user;
            // Screen directions, as the person sees them.
            if (lookAt == "left") return {-30.0f, 0.0f};
            if (lookAt == "right") return {66.0f, 0.0f};
            if (lookAt == "up") return {10.0f, -20.0f};
            if (lookAt == "down") return {10.0f, 22.0f};
            if (lookAt == "away") return {-38.0f, 6.0f};
        }
        if (attention != Attention::None) return user + glance * 0.2f;
        return in.pointerValid ? pointer + glance * 0.35f : glance + glm::vec2(6.0f, 0.0f);
    }

    void applyHead(const AnimInputs& in, float dt) {
        const float amount = lookAmount();
        const glm::vec2 target = lookTarget(in);
        // Eyes jump first, the head follows: that is what makes a gaze feel alive.
        const glm::vec2 headTarget = glm::clamp(target * 0.8f, glm::vec2(-34.0f, -18.0f),
                                                glm::vec2(54.0f, 20.0f)) * amount;
        headLook.x = approach(headLook.x, headTarget.x, 0.24f, dt);
        headLook.y = approach(headLook.y, headTarget.y, 0.22f, dt);
        const glm::vec2 left = (target - headLook) * std::min(1.0f, amount * 1.6f);
        eyeLook.x = approach(eyeLook.x, glm::clamp(left.x / 26.0f, -1.0f, 1.0f), 0.05f, dt);
        eyeLook.y = approach(eyeLook.y, glm::clamp(left.y / 22.0f, -1.0f, 1.0f), 0.05f, dt);

        const auto gesture = [this](double at, double length) {
            const auto t = static_cast<float>((now - at) / length);
            return t > 0.0f && t < 1.0f ? t : -1.0f;
        };
        float pitch = headLook.y;
        float yawNow = headLook.x;
        float roll = 0.0f;
        if (const float t = gesture(nodAt, 1.1); t >= 0.0f) {
            pitch += 11.0f * std::sin(t * 2.0f * 2.0f * kPi) * smooth((1.0f - t) * 2.5f) + 3.0f * std::sin(t * kPi);
        }
        if (const float t = gesture(shakeAt, 1.3); t >= 0.0f) {
            yawNow += 15.0f * std::sin(t * 2.5f * 2.0f * kPi) * smooth((1.0f - t) * 2.5f);
        }
        if (const float t = gesture(tiltAt, 2.0); t >= 0.0f) {
            roll += 15.0f * smooth(t * 5.0f) * smooth((1.0f - t) * 4.0f);
        }
        const auto add = [this](int node, const glm::quat& q) {
            glm::quat& r = pose[static_cast<std::size_t>(node)].rotation;
            r = glm::normalize(r * q);
        };
        add(chest, turn(0.0f, yawNow * 0.12f, 0.0f));
        add(neck, turn(pitch * 0.35f, yawNow * 0.33f, roll * 0.3f));
        add(head, turn(pitch * 0.65f, yawNow * 0.55f, roll * 0.7f));

        // Ears: mood, plus a quick independent flick now and then.
        const float mood = emotion && now < emotionUntil ? emotion->ears : 0.0f;
        earNow = approach(earNow, mood, 0.15f, dt);
        const float flick = gesture(twitchAt, 0.34) >= 0.0f
                                ? std::sin(gesture(twitchAt, 0.34) * 3.0f * kPi) * 13.0f
                                : 0.0f;
        add(earL, turn(0.0f, 0.0f, earNow + (twitchEar != 1 ? flick : 0.0f)));
        add(earR, turn(0.0f, 0.0f, -earNow - (twitchEar != 0 ? flick : 0.0f)));
    }

    // The sound itself moves her, on top of any clip: her head and chest dip on
    // each beat, ears jump with the bass, and the tail swings from beat to beat.
    void applySound(const AnimInputs& in, float dt) {
        const std::string_view clip = kSpecs[static_cast<std::size_t>(current)].clip;
        const bool still = clip == "Typing" || clip == "Sleep" || clip == "Held";
        const float strength = in.music && !still ? 0.45f + 0.55f * glm::clamp(in.level, 0.0f, 1.0f)
                                                  : 0.0f;
        soundAmount = approach(soundAmount, strength, still ? 0.12f : 0.4f, dt);
        thump = approach(thump, in.beatPulse, in.beatPulse > thump ? 0.035f : 0.09f, dt);
        if (soundAmount < 0.005f) return;
        // Dances already nod; standing and talking need the larger share.
        const float share = kSpecs[static_cast<std::size_t>(current)].beats > 0.0f ? 0.6f : 1.0f;
        const float dip = thump * soundAmount * share;
        const auto add = [this](int node, const glm::quat& q) {
            glm::quat& r = pose[static_cast<std::size_t>(node)].rotation;
            r = glm::normalize(r * q);
        };
        add(chest, turn(3.0f * dip, 0.0f, 0.0f));
        add(neck, turn(3.0f * dip, 0.0f, 0.0f));
        add(head, turn(5.5f * dip, 0.0f, 0.0f));
        const float ears = (6.0f * thump + 8.0f * glm::clamp(in.bass, 0.0f, 1.0f)) * soundAmount;
        add(earL, turn(0.0f, 0.0f, -ears));
        add(earR, turn(0.0f, 0.0f, ears));
        if (in.bpm > 30.0f) {
            tailPhase = std::fmod(tailPhase + dt * in.bpm / 60.0f * kPi, 2.0f * kPi); // one side per beat
            for (std::size_t i = 0; i < tail.size(); ++i) {
                if (tail[i] < 0) continue;
                const float lag = static_cast<float>(i) * 0.45f;
                add(tail[i], turn(0.0f, 0.0f, 4.0f * soundAmount * std::sin(tailPhase - lag)));
            }
        }
    }

    void applyFace(const AnimInputs& in, float dt) {
        const bool asleep = current == specOf("Sleep");
        const bool feeling = emotion && now < emotionUntil && !asleep && !petted;
        // Emotion replaces most of the clip's own expression, never all of it.
        std::vector<float> target(face.size(), 0.0f);
        if (feeling) {
            for (const Shape& shape : emotion->shapes) addShape(target, shape.name, shape.value);
        }
        emotionWeight = approach(emotionWeight, feeling ? 0.88f : 0.0f, 0.13f, dt);
        emotionNow.resize(face.size(), 0.0f);
        for (std::size_t i = 0; i < face.size(); ++i) {
            if (feeling) emotionNow[i] = approach(emotionNow[i], target[i], 0.10f, dt);
            face[i] = glm::mix(face[i], emotionNow[i], emotionWeight);
        }

        // Speech owns the mouth while it lasts.
        const double spoken = now - mouthStart;
        Viseme want;
        const bool speaking = !mouth.empty() && spoken < mouthSeconds;
        if (speaking) {
            const double at = spoken / mouthSeconds * static_cast<double>(mouth.size());
            want = mouth[std::min(mouth.size() - 1, static_cast<std::size_t>(std::max(at, 0.0)))];
        } else if (current == specOf("Sing") && in.music) {
            const float beat = 0.5f + 0.5f * std::sin(static_cast<float>(now) * 7.0f);
            want.open = glm::clamp(0.15f + in.level * 0.75f, 0.0f, 0.8f) * (0.45f + 0.55f * beat);
            want.funnel = 0.35f * (1.0f - beat);
        }
        const float tau = 0.035f;
        mouthNow.open = approach(mouthNow.open, want.open, tau, dt);
        mouthNow.funnel = approach(mouthNow.funnel, want.funnel, tau, dt);
        mouthNow.pucker = approach(mouthNow.pucker, want.pucker, tau, dt);
        mouthNow.stretch = approach(mouthNow.stretch, want.stretch, tau, dt);
        mouthNow.close = approach(mouthNow.close, want.close, tau, dt);

        const auto shape = [this](const char* name) -> float& {
            static float none = 0.0f;
            const int index = model->findMorph(name);
            return index >= 0 ? face[static_cast<std::size_t>(index)] : none;
        };
        if (speaking) {
            shape("jawOpen") *= 0.25f;
            for (const char* name : {"mouthFunnel", "mouthPucker"}) shape(name) *= 0.3f;
        }
        shape("jawOpen") += mouthNow.open;
        shape("mouthFunnel") += mouthNow.funnel;
        shape("mouthPucker") += mouthNow.pucker;
        shape("mouthClose") += mouthNow.close * 0.3f;
        for (const char* name : {"mouthStretch_L", "mouthStretch_R"}) {
            shape(name) += mouthNow.stretch * 0.5f;
        }

        // Eyes. A positive yaw turns towards her left.
        const float open = 1.0f - std::max(shape("eyeBlink_L"), shape("eyeBlink_R"));
        const float side = eyeLook.x * glm::clamp(open * 1.5f, 0.0f, 1.0f);
        const float lift = eyeLook.y * glm::clamp(open * 1.5f, 0.0f, 1.0f);
        shape("eyeLookOut_L") += std::max(side, 0.0f);
        shape("eyeLookIn_R") += std::max(side, 0.0f);
        shape("eyeLookIn_L") += std::max(-side, 0.0f);
        shape("eyeLookOut_R") += std::max(-side, 0.0f);
        for (const char* name : {"eyeLookDown_L", "eyeLookDown_R"}) shape(name) += std::max(lift, 0.0f);
        for (const char* name : {"eyeLookUp_L", "eyeLookUp_R"}) shape(name) += std::max(-lift, 0.0f);

        const auto blinkAge = static_cast<float>(now - blinkAt);
        const float blink = blinkAge < 0.07f   ? blinkAge / 0.07f
                            : blinkAge < 0.10f ? 1.0f
                                               : std::max(0.0f, 1.0f - (blinkAge - 0.10f) / 0.10f);
        for (const char* name : {"eyeBlink_L", "eyeBlink_R"}) {
            shape(name) = std::max(shape(name), blink);
        }
        for (const auto& [lid, wide, squint] :
             {std::array{"eyeBlink_L", "eyeWide_L", "eyeSquint_L"},
              std::array{"eyeBlink_R", "eyeWide_R", "eyeSquint_R"}}) {
            const float keep = 1.0f - glm::clamp(shape(lid), 0.0f, 1.0f);
            shape(wide) *= keep;
            shape(squint) *= keep;
        }
        for (float& weight : face) weight = glm::clamp(weight, 0.0f, 1.0f);
    }
};

Animator::Animator() : impl_(std::make_unique<Impl>()) {}
Animator::~Animator() = default;

bool Animator::init(const Model& model, std::string* error) {
    impl_ = std::make_unique<Impl>();
    Impl& s = *impl_;
    s.model = &model;
    s.hips = model.findNode("Hips");
    s.chest = model.findNode("Chest");
    s.neck = model.findNode("Neck");
    s.head = model.findNode("Head");
    s.earL = model.findNode("EarBone_L");
    s.earR = model.findNode("EarBone_R");
    for (std::size_t i = 0; i < s.tail.size(); ++i) {
        s.tail[i] = model.findNode("Tail" + std::to_string(i + 1));
    }
    if (std::min({s.hips, s.chest, s.neck, s.head, s.earL, s.earR}) < 0 ||
        model.findMorph("jawOpen") < 0) {
        if (error) *error = "this model has no CatRig skeleton with face shapes";
        return false;
    }
    for (std::size_t i = 0; i < kSpecCount; ++i) {
        s.clips[i] = model.findClip(kSpecs[i].clip);
        if (s.clips[i] < 0) {
            if (error) *error = std::string("model has no animation '") + kSpecs[i].clip + "'";
            return false;
        }
    }
    s.danceSpec = specOf("Cute_Dance");
    s.current = specOf("Idle");
    s.layers = {{s.current, 0.0f, 1.0f}};
    s.blendLayers();
    model.computeGlobals(s.pose, s.globals);
    model.computeSkinMatrices(s.globals, s.skin);
    s.ready = true;
    return true;
}

void Animator::command(AnimCommand command, double now) {
    switch (command) {
    case AnimCommand::Dance: act("dance", now, 20.0); break;
    case AnimCommand::Sing: act("sing", now); break;
    case AnimCommand::Sleep: act("sleep", now); break;
    case AnimCommand::Wake: act("wake", now); break;
    case AnimCommand::Jump: act("jump", now); break;
    case AnimCommand::Walk: act("walk", now); break;
    case AnimCommand::Run: act("run", now); break;
    case AnimCommand::Wave: act("wave", now); break;
    case AnimCommand::Happy:
        act("cheer", now, 2.0);
        setEmotion("happy", now, 2.5);
        break;
    case AnimCommand::Surprised:
        act("surprised", now);
        setEmotion("surprised", now, 1.6);
        break;
    }
}

bool Animator::act(std::string_view action, double now, double seconds) {
    Impl& s = *impl_;
    if (!s.ready) return false;
    s.now = std::max(s.now, now);
    s.lastActivity = s.now;
    if (action == "sleep") {
        s.sleeping = true;
        s.actSpec = -1;
        s.walkUntil = 0.0;
        return true;
    }
    s.sleeping = false;
    if (action == "wake" || action == "idle") {
        s.actSpec = -1;
        s.walkUntil = 0.0;
        return true;
    }
    if (action == "nod") { s.nodAt = s.now; return true; }
    if (action == "shake_head") { s.shakeAt = s.now; return true; }
    if (action == "tilt_head") { s.tiltAt = s.now; return true; }
    if (action == "ear_twitch") {
        s.twitchAt = s.now;
        s.twitchEar = 2;
        return true;
    }
    if (action == "walk" || action == "run") {
        const bool run = action == "run";
        walk(s.random(0.0f, 1.0f) < 0.5f ? -1.0f : 1.0f, run, now, seconds > 0.0 ? seconds : (run ? 2.2 : 3.2));
        return true;
    }
    if (action == "dance" && seconds <= 0.0) {
        // "Dance for me": a different style each time.
        static const char* const kShow[] = {"hiphop", "idol", "ballet", "dance", "groove"};
        action = kShow[s.showDance++ % std::size(kShow)];
    }
    for (const ActionClip& entry : kActionClips) {
        if (action == entry.action) {
            const int spec = specOf(entry.clip);
            s.startAct(spec, seconds > 0.0 ? seconds
                                           : kSpecs[static_cast<std::size_t>(spec)].seconds);
            return true;
        }
    }
    return false;
}

bool Animator::setEmotion(std::string_view name, double now, double holdSeconds) {
    Impl& s = *impl_;
    for (const EmotionSpec& spec : emotionSpecs()) {
        if (name == spec.name) {
            s.emotion = &spec;
            s.emotionUntil = now + holdSeconds;
            return true;
        }
    }
    return false;
}

void Animator::look(std::string_view where, double now, double holdSeconds) {
    impl_->lookAt = where;
    impl_->lookUntil = now + holdSeconds;
}

void Animator::setAttention(Attention attention) {
    Impl& s = *impl_;
    if (attention != Attention::None) {
        s.sleeping = false;
        s.lastActivity = s.now;
    }
    s.attention = attention;
}

void Animator::speak(const std::string& text, double now, double seconds) {
    impl_->mouth = mouthTrack(text);
    impl_->mouthStart = now;
    impl_->mouthSeconds = seconds;
}

void Animator::setPetted(bool petted) {
    impl_->petted = petted;
    if (petted) {
        impl_->sleeping = false;
        impl_->lastActivity = impl_->now;
    }
}

void Animator::setHeld(bool held) {
    impl_->held = held;
    impl_->sleeping = false;
    impl_->walkUntil = 0.0;
    impl_->lastActivity = impl_->now;
}

void Animator::walk(float direction, bool run, double now, double seconds) {
    Impl& s = *impl_;
    s.walkDir = direction < 0.0f ? -1.0f : 1.0f;
    s.walkRun = run;
    s.walkUntil = now + seconds;
    s.actSpec = -1;
    s.sleeping = false;
    s.lastActivity = now;
}

void Animator::update(const AnimInputs& in) {
    Impl& s = *impl_;
    s.travelled = 0.0f;
    if (!s.ready || in.paused) return;
    const float dt = glm::clamp(in.dt, 0.0f, 0.1f);
    s.now = std::max(s.now, in.now);
    if (!s.started) {
        s.started = true;
        s.lastActivity = s.now;
        s.nextFidget = s.now + 10.0;
        s.nextBlink = s.now + 1.0;
        s.nextTwitch = s.now + 3.0;
        s.nextSing = s.now + 40.0;
    }

    if (in.typing) s.lastTyping = s.now;
    if (in.typing || in.music || s.petted || s.held) {
        s.lastActivity = s.now;
        s.sleeping = false;
    } else if (s.now - s.lastActivity > kSleepAfter) {
        s.sleeping = true;
    }
    // Calm or wild? How percussive it is says more than loudness, which mostly
    // reflects the volume knob, or tempo, which is easily tracked at half or double.
    const float loud = glm::clamp(0.6f * in.level + 0.4f * in.bass, 0.0f, 1.0f);
    const float drive = in.music ? 0.85f * in.brightness + 0.15f * loud : 0.0f;
    s.energy = in.music && !s.hadMusic ? drive : approach(s.energy, drive, 1.5f, dt);
    s.hadMusic = in.music;

    const int previous = s.current;
    s.current = s.chooseClip(in);
    if (s.current != previous) s.beatError = 0.0f;
    s.idleLife(in);
    s.advanceLayers(in, dt);
    s.blendLayers();
    s.applyHead(in, dt);
    s.applySound(in, dt);
    s.applyFace(in, dt);

    // Walking turns the whole body; the app moves the window underneath her.
    const bool walking = s.current == specOf("Walk");
    const float yawTarget = walking ? s.walkDir * 68.0f : 0.0f;
    s.yaw = approach(s.yaw, yawTarget, 0.14f, dt);
    if (walking && std::abs(s.yaw) > 30.0f) {
        s.travelled = s.walkDir * dt * (s.walkRun ? 0.62f : 0.34f);
    }

    s.model->computeGlobals(s.pose, s.globals);
    s.model->computeSkinMatrices(s.globals, s.skin);
    s.matrix = glm::rotate(glm::mat4(1.0f), s.yaw * kDeg, glm::vec3(0.0f, 1.0f, 0.0f));
    s.headTop = glm::vec3(s.matrix * s.globals[static_cast<std::size_t>(s.head)] *
                          glm::vec4(0.0f, 0.42f, 0.0f, 1.0f));

    char buffer[256];
    std::snprintf(buffer, sizeof(buffer),
                  "clip=%s layers=%zu emotion=%s(%.2f) energy=%.2f beatErr=%.2f look=%.0f,%.0f "
                  "yaw=%.0f",
                  kSpecs[static_cast<std::size_t>(s.current)].clip, s.layers.size(),
                  emotion().c_str(), static_cast<double>(s.emotionWeight),
                  static_cast<double>(s.energy), static_cast<double>(s.beatError),
                  static_cast<double>(s.headLook.x), static_cast<double>(s.headLook.y),
                  static_cast<double>(s.yaw));
    s.debug = buffer;
}

MascotMode Animator::mode() const {
    const Impl& s = *impl_;
    const std::string_view clip = kSpecs[static_cast<std::size_t>(s.current)].clip;
    if (clip == "Held") return MascotMode::Held;
    if (clip == "Petted") return MascotMode::Petted;
    if (clip == "Walk") return s.walkRun ? MascotMode::Run : MascotMode::Walk;
    if (clip == "Sleep") return MascotMode::Sleep;
    if (clip == "Sing") return MascotMode::Sing;
    if (clip == "Cheer") return MascotMode::Jump;
    if (clip == "Typing") return MascotMode::Typing;
    if (clip == "Talk") return MascotMode::Talk;
    if (clip == "Think") return MascotMode::Think;
    if (clip == "Listen") return MascotMode::Listen;
    if (clip == "Idle") return MascotMode::Idle;
    return kSpecs[static_cast<std::size_t>(s.current)].beats > 0.0f ? MascotMode::Dance
                                                                    : MascotMode::Act;
}

bool Animator::busy() const {
    return impl_->now < impl_->walkUntil ||
           (impl_->actSpec >= 0 && impl_->now < impl_->actUntil);
}

std::string Animator::emotion() const {
    const Impl& s = *impl_;
    return s.emotion && s.now < s.emotionUntil ? s.emotion->name : "neutral";
}

const std::vector<glm::mat4>& Animator::skinMatrices() const { return impl_->skin; }
const std::vector<float>& Animator::faceWeights() const { return impl_->face; }
glm::mat4 Animator::modelMatrix() const { return impl_->matrix; }
glm::vec3 Animator::headWorld() const { return impl_->headTop; }
float Animator::travel() const { return impl_->travelled; }
std::string Animator::debugState() const { return impl_->debug; }

} // namespace cm
