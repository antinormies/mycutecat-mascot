// Procedural animation: clip playback, weighted pose blending, seated IK,
// look-at, typing, dance/sing, sleep, locomotion, jump and gestures.
//
// Main-thread only. All IK works in world/skeleton space through rotation
// deltas on the *joint* hierarchy, so it does not depend on the local bone
// axes of the Mixamo rig (only on the fact that bone scales are 1).

#include "anim.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

namespace cm {
namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kDeg = kPi / 180.0f;
constexpr float kTwoPi = 2.0f * kPi;

constexpr float kSitHipDrop = 0.0f;       // keep the authored standing height
constexpr float kSleepAfter = 180.0f;     // idle seconds before sleeping
constexpr float kJumpDuration = 3.03f;    // one-shot jump clip length
constexpr float kDanceDuration = 20.0f;   // explicit dance command
constexpr float kSingDuration = 9.0f;     // sing performance
constexpr float kWorldReach = 0.985f;     // max IK target fraction of true reach

inline float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

inline float approachTau(float current, float target, float tauIn, float tauOut, float dt) {
    const float tau = (target > current) ? tauIn : tauOut;
    const float k = 1.0f - std::exp(-dt / std::max(1.0e-3f, tau));
    const float v = current + (target - current) * k;
    return std::abs(v - target) < 1.0e-4f ? target : v;
}

inline float smooth01(float x) {
    x = clampf(x, 0.0f, 1.0f);
    return x * x * (3.0f - 2.0f * x);
}

inline double wrapPi(double a) {
    while (a > static_cast<double>(kPi)) a -= 2.0 * kPi;
    while (a < -static_cast<double>(kPi)) a += 2.0 * kPi;
    return a;
}

glm::vec3 safeDir(const glm::vec3& v) {
    const float len = glm::length(v);
    return len > 1.0e-6f ? v / len : glm::vec3(0.0f, 1.0f, 0.0f);
}

// Shortest-arc quaternion rotating `from` onto `to` (both arbitrary vectors).
glm::quat rotationBetween(const glm::vec3& from, const glm::vec3& to) {
    const glm::vec3 a = safeDir(from);
    const glm::vec3 b = safeDir(to);
    const float d = clampf(glm::dot(a, b), -1.0f, 1.0f);
    if (d > 1.0f - 1.0e-6f) {
        return glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
    }
    if (d < -1.0f + 1.0e-6f) {
        glm::vec3 axis = glm::cross(glm::vec3(0.0f, 1.0f, 0.0f), a);
        if (glm::dot(axis, axis) < 1.0e-6f) {
            axis = glm::cross(glm::vec3(1.0f, 0.0f, 0.0f), a);
        }
        return glm::angleAxis(kPi, safeDir(axis));
    }
    return glm::angleAxis(std::acos(d), safeDir(glm::cross(a, b)));
}

glm::mat4 trsMatrix(const LocalTRS& t) {
    glm::mat4 m = glm::translate(glm::mat4(1.0f), t.translation);
    m *= glm::mat4_cast(t.rotation);
    return glm::scale(m, t.scale);
}

// ---------------------------------------------------------------------------
// Rig lookups
// ---------------------------------------------------------------------------

struct Rig {
    int hips = -1;
    int spine = -1;
    int spine1 = -1;
    int spine2 = -1;
    int neck = -1;
    int head = -1;
    int headTop = -1;
    int lArm = -1, lForeArm = -1, lHand = -1, lHandTip = -1;
    int rArm = -1, rForeArm = -1, rHand = -1, rHandTip = -1;
    int lUpLeg = -1, lLeg = -1, lFoot = -1, lToe = -1;
    int rUpLeg = -1, rLeg = -1, rFoot = -1, rToe = -1;

    bool init(const Model& model) {
        auto node = [&model](const char* name) { return model.findNode(name); };
        hips = node("mixamorig:Hips");
        spine = node("mixamorig:Spine");
        spine1 = node("mixamorig:Spine1");
        spine2 = node("mixamorig:Spine2");
        neck = node("mixamorig:Neck");
        head = node("mixamorig:Head");
        headTop = node("mixamorig:HeadTop_End");
        lArm = node("mixamorig:LeftArm");
        lForeArm = node("mixamorig:LeftForeArm");
        lHand = node("mixamorig:LeftHand");
        rArm = node("mixamorig:RightArm");
        rForeArm = node("mixamorig:RightForeArm");
        rHand = node("mixamorig:RightHand");
        lUpLeg = node("mixamorig:LeftUpLeg");
        lLeg = node("mixamorig:LeftLeg");
        lFoot = node("mixamorig:LeftFoot");
        lToe = node("mixamorig:LeftToeBase");
        rUpLeg = node("mixamorig:RightUpLeg");
        rLeg = node("mixamorig:RightLeg");
        rFoot = node("mixamorig:RightFoot");
        rToe = node("mixamorig:RightToeBase");
        const int ids[] = {hips,   spine,    spine1,  spine2,  neck,  head,   headTop,
                           lArm,   lForeArm, lHand,  rArm,    rForeArm, rHand,
                           lUpLeg, lLeg,     lFoot,   lToe,    rUpLeg, rLeg,   rFoot, rToe};
        for (int id : ids) {
            if (id < 0) {
                return false;
            }
        }
        return true;
    }
};

// ---------------------------------------------------------------------------
// Skeleton solver: local TRS -> globals, world-space delta rotations, CCD IK
// ---------------------------------------------------------------------------

struct Solver {
    const Model* model = nullptr;
    std::vector<int> parents;
    std::vector<std::vector<int>> children;

    bool init(const Model& m) {
        model = &m;
        const int n = m.nodeCount();
        if (n <= 0) {
            return false;
        }
        parents.assign(static_cast<std::size_t>(n), -1);
        children.assign(static_cast<std::size_t>(n), {});
        for (int i = 0; i < n; ++i) {
            const int p = m.node(i).parent;
            parents[static_cast<std::size_t>(i)] = p;
            if (p >= 0 && p < n) {
                children[static_cast<std::size_t>(p)].push_back(i);
            }
        }
        return true;
    }

    void computeGlobals(const std::vector<LocalTRS>& locals,
                        std::vector<glm::mat4>& globals) const {
        model->computeGlobals(locals, globals);
    }

    void refresh(std::vector<LocalTRS>& locals, std::vector<glm::mat4>& globals,
                 int node) const {
        for (int child : children[static_cast<std::size_t>(node)]) {
            globals[static_cast<std::size_t>(child)] =
                globals[static_cast<std::size_t>(node)] *
                trsMatrix(locals[static_cast<std::size_t>(child)]);
            refresh(locals, globals, child);
        }
    }

