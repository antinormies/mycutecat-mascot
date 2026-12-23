#pragma once
// glTF model + skeleton + animation clips. Contract: do not change signatures
// without updating .team/context.md.

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

namespace cm {

struct LocalTRS {
    glm::vec3 translation{0.0f};
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f}; // glm order: w,x,y,z
    glm::vec3 scale{1.0f};
};

struct Node {
    std::string name;
    int parent = -1;
    LocalTRS rest;
    glm::mat4 inverseBind{1.0f};
    bool isJoint = false;
};

struct SkinVertex {
    glm::vec3 position{0.0f};
    glm::vec3 normal{0.0f, 1.0f, 0.0f};
    glm::vec2 uv{0.0f};
    glm::uvec4 joints{0};
    glm::vec4 weights{1.0f, 0.0f, 0.0f, 0.0f};
};

struct Primitive {
    std::vector<SkinVertex> vertices;
    std::vector<std::uint32_t> indices;
    glm::vec3 boundsMin{0.0f};
    glm::vec3 boundsMax{0.0f};
};

enum class Interpolation { Linear, Step, CubicSpline };
enum class ChannelPath { Translation, Rotation, Scale };

struct ClipChannel {
    int node = -1;
    ChannelPath path = ChannelPath::Translation;
    Interpolation interp = Interpolation::Linear;
    std::vector<float> times;
    // Translation/Scale: xyz used. Rotation: xyzw quaternion (glTF order).
    std::vector<glm::vec4> values;
};

struct Clip {
    std::string name;
    float duration = 0.0f;
    std::vector<ClipChannel> channels;
    // Optional face track: morphTimes.size() rows of morphTargets().size() weights.
    std::vector<float> morphTimes;
    std::vector<float> morphValues;
};

// One contiguous index range drawn with one base-colour texture.
struct SubMesh {
    std::string name;
    std::uint32_t firstIndex = 0;
    std::uint32_t indexCount = 0;
    int texture = 0;      // index into baseColorTextures()
    bool morphed = false; // vertices move with the face weights
};

struct MorphDelta {
    std::uint32_t vertex = 0; // index into primitive().vertices
    glm::vec3 position{0.0f};
    glm::vec3 normal{0.0f};
};

struct MorphTarget {
    std::string name; // ARKit blendshape name, e.g. "jawOpen"
    std::vector<MorphDelta> deltas;
};

struct TextureData {
    int width = 0;
    int height = 0;
    int channels = 0;
    std::vector<std::uint8_t> pixels; // tightly packed, top row first
    bool valid() const { return width > 0 && height > 0 && !pixels.empty(); }
};

class Model {
public:
    Model();
    ~Model();
    Model(const Model&) = delete;
    Model& operator=(const Model&) = delete;

    // Loads a .glb. Returns false and fills *error on failure.
    bool load(const std::string& path, std::string* error);

    const std::string& sourcePath() const;

    int nodeCount() const;
    const Node& node(int index) const;
    int findNode(std::string_view name) const; // -1 if absent

    // Skin joints in skin order; node indices into node().
    const std::vector<int>& skinJoints() const;
    // Node that owns the skinned mesh primitive.
    int meshNode() const;

    int clipCount() const;
    const Clip& clip(int index) const;
    int findClip(std::string_view name) const; // exact, else case-insensitive substring; -1

    // All parts merged into one vertex/index buffer; subMeshes() splits it.
    const Primitive& primitive() const;
    const std::vector<SubMesh>& subMeshes() const;
    const std::vector<TextureData>& baseColorTextures() const;

    // Face blendshapes. All deltas lie in [morphFirstVertex, +morphVertexCount).
    const std::vector<MorphTarget>& morphTargets() const;
    int findMorph(std::string_view name) const; // -1 if absent
    std::uint32_t morphFirstVertex() const;
    std::uint32_t morphVertexCount() const;
    // Frees CPU-side texture pixels after the renderer uploaded GPU copies.
    void releaseTextureData();

    glm::vec3 boundsMin() const;
    glm::vec3 boundsMax() const;

    // Resizes locals to nodeCount() and fills the rest pose.
    void restPose(std::vector<LocalTRS>& locals) const;

    // Samples clip at time (seconds). Loops time into [0,duration). Writes only
    // nodes that have channels; call restPose() first. locals must be sized.
    void sampleClip(int clipIndex, float timeSeconds, std::vector<LocalTRS>& locals) const;

    // Samples the clip's face weights (0 for every target when it has none).
    void sampleClipMorphs(int clipIndex, float timeSeconds, std::vector<float>& weights) const;

    // Computes global node matrices (locals.size() entries), parents before children.
    void computeGlobals(const std::vector<LocalTRS>& locals,
                        std::vector<glm::mat4>& globals) const;

    // out[i] corresponds to skinJoints()[i]:
    //   inverse(meshNodeGlobal) * jointGlobal * inverseBind.
    void computeSkinMatrices(const std::vector<glm::mat4>& globals,
                             std::vector<glm::mat4>& out) const;

    std::string stats() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace cm
