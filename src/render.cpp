// OpenGL 3.3 core renderer: skinned mesh, simple lighting, contact shadow and
// framebuffer readback. No GTK calls here.
#include "render.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <epoxy/gl.h>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

#ifndef GL_TEXTURE_MAX_ANISOTROPY_EXT
#define GL_TEXTURE_MAX_ANISOTROPY_EXT 0x84FE
#endif

namespace cm {
namespace {

constexpr int kMaxBones = 64;
constexpr int kShadowTextureSize = 256;

const char* kCatVertexSrc = R"GLSL(
#version 330 core
layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec2 aUv;
layout(location = 3) in uvec4 aJoints;
layout(location = 4) in vec4 aWeights;

uniform mat4 uViewProj;
uniform mat4 uModel;
uniform mat4 uBones[64];

out vec3 vWorldPos;
out vec3 vNormal;
out vec2 vUv;

void main() {
    mat4 skin = aWeights.x * uBones[aJoints.x] +
                aWeights.y * uBones[aJoints.y] +
                aWeights.z * uBones[aJoints.z] +
                aWeights.w * uBones[aJoints.w];
    vec4 world = uModel * (skin * vec4(aPosition, 1.0));
    vWorldPos = world.xyz;
    vNormal = mat3(uModel) * (mat3(skin) * aNormal);
    vUv = aUv;
    gl_Position = uViewProj * world;
}
)GLSL";

const char* kCatFragmentSrc = R"GLSL(
#version 330 core
in vec3 vWorldPos;
in vec3 vNormal;
in vec2 vUv;

uniform sampler2D uBaseColor;
uniform vec3 uCameraPos;

out vec4 fragColor;

void main() {
    vec3 albedo = texture(uBaseColor, vUv).rgb;
    vec3 n = normalize(vNormal);
    if (!gl_FrontFacing) {
        n = -n; // material is double sided
    }
    vec3 v = normalize(uCameraPos - vWorldPos);

    // Baked texture stays faithful; lighting only shapes it.
    vec3 keyDir = normalize(vec3(-0.42, 0.80, 0.62));
    vec3 fillDir = normalize(vec3(0.68, 0.16, 0.42));
    vec3 rimDir = normalize(vec3(0.10, 0.45, -1.0));

    float key = max(dot(n, keyDir), 0.0);
    float fill = max(dot(n, fillDir), 0.0);
    float fresnel = pow(clamp(1.0 - max(dot(n, v), 0.0), 0.0, 1.0), 2.5);
    float rim = fresnel * clamp(dot(n, rimDir) + 0.35, 0.0, 1.0);

    vec3 ambient = vec3(0.62);
    vec3 lighting = ambient +
                    vec3(1.00, 0.96, 0.90) * key * 0.40 +
                    vec3(0.60, 0.74, 1.00) * fill * 0.16 +
                    vec3(0.65, 0.80, 1.00) * rim * 0.22;

    vec3 color = clamp(albedo * lighting, 0.0, 1.0);
    fragColor = vec4(color, 1.0);
}
)GLSL";

const char* kShadowVertexSrc = R"GLSL(
#version 330 core
layout(location = 0) in vec2 aCorner;

uniform mat4 uViewProj;
uniform mat4 uModel;

out vec2 vUv;

void main() {
    vUv = aCorner * 0.5 + 0.5;
    gl_Position = uViewProj * uModel * vec4(aCorner.x, 0.0, aCorner.y, 1.0);
}
)GLSL";

const char* kShadowFragmentSrc = R"GLSL(
#version 330 core
in vec2 vUv;

uniform sampler2D uShadow;
uniform float uOpacity;

out vec4 fragColor;

void main() {
    float a = texture(uShadow, vUv).a * uOpacity;
    if (a <= 0.002) {
        discard;
    }
    fragColor = vec4(0.045, 0.05, 0.065, a);
}
)GLSL";