    // Rotates a joint by a world-space delta and rewrites its local rotation so
    // the skeleton stays consistent. Requires orthonormal bone scales.
    void applyWorldDelta(std::vector<LocalTRS>& locals, std::vector<glm::mat4>& globals,
                         int node, const glm::quat& delta) const {
        if (node < 0) {
            return;
        }
        const glm::mat3 rot = glm::mat3_cast(glm::normalize(delta)) *
                              glm::mat3(globals[static_cast<std::size_t>(node)]);
        glm::mat4 m = globals[static_cast<std::size_t>(node)];
        m[0] = glm::vec4(rot[0], 0.0f);
        m[1] = glm::vec4(rot[1], 0.0f);
        m[2] = glm::vec4(rot[2], 0.0f);
        globals[static_cast<std::size_t>(node)] = m;

        const int p = parents[static_cast<std::size_t>(node)];
        const glm::mat3 parentRot =
            p >= 0 ? glm::mat3(globals[static_cast<std::size_t>(p)]) : glm::mat3(1.0f);
        const glm::mat3 localRot = glm::transpose(parentRot) * rot;
        locals[static_cast<std::size_t>(node)].rotation =
            glm::normalize(glm::quat_cast(localRot));
        refresh(locals, globals, node);
    }

    // Points the bone (node -> child) along `dir` in world space.
    void aim(std::vector<LocalTRS>& locals, std::vector<glm::mat4>& globals, int node,
             int child, const glm::vec3& dir) const {
        if (node < 0 || child < 0) {
            return;
        }
        const glm::vec3 from = glm::vec3(globals[static_cast<std::size_t>(child)][3]) -
                               glm::vec3(globals[static_cast<std::size_t>(node)][3]);
        applyWorldDelta(locals, globals, node, rotationBetween(from, dir));
    }

    static float chainLength(const std::vector<glm::mat4>& globals, const int* chain,
                             int count) {
        float total = 0.0f;
        for (int i = 0; i + 1 < count; ++i) {
            total += glm::length(glm::vec3(globals[static_cast<std::size_t>(chain[i + 1])][3]) -
                                 glm::vec3(globals[static_cast<std::size_t>(chain[i])][3]));
        }
        return total;
    }

    // 2-bone/3-bone CCD with a pole hint for the mid joint.
    void solveChain(std::vector<LocalTRS>& locals, std::vector<glm::mat4>& globals,
                    const int* chain, int count, glm::vec3 target, const glm::vec3& pole,
                    int iterations) const {
        if (count < 2) {
            return;
        }
        const glm::vec3 root = glm::vec3(globals[static_cast<std::size_t>(chain[0])][3]);
        const float reach = chainLength(globals, chain, count) * kWorldReach;
        glm::vec3 toTarget = target - root;
        const float distance = glm::length(toTarget);
        if (distance > reach && distance > 1.0e-5f) {
            target = root + toTarget * (reach / distance);
        }

        if (count >= 3) {
            // A straight chain has no bend plane to align: introduce one first,
            // bending the mid joint away from the pole so that CCD (which pulls
            // the effector back) folds the knee/elbow towards the pole.
            const glm::vec3 end =
                glm::vec3(globals[static_cast<std::size_t>(chain[count - 1])][3]);
            glm::vec3 axis = end - root;
            const float axisLen = glm::length(axis);
            if (axisLen > 1.0e-5f) {
                axis /= axisLen;
                const glm::vec3 mid =
                    glm::vec3(globals[static_cast<std::size_t>(chain[count / 2])][3]);
                glm::vec3 vMid = mid - root;
                vMid -= axis * glm::dot(vMid, axis);
                if (glm::length(vMid) < 0.02f) {
                    glm::vec3 bendAxis = glm::cross(axis, pole);
                    if (glm::length(bendAxis) > 1.0e-4f) {
                        applyWorldDelta(locals, globals, chain[count / 2],
                                        glm::angleAxis(-25.0f * kDeg,
                                                       glm::normalize(bendAxis)));
                    }
                }
            }
        }

        const auto alignPole = [&]() {
            if (count < 3) {
                return;
            }
            const glm::vec3 start =
                glm::vec3(globals[static_cast<std::size_t>(chain[0])][3]);
            const glm::vec3 end =
                glm::vec3(globals[static_cast<std::size_t>(chain[count - 1])][3]);
            glm::vec3 axis = end - start;
            const float axisLen = glm::length(axis);
            if (axisLen < 1.0e-5f) {
                return;
            }
            axis /= axisLen;
            const glm::vec3 mid =
                glm::vec3(globals[static_cast<std::size_t>(chain[count / 2])][3]);
            glm::vec3 vMid = mid - start;
            vMid -= axis * glm::dot(vMid, axis);
            glm::vec3 vPole = pole - axis * glm::dot(pole, axis);
            if (glm::length(vMid) < 1.0e-5f || glm::length(vPole) < 1.0e-5f) {
                return;
            }
            vMid = glm::normalize(vMid);
            vPole = glm::normalize(vPole);
            const float angle = std::atan2(glm::dot(glm::cross(vMid, vPole), axis),
                                           clampf(glm::dot(vMid, vPole), -1.0f, 1.0f));
            // Rotating about the root->effector axis keeps the effector in place.
            applyWorldDelta(locals, globals, chain[0], glm::angleAxis(angle, axis));
        };

        for (int it = 0; it < iterations; ++it) {
            for (int i = count - 2; i >= 0; --i) {
                const glm::vec3 origin =
                    glm::vec3(globals[static_cast<std::size_t>(chain[i])][3]);
                const glm::vec3 effector =
                    glm::vec3(globals[static_cast<std::size_t>(chain[count - 1])][3]);
                const glm::vec3 toEff = effector - origin;
                const glm::vec3 toTgt = target - origin;
                if (glm::dot(toEff, toEff) < 1.0e-10f || glm::dot(toTgt, toTgt) < 1.0e-10f) {
                    continue;
                }
                applyWorldDelta(locals, globals, chain[i], rotationBetween(toEff, toTgt));
            }
        }
        alignPole();
        // Two clean-up passes; the pole rotation above keeps the effector fixed.
        for (int it = 0; it < 2; ++it) {
            for (int i = count - 2; i >= 0; --i) {
                const glm::vec3 origin =
                    glm::vec3(globals[static_cast<std::size_t>(chain[i])][3]);
                const glm::vec3 effector =
                    glm::vec3(globals[static_cast<std::size_t>(chain[count - 1])][3]);
                const glm::vec3 toEff = effector - origin;
                const glm::vec3 toTgt = target - origin;
                if (glm::dot(toEff, toEff) < 1.0e-10f || glm::dot(toTgt, toTgt) < 1.0e-10f) {
                    continue;
                }
                applyWorldDelta(locals, globals, chain[i], rotationBetween(toEff, toTgt));
            }
        }
    }
};

// ---------------------------------------------------------------------------
// Per-instance state (anim.h has no members; see file header)
// ---------------------------------------------------------------------------

struct SeatedPose {
    float hipDrop = kSitHipDrop;
    float hipForward = 0.02f;
    float leanDeg = 4.5f;
    float twistDeg = 0.0f;
    float sideLeanDeg = 0.0f;
    float hipRollDeg = 0.0f;
    float headDownDeg = 0.0f;
    float lArmRaiseDeg = 0.0f;
    float rArmRaiseDeg = 0.0f;
    float lElbowDeg = 0.0f;
    float rElbowDeg = 0.0f;
    float headTiltDeg = 0.0f;
    // Dangling legs hang straight down past the screen edge: the skirt falls
    // naturally and the wide-knee squat never appears.
    // Knees drawn up together, feet forward on the screen edge: an
    // unmistakably seated silhouette (straight legs read as standing) without
    // the wide-knee squat.
    glm::vec3 lFoot{0.08f, 0.04f, 0.20f};
    glm::vec3 rFoot{-0.08f, 0.04f, 0.20f};
    // Hands rest on the knees, palms down.
    glm::vec3 lHand{0.10f, 0.52f, 0.31f};
    glm::vec3 rHand{-0.10f, 0.52f, 0.31f};
    glm::vec3 lHandAim{0.10f, -0.45f, 0.88f};
    glm::vec3 rHandAim{-0.10f, -0.45f, 0.88f};
};

enum class Gesture { Wave = 0, Happy = 1, Surprised = 2, Stretch = 3 };

struct AnimState {
    const Model* model = nullptr;
    Solver solver;
    Rig rig;
    int danceClip = -1;
    int walkClip = -1;
    int runClip = -1;
    int jumpClip = -1;

