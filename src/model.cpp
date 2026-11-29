// glTF model, skeleton and animation clip loading (cgltf) plus the CPU-side
// pose/skinning math. No OpenGL calls live in this translation unit.
#include "model.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <sstream>
#include <string>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/type_ptr.hpp>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-variable"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#define CGLTF_IMPLEMENTATION
#include "cgltf.h"
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"
#pragma GCC diagnostic pop

namespace cm {
namespace {

struct CgltfOwner {
    cgltf_data* data = nullptr;
    ~CgltfOwner() {
        if (data) {
            cgltf_free(data);
        }
    }
};

std::string safeName(const char* name) {
    return name ? std::string(name) : std::string();
}

float length3(const glm::vec3& v) {
    return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
}

// glTF stores column-major matrices, which is exactly glm's layout.
LocalTRS matrixToTRS(const cgltf_float m[16]) {
    glm::mat4 mat(1.0f);
    std::memcpy(glm::value_ptr(mat), m, sizeof(float) * 16);

    LocalTRS out;
    out.translation = glm::vec3(mat[3][0], mat[3][1], mat[3][2]);

    glm::vec3 c0(mat[0][0], mat[0][1], mat[0][2]);
    glm::vec3 c1(mat[1][0], mat[1][1], mat[1][2]);
    glm::vec3 c2(mat[2][0], mat[2][1], mat[2][2]);
    out.scale = glm::vec3(length3(c0), length3(c1), length3(c2));

    if (out.scale.x > 1e-8f) {
        c0 /= out.scale.x;
    } else {
        c0 = glm::vec3(1.0f, 0.0f, 0.0f);
        out.scale.x = 1.0f;
    }
    if (out.scale.y > 1e-8f) {
        c1 /= out.scale.y;
    } else {
        c1 = glm::vec3(0.0f, 1.0f, 0.0f);
        out.scale.y = 1.0f;
    }
    if (out.scale.z > 1e-8f) {
        c2 /= out.scale.z;
    } else {
        c2 = glm::vec3(0.0f, 0.0f, 1.0f);
        out.scale.z = 1.0f;
    }

    const glm::mat3 rot(c0, c1, c2);
    out.rotation = glm::normalize(glm::quat_cast(rot));
    return out;
}

void fillSolid(TextureData& tex, std::uint8_t r, std::uint8_t g, std::uint8_t b,
               std::uint8_t a) {
    tex.width = 1;
    tex.height = 1;
    tex.channels = 4;
    tex.pixels.assign({r, g, b, a});
}

bool decodeTextureView(const cgltf_texture_view& view, TextureData& out) {
    if (!view.texture || !view.texture->image) {
        return false;
    }
    const cgltf_image* image = view.texture->image;
    if (!image->buffer_view) {
        // The asset embeds PNGs in buffer views; external URIs are not used.
        return false;
    }
    const auto* bytes = static_cast<const unsigned char*>(
        cgltf_buffer_view_data(image->buffer_view));
    if (!bytes || image->buffer_view->size == 0) {
        return false;
    }

    int width = 0;
    int height = 0;
    int channels = 0;
    const int size = static_cast<int>(image->buffer_view->size);
    stbi_uc* decoded = stbi_load_from_memory(bytes, size, &width, &height, &channels, 4);
    if (!decoded || width <= 0 || height <= 0) {
        if (decoded) {
            stbi_image_free(decoded);
        }
        return false;
    }

    out.width = width;
    out.height = height;
    out.channels = 4;
    out.pixels.assign(decoded, decoded + static_cast<std::size_t>(width) *
                                              static_cast<std::size_t>(height) * 4u);
    stbi_image_free(decoded);
    return true;
}

bool sameNameNoCase(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        const auto ca = static_cast<unsigned char>(a[i]);
        const auto cb = static_cast<unsigned char>(b[i]);
        if (std::tolower(ca) != std::tolower(cb)) {
            return false;
        }
    }
    return true;
}

bool containsNoCase(std::string_view haystack, std::string_view needle) {
    if (needle.empty()) {
        return true;
    }
    if (needle.size() > haystack.size()) {
        return false;
    }
    for (std::size_t i = 0; i + needle.size() <= haystack.size(); ++i) {
        if (sameNameNoCase(haystack.substr(i, needle.size()), needle)) {
            return true;
        }
    }
    return false;
}

ChannelPath toPath(cgltf_animation_path_type type, bool* valid) {
    switch (type) {
    case cgltf_animation_path_type_translation:
        *valid = true;
        return ChannelPath::Translation;
    case cgltf_animation_path_type_rotation:
        *valid = true;
        return ChannelPath::Rotation;
    case cgltf_animation_path_type_scale:
        *valid = true;
        return ChannelPath::Scale;
    default:
        *valid = false;
        return ChannelPath::Translation;
    }
}

Interpolation toInterp(cgltf_interpolation_type type) {
    switch (type) {
    case cgltf_interpolation_type_step:
        return Interpolation::Step;
    case cgltf_interpolation_type_cubic_spline:
        return Interpolation::CubicSpline;
    case cgltf_interpolation_type_linear:
    default:
        return Interpolation::Linear;
    }
}

} // namespace

