#pragma once

#include <glm/glm.hpp>

#include <cstdint>

namespace renderer {

// Pure-data per-frame viewing snapshot (ADR-0005: right-handed Y-up, Vulkan [0, 1] Reverse-Z).
struct RenderView {
    glm::vec3 cameraPosition{0.0f, 0.0f, 3.0f};
    glm::mat4 viewMatrix{1.0f};
    glm::mat4 projectionMatrix{1.0f};
    glm::mat4 viewProjectionMatrix{1.0f};
    glm::mat4 invViewProjectionMatrix{1.0f};
    uint32_t viewportWidth = 1280u;
    uint32_t viewportHeight = 720u;
    float nearPlane = 0.05f;
    float farPlane = 1000.0f;
    float exposure = 1.0f;
    glm::vec4 clearColor{0.04f, 0.05f, 0.08f, 1.0f};

    // Right-handed Y-up view matrix (camera looks down -Z in view space).
    [[nodiscard]] static glm::mat4 MakeLookAtRH(
        const glm::vec3& eye,
        const glm::vec3& target,
        const glm::vec3& up = glm::vec3(0.0f, 1.0f, 0.0f)) noexcept;

    // Right-handed Vulkan [0, 1] Reverse-Z perspective projection with Vulkan Y-flip:
    // z_view = -nearPlane -> z_ndc = 1.0; z_view = -farPlane -> z_ndc = 0.0.
    [[nodiscard]] static glm::mat4 MakeReverseZPerspectiveRH(
        float fovYRadians,
        float aspect,
        float nearPlane,
        float farPlane) noexcept;

    [[nodiscard]] static RenderView Create(
        const glm::vec3& eye,
        const glm::vec3& target,
        const glm::vec3& up,
        float fovYRadians,
        uint32_t viewportWidth,
        uint32_t viewportHeight,
        float nearPlane = 0.05f,
        float farPlane = 1000.0f,
        float exposure = 1.0f) noexcept;
};

} // namespace renderer
