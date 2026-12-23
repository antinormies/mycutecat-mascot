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
    std::vector<SubMesh> subMeshes;
    std::vector<TextureData> baseColors;
    std::vector<MorphTarget> morphs;
    std::uint32_t morphFirst = 0;
    std::uint32_t morphCount = 0;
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

bool appendPrimitive(const cgltf_primitive& prim, std::size_t jointCount, Primitive& out,
                     SubMesh& sub, std::string* message) {
    auto fail = [message](const char* text) {
        *message = text;
        return false;
    };
    if (prim.type != cgltf_primitive_type_triangles) {
        return fail("primitive is not GL_TRIANGLES");
    }
    const cgltf_accessor* aPos = cgltf_find_accessor(&prim, cgltf_attribute_type_position, 0);
    const cgltf_accessor* aNormal = cgltf_find_accessor(&prim, cgltf_attribute_type_normal, 0);
    const cgltf_accessor* aUv = cgltf_find_accessor(&prim, cgltf_attribute_type_texcoord, 0);
    const cgltf_accessor* aJoints = cgltf_find_accessor(&prim, cgltf_attribute_type_joints, 0);
    const cgltf_accessor* aWeights = cgltf_find_accessor(&prim, cgltf_attribute_type_weights, 0);
    if (!aPos || !aJoints || !aWeights) {
        return fail("primitive needs POSITION, JOINTS_0 and WEIGHTS_0");
    }

    const auto base = static_cast<std::uint32_t>(out.vertices.size());
    const auto count = static_cast<std::size_t>(aPos->count);
    out.vertices.resize(base + count);
    for (std::size_t i = 0; i < count; ++i) {
        SkinVertex& v = out.vertices[base + i];
        cgltf_float tmp[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        if (!cgltf_accessor_read_float(aPos, i, tmp, 3)) {
            return fail("failed to read POSITION");
        }
        v.position = glm::vec3(tmp[0], tmp[1], tmp[2]);
        if (aNormal && cgltf_accessor_read_float(aNormal, i, tmp, 3)) {
            const glm::vec3 n(tmp[0], tmp[1], tmp[2]);
            if (glm::length(n) > 1e-8f) {
                v.normal = glm::normalize(n);
            }
        }
        if (aUv && cgltf_accessor_read_float(aUv, i, tmp, 2)) {
            v.uv = glm::vec2(tmp[0], tmp[1]);
        }

        cgltf_uint joints[4] = {0u, 0u, 0u, 0u};
        cgltf_float weights[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        cgltf_accessor_read_uint(aJoints, i, joints, 4);
        cgltf_accessor_read_float(aWeights, i, weights, 4);
        float sum = 0.0f;
        for (int k = 0; k < 4; ++k) {
            if (joints[k] >= jointCount || !std::isfinite(weights[k])) {
                joints[k] = 0u;
                weights[k] = 0.0f;
            }
            sum += weights[k];
        }
        if (sum < 1e-6f) {
            weights[0] = sum = 1.0f;
            joints[0] = 0u;
        }
        v.joints = glm::uvec4(joints[0], joints[1], joints[2], joints[3]);
        v.weights = glm::vec4(weights[0], weights[1], weights[2], weights[3]) / sum;
    }

    const std::size_t indexCount = prim.indices ? prim.indices->count : count;
    sub.firstIndex = static_cast<std::uint32_t>(out.indices.size());
    sub.indexCount = static_cast<std::uint32_t>(indexCount);
    out.indices.reserve(out.indices.size() + indexCount);
    for (std::size_t i = 0; i < indexCount; ++i) {
        const std::size_t index = prim.indices ? cgltf_accessor_read_index(prim.indices, i) : i;
        if (index >= count) {
            return fail("index out of range");
        }
        out.indices.push_back(base + static_cast<std::uint32_t>(index));
    }
    return true;
}

bool readMorphs(const cgltf_mesh& mesh, const cgltf_primitive& prim, std::size_t firstVertex,
                std::vector<MorphTarget>& out, std::string* message) {
    std::vector<cgltf_float> positions;
    std::vector<cgltf_float> normals;
    for (cgltf_size t = 0; t < prim.targets_count; ++t) {
        const cgltf_morph_target& source = prim.targets[t];
        const cgltf_accessor* aPos = nullptr;
        const cgltf_accessor* aNormal = nullptr;
        for (cgltf_size a = 0; a < source.attributes_count; ++a) {
            const cgltf_attribute& attribute = source.attributes[a];
            if (attribute.type == cgltf_attribute_type_position) aPos = attribute.data;
            if (attribute.type == cgltf_attribute_type_normal) aNormal = attribute.data;
        }
        const std::size_t count = aPos ? aPos->count : 0;
        // unpack (unlike read_float) resolves sparse accessors.
        positions.assign(count * 3, 0.0f);
        normals.assign(count * 3, 0.0f);
        if (!aPos ||
            cgltf_accessor_unpack_floats(aPos, positions.data(), positions.size()) !=
                positions.size()) {
            *message = "unreadable morph target " + std::to_string(t);
            return false;
        }
        if (aNormal && aNormal->count == count) {
            cgltf_accessor_unpack_floats(aNormal, normals.data(), normals.size());
        }
        MorphTarget target;
        target.name = t < mesh.target_names_count ? safeName(mesh.target_names[t])
                                                  : "morph_" + std::to_string(t);
        for (std::size_t v = 0; v < count; ++v) {
            MorphDelta delta;
            delta.position = glm::vec3(positions[v * 3], positions[v * 3 + 1], positions[v * 3 + 2]);
            delta.normal = glm::vec3(normals[v * 3], normals[v * 3 + 1], normals[v * 3 + 2]);
            if (glm::dot(delta.position, delta.position) > 1e-13f ||
                glm::dot(delta.normal, delta.normal) > 1e-8f) {
                delta.vertex = static_cast<std::uint32_t>(firstVertex + v);
                target.deltas.push_back(delta);
            }
        }
        out.push_back(std::move(target));
    }
    return true;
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

    // Merge every primitive that uses this skin into one buffer. Each keeps its
    // own index range so it can be drawn with its own texture.
    std::vector<const cgltf_image*> images;
    const cgltf_node* morphNode = nullptr;
    bool haveBounds = false;
    for (std::size_t ni = 0; ni < data->nodes_count; ++ni) {
        const cgltf_node& node = data->nodes[ni];
        if (!node.mesh || (node.skin && node.skin != skin)) {
            continue;
        }
        for (cgltf_size pi = 0; pi < node.mesh->primitives_count; ++pi) {
            const cgltf_primitive& prim = node.mesh->primitives[pi];
            const std::string label = safeName(node.mesh->name);
            const std::size_t firstVertex = fresh.primitive.vertices.size();
            SubMesh sub;
            sub.name = label;
            std::string message;
            if (!appendPrimitive(prim, fresh.skinJoints.size(), fresh.primitive, sub, &message)) {
                return fail(label + ": " + message);
            }
            for (std::size_t v = firstVertex; v < fresh.primitive.vertices.size(); ++v) {
                const glm::vec3& position = fresh.primitive.vertices[v].position;
                fresh.boundsMin = haveBounds ? glm::min(fresh.boundsMin, position) : position;
                fresh.boundsMax = haveBounds ? glm::max(fresh.boundsMax, position) : position;
                haveBounds = true;
            }

            // Only the baked base colour is lit; the other maps are never decoded.
            const cgltf_texture* texture =
                prim.material
                    ? prim.material->pbr_metallic_roughness.base_color_texture.texture
                    : nullptr;
            const cgltf_image* image = texture ? texture->image : nullptr;
            const auto known = std::find(images.begin(), images.end(), image);
            sub.texture = static_cast<int>(known - images.begin());
            if (known == images.end()) {
                images.push_back(image);
                TextureData decoded;
                if (!image ||
                    !decodeTextureView(prim.material->pbr_metallic_roughness.base_color_texture,
                                       decoded)) {
                    fillSolid(decoded, 255, 255, 255, 255);
                }
                fresh.baseColors.push_back(std::move(decoded));
            }

            if (prim.targets_count > 0 && !morphNode) {
                if (!readMorphs(*node.mesh, prim, firstVertex, fresh.morphs, &message)) {
                    return fail(label + ": " + message);
                }
                morphNode = &node;
                sub.morphed = true;
                fresh.morphFirst = static_cast<std::uint32_t>(firstVertex);
                fresh.morphCount =
                    static_cast<std::uint32_t>(fresh.primitive.vertices.size() - firstVertex);
            }
            fresh.subMeshes.push_back(sub);
        }
    }
    if (fresh.subMeshes.empty()) {
        return fail("mesh has no primitives");
    }
    fresh.primitive.boundsMin = fresh.boundsMin;
    fresh.primitive.boundsMax = fresh.boundsMax;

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
            if (src.target_path == cgltf_animation_path_type_weights) {
                const std::size_t rows = src.sampler->input->count;
                const std::size_t cells = src.sampler->output->count;
                if (src.target_node == morphNode && cells == rows * fresh.morphs.size()) {
                    clip.morphTimes.resize(rows);
                    clip.morphValues.resize(cells);
                    cgltf_accessor_unpack_floats(src.sampler->input, clip.morphTimes.data(), rows);
                    cgltf_accessor_unpack_floats(src.sampler->output, clip.morphValues.data(),
                                                 cells);
                }
                continue;
            }
            bool validPath = false;
            const ChannelPath path = toPath(src.target_path, &validPath);
            if (!validPath) {
                continue;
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

const std::vector<SubMesh>& Model::subMeshes() const { return impl_->subMeshes; }

const std::vector<TextureData>& Model::baseColorTextures() const { return impl_->baseColors; }

const std::vector<MorphTarget>& Model::morphTargets() const { return impl_->morphs; }

int Model::findMorph(std::string_view name) const {
    for (std::size_t i = 0; i < impl_->morphs.size(); ++i) {
        if (impl_->morphs[i].name == name) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

std::uint32_t Model::morphFirstVertex() const { return impl_->morphFirst; }

std::uint32_t Model::morphVertexCount() const { return impl_->morphCount; }

void Model::releaseTextureData() {
    for (TextureData& texture : impl_->baseColors) {
        texture.pixels.clear();
        texture.pixels.shrink_to_fit();
    }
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

void Model::sampleClipMorphs(int clipIndex, float timeSeconds,
                             std::vector<float>& weights) const {
    const std::size_t targets = impl_->morphs.size();
    weights.assign(targets, 0.0f);
    if (clipIndex < 0 || clipIndex >= clipCount()) {
        return;
    }
    const Clip& clip = impl_->clips[static_cast<std::size_t>(clipIndex)];
    if (clip.morphTimes.empty() || clip.duration <= 0.0f) {
        return;
    }
    float t = std::fmod(timeSeconds, clip.duration);
    if (t < 0.0f) {
        t += clip.duration;
    }
    const auto next = std::upper_bound(clip.morphTimes.begin(), clip.morphTimes.end(), t);
    const auto last = static_cast<std::ptrdiff_t>(clip.morphTimes.size()) - 1;
    const auto i1 = std::min<std::ptrdiff_t>(next - clip.morphTimes.begin(), last);
    const auto i0 = std::max<std::ptrdiff_t>(i1 - 1, 0);
    const float t0 = clip.morphTimes[static_cast<std::size_t>(i0)];
    const float span = clip.morphTimes[static_cast<std::size_t>(i1)] - t0;
    const float alpha = span > 1e-8f ? glm::clamp((t - t0) / span, 0.0f, 1.0f) : 0.0f;
    const float* a = clip.morphValues.data() + static_cast<std::size_t>(i0) * targets;
    const float* b = clip.morphValues.data() + static_cast<std::size_t>(i1) * targets;
    for (std::size_t k = 0; k < targets; ++k) {
        weights[k] = a[k] + (b[k] - a[k]) * alpha;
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
    out << "parts: " << impl_->subMeshes.size() << "  textures: " << impl_->baseColors.size()
        << "  face shapes: " << impl_->morphs.size() << "\n";
    out << "clips: " << impl_->clips.size();
    for (const Clip& clip : impl_->clips) {
        out << "\n  " << clip.name << "  " << clip.duration << " s, "
            << clip.channels.size() << " channels";
    }
    return out.str();
}

} // namespace cm