struct Model::Impl {
    std::string sourcePath;
    std::vector<Node> nodes;
    std::vector<int> skinJoints;
    std::vector<int> drawOrder; // parents before children
    int meshNode = -1;
    std::vector<Clip> clips;
    Primitive primitive;
    TextureData baseColor;
    TextureData normal;
    TextureData metallicRoughness;
    glm::vec3 boundsMin{0.0f};
    glm::vec3 boundsMax{0.0f};
};

Model::Model() : impl_(std::make_unique<Impl>()) {}
Model::~Model() = default;

namespace {

// Fills the node array, parent links and a parents-before-children draw order.
void buildNodes(const cgltf_data* data, std::vector<Node>& nodes,
                std::vector<int>& drawOrder) {
    const std::size_t count = data->nodes_count;
    nodes.assign(count, Node{});

    for (std::size_t i = 0; i < count; ++i) {
        const cgltf_node& src = data->nodes[i];
        Node& dst = nodes[i];
        dst.name = safeName(src.name);
        dst.parent = -1;
        if (src.has_matrix) {
            dst.rest = matrixToTRS(src.matrix);
        } else {
            if (src.has_translation) {
                dst.rest.translation =
                    glm::vec3(src.translation[0], src.translation[1], src.translation[2]);
            }
            if (src.has_rotation) {
                // glTF is xyzw, glm::quat is wxyz.
                dst.rest.rotation = glm::quat(src.rotation[3], src.rotation[0],
                                              src.rotation[1], src.rotation[2]);
                dst.rest.rotation = glm::normalize(dst.rest.rotation);
            }
            if (src.has_scale) {
                dst.rest.scale = glm::vec3(src.scale[0], src.scale[1], src.scale[2]);
            }
        }
    }

    // Parent links come from the child lists, never from node ordering.
    for (std::size_t i = 0; i < count; ++i) {
        const cgltf_node& src = data->nodes[i];
        for (cgltf_size c = 0; c < src.children_count; ++c) {
            const cgltf_node* child = src.children[c];
            if (!child) {
                continue;
            }
            const auto childIdx =
                static_cast<std::size_t>(child - data->nodes); // pointer arithmetic on array
            if (childIdx < count) {
                nodes[childIdx].parent = static_cast<int>(i);
            }
        }
    }

    // Depth of every node (cycle-safe) then stable sort by depth.
    const int n = static_cast<int>(count);
    std::vector<int> depth(static_cast<std::size_t>(n), -1);
    for (int i = 0; i < n; ++i) {
        if (depth[static_cast<std::size_t>(i)] >= 0) {
            continue;
        }
        std::vector<int> chain;
        int current = i;
        int guard = 0;
        while (current >= 0 && depth[static_cast<std::size_t>(current)] < 0 &&
               guard <= n) {
            chain.push_back(current);
            current = nodes[static_cast<std::size_t>(current)].parent;
            ++guard;
        }
        int base = (current >= 0) ? depth[static_cast<std::size_t>(current)] : -1;
        for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
            base += 1;
            depth[static_cast<std::size_t>(*it)] = base;
        }
    }

    drawOrder.resize(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        drawOrder[static_cast<std::size_t>(i)] = i;
    }
    std::stable_sort(drawOrder.begin(), drawOrder.end(),
                     [&depth](int a, int b) {
                         return depth[static_cast<std::size_t>(a)] <
                                depth[static_cast<std::size_t>(b)];
                     });
}

} // namespace

