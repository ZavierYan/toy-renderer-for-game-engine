#pragma once

#include <renderer/asset/mesh_desc.hpp>
#include <renderer/scene/render_view.hpp>

#include <glm/glm.hpp>

#include <cstdint>

namespace host {

// Interactive right-handed Y-up spherical orbit camera for mvp_host.
class OrbitCamera {
public:
    OrbitCamera() = default;

    void FrameAabb(const renderer::asset::Aabb& bounds) noexcept;
    void Reset() noexcept;

    void Orbit(float deltaX, float deltaY) noexcept;
    void Zoom(float scrollDelta) noexcept;
    void Pan(float deltaX, float deltaY) noexcept;

    [[nodiscard]] glm::vec3 GetEyePosition() const noexcept;
    [[nodiscard]] glm::vec3 GetTarget() const noexcept { return target_; }
    [[nodiscard]] float GetDistance() const noexcept { return distance_; }
    [[nodiscard]] float GetYaw() const noexcept { return yaw_; }
    [[nodiscard]] float GetPitch() const noexcept { return pitch_; }

    [[nodiscard]] renderer::RenderView BuildRenderView(
        uint32_t viewportWidth,
        uint32_t viewportHeight,
        float exposure = 1.0f) const noexcept;

private:
    glm::vec3 target_{0.0f, 0.0f, 0.0f};
    float yaw_ = 0.35f;
    float pitch_ = 0.22f;
    float distance_ = 3.0f;
    float fovYRadians_ = glm::radians(45.0f);
    float minDistance_ = 0.2f;
    float maxDistance_ = 500.0f;
    float sceneRadius_ = 1.0f;

    glm::vec3 defaultTarget_{0.0f, 0.0f, 0.0f};
    float defaultYaw_ = 0.35f;
    float defaultPitch_ = 0.22f;
    float defaultDistance_ = 3.0f;
};

} // namespace host