bool contextHasExtension(const char* name) {
    GLint count = 0;
    glGetIntegerv(GL_NUM_EXTENSIONS, &count);
    for (GLint i = 0; i < count; ++i) {
        const char* extension =
            reinterpret_cast<const char*>(glGetStringi(GL_EXTENSIONS, static_cast<GLuint>(i)));
        if (extension && std::strcmp(extension, name) == 0) {
            return true;
        }
    }
    return false;
}

GLuint compileShader(GLenum type, const char* source, std::string* error) {
    GLuint shader = glCreateShader(type);
    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);

    GLint ok = GL_FALSE;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (ok != GL_TRUE) {
        GLint length = 0;
        glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &length);
        std::string log(static_cast<std::size_t>(std::max(length, 1)), '\0');
        glGetShaderInfoLog(shader, length, nullptr, log.data());
        if (error) {
            *error = std::string(type == GL_VERTEX_SHADER ? "vertex" : "fragment") +
                     " shader compile failed: " + log;
        }
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

GLuint linkProgram(const char* vertexSrc, const char* fragmentSrc, std::string* error) {
    GLuint vertex = compileShader(GL_VERTEX_SHADER, vertexSrc, error);
    if (!vertex) {
        return 0;
    }
    GLuint fragment = compileShader(GL_FRAGMENT_SHADER, fragmentSrc, error);
    if (!fragment) {
        glDeleteShader(vertex);
        return 0;
    }

    GLuint program = glCreateProgram();
    glAttachShader(program, vertex);
    glAttachShader(program, fragment);
    glLinkProgram(program);
    glDeleteShader(vertex);
    glDeleteShader(fragment);

    GLint ok = GL_FALSE;
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    if (ok != GL_TRUE) {
        GLint length = 0;
        glGetProgramiv(program, GL_INFO_LOG_LENGTH, &length);
        std::string log(static_cast<std::size_t>(std::max(length, 1)), '\0');
        glGetProgramInfoLog(program, length, nullptr, log.data());
        if (error) {
            *error = "program link failed: " + log;
        }
        glDeleteProgram(program);
        return 0;
    }
    return program;
}

} // namespace

struct Renderer::Impl {
    GLuint program = 0;
    GLuint vao = 0;
    GLuint vbo = 0;
    GLuint ebo = 0;
    std::vector<SubMesh> subMeshes;
    std::vector<GLuint> baseColorTextures;

    // The face streams position+normal from its own buffer so that changing an
    // expression never touches (or stalls on) the static geometry.
    struct FaceVertex {
        glm::vec3 position;
        glm::vec3 normal;
    };
    GLuint faceVao = 0;
    GLuint faceVbo = 0;
    std::uint32_t faceFirst = 0;
    std::vector<FaceVertex> faceBase;
    std::vector<FaceVertex> faceNow;
    std::vector<MorphTarget> morphs;
    std::vector<float> morphWeights;

    GLuint shadowProgram = 0;
    GLuint shadowVao = 0;
    GLuint shadowVbo = 0;
    GLuint shadowTexture = 0;


    GLint uViewProj = -1;
    GLint uModel = -1;
    GLint uBones = -1;
    GLint uBaseColor = -1;
    GLint uCameraPos = -1;

    GLint uShadowViewProj = -1;
    GLint uShadowModel = -1;
    GLint uShadowTexture = -1;
    GLint uShadowOpacity = -1;

    int viewportWidth = 600;
    int viewportHeight = 800;

    bool initialized = false;
    bool modelUploaded = false;
    bool anisotropyAvailable = false;
    float maxAnisotropy = 1.0f;
    std::string info;
    std::string error;
};

Renderer::Renderer() : impl_(std::make_unique<Impl>()) {}
Renderer::~Renderer() = default;