    std::vector<LocalTRS> blended;
    std::vector<LocalTRS> scratchPose;
    std::vector<glm::mat4> globals;
    std::vector<glm::mat4> scratchGlobals;
    std::vector<glm::mat4> skin;
    glm::mat4 modelMatrix{1.0f};
    glm::vec3 headWorldPos{0.0f};

    // layer weights
    float wSit = 1.0f, wType = 0.0f, wDance = 0.0f, wSing = 0.0f;
    float wSleep = 0.0f, wLoco = 0.0f, wJump = 0.0f, wGest = 0.0f;
    float groove = 0.0f;

    // clock / timers
    double now = 0.0;
    float worldHalfWidth = 0.7f;
    double lastActivity = 0.0;
    bool clockSeeded = false;
    double lastTyping = -1.0e6;
    double sleepAt = kSleepAfter;
    bool sleeping = false;
    double danceUntil = -1.0e6;
    double singUntil = -1.0e6;
    double nextAutoSing = 40.0;
    double jumpStart = -1.0e6;
    double locoUntil = -1.0e6;
    double locoDir = 1.0;
    bool locoRun = false;
    double gestStart = -1.0e6;
    double gestDur = 0.0;
    Gesture gestKind = Gesture::Wave;
    float gestScale = 1.0f;

    // locomotion / transform
    double modelX = 0.0;
    double modelXTarget = 0.0;
    double yaw = 0.0;
    float hopY = 0.0f;

    // animation phases
    float breathPhase = 0.0f;
    float swingPhase = 0.0f;
    float tapPhase = 0.0f;
    float dancePhase = 0.0f;
    float beatBounce = 0.0f;
    float armAccent = 0.0f;
    float typeEnergy = 0.0f;
    bool beatHigh = false;
    int beatIndex = 0;
    double fidgetStart = -1.0e6;
    double fidgetDur = 0.0f;
    float fidgetAmp = 0.0f;
    double nextFidget = 8.0;
    bool firstFidget = true;

    float lookYaw = 0.0f;
    float lookPitch = 0.0f;
    double nextGlance = 2.0;
    float glanceYaw = 0.0f;
    float glancePitch = 0.0f;
    float walkTime = 0.0f;
    float runTime = 0.0f;
    float danceTime = 0.0f;
    float singTime = 0.0f;

    std::mt19937 rng{0x9e3779b9u};
    std::string debug;
    std::string debugClip = "rest";
    float debugClipTime = 0.0f;
};

// ---------------------------------------------------------------------------
// Pose building
// ---------------------------------------------------------------------------

void stripHipsRootMotion(AnimState& s, std::vector<LocalTRS>& pose) {
    const int hips = s.rig.hips;
    if (hips < 0) {
        return;
    }
    const LocalTRS& rest = s.model->node(hips).rest;
    pose[static_cast<std::size_t>(hips)].translation.x = rest.translation.x;
    pose[static_cast<std::size_t>(hips)].translation.z = rest.translation.z;
}

void sampleStandingClip(AnimState& s, int clipIndex, float time, std::vector<LocalTRS>& out) {
    s.model->restPose(out);
    if (clipIndex >= 0) {
        s.model->sampleClip(clipIndex, time, out);
    }
    stripHipsRootMotion(s, out);
}

void buildSeated(AnimState& s, const SeatedPose& spec, std::vector<LocalTRS>& out) {
    const Rig& rig = s.rig;
    s.model->restPose(out);

    LocalTRS& hips = out[static_cast<std::size_t>(rig.hips)];
    hips.translation.y -= spec.hipDrop;
    hips.translation.z += spec.hipForward;

    s.solver.computeGlobals(out, s.scratchGlobals);

    if (std::abs(spec.hipRollDeg) > 0.001f) {
        s.solver.applyWorldDelta(
            out, s.scratchGlobals, rig.hips,
            glm::angleAxis(spec.hipRollDeg * kDeg, glm::vec3(0.0f, 0.0f, 1.0f)));
    }
    if (std::abs(spec.leanDeg) > 0.001f) {
        const glm::quat lean = glm::angleAxis(spec.leanDeg * kDeg, glm::vec3(1.0f, 0.0f, 0.0f));
        s.solver.applyWorldDelta(out, s.scratchGlobals, rig.spine, lean);
        s.solver.applyWorldDelta(out, s.scratchGlobals, rig.spine1,
                                 glm::angleAxis(spec.leanDeg * 0.45f * kDeg,
                                                glm::vec3(1.0f, 0.0f, 0.0f)));
    }
    if (std::abs(spec.twistDeg) > 0.001f) {
        s.solver.applyWorldDelta(out, s.scratchGlobals, rig.spine1,
                                 glm::angleAxis(spec.twistDeg * kDeg, glm::vec3(0.0f, 1.0f, 0.0f)));
    }
    if (std::abs(spec.sideLeanDeg) > 0.001f) {
        s.solver.applyWorldDelta(out, s.scratchGlobals, rig.spine1,
                                 glm::angleAxis(spec.sideLeanDeg * kDeg,
                                                glm::vec3(0.0f, 0.0f, 1.0f)));
    }
    if (std::abs(spec.headDownDeg) > 0.001f || std::abs(spec.headTiltDeg) > 0.001f) {
        s.solver.applyWorldDelta(
            out, s.scratchGlobals, rig.neck,
            glm::angleAxis(spec.headDownDeg * 0.4f * kDeg, glm::vec3(1.0f, 0.0f, 0.0f)));
        const glm::quat headDelta =
            glm::angleAxis(spec.headDownDeg * 0.6f * kDeg, glm::vec3(1.0f, 0.0f, 0.0f)) *
            glm::angleAxis(spec.headTiltDeg * kDeg, glm::vec3(0.0f, 0.0f, 1.0f)) *
            glm::angleAxis(-spec.twistDeg * 0.5f * kDeg, glm::vec3(0.0f, 1.0f, 0.0f));
        s.solver.applyWorldDelta(out, s.scratchGlobals, rig.head, headDelta);
    }

    // Keep the model's authored A-pose limbs. The skirt/apron is skinned to
    // the legs (a synthesized sit tears it), and the Mixamo hand chain has
    // accessory children (IK wrists flip the palms). Only the upper arms are
    // tucked slightly inward from the A-pose; everything else follows the rig.
    const int arms[2] = {rig.lArm, rig.rArm};
    for (int side = 0; side < 2; ++side) {
        const float inward = side == 0 ? -14.0f : 14.0f;
        s.solver.applyWorldDelta(
            out, s.scratchGlobals, arms[side],
            glm::angleAxis(inward * kDeg, glm::vec3(0.0f, 0.0f, 1.0f)));
    }
    // FK arm gestures for the alive idle: raise the upper arms sideways and
    // bend the elbows, so the hands stay in the authored palm orientation.
    const float sign = 1.0f;
    if (std::abs(spec.lArmRaiseDeg) > 0.01f) {
        s.solver.applyWorldDelta(
            out, s.scratchGlobals, rig.lArm,
            glm::angleAxis(sign * spec.lArmRaiseDeg * kDeg, glm::vec3(0.0f, 0.0f, 1.0f)));
    }
    if (std::abs(spec.rArmRaiseDeg) > 0.01f) {
        s.solver.applyWorldDelta(
            out, s.scratchGlobals, rig.rArm,
            glm::angleAxis(-sign * spec.rArmRaiseDeg * kDeg, glm::vec3(0.0f, 0.0f, 1.0f)));
    }
    if (std::abs(spec.lElbowDeg) > 0.01f) {
        s.solver.applyWorldDelta(
            out, s.scratchGlobals, rig.lForeArm,
            glm::angleAxis(sign * spec.lElbowDeg * kDeg, glm::vec3(0.0f, 0.0f, 1.0f)));
    }
    if (std::abs(spec.rElbowDeg) > 0.01f) {
        s.solver.applyWorldDelta(
            out, s.scratchGlobals, rig.rForeArm,
            glm::angleAxis(-sign * spec.rElbowDeg * kDeg, glm::vec3(0.0f, 0.0f, 1.0f)));
    }
}

void blendInto(std::vector<LocalTRS>& acc, const std::vector<LocalTRS>& add, float weight,
               float& total) {
    if (weight <= 1.0e-4f || acc.size() != add.size()) {
        return;
    }
    const float a = weight / (total + weight);
    for (std::size_t i = 0; i < acc.size(); ++i) {
        acc[i].translation = glm::mix(acc[i].translation, add[i].translation, a);
        acc[i].rotation = glm::slerp(acc[i].rotation, add[i].rotation, a);
        acc[i].scale = glm::mix(acc[i].scale, add[i].scale, a);
    }
    total += weight;
}

} // namespace

