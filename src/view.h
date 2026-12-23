#pragma once
// Window size and camera shared by the app and the headless stage tool.

#include <algorithm>
#include <cmath>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include "render.h"

namespace cm {

// Physical pixels. The space above the head is for speech bubbles.
constexpr int kWindowWidth = 540;
constexpr int kWindowHeight = 820;
constexpr float kMinZoom = 0.75f;
constexpr float kMaxZoom = 1.25f;
constexpr float kPixelsPerMetre = 258.0f; // at zoom 1

inline float pixelsPerMetre(float zoom) {
    return kPixelsPerMetre * std::clamp(zoom, kMinZoom, kMaxZoom);
}

// A slight three-quarter view. The feet stay on the window's bottom edge at
// every zoom, so she always stands on the edge of the screen.
inline CameraSettings makeCamera(float zoom) {
    const float half = 0.5f * static_cast<float>(kWindowHeight) / pixelsPerMetre(zoom);
    CameraSettings camera;
    const glm::vec3 direction = glm::normalize(glm::vec3(1.30f, 0.15f, 3.98f));
    const float distance = 5.0f;
    camera.target = glm::vec3(0.0f, half - 0.03f, 0.0f);
    camera.eye = camera.target + direction * distance;
    camera.fovYDegrees = glm::degrees(2.0f * std::atan(half / distance));
    return camera;
}

inline glm::vec2 projectToPixels(const glm::vec3& world, const CameraSettings& camera, int width,
                                 int height) {
    const float aspect = static_cast<float>(width) / static_cast<float>(height);
    const glm::vec4 clip =
        glm::perspective(glm::radians(camera.fovYDegrees), aspect, camera.nearZ, camera.farZ) *
        glm::lookAt(camera.eye, camera.target, camera.up) * glm::vec4(world, 1.0f);
    if (clip.w <= 1.0e-4f) {
        return {static_cast<float>(width) * 0.5f, static_cast<float>(height) * 0.5f};
    }
    return {(clip.x / clip.w * 0.5f + 0.5f) * static_cast<float>(width),
            (0.5f - clip.y / clip.w * 0.5f) * static_cast<float>(height)};
}

} // namespace cm