bool Renderer::init(std::string* error) {
    Impl& s = *impl_;
    s.error.clear();

    // GTK/GDK may leave stale errors in the queue from context creation.
    while (glGetError() != GL_NO_ERROR) {
    }

    const char* version = reinterpret_cast<const char*>(glGetString(GL_VERSION));
    const char* renderer = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
    const char* vendor = reinterpret_cast<const char*>(glGetString(GL_VENDOR));
    const char* glsl = reinterpret_cast<const char*>(glGetString(GL_SHADING_LANGUAGE_VERSION));
    s.info = std::string("GL ") + (version ? version : "?") + " | " +
             (renderer ? renderer : "?") + " | " + (vendor ? vendor : "?") +
             " | GLSL " + (glsl ? glsl : "?");

    s.anisotropyAvailable = contextHasExtension("GL_EXT_texture_filter_anisotropic");
    if (s.anisotropyAvailable) {
        GLfloat maxAniso = 1.0f;
        glGetFloatv(GL_TEXTURE_MAX_ANISOTROPY_EXT, &maxAniso);
        s.maxAnisotropy = std::clamp(maxAniso, 1.0f, 8.0f);
        if (glGetError() != GL_NO_ERROR) {
            // Some drivers expose the name but reject the query.
            s.anisotropyAvailable = false;
            s.maxAnisotropy = 1.0f;
        }
    }

    std::string programError;
    s.program = linkProgram(kCatVertexSrc, kCatFragmentSrc, &programError);
    if (!s.program) {
        s.error = programError;
        if (error) {
            *error = s.error;
        }
        return false;
    }
    {
        const GLenum catErr = glGetError();
        if (catErr != GL_NO_ERROR) {
            s.error = "GL error during cat program setup: 0x" + std::to_string(catErr);
            if (error) { *error = s.error; }
            return false;
        }
    }
    s.shadowProgram = linkProgram(kShadowVertexSrc, kShadowFragmentSrc, &programError);
    if (!s.shadowProgram) {
        s.error = programError;
        if (error) {
            *error = s.error;
        }
        return false;
    }
    {
        const GLenum shaderErr = glGetError();
        if (shaderErr != GL_NO_ERROR) {
            s.error = "GL error during shader setup: 0x" + std::to_string(shaderErr);
            if (error) {
                *error = s.error;
            }
            return false;
        }
    }

    s.uViewProj = glGetUniformLocation(s.program, "uViewProj");
    s.uModel = glGetUniformLocation(s.program, "uModel");
    s.uBones = glGetUniformLocation(s.program, "uBones");
    s.uBaseColor = glGetUniformLocation(s.program, "uBaseColor");
    s.uCameraPos = glGetUniformLocation(s.program, "uCameraPos");

    s.uShadowViewProj = glGetUniformLocation(s.shadowProgram, "uViewProj");
    s.uShadowModel = glGetUniformLocation(s.shadowProgram, "uModel");
    s.uShadowTexture = glGetUniformLocation(s.shadowProgram, "uShadow");
    s.uShadowOpacity = glGetUniformLocation(s.shadowProgram, "uOpacity");

    // Procedural soft radial shadow blob.
    {
        const int size = kShadowTextureSize;
        std::vector<std::uint8_t> pixels(static_cast<std::size_t>(size) * size * 4u);
        for (int y = 0; y < size; ++y) {
            for (int x = 0; x < size; ++x) {
                const float u = (static_cast<float>(x) + 0.5f) / size * 2.0f - 1.0f;
                const float v = (static_cast<float>(y) + 0.5f) / size * 2.0f - 1.0f;
                const float d = std::sqrt(u * u + v * v);
                float falloff = 1.0f - glm::clamp(d, 0.0f, 1.0f);
                falloff = falloff * falloff;
                const auto alpha = static_cast<std::uint8_t>(
                    glm::clamp(falloff, 0.0f, 1.0f) * 255.0f);
                const std::size_t offset =
                    (static_cast<std::size_t>(y) * size + x) * 4u;
                pixels[offset + 0] = 255;
                pixels[offset + 1] = 255;
                pixels[offset + 2] = 255;
                pixels[offset + 3] = alpha;
            }
        }

        glGenTextures(1, &s.shadowTexture);
        glBindTexture(GL_TEXTURE_2D, s.shadowTexture);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, size, size, 0, GL_RGBA,
                     GL_UNSIGNED_BYTE, pixels.data());
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

        const float quad[] = {-1.0f, -1.0f, 1.0f, -1.0f,
                              -1.0f, 1.0f,  1.0f, 1.0f};
        glGenVertexArrays(1, &s.shadowVao);
        glGenBuffers(1, &s.shadowVbo);
        glBindVertexArray(s.shadowVao);
        glBindBuffer(GL_ARRAY_BUFFER, s.shadowVbo);
        glBufferData(GL_ARRAY_BUFFER, sizeof(quad), quad, GL_STATIC_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(float), nullptr);
        glBindVertexArray(0);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        glBindTexture(GL_TEXTURE_2D, 0);
    }

    s.initialized = true;
    const GLenum glErr = glGetError();
    if (glErr != GL_NO_ERROR) {
        s.error = "GL error during init: 0x" + std::to_string(glErr);
        if (error) {
            *error = s.error;
        }
        return false;
    }
    if (error) {
        error->clear();
    }
    return true;
}