struct Animator::Impl {
    AnimState state;
    bool ready = false;
};

// ---------------------------------------------------------------------------
// Animator
// ---------------------------------------------------------------------------

Animator::Animator() : impl_(std::make_unique<Impl>()) {}
Animator::~Animator() = default;

bool Animator::init(const Model& model, std::string* error) {
    impl_ = std::make_unique<Impl>();
    AnimState& s = impl_->state;
    if (!s.solver.init(model) || !s.rig.init(model)) {
        if (error) {
            *error = "anim: model has no Mixamo skeleton";
        }
        return false;
    }
    s.model = &model;
    s.danceClip = model.findClip("All_Night_Dance");
    s.walkClip = model.findClip("Walking");
    s.runClip = model.findClip("Running");
    s.jumpClip = model.findClip("_360_Power_Spin_Jump");
    if (s.danceClip < 0 || s.walkClip < 0 || s.runClip < 0 || s.jumpClip < 0) {
        if (error) {
            *error = "anim: missing animation clips";
        }
        return false;
    }
    s.rig.lHandTip =
        s.solver.children[static_cast<std::size_t>(s.rig.lHand)].empty()
            ? -1
            : s.solver.children[static_cast<std::size_t>(s.rig.lHand)][0];
    s.rig.rHandTip =
        s.solver.children[static_cast<std::size_t>(s.rig.rHand)].empty()
            ? -1
            : s.solver.children[static_cast<std::size_t>(s.rig.rHand)][0];

    const std::size_t nodes = static_cast<std::size_t>(model.nodeCount());
    s.blended.resize(nodes);
    s.scratchPose.resize(nodes);
    s.globals.assign(nodes, glm::mat4(1.0f));
    s.scratchGlobals.assign(nodes, glm::mat4(1.0f));
    s.skin.assign(model.skinJoints().size(), glm::mat4(1.0f));

    // A valid seated pose exists before the first update().
    buildSeated(s, SeatedPose{}, s.blended);
    s.solver.computeGlobals(s.blended, s.globals);
    model.computeSkinMatrices(s.globals, s.skin);
    s.headWorldPos = glm::vec3(s.globals[static_cast<std::size_t>(s.rig.headTop)][3]);

    impl_->ready = true;
    return true;
}

void Animator::command(AnimCommand cmd, double nowSeconds) {
    AnimState* sp = (impl_->ready ? &impl_->state : nullptr);
    if (!sp) {
        return;
    }
    AnimState& s = *sp;
    const double t = nowSeconds > 0.0 ? nowSeconds : s.now;
    s.lastActivity = t;
    if (cmd != AnimCommand::Sleep) {
        s.sleeping = false;
    }

    switch (cmd) {
    case AnimCommand::Dance:
        s.danceUntil = t + kDanceDuration;
        s.nextAutoSing = std::max(s.nextAutoSing, t + 25.0);
        break;
    case AnimCommand::Sing:
        s.singUntil = t + kSingDuration;
        s.danceUntil = std::max(s.danceUntil, t + kSingDuration + 1.0);
        break;
    case AnimCommand::Sleep:
        s.sleeping = true;
        s.danceUntil = t;
        s.singUntil = t;
        s.locoUntil = t;
        s.gestStart = t;
        s.gestDur = 0.0;
        s.hopY = 0.0f;
        break;
    case AnimCommand::Wake:
        s.sleeping = false;
        s.nextFidget = t + 6.0;
        break;
    case AnimCommand::Jump:
        s.jumpStart = t;
        s.locoUntil = t;
        s.gestStart = t;
        s.gestDur = 0.0;
        break;
    case AnimCommand::Walk:
    case AnimCommand::Run: {
        const bool run = cmd == AnimCommand::Run;
        // Keep the whole silhouette inside the portrait window: the model is
        // 0.91 m wide, so margin by its real bounds (not a guessed 0.35).
        const double margin =
            std::max(0.30, static_cast<double>(s.model->boundsMax().x) + 0.02);
        const double half =
            std::max(0.15, static_cast<double>(s.worldHalfWidth) - margin);
        double dir = (s.modelX > 0.02) ? -1.0 : 1.0;
        if (run) {
            s.modelXTarget = dir > 0.0 ? half : -half;
        } else {
            s.modelXTarget = clampf(static_cast<float>(s.modelX + dir * 0.55), -half, half);
            if (std::abs(s.modelXTarget - s.modelX) < 0.08) {
                dir = -dir;
                s.modelXTarget = clampf(static_cast<float>(s.modelX + dir * 0.55), -half, half);
            }
        }
        s.locoDir = (s.modelXTarget >= s.modelX) ? 1.0 : -1.0;
        s.locoRun = run;
        const double speed = run ? 0.55 : 0.16;
        s.locoUntil = t + std::abs(s.modelXTarget - s.modelX) / speed + 0.15;
        s.jumpStart = t - static_cast<double>(kJumpDuration); // cancel any jump
        break;
    }
    case AnimCommand::Wave:
    case AnimCommand::Happy:
    case AnimCommand::Surprised:
        s.gestStart = t;
        s.gestDur = cmd == AnimCommand::Wave ? 1.6 : (cmd == AnimCommand::Happy ? 1.2 : 0.9);
        s.gestKind = cmd == AnimCommand::Wave
                         ? Gesture::Wave
                         : (cmd == AnimCommand::Happy ? Gesture::Happy : Gesture::Surprised);
        s.gestScale = 1.0f;
        break;
    }
}

