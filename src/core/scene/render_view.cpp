#include <renderer/scene/render_view.hpp>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>

namespace renderer {

glm::mat4 RenderView::MakeLookAtRH(
    const glm::vec3& eye,
    const glm::vec3& target,
    const glm::vec3& up) noexcept {
    return glm::lookAtRH(eye, target, up);
}

glm::mat4 RenderView::MakeReverseZPerspectiveRH(
    float fovYRadians,
    float aspect,
    float nearPlane,
    float farPlane) noexcept {
    const float safeAspect = std::max(aspect, 1e-4f);
    const float safeNear = std::max(nearPlane, 1e-5f);
    const float safeFar = std::max(farPlane, safeNear + 1e-3f);
    const float f = 1.0f / std::tan(fovYRadians * 0.5f);
    const float denom = safeFar - safeNear;

    glm::mat4 proj(0.0f);
    proj[0][0] = f / safeAspect;
    proj[1][1] = -f; // Vulkan clip-space Y-down flip (preserves CCW front-face for RH Y-up)
    proj[2][2] = safeNear / denom;
    proj[2][3] = -1.0f;
    proj[3][2] = (safeNear * safeFar) / denom;
    return proj;
}

RenderView RenderView::Create(
    const glm::vec3& eye,
    const glm::vec3& target,
    const glm::vec3& up,
    float fovYRadians,
    uint32_t viewportWidth,
    uint32_t viewportHeight,
    float nearPlane,
    float farPlane,
    float exposure) noexcept {
    RenderView view{};
    view.cameraPosition = eye;
    view.viewportWidth = std::max(1u, viewportWidth);
    view.viewportHeight = std::max(1u, viewportHeight);
    view.nearPlane = std::max(nearPlane, 1e-5f);
    view.farPlane = std::max(farPlane, view.nearPlane + 1e-3f);
    view.exposure = std::max(exposure, 1e-4f);

    const float aspect =
        static_cast<float>(view.viewportWidth) / static_cast<float>(view.viewportHeight);
    view.viewMatrix = MakeLookAtRH(eye, target, up);
    view.projectionMatrix = MakeReverseZPerspectiveRH(fovYRadians, aspect, view.nearPlane, view.farPlane);
    view.viewProjectionMatrix = view.projectionMatrix * view.viewMatrix;
    view.invViewProjectionMatrix = glm::inverse(view.viewProjectionMatrix);
    return view;
}

} // namespace renderer