void Renderer::shutdown() {
    Impl& s = *impl_;
    releaseModel();
    if (s.shadowTexture) {
        glDeleteTextures(1, &s.shadowTexture);
    }
    if (s.shadowVbo) {
        glDeleteBuffers(1, &s.shadowVbo);
    }
    if (s.shadowVao) {
        glDeleteVertexArrays(1, &s.shadowVao);
    }
    if (s.program) {
        glDeleteProgram(s.program);
    }
    if (s.shadowProgram) {
        glDeleteProgram(s.shadowProgram);
    }
    s = Impl{};
}

namespace {

GLuint uploadTexture(const TextureData& source, const std::uint8_t fallback[4],
                     bool anisotropyAvailable, float maxAnisotropy,
                     std::string* error) {
    std::uint8_t single[4] = {fallback[0], fallback[1], fallback[2], fallback[3]};
    int width = source.valid() ? source.width : 1;
    int height = source.valid() ? source.height : 1;
    const std::uint8_t* pixels = source.valid() ? source.pixels.data() : single;

    // The cat is only ~440 px tall on screen; 1024 px textures are already
    // oversampled. Downsample 2048 px sources with a box filter to keep the
    // GPU footprint small on this shared-memory iGPU.
    std::vector<std::uint8_t> reduced;
    if (source.valid() && (width > 1024 || height > 1024)) {
        const int factor = (std::max(width, height) + 1023) / 1024;
        const int outWidth = std::max(1, width / factor);
        const int outHeight = std::max(1, height / factor);
        reduced.assign(static_cast<std::size_t>(outWidth) * outHeight * 4, 0);
        for (int y = 0; y < outHeight; ++y) {
            for (int x = 0; x < outWidth; ++x) {
                int sum[4] = {0, 0, 0, 0};
                int samples = 0;
                for (int sy = 0; sy < factor; ++sy) {
                    const int py = std::min(height - 1, y * factor + sy);
                    for (int sx = 0; sx < factor; ++sx) {
                        const int px = std::min(width - 1, x * factor + sx);
                        const std::uint8_t* p =
                            source.pixels.data() +
                            (static_cast<std::size_t>(py) * width + px) * 4;
                        sum[0] += p[0];
                        sum[1] += p[1];
                        sum[2] += p[2];
                        sum[3] += p[3];
                        ++samples;
                    }
                }
                std::uint8_t* dst =
                    reduced.data() + (static_cast<std::size_t>(y) * outWidth + x) * 4;
                for (int c = 0; c < 4; ++c) {
                    dst[c] = static_cast<std::uint8_t>(sum[c] / samples);
                }
            }
        }
        pixels = reduced.data();
        width = outWidth;
        height = outHeight;
    }

    GLuint texture = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA,
                 GL_UNSIGNED_BYTE, pixels);
    glGenerateMipmap(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    if (anisotropyAvailable) {
        glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, maxAnisotropy);
    }
    glBindTexture(GL_TEXTURE_2D, 0);

    const GLenum glErr = glGetError();
    if (glErr != GL_NO_ERROR) {
        if (error) {
            *error = "GL error while uploading texture: 0x" + std::to_string(glErr);
        }
        glDeleteTextures(1, &texture);
        return 0;
    }
    return texture;
}

} // namespace