void Animator::update(const AnimInputs& inputs) {
    AnimState* sp = (impl_->ready ? &impl_->state : nullptr);
    if (!sp) {
        return;
    }
    AnimState& s = *sp;
    if (inputs.paused) {
        return; // freeze time and keep the last pose
    }

    const float dt = clampf(inputs.dt, 0.0f, 0.1f);
    s.now = inputs.now > 0.0 ? inputs.now : s.now + static_cast<double>(dt);
    const double now = s.now;
    // The app feeds CLOCK_MONOTONIC (seconds since boot), while a fresh
    // AnimState uses small absolute defaults. Seed every wall-clock timer on
    // the first frame, otherwise the cat instantly sleeps, waves and sings.
    if (!s.clockSeeded) {
        s.clockSeeded = true;
        if (s.lastActivity == 0.0) {
            s.lastActivity = now;
        }
        s.nextFidget = now + 1.2 +
                       std::uniform_real_distribution<float>(0.0f, 0.8f)(s.rng);
        s.nextGlance = now + 0.5;
        s.nextAutoSing = now + 40.0;
    }
    s.worldHalfWidth = std::max(0.4f, inputs.worldHalfWidth);

    // ---- inputs, timers --------------------------------------------------
    if (inputs.typing) {
        s.lastTyping = now;
        s.lastActivity = now;
    }
    if (inputs.music) {
        s.lastActivity = now;
        s.danceUntil = std::max(s.danceUntil, now + 0.35);
    }
    const bool typingHold = inputs.typing || (now - s.lastTyping < 0.45);

    if (s.sleeping) {
        if (inputs.typing || inputs.music) {
            s.sleeping = false;
            s.lastActivity = now;
        }
    } else if (now - s.lastActivity > static_cast<double>(kSleepAfter)) {
        s.sleeping = true;
    }

    if (inputs.music && !typingHold && now >= s.nextAutoSing) {
        s.singUntil = now + kSingDuration;
        s.nextAutoSing = now + 50.0 + std::uniform_real_distribution<float>(0.0f, 40.0f)(s.rng);
    }

    const bool jumpActive = now < s.jumpStart + static_cast<double>(kJumpDuration);
    const bool locoActive = now < s.locoUntil;
    const bool gestActive = now < s.gestStart + s.gestDur;
    const bool danceActive = now < s.danceUntil;
    const bool singActive = now < s.singUntil;

    // ---- transform: hop, locomotion, facing ------------------------------
    if (jumpActive) {
        const float u = clampf(static_cast<float>((now - s.jumpStart) / kJumpDuration), 0.0f,
                               1.0f);
        s.hopY = 0.30f * std::sin(kPi * u);
    } else {
        s.hopY = 0.0f;
    }

    if (locoActive) {
        const double speed = s.locoRun ? 0.55 : 0.16;
        const double remain = s.modelXTarget - s.modelX;
        const double step = speed * static_cast<double>(dt);
        if (std::abs(remain) <= step) {
            s.modelX = s.modelXTarget;
            s.locoUntil = now; // arrived: stop the performance
        } else {
            s.modelX += remain > 0.0 ? step : -step;
        }
        s.modelX = clampf(static_cast<float>(s.modelX), -s.worldHalfWidth + 0.3f,
                          s.worldHalfWidth - 0.3f);
    }
    const double desiredYaw = (locoActive && now + dt < s.locoUntil) ? s.locoDir * (kPi * 0.5) : 0.0;
    {
        const double maxTurn = 5.0 * static_cast<double>(dt);
        const double dy = clampf(static_cast<float>(wrapPi(desiredYaw - s.yaw)),
                                 static_cast<float>(-maxTurn), static_cast<float>(maxTurn));
        s.yaw += dy;
    }

    // ---- layer targets ---------------------------------------------------
    const bool asleep = s.sleeping;
    const bool canShow = !asleep;
    const bool jumpNow = jumpActive;
    const bool locoNow = locoActive && !jumpNow;
    const bool singNow = canShow && singActive && !jumpNow && !locoNow;
    const bool typingLayer = canShow && typingHold && !jumpNow && !locoNow && !singNow;
    const bool danceNow = canShow && danceActive && !jumpNow && !locoNow && !singNow &&
                          !typingLayer;
    const bool gestNow = canShow && gestActive && !jumpNow && !locoNow && !singNow &&
                         !danceNow && !typingLayer;

    const float grooveTarget = 0.0f; // typing must stay calm, not groove
    s.groove = approachTau(s.groove, grooveTarget, 0.3f, 0.6f, dt);

    s.wType = approachTau(s.wType, typingLayer ? 1.0f : 0.0f, 0.20f, 0.50f, dt);
    s.wDance = approachTau(s.wDance, danceNow ? 1.0f : 0.0f, 0.40f, 0.60f, dt);
    s.wSing = approachTau(s.wSing, singNow ? 1.0f : 0.0f, 0.40f, 0.60f, dt);
    s.wSleep = approachTau(s.wSleep, asleep ? 1.0f : 0.0f, 1.20f, 0.35f, dt);
    s.wLoco = approachTau(s.wLoco, locoNow ? 1.0f : 0.0f, 0.20f, 0.40f, dt);
    s.wJump = approachTau(s.wJump, jumpNow ? 1.0f : 0.0f, 0.15f, 0.35f, dt);
    s.wGest = approachTau(s.wGest, gestNow ? 1.0f : 0.0f, 0.15f, 0.30f, dt);

    // While the user is typing, typing owns the body. Do not let the music
    // branch re-assert itself between keystrokes (that alternation is what
    // reads as shaking); hold the typing pose for the 3 s typing window.
    if (typingHold) {
        s.wType = 1.0f;
        s.wDance = 0.0f;
        s.wSing = 0.0f;
        s.groove = 0.0f;
        s.beatBounce = 0.0f;
        s.armAccent = 0.0f;
    }

    const float maxOther = std::max({s.wType, s.wDance, s.wSing, s.wSleep, s.wLoco, s.wJump,
                                     s.wGest});
    s.wSit = 1.0f - clampf(maxOther, 0.0f, 1.0f);

    const float eps = 2.0e-3f;
    if (s.wSit < eps) s.wSit = 0.0f;
    if (s.wType < eps) s.wType = 0.0f;
    if (s.wDance < eps) s.wDance = 0.0f;
    if (s.wSing < eps) s.wSing = 0.0f;
    if (s.wSleep < eps) s.wSleep = 0.0f;
    if (s.wLoco < eps) s.wLoco = 0.0f;
    if (s.wJump < eps) s.wJump = 0.0f;
    if (s.wGest < eps) s.wGest = 0.0f;

    // ---- phases ----------------------------------------------------------
    s.breathPhase += kTwoPi * (asleep ? 0.10f : 0.15f) * dt;
    if (s.breathPhase > kTwoPi) s.breathPhase = std::fmod(s.breathPhase, kTwoPi);
    s.swingPhase += kTwoPi * 0.30f * dt;
    if (s.swingPhase > kTwoPi) s.swingPhase = std::fmod(s.swingPhase, kTwoPi);
    if (typingHold) {
        const float hz = clampf(inputs.typingSpeed, 4.0f, 12.0f);
        s.tapPhase += kTwoPi * hz * dt;
        if (s.tapPhase > kTwoPi) s.tapPhase = std::fmod(s.tapPhase, kTwoPi);
    }
    {
        const float speedNorm = clampf(inputs.typingSpeed / 10.0f, 0.0f, 1.0f);
        s.typeEnergy = approachTau(s.typeEnergy, s.wType * speedNorm, 0.20f, 0.40f, dt);
    }
    s.dancePhase += kTwoPi * (inputs.bpm > 1.0f ? inputs.bpm / 60.0f : 2.0f) * dt;
    if (s.dancePhase > kTwoPi) s.dancePhase = std::fmod(s.dancePhase, kTwoPi);

    if (inputs.beatPulse > 0.55f && !s.beatHigh) {
        s.beatHigh = true;
        s.beatBounce = 1.0f;
        ++s.beatIndex;
        if (s.beatIndex % 8 == 0) s.armAccent = 1.0f;
    } else if (inputs.beatPulse < 0.25f) {
        s.beatHigh = false;
    }
    s.beatBounce *= std::exp(-7.0f * dt);
    s.armAccent *= std::exp(-4.0f * dt);

    // clip times
    if (s.wDance > 0.0f) {
        s.danceTime += dt * clampf(0.95f + 0.10f * inputs.level +
                                       0.05f * (inputs.bpm / 120.0f - 1.0f),
                                   0.85f, 1.15f);
        if (s.danceTime > s.model->clip(s.danceClip).duration) {
            s.danceTime = std::fmod(s.danceTime, s.model->clip(s.danceClip).duration);
        }
        s.debugClip = "dance";
        s.debugClipTime = s.danceTime;
    }
    if (s.wSing > 0.0f) {
        s.singTime += dt * 0.9f;
        if (s.singTime > s.model->clip(s.danceClip).duration) {
            s.singTime = std::fmod(s.singTime, s.model->clip(s.danceClip).duration);
        }
        s.debugClip = "sing";
        s.debugClipTime = s.singTime;
    }
    if (s.wLoco > 0.0f) {
        if (s.locoRun) {
            s.runTime += dt * 0.9f;
            if (s.runTime > s.model->clip(s.runClip).duration) {
                s.runTime = std::fmod(s.runTime, s.model->clip(s.runClip).duration);
            }
            s.debugClip = "run";
            s.debugClipTime = s.runTime;
        } else {
            s.walkTime += dt * 0.55f;
            if (s.walkTime > s.model->clip(s.walkClip).duration) {
                s.walkTime = std::fmod(s.walkTime, s.model->clip(s.walkClip).duration);
            }
            s.debugClip = "walk";
            s.debugClipTime = s.walkTime;
        }
    }
    if (s.wJump > 0.0f) {
        s.debugClip = "jump";
        s.debugClipTime = static_cast<float>(now - s.jumpStart);
    }

    // ---- idle fidgets ----------------------------------------------------
    if (now >= s.nextFidget && !asleep && !jumpNow && !locoNow && !danceNow && !singNow &&
        !typingHold) {
        s.fidgetStart = now;
        s.fidgetDur = 1.6;
        const unsigned pick = s.firstFidget ? 1u : s.rng() % 3u;
        s.firstFidget = false;
        s.fidgetAmp = pick == 2u ? 1.0f : 0.0f;
        if (pick < 2u) {
            s.gestStart = now;
            s.gestDur = pick == 0u ? 1.5 : 2.2;
            s.gestKind = pick == 0u ? Gesture::Wave : Gesture::Stretch;
            s.gestScale = pick == 0u ? 0.85f : 0.7f;
            s.fidgetAmp = 0.0f;
        }
        s.nextFidget = now + 4.0 + std::uniform_real_distribution<float>(0.0f, 6.0f)(s.rng);
    }
    if (!asleep && !jumpNow && !locoNow && !danceNow && !singNow && s.wType < 0.2f &&
        now >= s.nextGlance) {
        s.glanceYaw = std::uniform_real_distribution<float>(-26.0f, 26.0f)(s.rng);
        s.glancePitch = std::uniform_real_distribution<float>(-7.0f, 9.0f)(s.rng);
        s.nextGlance = now + 1.2 + std::uniform_real_distribution<float>(0.0f, 1.8f)(s.rng);
    }
    const double fidgetAge = now - s.fidgetStart;
    const float fidgetTilt =
        (fidgetAge >= 0.0 && fidgetAge < s.fidgetDur)
            ? s.fidgetAmp * std::sin(kPi * static_cast<float>(fidgetAge / s.fidgetDur))
            : 0.0f;

    // ---- pose composition ------------------------------------------------
    s.model->restPose(s.blended);
    float total = 0.0f;

    if (s.wSit > 0.0f) {
        SeatedPose p;
        const float shift = std::sin(s.swingPhase);
        p.headTiltDeg = 2.0f * std::sin(s.breathPhase * 0.5f);
        p.hipRollDeg = 2.6f * shift;
        p.sideLeanDeg = -1.3f * shift;
        p.twistDeg = 1.0f * std::sin(s.swingPhase * 0.71f);
        buildSeated(s, p, s.scratchPose);
        blendInto(s.blended, s.scratchPose, s.wSit, total);
    }
    if (s.wType > 0.0f) {
        SeatedPose p;
        const float tap = std::sin(s.tapPhase);
        // Listening/typing body language: lean in, head toward the keys,
        // torso bobbing with the keystroke rhythm. No broken wrist IK.
        p.leanDeg = 8.0f + 0.6f * tap;
        p.headDownDeg = 15.0f + 1.2f * tap;
        p.headTiltDeg = 1.2f * std::sin(s.swingPhase * 0.7f);
        p.hipRollDeg = 0.5f * std::sin(s.swingPhase);
        p.twistDeg = 1.0f * std::sin(s.swingPhase * 0.71f);
        buildSeated(s, p, s.scratchPose);
        blendInto(s.blended, s.scratchPose, s.wType, total);
    }
    if (s.wSleep > 0.0f) {
        SeatedPose p;
        p.hipDrop = 0.01f;
        p.leanDeg = 16.0f;
        p.headDownDeg = 27.0f;
        p.headTiltDeg = 6.0f;
        p.hipRollDeg = 0.7f * std::sin(s.swingPhase);
        buildSeated(s, p, s.scratchPose);
        blendInto(s.blended, s.scratchPose, s.wSleep, total);
    }
    if (s.wGest > 0.0f) {
        SeatedPose p;
        const float u = clampf(static_cast<float>((now - s.gestStart) / std::max(0.1, s.gestDur)),
                               0.0f, 1.0f);
        const float amp = s.gestScale * smooth01(u / 0.22f) * smooth01((1.0f - u) / 0.28f);
        if (s.gestKind == Gesture::Wave) {
            const float wave = std::sin(static_cast<float>(now) * 12.0f);
            p.lArmRaiseDeg = 44.0f * amp;
            p.lElbowDeg = (150.0f + 16.0f * wave) * amp;
            p.headTiltDeg = 7.0f * amp;
            p.sideLeanDeg = 3.0f * amp;
            p.hipRollDeg = 1.0f * amp;
        } else if (s.gestKind == Gesture::Happy) {
            p.lArmRaiseDeg = 32.0f * amp;
            p.rArmRaiseDeg = 32.0f * amp;
            p.lElbowDeg = 16.0f * amp;
            p.rElbowDeg = 16.0f * amp;
            p.headDownDeg = -5.0f * amp;
            p.hipRollDeg = 1.6f * amp;
        } else if (s.gestKind == Gesture::Stretch) {
            p.lArmRaiseDeg = 44.0f * amp;
            p.rArmRaiseDeg = 44.0f * amp;
            p.lElbowDeg = 8.0f * amp;
            p.rElbowDeg = 8.0f * amp;
            p.leanDeg = 4.5f - 8.0f * amp;
            p.headDownDeg = -6.0f * amp;
            p.hipRollDeg = 0.8f * amp;
        } else {
            p.leanDeg = 4.5f - 10.0f * amp;
            p.headDownDeg = -7.0f * amp;
            p.headTiltDeg = 8.0f * amp;
        }
        buildSeated(s, p, s.scratchPose);
        blendInto(s.blended, s.scratchPose, s.wGest, total);
    }
    if (s.wJump > 0.0f) {
        const float t = static_cast<float>(now - s.jumpStart);
        sampleStandingClip(s, s.jumpClip, t, s.scratchPose);
        blendInto(s.blended, s.scratchPose, s.wJump, total);
    }
    if (s.wLoco > 0.0f) {
        sampleStandingClip(s, s.locoRun ? s.runClip : s.walkClip,
                           s.locoRun ? s.runTime : s.walkTime, s.scratchPose);
        blendInto(s.blended, s.scratchPose, s.wLoco, total);
    }
    if (s.wDance > 0.0f) {
        sampleStandingClip(s, s.danceClip, s.danceTime, s.scratchPose);
        blendInto(s.blended, s.scratchPose, s.wDance, total);
    }
    if (s.wSing > 0.0f) {
        sampleStandingClip(s, s.danceClip, s.singTime, s.scratchPose);
        blendInto(s.blended, s.scratchPose, s.wSing, total);
    }
    if (total <= 1.0e-4f) {
        SeatedPose p;
        buildSeated(s, p, s.scratchPose);
        blendInto(s.blended, s.scratchPose, 1.0f, total);
    }

    // ---- post pass: bounce, breathing, look-at, accents -------------------
    const float beatB =
        s.beatBounce * (s.wDance + 0.7f * s.wSing + 0.5f * s.groove) *
        (1.0f - s.wType);
    const float typeBob = 0.0f;
    const float idleCalm =
        clampf(1.0f - (s.wDance + s.wSing + s.wLoco + s.wJump), 0.0f, 1.0f);
    const float idleBreathBob = 0.004f * std::sin(s.breathPhase) * idleCalm;
    s.blended[static_cast<std::size_t>(s.rig.hips)].translation.y +=
        0.014f * beatB + typeBob + idleBreathBob;
    for (LocalTRS& n : s.blended) {
        n.rotation = glm::normalize(n.rotation);
    }
    s.solver.computeGlobals(s.blended, s.globals);

    // breathing: chest rise, tiny shoulder motion
    {
        const float amp = (asleep ? 1.6f : 1.5f) * 0.9f * kDeg;
        const float b = std::sin(s.breathPhase);
        s.solver.applyWorldDelta(s.blended, s.globals, s.rig.spine1,
                                 glm::angleAxis(0.9f * amp * b, glm::vec3(1.0f, 0.0f, 0.0f)));
        s.solver.applyWorldDelta(s.blended, s.globals, s.rig.spine2,
                                 glm::angleAxis(0.6f * amp * b, glm::vec3(1.0f, 0.0f, 0.0f)));
    }

    // head look-at (clamped) plus typing's downward pitch and fidget tilt
    {
        const glm::vec2 ndc = inputs.pointerValid ? inputs.pointerNdc : glm::vec2(0.0f);
        const float lookScale = 1.0f - 0.55f * s.wLoco - 0.85f * s.wSleep;
        const float targetYaw =
            clampf(ndc.x * 34.0f + s.glanceYaw * 0.85f, -32.0f, 32.0f) * lookScale;
        const float idleNod = 0.9f * std::sin(s.breathPhase * 1.1f) * idleCalm;
        const float targetPitch =
            clampf(-ndc.y * 18.0f + s.glancePitch * 0.7f + idleNod, -18.0f, 18.0f) * lookScale;
        s.lookYaw = approachTau(s.lookYaw, targetYaw, 0.22f, 0.22f, dt);
        s.lookPitch = approachTau(s.lookPitch, targetPitch, 0.18f, 0.18f, dt);
        const float typingPitch = 15.0f * s.wType;
        const float yaw = s.lookYaw * kDeg;
        const float pitch = (s.lookPitch + typingPitch) * kDeg;
        const float tilt = fidgetTilt * 9.0f * kDeg * (1.0f - s.wSleep);
        if (std::abs(yaw) + std::abs(pitch) + std::abs(tilt) > 1.0e-4f) {
            s.solver.applyWorldDelta(
                s.blended, s.globals, s.rig.neck,
                glm::angleAxis(0.45f * yaw, glm::vec3(0.0f, 1.0f, 0.0f)) *
                    glm::angleAxis(0.45f * pitch, glm::vec3(1.0f, 0.0f, 0.0f)));
            s.solver.applyWorldDelta(
                s.blended, s.globals, s.rig.head,
                glm::angleAxis(0.60f * yaw, glm::vec3(0.0f, 1.0f, 0.0f)) *
                    glm::angleAxis(0.60f * pitch, glm::vec3(1.0f, 0.0f, 0.0f)) *
                    glm::angleAxis(tilt, glm::vec3(0.0f, 0.0f, 1.0f)));
        }
    }

    // dance accents
    if (s.wDance + s.wSing + s.groove > 0.01f) {
        const float dance = s.wDance + 0.7f * s.wSing;
        if (dance > 0.01f) {
            s.solver.applyWorldDelta(
                s.blended, s.globals, s.rig.head,
                glm::angleAxis(-0.10f * s.beatBounce * dance, glm::vec3(1.0f, 0.0f, 0.0f)));
            if (s.armAccent > 0.01f) {
                s.solver.applyWorldDelta(
                    s.blended, s.globals, s.rig.lArm,
                    glm::angleAxis(0.14f * s.armAccent * dance, glm::vec3(0.0f, 0.0f, 1.0f)));
                s.solver.applyWorldDelta(
                    s.blended, s.globals, s.rig.rArm,
                    glm::angleAxis(-0.14f * s.armAccent * dance, glm::vec3(0.0f, 0.0f, 1.0f)));
            }
        }
        if (s.groove > 0.01f) {
            const float sway = std::sin(s.dancePhase);
            s.solver.applyWorldDelta(
                s.blended, s.globals, s.rig.spine1,
                glm::angleAxis(0.06f * s.groove * sway, glm::vec3(0.0f, 0.0f, 1.0f)));
            s.solver.applyWorldDelta(
                s.blended, s.globals, s.rig.head,
                glm::angleAxis(0.05f * s.groove * sway, glm::vec3(0.0f, 0.0f, 1.0f)) *
                    glm::angleAxis(-0.05f * s.groove * s.beatBounce,
                                   glm::vec3(1.0f, 0.0f, 0.0f)));
        }
    }

    // Let the authored wrist keys drive the dance hands again now that the
    // hand skin is bound to LeftHand/RightHand (the old guard made the hand
    // stiff and clipped through the body when it came forward).
    s.solver.computeGlobals(s.blended, s.globals);

    // Small authored wrist follow-through during dance/sing: the clip's hand
    // keys are subtle and the fingers have no bones, so add a gentle wrist
    // flick to keep the hands from reading as rigid.
    {
        const float danceHands = s.wDance + s.wSing;
        if (danceHands > 0.01f) {
            const float flick = 4.0f * std::sin(static_cast<float>(now) * 4.0f) * danceHands;
            s.solver.applyWorldDelta(
                s.blended, s.globals, s.rig.lHand,
                glm::angleAxis(flick * kDeg, glm::vec3(0.0f, 0.0f, 1.0f)));
            s.solver.applyWorldDelta(
                s.blended, s.globals, s.rig.rHand,
                glm::angleAxis(-flick * kDeg, glm::vec3(0.0f, 0.0f, 1.0f)));
        }
    }

    // ---- idle life layer --------------------------------------------------
    const float idleArm =
        clampf(s.wSit + 0.55f * s.wType + 0.25f * s.wSleep, 0.0f, 1.0f) * idleCalm *
        (1.0f - s.wType);
    if (idleArm > 0.01f) {
        const float breathe = std::sin(s.breathPhase * 0.8f);
        const float sway = std::sin(s.swingPhase * 0.55f);
        for (int side = 0; side < 2; ++side) {
            const int arm = side == 0 ? s.rig.lArm : s.rig.rArm;
            const float sgn = side == 0 ? 1.0f : -1.0f;
            const float ax = (2.8f * breathe + 6.5f * fidgetTilt) * idleArm;
            const float az = 1.4f * sway * sgn * idleArm;
            s.solver.applyWorldDelta(
                s.blended, s.globals, arm,
                glm::angleAxis(ax * kDeg, glm::vec3(1.0f, 0.0f, 0.0f)) *
                    glm::angleAxis(az * kDeg, glm::vec3(0.0f, 0.0f, 1.0f)));
            if (fidgetTilt > 0.01f) {
                const int fore = side == 0 ? s.rig.lForeArm : s.rig.rForeArm;
                s.solver.applyWorldDelta(
                    s.blended, s.globals, fore,
                    glm::angleAxis(4.5f * fidgetTilt * idleArm * kDeg,
                                   glm::vec3(1.0f, 0.0f, 0.0f)));
            }
        }
        const float tap = 2.5f * std::sin(s.swingPhase * 1.7f) * idleArm;
        if (std::abs(tap) > 0.01f) {
            s.solver.applyWorldDelta(
                s.blended, s.globals, s.rig.lFoot,
                glm::angleAxis(tap * kDeg, glm::vec3(1.0f, 0.0f, 0.0f)));
            s.solver.applyWorldDelta(
                s.blended, s.globals, s.rig.rFoot,
                glm::angleAxis(-tap * kDeg, glm::vec3(1.0f, 0.0f, 0.0f)));
        }
    }

    // ---- outputs ---------------------------------------------------------
    s.model->computeSkinMatrices(s.globals, s.skin);
    s.modelMatrix = glm::translate(glm::mat4(1.0f),
                                   glm::vec3(static_cast<float>(s.modelX), s.hopY, 0.0f)) *
                    glm::rotate(glm::mat4(1.0f), static_cast<float>(s.yaw),
                                glm::vec3(0.0f, 1.0f, 0.0f));
    s.headWorldPos =
        glm::vec3(s.modelMatrix *
                  glm::vec4(glm::vec3(s.globals[static_cast<std::size_t>(s.rig.headTop)][3]),
                            1.0f));

    char buffer[320];
    std::snprintf(buffer, sizeof(buffer),
                  "mode weight sit=%.2f type=%.2f dance=%.2f sing=%.2f sleep=%.2f "
                  "loco=%.2f jump=%.2f gest=%.2f groove=%.2f root=%s %.2f x=%.2f yaw=%.0f",
                  s.wSit, s.wType, s.wDance, s.wSing, s.wSleep, s.wLoco, s.wJump, s.wGest,
                  s.groove, s.debugClip.c_str(), static_cast<double>(s.debugClipTime),
                  s.modelX, s.yaw * 180.0 / kPi);
    s.debug = buffer;
}