bool Model::load(const std::string& path, std::string* error) {
    auto fail = [error](const std::string& message) {
        if (error) {
            *error = message;
        }
        return false;
    };

    Impl fresh;
    fresh.sourcePath = path;

    cgltf_options options{};
    CgltfOwner owner;
    cgltf_result result = cgltf_parse_file(&options, path.c_str(), &owner.data);
    if (result != cgltf_result_success || !owner.data) {
        return fail("cgltf_parse_file('" + path + "') failed: result " +
                    std::to_string(static_cast<int>(result)));
    }
    result = cgltf_load_buffers(&options, owner.data, path.c_str());
    if (result != cgltf_result_success) {
        return fail("cgltf_load_buffers failed: result " +
                    std::to_string(static_cast<int>(result)));
    }
    const cgltf_data* data = owner.data;

    if (data->nodes_count == 0 || data->meshes_count == 0) {
        return fail("glTF has no nodes or no mesh");
    }

    buildNodes(data, fresh.nodes, fresh.drawOrder);

    // The hand accessory bones (wrist cuffs/ribbons) were exported as children
    // of the hands, but their clips never animate them, so every wrist roll
    // swings/stretches the cuff. Move them under the forearms while preserving
    // their bind-world transform; the sleeve follows the arm, not the wrist.
    {
        auto trs = [](const LocalTRS& t) {
            glm::mat4 m = glm::translate(glm::mat4(1.0f), t.translation);
            m *= glm::mat4_cast(t.rotation);
            return glm::scale(m, t.scale);
        };
        std::vector<glm::mat4> restGlobals(fresh.nodes.size(), glm::mat4(1.0f));
        for (const int idx : fresh.drawOrder) {
            const Node& n = fresh.nodes[static_cast<std::size_t>(idx)];
            const glm::mat4 local = trs(n.rest);
            restGlobals[static_cast<std::size_t>(idx)] =
                n.parent >= 0 ? restGlobals[static_cast<std::size_t>(n.parent)] * local : local;
        }
        auto indexOf = [&fresh](const char* name) {
            for (std::size_t i = 0; i < fresh.nodes.size(); ++i) {
                if (fresh.nodes[i].name == name) return static_cast<int>(i);
            }
            return -1;
        };
        const std::pair<const char*, const char*> moves[] = {
            {"Bone_029", "mixamorig:LeftForeArm"},
            {"Bone_030", "mixamorig:RightForeArm"},
        };
        for (const auto& [boneName, parentName] : moves) {
            const int bone = indexOf(boneName);
            const int parent = indexOf(parentName);
            if (bone < 0 || parent < 0) continue;
            const glm::mat4 local =
                glm::inverse(restGlobals[static_cast<std::size_t>(parent)]) *
                restGlobals[static_cast<std::size_t>(bone)];
            glm::mat3 basis(local);
            glm::vec3 scale(glm::length(basis[0]), glm::length(basis[1]),
                            glm::length(basis[2]));
            if (scale.x > 1.0e-6f) basis[0] /= scale.x;
            if (scale.y > 1.0e-6f) basis[1] /= scale.y;
            if (scale.z > 1.0e-6f) basis[2] /= scale.z;
            LocalTRS rest;
            rest.translation = glm::vec3(local[3]);
            rest.rotation = glm::normalize(glm::quat_cast(basis));
            rest.scale = scale;
            Node& node = fresh.nodes[static_cast<std::size_t>(bone)];
            node.parent = parent;
            node.rest = rest;
        }
    }

    // Locate the skinned mesh node and its skin.
    const cgltf_mesh* mesh = nullptr;
    for (std::size_t i = 0; i < data->nodes_count; ++i) {
        const cgltf_node& node = data->nodes[i];
        if (node.mesh) {
            mesh = node.mesh;
            fresh.meshNode = static_cast<int>(i);
            break;
        }
    }
    if (!mesh) {
        return fail("no node references a mesh");
    }

    const cgltf_skin* skin = nullptr;
    for (std::size_t i = 0; i < data->nodes_count; ++i) {
        if (data->nodes[i].mesh == mesh && data->nodes[i].skin) {
            skin = data->nodes[i].skin;
            break;
        }
    }
    if (!skin && data->skins_count > 0) {
        skin = &data->skins[0];
    }
    if (!skin) {
        return fail("mesh node has no skin");
    }

    fresh.skinJoints.clear();
    fresh.skinJoints.reserve(skin->joints_count);
    for (cgltf_size j = 0; j < skin->joints_count; ++j) {
        const cgltf_node* joint = skin->joints[j];
        if (!joint) {
            return fail("skin contains a null joint");
        }
        const int idx = static_cast<int>(joint - data->nodes);
        fresh.skinJoints.push_back(idx);
        if (idx >= 0 && idx < static_cast<int>(fresh.nodes.size())) {
            fresh.nodes[static_cast<std::size_t>(idx)].isJoint = true;
        }
    }
    if (fresh.skinJoints.empty()) {
        return fail("skin has no joints");
    }
    if (fresh.skinJoints.size() > 64) {
        return fail("skin has more than 64 joints; renderer supports 64");
    }

    // Inverse bind matrices, column-major on disk -> column-major glm.
    if (skin->inverse_bind_matrices) {
        for (cgltf_size j = 0; j < skin->joints_count; ++j) {
            cgltf_float values[16] = {0.0f};
            if (!cgltf_accessor_read_float(skin->inverse_bind_matrices, j, values, 16)) {
                return fail("failed to read inverse bind matrix " + std::to_string(j));
            }
            const int nodeIdx = fresh.skinJoints[static_cast<std::size_t>(j)];
            glm::mat4 ibm(1.0f);
            std::memcpy(glm::value_ptr(ibm), values, sizeof(float) * 16);
            fresh.nodes[static_cast<std::size_t>(nodeIdx)].inverseBind = ibm;
        }
    }

    // Single primitive.
    if (mesh->primitives_count < 1) {
        return fail("mesh has no primitives");
    }
    const cgltf_primitive& prim = mesh->primitives[0];
    if (prim.type != cgltf_primitive_type_triangles) {
        return fail("mesh primitive is not GL_TRIANGLES");
    }

    const cgltf_accessor* aPos =
        cgltf_find_accessor(&prim, cgltf_attribute_type_position, 0);
    const cgltf_accessor* aNormal =
        cgltf_find_accessor(&prim, cgltf_attribute_type_normal, 0);
    const cgltf_accessor* aUv =
        cgltf_find_accessor(&prim, cgltf_attribute_type_texcoord, 0);
    const cgltf_accessor* aJoints =
        cgltf_find_accessor(&prim, cgltf_attribute_type_joints, 0);
    const cgltf_accessor* aWeights =
        cgltf_find_accessor(&prim, cgltf_attribute_type_weights, 0);
    if (!aPos) {
        return fail("primitive has no POSITION attribute");
    }
    if (!aJoints || !aWeights) {
        return fail("primitive has no JOINTS_0/WEIGHTS_0; skinning requires them");
    }

    const std::size_t vertexCount = static_cast<std::size_t>(aPos->count);
    fresh.primitive.vertices.assign(vertexCount, SkinVertex{});
    const std::size_t jointCount = fresh.skinJoints.size();

    glm::vec3 computedMin(0.0f);
    glm::vec3 computedMax(0.0f);
    bool haveComputed = false;

    for (std::size_t i = 0; i < vertexCount; ++i) {
        SkinVertex& v = fresh.primitive.vertices[i];

        cgltf_float tmp[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        if (!cgltf_accessor_read_float(aPos, i, tmp, 3)) {
            return fail("failed to read POSITION at vertex " + std::to_string(i));
        }
        v.position = glm::vec3(tmp[0], tmp[1], tmp[2]);

        if (aNormal && cgltf_accessor_read_float(aNormal, i, tmp, 3)) {
            const glm::vec3 n(tmp[0], tmp[1], tmp[2]);
            v.normal = (glm::length(n) > 1e-8f) ? glm::normalize(n)
                                                : glm::vec3(0.0f, 1.0f, 0.0f);
        } else {
            v.normal = glm::vec3(0.0f, 1.0f, 0.0f);
        }

        if (aUv && cgltf_accessor_read_float(aUv, i, tmp, 2)) {
            v.uv = glm::vec2(tmp[0], tmp[1]);
        } else {
            v.uv = glm::vec2(0.0f);
        }

        cgltf_uint jointIdx[4] = {0u, 0u, 0u, 0u};
        if (!cgltf_accessor_read_uint(aJoints, i, jointIdx, 4)) {
            jointIdx[0] = jointIdx[1] = jointIdx[2] = jointIdx[3] = 0u;
        }

        cgltf_float weights[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        if (!cgltf_accessor_read_float(aWeights, i, weights, 4)) {
            weights[0] = 1.0f;
            weights[1] = weights[2] = weights[3] = 0.0f;
        }

        float sum = weights[0] + weights[1] + weights[2] + weights[3];
        if (sum < 1e-6f || !std::isfinite(sum)) {
            jointIdx[0] = jointIdx[1] = jointIdx[2] = jointIdx[3] = 0u;
            weights[0] = 1.0f;
            weights[1] = weights[2] = weights[3] = 0.0f;
            sum = 1.0f;
        }

        for (int k = 0; k < 4; ++k) {
            if (jointIdx[k] >= jointCount) {
                weights[k] = 0.0f;
            }
        }
        // Drop weights that lost their joint and renormalize.
        sum = weights[0] + weights[1] + weights[2] + weights[3];
        if (sum < 1e-6f) {
            jointIdx[0] = 0u;
            weights[0] = 1.0f;
            weights[1] = weights[2] = weights[3] = 0.0f;
            sum = 1.0f;
        }

        v.joints = glm::uvec4(jointIdx[0], jointIdx[1], jointIdx[2], jointIdx[3]);
        v.weights = glm::vec4(weights[0] / sum, weights[1] / sum, weights[2] / sum,
                              weights[3] / sum);

        if (!haveComputed) {
            computedMin = v.position;
            computedMax = v.position;
            haveComputed = true;
        } else {
            computedMin = glm::min(computedMin, v.position);
            computedMax = glm::max(computedMax, v.position);
        }
    }

    // Indices (u16/u32 via cgltf) or a generated triangle list.
    if (prim.indices) {
        const std::size_t indexCount = static_cast<std::size_t>(prim.indices->count);
        fresh.primitive.indices.resize(indexCount);
        for (std::size_t i = 0; i < indexCount; ++i) {
            fresh.primitive.indices[i] =
                static_cast<std::uint32_t>(cgltf_accessor_read_index(prim.indices, i));
        }
    } else {
        fresh.primitive.indices.resize(vertexCount);
        for (std::size_t i = 0; i < vertexCount; ++i) {
            fresh.primitive.indices[i] = static_cast<std::uint32_t>(i);
        }
    }

    if (aPos->has_min && aPos->has_max) {
        fresh.boundsMin = glm::vec3(aPos->min[0], aPos->min[1], aPos->min[2]);
        fresh.boundsMax = glm::vec3(aPos->max[0], aPos->max[1], aPos->max[2]);
    } else if (haveComputed) {
        fresh.boundsMin = computedMin;
        fresh.boundsMax = computedMax;
    }
    fresh.primitive.boundsMin = fresh.boundsMin;
    fresh.primitive.boundsMax = fresh.boundsMax;
    fresh.boundsMin = fresh.primitive.boundsMin;
    fresh.boundsMax = fresh.primitive.boundsMax;

    // Hand skin repair: the wrist accessory bones (Bone_024/025 on the left,
    // Bone_019/020 on the right) carry most of the hand's skin weights even
    // though the clips never animate them. That made the hand follow the sleeve
    // instead of its own wrist bone (the "left hand" dance error). Transfer the
    // accessory weights on vertices inside the hand to the hand bone; at the
    // bind pose every joint matrix is identity, so the rest shape is unchanged.
    {
        auto trs = [](const LocalTRS& t) {
            glm::mat4 m = glm::translate(glm::mat4(1.0f), t.translation);
            m *= glm::mat4_cast(t.rotation);
            return glm::scale(m, t.scale);
        };
        std::vector<glm::mat4> restGlobals(fresh.nodes.size(), glm::mat4(1.0f));
        for (const int idx : fresh.drawOrder) {
            const Node& n = fresh.nodes[static_cast<std::size_t>(idx)];
            const glm::mat4 local = trs(n.rest);
            restGlobals[static_cast<std::size_t>(idx)] =
                n.parent >= 0 ? restGlobals[static_cast<std::size_t>(n.parent)] * local : local;
        }
        auto nodeOf = [&fresh](const char* name) {
            for (std::size_t i = 0; i < fresh.nodes.size(); ++i) {
                if (fresh.nodes[i].name == name) return static_cast<int>(i);
            }
            return -1;
        };
        auto skinOf = [&fresh, &nodeOf](const char* name) {
            const int node = nodeOf(name);
            if (node < 0) return -1;
            for (std::size_t j = 0; j < fresh.skinJoints.size(); ++j) {
                if (fresh.skinJoints[j] == node) return static_cast<int>(j);
            }
            return -1;
        };
        const int lHand = skinOf("mixamorig:LeftHand");
        const int rHand = skinOf("mixamorig:RightHand");
        const int lAccA = skinOf("Bone_024");
        const int lAccB = skinOf("Bone_025");
        const int rAccA = skinOf("Bone_019");
        const int rAccB = skinOf("Bone_020");
        const int lNode = nodeOf("mixamorig:LeftHand");
        const int rNode = nodeOf("mixamorig:RightHand");
        const int meshNode = fresh.meshNode;
        if (lHand >= 0 && rHand >= 0 && lNode >= 0 && rNode >= 0 &&
            meshNode >= 0 && meshNode < static_cast<int>(fresh.nodes.size())) {
            const glm::mat4 invMesh =
                glm::inverse(restGlobals[static_cast<std::size_t>(meshNode)]);
            const glm::vec3 lPos = glm::vec3(
                invMesh * restGlobals[static_cast<std::size_t>(lNode)] *
                glm::vec4(0.0f, 0.0f, 0.0f, 1.0f));
            const glm::vec3 rPos = glm::vec3(
                invMesh * restGlobals[static_cast<std::size_t>(rNode)] *
                glm::vec4(0.0f, 0.0f, 0.0f, 1.0f));
            auto fix = [](SkinVertex& v, const glm::vec3& hand, int handJoint, int a1,
                          int a2) {
                if (glm::distance(v.position, hand) > 0.18f) return;
                bool touched = false;
                for (int k = 0; k < 4; ++k) {
                    const int j = static_cast<int>(v.joints[k]);
                    if (j == a1 || j == a2) {
                        v.joints[k] = static_cast<unsigned>(handJoint);
                        touched = true;
                    }
                }
                if (!touched) return;
                int first = -1;
                for (int k = 0; k < 4; ++k) {
                    if (static_cast<int>(v.joints[k]) == handJoint) {
                        if (first < 0) {
                            first = k;
                        } else {
                            v.weights[first] += v.weights[k];
                            v.weights[k] = 0.0f;
                        }
                    }
                }
                const float sum =
                    v.weights.x + v.weights.y + v.weights.z + v.weights.w;
                if (sum > 1.0e-6f) {
                    v.weights /= sum;
                } else {
                    v.joints = glm::uvec4(static_cast<unsigned>(handJoint), 0u, 0u, 0u);
                    v.weights = glm::vec4(1.0f, 0.0f, 0.0f, 0.0f);
                }
            };
            for (SkinVertex& v : fresh.primitive.vertices) {
                fix(v, lPos, lHand, lAccA, lAccB);
                fix(v, rPos, rHand, rAccA, rAccB);
            }
        }
    }

    // Textures: base color, normal, metallic-roughness. Fall back to 1x1 values.
    fillSolid(fresh.baseColor, 255, 255, 255, 255);
    fillSolid(fresh.normal, 128, 128, 255, 255);
    fillSolid(fresh.metallicRoughness, 255, 255, 255, 255);
    if (prim.material) {
        const cgltf_material& material = *prim.material;
        TextureData decoded;
        if (decodeTextureView(material.pbr_metallic_roughness.base_color_texture,
                              decoded)) {
            fresh.baseColor = std::move(decoded);
        }
        decoded = TextureData{};
        if (decodeTextureView(material.normal_texture, decoded)) {
            fresh.normal = std::move(decoded);
        }
        decoded = TextureData{};
        if (decodeTextureView(material.pbr_metallic_roughness.metallic_roughness_texture,
                              decoded)) {
            fresh.metallicRoughness = std::move(decoded);
        }
    }

    // Animation clips.
    fresh.clips.clear();
    fresh.clips.reserve(data->animations_count);
    for (cgltf_size ai = 0; ai < data->animations_count; ++ai) {
        const cgltf_animation& anim = data->animations[ai];
        Clip clip;
        clip.name = safeName(anim.name);
        clip.channels.reserve(anim.channels_count);

        for (cgltf_size ci = 0; ci < anim.channels_count; ++ci) {
            const cgltf_animation_channel& src = anim.channels[ci];
            if (!src.target_node || !src.sampler || !src.sampler->input ||
                !src.sampler->output) {
                continue;
            }
            bool validPath = false;
            const ChannelPath path = toPath(src.target_path, &validPath);
            if (!validPath) {
                continue; // weights/morph channels are not used
            }
            const int nodeIdx = static_cast<int>(src.target_node - data->nodes);
            if (nodeIdx < 0 || nodeIdx >= static_cast<int>(fresh.nodes.size())) {
                continue;
            }

            const cgltf_accessor* input = src.sampler->input;
            const cgltf_accessor* output = src.sampler->output;
            if (input->count == 0 || output->count == 0) {
                continue;
            }

            ClipChannel channel;
            channel.node = nodeIdx;
            channel.path = path;
            channel.interp = toInterp(src.sampler->interpolation);

            channel.times.resize(static_cast<std::size_t>(input->count));
            for (std::size_t i = 0; i < channel.times.size(); ++i) {
                cgltf_float t = 0.0f;
                if (cgltf_accessor_read_float(input, i, &t, 1)) {
                    channel.times[i] = t;
                }
            }

            const int components = (path == ChannelPath::Rotation) ? 4 : 3;
            const std::size_t valueCount = static_cast<std::size_t>(output->count);
            channel.values.resize(valueCount, glm::vec4(0.0f));
            for (std::size_t i = 0; i < valueCount; ++i) {
                cgltf_float tmp[4] = {0.0f, 0.0f, 0.0f, 0.0f};
                if (!cgltf_accessor_read_float(output, i, tmp, components)) {
                    continue;
                }
                channel.values[i] = glm::vec4(
                    tmp[0], tmp[1], tmp[2], components == 4 ? tmp[3] : 0.0f);
            }

            // Keep only well-formed samplers.
            const std::size_t stride =
                channel.interp == Interpolation::CubicSpline ? 3u : 1u;
            if (channel.values.size() != channel.times.size() * stride) {
                if (channel.interp == Interpolation::CubicSpline &&
                    channel.values.size() == channel.times.size()) {
                    channel.interp = Interpolation::Linear;
                } else {
                    continue;
                }
            }

            const float last = channel.times.back();
            if (last > clip.duration) {
                clip.duration = last;
            }
            clip.channels.push_back(std::move(channel));
        }

        if (!clip.channels.empty()) {
            fresh.clips.push_back(std::move(clip));
        }
    }

    if (fresh.clips.empty()) {
        return fail("glTF has no usable animation clips");
    }

    *impl_ = std::move(fresh);
    if (error) {
        error->clear();
    }
    return true;
}

const std::string& Model::sourcePath() const { return impl_->sourcePath; }

int Model::nodeCount() const { return static_cast<int>(impl_->nodes.size()); }

const Node& Model::node(int index) const { return impl_->nodes[static_cast<std::size_t>(index)]; }

int Model::findNode(std::string_view name) const {
    for (std::size_t i = 0; i < impl_->nodes.size(); ++i) {
        if (impl_->nodes[i].name == name) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

const std::vector<int>& Model::skinJoints() const { return impl_->skinJoints; }

int Model::meshNode() const { return impl_->meshNode; }

int Model::clipCount() const { return static_cast<int>(impl_->clips.size()); }

const Clip& Model::clip(int index) const { return impl_->clips[static_cast<std::size_t>(index)]; }

int Model::findClip(std::string_view name) const {
    for (std::size_t i = 0; i < impl_->clips.size(); ++i) {
        if (impl_->clips[i].name == name) {
            return static_cast<int>(i);
        }
    }
    for (std::size_t i = 0; i < impl_->clips.size(); ++i) {
        if (containsNoCase(impl_->clips[i].name, name)) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

const Primitive& Model::primitive() const { return impl_->primitive; }

const TextureData& Model::baseColorTexture() const { return impl_->baseColor; }

const TextureData& Model::normalTexture() const { return impl_->normal; }

const TextureData& Model::metallicRoughnessTexture() const {
    return impl_->metallicRoughness;
}

void Model::releaseTextureData() {
    auto release = [](TextureData& tex) {
        tex.pixels.clear();
        tex.pixels.shrink_to_fit();
    };
    release(impl_->baseColor);
    release(impl_->normal);
    release(impl_->metallicRoughness);
}

glm::vec3 Model::boundsMin() const { return impl_->boundsMin; }

glm::vec3 Model::boundsMax() const { return impl_->boundsMax; }

void Model::restPose(std::vector<LocalTRS>& locals) const {
    locals.resize(impl_->nodes.size());
    for (std::size_t i = 0; i < impl_->nodes.size(); ++i) {
        locals[i] = impl_->nodes[i].rest;
    }
}

void Model::sampleClip(int clipIndex, float timeSeconds, std::vector<LocalTRS>& locals) const {
    if (clipIndex < 0 || clipIndex >= static_cast<int>(impl_->clips.size())) {
        return;
    }
    const Clip& clip = impl_->clips[static_cast<std::size_t>(clipIndex)];
    if (clip.duration <= 0.0f || clip.channels.empty()) {
        return;
    }

    float t = std::fmod(timeSeconds, clip.duration);
    if (t < 0.0f) {
        t += clip.duration;
    }

    for (const ClipChannel& ch : clip.channels) {
        const std::size_t n = ch.times.size();
        if (n == 0 || ch.values.empty()) {
            continue;
        }
        if (ch.node < 0 || static_cast<std::size_t>(ch.node) >= locals.size()) {
            continue;
        }

        const bool cubic = ch.interp == Interpolation::CubicSpline &&
                           ch.values.size() == n * 3;
        const std::size_t stride = cubic ? 3u : 1u;
        const std::size_t middle = cubic ? 1u : 0u;

        std::size_t i0 = 0;
        if (t <= ch.times.front()) {
            i0 = 0;
        } else if (t >= ch.times.back()) {
            i0 = n - 1;
        } else {
            const auto it = std::upper_bound(ch.times.begin(), ch.times.end(), t);
            i0 = static_cast<std::size_t>(it - ch.times.begin());
            i0 = (i0 == 0) ? 0 : i0 - 1;
            if (i0 > n - 1) {
                i0 = n - 1;
            }
        }

        const auto valueAt = [&](std::size_t i) -> const glm::vec4& {
            return ch.values[i * stride + middle];
        };

        glm::vec4 sampled = valueAt(i0);
        if (i0 + 1 < n) {
            const float t0 = ch.times[i0];
            const float t1 = ch.times[i0 + 1];
            const float span = t1 - t0;
            float alpha = span > 1e-8f ? (t - t0) / span : 0.0f;
            alpha = glm::clamp(alpha, 0.0f, 1.0f);

            if (ch.interp == Interpolation::Step) {
                sampled = valueAt(i0);
            } else if (cubic) {
                const glm::vec4 p0 = valueAt(i0);
                const glm::vec4 p1 = valueAt(i0 + 1);
                const glm::vec4 m0 = ch.values[i0 * 3 + 2] * span;
                const glm::vec4 m1 = ch.values[(i0 + 1) * 3 + 0] * span;
                const float a2 = alpha * alpha;
                const float a3 = a2 * alpha;
                const float h00 = 2.0f * a3 - 3.0f * a2 + 1.0f;
                const float h10 = a3 - 2.0f * a2 + alpha;
                const float h01 = -2.0f * a3 + 3.0f * a2;
                const float h11 = a3 - a2;
                sampled = h00 * p0 + h10 * m0 + h01 * p1 + h11 * m1;
            } else if (ch.path == ChannelPath::Rotation) {
                const glm::vec4& v0 = valueAt(i0);
                const glm::vec4& v1 = valueAt(i0 + 1);
                const glm::quat q0(v0.w, v0.x, v0.y, v0.z);
                glm::quat q1(v1.w, v1.x, v1.y, v1.z);
                glm::quat blended = glm::slerp(glm::normalize(q0),
                                               glm::normalize(q1), alpha);
                blended = glm::normalize(blended);
                sampled = glm::vec4(blended.x, blended.y, blended.z, blended.w);
            } else {
                sampled = glm::mix(valueAt(i0), valueAt(i0 + 1), alpha);
            }
        }

        LocalTRS& local = locals[static_cast<std::size_t>(ch.node)];
        if (ch.path == ChannelPath::Translation) {
            local.translation = glm::vec3(sampled.x, sampled.y, sampled.z);
        } else if (ch.path == ChannelPath::Scale) {
            local.scale = glm::vec3(sampled.x, sampled.y, sampled.z);
        } else {
            glm::quat q(sampled.w, sampled.x, sampled.y, sampled.z);
            const float len = std::sqrt(q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z);
            local.rotation = (len > 1e-8f) ? glm::normalize(q)
                                           : glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
        }
    }
}

void Model::computeGlobals(const std::vector<LocalTRS>& locals,
                           std::vector<glm::mat4>& globals) const {
    const std::size_t count = std::min(locals.size(), impl_->nodes.size());
    globals.assign(locals.size(), glm::mat4(1.0f));

    for (const int nodeIdx : impl_->drawOrder) {
        if (nodeIdx < 0 || static_cast<std::size_t>(nodeIdx) >= count) {
            continue;
        }
        const LocalTRS& local = locals[static_cast<std::size_t>(nodeIdx)];
        const glm::mat4 localMatrix =
            glm::translate(glm::mat4(1.0f), local.translation) *
            glm::mat4_cast(local.rotation) * glm::scale(glm::mat4(1.0f), local.scale);

        const int parent = impl_->nodes[static_cast<std::size_t>(nodeIdx)].parent;
        if (parent >= 0 && static_cast<std::size_t>(parent) < globals.size() &&
            static_cast<std::size_t>(parent) < count) {
            globals[static_cast<std::size_t>(nodeIdx)] =
                globals[static_cast<std::size_t>(parent)] * localMatrix;
        } else {
            globals[static_cast<std::size_t>(nodeIdx)] = localMatrix;
        }
    }
}

void Model::computeSkinMatrices(const std::vector<glm::mat4>& globals,
                                std::vector<glm::mat4>& out) const {
    out.assign(impl_->skinJoints.size(), glm::mat4(1.0f));

    glm::mat4 inverseMesh(1.0f);
    if (impl_->meshNode >= 0 &&
        static_cast<std::size_t>(impl_->meshNode) < globals.size()) {
        inverseMesh = glm::inverse(globals[static_cast<std::size_t>(impl_->meshNode)]);
    }

    for (std::size_t i = 0; i < impl_->skinJoints.size(); ++i) {
        const int nodeIdx = impl_->skinJoints[i];
        glm::mat4 jointGlobal(1.0f);
        if (nodeIdx >= 0 && static_cast<std::size_t>(nodeIdx) < globals.size()) {
            jointGlobal = globals[static_cast<std::size_t>(nodeIdx)];
        }
        const glm::mat4& inverseBind =
            impl_->nodes[static_cast<std::size_t>(nodeIdx)].inverseBind;
        out[i] = inverseMesh * jointGlobal * inverseBind;
    }
}

std::string Model::stats() const {
    std::ostringstream out;
    out.setf(std::ios::fixed);
    out.precision(3);

    std::size_t joints = impl_->skinJoints.size();
    out << "source: " << impl_->sourcePath << "\n";
    out << "nodes: " << impl_->nodes.size() << " (" << joints << " joints)\n";
    if (impl_->meshNode >= 0) {
        out << "mesh node: " << impl_->meshNode << " '"
            << impl_->nodes[static_cast<std::size_t>(impl_->meshNode)].name << "'\n";
    }
    out << "vertices: " << impl_->primitive.vertices.size()
        << "  indices: " << impl_->primitive.indices.size()
        << "  triangles: " << impl_->primitive.indices.size() / 3 << "\n";
    out << "bounds: min (" << impl_->boundsMin.x << ", " << impl_->boundsMin.y << ", "
        << impl_->boundsMin.z << ") max (" << impl_->boundsMax.x << ", "
        << impl_->boundsMax.y << ", " << impl_->boundsMax.z << ")\n";
    out << "textures: base " << impl_->baseColor.width << "x" << impl_->baseColor.height
        << " normal " << impl_->normal.width << "x" << impl_->normal.height
        << " metallicRoughness " << impl_->metallicRoughness.width << "x"
        << impl_->metallicRoughness.height << "\n";
    out << "clips: " << impl_->clips.size();
    for (const Clip& clip : impl_->clips) {
        out << "\n  " << clip.name << "  " << clip.duration << " s, "
            << clip.channels.size() << " channels";
    }
    return out.str();
}

} // namespace cm