bool Renderer::uploadModel(const Model& model, std::string* error) {
    Impl& s = *impl_;
    if (!s.initialized) {
        s.error = "Renderer::init() must succeed before uploadModel()";
        if (error) {
            *error = s.error;
        }
        return false;
    }

    releaseModel();

    const Primitive& primitive = model.primitive();
    if (primitive.vertices.empty() || primitive.indices.empty()) {
        s.error = "model primitive is empty";
        if (error) {
            *error = s.error;
        }
        return false;
    }

    glGenVertexArrays(1, &s.vao);
    glGenBuffers(1, &s.vbo);
    glGenBuffers(1, &s.ebo);
    glBindVertexArray(s.vao);

    glBindBuffer(GL_ARRAY_BUFFER, s.vbo);
    glBufferData(GL_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(primitive.vertices.size() * sizeof(SkinVertex)),
                 primitive.vertices.data(), GL_STATIC_DRAW);

    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, s.ebo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(primitive.indices.size() * sizeof(std::uint32_t)),
                 primitive.indices.data(), GL_STATIC_DRAW);

    const GLsizei stride = static_cast<GLsizei>(sizeof(SkinVertex));
    const auto offset = [](std::size_t bytes) { return reinterpret_cast<const void*>(bytes); };
    // Attributes 2..4 (uv, joints, weights) starting at vertex `first`.
    const auto bindStatic = [&](std::size_t first) {
        const std::size_t start = first * sizeof(SkinVertex);
        glEnableVertexAttribArray(2);
        glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, stride,
                              offset(start + offsetof(SkinVertex, uv)));
        glEnableVertexAttribArray(3);
        glVertexAttribIPointer(3, 4, GL_UNSIGNED_INT, stride,
                               offset(start + offsetof(SkinVertex, joints)));
        glEnableVertexAttribArray(4);
        glVertexAttribPointer(4, 4, GL_FLOAT, GL_FALSE, stride,
                              offset(start + offsetof(SkinVertex, weights)));
    };
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride,
                          offset(offsetof(SkinVertex, position)));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, stride,
                          offset(offsetof(SkinVertex, normal)));
    bindStatic(0);

    if (model.morphVertexCount() > 0) {
        s.faceFirst = model.morphFirstVertex();
        s.morphs = model.morphTargets();
        s.morphWeights.assign(s.morphs.size(), 0.0f);
        s.faceBase.resize(model.morphVertexCount());
        for (std::size_t i = 0; i < s.faceBase.size(); ++i) {
            const SkinVertex& v = primitive.vertices[s.faceFirst + i];
            s.faceBase[i] = {v.position, v.normal};
        }
        s.faceNow = s.faceBase;
        glGenVertexArrays(1, &s.faceVao);
        glGenBuffers(1, &s.faceVbo);
        glBindVertexArray(s.faceVao);
        bindStatic(s.faceFirst); // still sourced from s.vbo
        glBindBuffer(GL_ARRAY_BUFFER, s.faceVbo);
        const auto faceStride = static_cast<GLsizei>(sizeof(Impl::FaceVertex));
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, faceStride,
                              offset(offsetof(Impl::FaceVertex, position)));
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, faceStride,
                              offset(offsetof(Impl::FaceVertex, normal)));
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, s.ebo);
        uploadFace();
    }

    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);

    std::string textureError;
    const std::uint8_t white[4] = {255, 255, 255, 255};
    for (const TextureData& source : model.baseColorTextures()) {
        const GLuint texture = uploadTexture(source, white, s.anisotropyAvailable,
                                             s.maxAnisotropy, &textureError);
        if (!texture) {
            s.error = textureError.empty() ? "texture upload failed" : textureError;
            if (error) {
                *error = s.error;
            }
            return false;
        }
        s.baseColorTextures.push_back(texture);
    }

    s.subMeshes = model.subMeshes();
    s.modelUploaded = true;
    if (error) {
        error->clear();
    }
    return true;
}