MascotMode Animator::mode() const {
    const AnimState* s = (impl_->ready ? &impl_->state : nullptr);
    if (!s) {
        return MascotMode::Sit;
    }
    if (s->wSleep >= 0.5f) return MascotMode::Sleep;
    if (s->wJump >= 0.5f) return MascotMode::Jump;
    if (s->wLoco >= 0.5f) return s->locoRun ? MascotMode::Run : MascotMode::Walk;
    if (s->wSing >= 0.5f) return MascotMode::Sing;
    if (s->wDance >= 0.5f) return MascotMode::Dance;
    if (s->wType >= 0.5f) return MascotMode::Typing;
    return MascotMode::Sit;
}

const std::vector<glm::mat4>& Animator::skinMatrices() const {
    static const std::vector<glm::mat4> empty;
    const AnimState* s = (impl_->ready ? &impl_->state : nullptr);
    return s ? s->skin : empty;
}

glm::mat4 Animator::modelMatrix() const {
    const AnimState* s = (impl_->ready ? &impl_->state : nullptr);
    return s ? s->modelMatrix : glm::mat4(1.0f);
}

glm::vec3 Animator::headWorld() const {
    const AnimState* s = (impl_->ready ? &impl_->state : nullptr);
    return s ? s->headWorldPos : glm::vec3(0.0f);
}

float Animator::modelX() const {
    const AnimState* s = (impl_->ready ? &impl_->state : nullptr);
    return s ? static_cast<float>(s->modelX) : 0.0f;
}

std::string Animator::debugState() const {
    const AnimState* s = (impl_->ready ? &impl_->state : nullptr);
    return s ? s->debug : std::string("uninitialised");
}

} // namespace cm
