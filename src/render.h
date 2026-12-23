#pragma once
// Skinned-mesh renderer. All methods require a current OpenGL 3.3 core context
// on the calling thread. Contract: do not change signatures unilaterally.

#include <string>
#include <vector>

#include <glm/glm.hpp>

#include "model.h"

namespace cm {

struct CameraSettings {
    glm::vec3 eye{0.0f, 1.05f, 3.4f};
    glm::vec3 target{0.0f, 0.88f, 0.0f};
    glm::vec3 up{0.0f, 1.0f, 0.0f};
    float fovYDegrees = 32.0f;
    float nearZ = 0.05f;
    float farZ = 50.0f;
};

class Renderer {
public:
    Renderer();
    ~Renderer();
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    bool init(std::string* error);
    void shutdown();

    bool uploadModel(const Model& model, std::string* error);
    bool hasModel() const;

    void setViewport(int width, int height);

    // Clears color (transparent ? alpha 0 : dark studio backdrop) and depth.
    void beginFrame(bool transparent);

    // Face shape weights in Model::morphTargets() order; uploads only on change.
    void setMorphWeights(const std::vector<float>& weights);

    // Draws the skinned cat. skinMatrices.size() == model.skinJoints().size().
    void drawCat(const std::vector<glm::mat4>& skinMatrices,
                 const glm::mat4& modelMatrix,
                 const CameraSettings& camera);

    // Soft radial contact shadow in the XZ plane at y ~= 0.001.
    void drawShadow(const glm::vec3& center, float radiusX, float radiusZ,
                    const CameraSettings& camera, float opacity);

    void finish();

    // Reads the current default framebuffer. Row 0 is the top row in `out`.
    bool readPixelsRGBA(std::vector<unsigned char>& out, int width, int height);

    std::string glInfo() const;
    std::string lastError() const;

private:
    void releaseModel();
    void uploadFace();

    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace cm