void Renderer::releaseModel() {
    Impl& s = *impl_;
    for (const GLuint texture : s.baseColorTextures) {
        glDeleteTextures(1, &texture);
    }
    s.baseColorTextures.clear();
    // Deleting name 0 is a no-op in GL.
    glDeleteVertexArrays(1, &s.vao);
    glDeleteVertexArrays(1, &s.faceVao);
    glDeleteBuffers(1, &s.vbo);
    glDeleteBuffers(1, &s.ebo);
    glDeleteBuffers(1, &s.faceVbo);
    s.vao = s.faceVao = s.vbo = s.ebo = s.faceVbo = 0;
    s.subMeshes.clear();
    s.morphs.clear();
    s.morphWeights.clear();
    s.faceBase.clear();
    s.faceNow.clear();
    s.modelUploaded = false;
}

void Renderer::uploadFace() {
    const Impl& s = *impl_;
    glBindBuffer(GL_ARRAY_BUFFER, s.faceVbo);
    // Respecifying the whole store orphans the old one instead of waiting for it.
    glBufferData(GL_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(s.faceNow.size() * sizeof(Impl::FaceVertex)),
                 s.faceNow.data(), GL_STREAM_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
}

void Renderer::setMorphWeights(const std::vector<float>& weights) {
    Impl& s = *impl_;
    if (!s.faceVbo || weights.size() != s.morphWeights.size()) {
        return;
    }
    bool changed = false;
    for (std::size_t i = 0; i < weights.size(); ++i) {
        changed = changed || std::abs(weights[i] - s.morphWeights[i]) > 0.002f;
    }
    if (!changed) {
        return;
    }
    s.morphWeights = weights;
    s.faceNow = s.faceBase;
    for (std::size_t i = 0; i < weights.size(); ++i) {
        const float w = weights[i];
        if (std::abs(w) < 0.002f) {
            continue;
        }
        for (const MorphDelta& delta : s.morphs[i].deltas) {
            Impl::FaceVertex& v = s.faceNow[delta.vertex - s.faceFirst];
            v.position += w * delta.position;
            v.normal += w * delta.normal;
        }
    }
    uploadFace();
}

bool Renderer::hasModel() const { return impl_->modelUploaded; }

void Renderer::setViewport(int width, int height) {
    impl_->viewportWidth = width > 0 ? width : 1;
    impl_->viewportHeight = height > 0 ? height : 1;
    glViewport(0, 0, impl_->viewportWidth, impl_->viewportHeight);
}

void Renderer::beginFrame(bool transparent) {
    const Impl& s = *impl_;
    glViewport(0, 0, s.viewportWidth, s.viewportHeight);

    glDisable(GL_SCISSOR_TEST);
    glDepthMask(GL_TRUE);
    glClearDepth(1.0);
    if (transparent) {
        glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    } else {
        glClearColor(0.07f, 0.08f, 0.10f, 1.0f);
    }
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glDisable(GL_CULL_FACE); // material is double sided
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
}

void Renderer::drawCat(const std::vector<glm::mat4>& skinMatrices,
                       const glm::mat4& modelMatrix, const CameraSettings& camera) {
    Impl& s = *impl_;
    if (!s.modelUploaded || s.program == 0) {
        return;
    }

    const float aspect = static_cast<float>(s.viewportWidth) /
                         static_cast<float>(s.viewportHeight);
    const glm::mat4 projection =
        glm::perspective(glm::radians(camera.fovYDegrees), aspect, camera.nearZ,
                         camera.farZ);
    const glm::mat4 view = glm::lookAt(camera.eye, camera.target, camera.up);
    const glm::mat4 viewProjection = projection * view;

    std::array<glm::mat4, kMaxBones> bones;
    bones.fill(glm::mat4(1.0f));
    const std::size_t boneCount =
        std::min<std::size_t>(skinMatrices.size(), static_cast<std::size_t>(kMaxBones));
    for (std::size_t i = 0; i < boneCount; ++i) {
        bones[i] = skinMatrices[i];
    }

    glUseProgram(s.program);
    glUniformMatrix4fv(s.uViewProj, 1, GL_FALSE, glm::value_ptr(viewProjection));
    glUniformMatrix4fv(s.uModel, 1, GL_FALSE, glm::value_ptr(modelMatrix));
    glUniformMatrix4fv(s.uBones, kMaxBones, GL_FALSE, glm::value_ptr(bones[0]));
    glUniform3f(s.uCameraPos, camera.eye.x, camera.eye.y, camera.eye.z);

    glActiveTexture(GL_TEXTURE0);
    glUniform1i(s.uBaseColor, 0);
    for (const SubMesh& sub : s.subMeshes) {
        const bool face = sub.morphed && s.faceVao;
        glBindTexture(GL_TEXTURE_2D,
                      s.baseColorTextures[static_cast<std::size_t>(sub.texture)]);
        glBindVertexArray(face ? s.faceVao : s.vao);
        glDrawElementsBaseVertex(
            GL_TRIANGLES, static_cast<GLsizei>(sub.indexCount), GL_UNSIGNED_INT,
            reinterpret_cast<const void*>(sub.firstIndex * sizeof(std::uint32_t)),
            face ? -static_cast<GLint>(s.faceFirst) : 0);
    }
    glBindVertexArray(0);
    glBindTexture(GL_TEXTURE_2D, 0);
    glUseProgram(0);
}

void Renderer::drawShadow(const glm::vec3& center, float radiusX, float radiusZ,
                          const CameraSettings& camera, float opacity) {
    Impl& s = *impl_;
    if (s.shadowProgram == 0 || s.shadowTexture == 0 || opacity <= 0.0f) {
        return;
    }

    const float aspect = static_cast<float>(s.viewportWidth) /
                         static_cast<float>(s.viewportHeight);
    const glm::mat4 projection =
        glm::perspective(glm::radians(camera.fovYDegrees), aspect, camera.nearZ,
                         camera.farZ);
    const glm::mat4 view = glm::lookAt(camera.eye, camera.target, camera.up);
    const glm::mat4 viewProjection = projection * view;

    const glm::mat4 model =
        glm::translate(glm::mat4(1.0f), center) *
        glm::scale(glm::mat4(1.0f), glm::vec3(radiusX, 1.0f, radiusZ));

    glUseProgram(s.shadowProgram);
    glUniformMatrix4fv(s.uShadowViewProj, 1, GL_FALSE, glm::value_ptr(viewProjection));
    glUniformMatrix4fv(s.uShadowModel, 1, GL_FALSE, glm::value_ptr(model));
    glUniform1f(s.uShadowOpacity, glm::clamp(opacity, 0.0f, 1.0f));
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, s.shadowTexture);
    glUniform1i(s.uShadowTexture, 0);

    glDepthMask(GL_FALSE);
    glBindVertexArray(s.shadowVao);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glBindVertexArray(0);
    glDepthMask(GL_TRUE);
    glBindTexture(GL_TEXTURE_2D, 0);
    glUseProgram(0);
}

void Renderer::finish() { glFlush(); }

bool Renderer::readPixelsRGBA(std::vector<unsigned char>& out, int width, int height) {
    if (width <= 0 || height <= 0) {
        impl_->error = "readPixelsRGBA: invalid size";
        return false;
    }
    const std::size_t rowBytes = static_cast<std::size_t>(width) * 4u;
    std::vector<unsigned char> buffer(rowBytes * static_cast<std::size_t>(height));

    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, buffer.data());
    const GLenum glErr = glGetError();
    if (glErr != GL_NO_ERROR) {
        impl_->error = "glReadPixels failed: 0x" + std::to_string(glErr);
        return false;
    }

    out.resize(buffer.size());
    for (int y = 0; y < height; ++y) {
        const auto* source = buffer.data() + static_cast<std::size_t>(height - 1 - y) * rowBytes;
        auto* target = out.data() + static_cast<std::size_t>(y) * rowBytes;
        std::copy(source, source + rowBytes, target);
    }
    return true;
}

std::string Renderer::glInfo() const { return impl_->info; }

std::string Renderer::lastError() const { return impl_->error; }

} // namespace cm
