#include "orbit_camera.hpp"

#include <algorithm>
#include <cmath>

namespace host {

namespace {

constexpr float kMaxPitch = glm::radians(85.0f);
constexpr float kOrbitSensitivity = 0.0065f;
constexpr float kPanSensitivity = 0.0018f;

} // namespace

void OrbitCamera::FrameAabb(const renderer::asset::Aabb& bounds) noexcept {
    if (!bounds.IsValid()) {
        defaultTarget_ = glm::vec3(0.0f);
        sceneRadius_ = 1.0f;
        defaultDistance_ = 3.0f;
    } else {
        defaultTarget_ = bounds.Center();
        sceneRadius_ = std::max(bounds.Radius(), 0.05f);
        const float halfSin = std::sin(fovYRadians_ * 0.5f);
        defaultDistance_ = std::max((sceneRadius_ / std::max(halfSin, 0.1f)) * 1.2f, 0.25f);
    }

    minDistance_ = std::max(sceneRadius_ * 0.15f, 0.05f);
    maxDistance_ = std::max(sceneRadius_ * 40.0f, 50.0f);
    defaultYaw_ = 0.35f;
    defaultPitch_ = 0.22f;
    Reset();
}

void OrbitCamera::Reset() noexcept {
    target_ = defaultTarget_;
    yaw_ = defaultYaw_;
    pitch_ = defaultPitch_;
    distance_ = std::clamp(defaultDistance_, minDistance_, maxDistance_);
}

void OrbitCamera::Orbit(float deltaX, float deltaY) noexcept {
    yaw_ -= deltaX * kOrbitSensitivity;
    pitch_ = std::clamp(pitch_ + deltaY * kOrbitSensitivity, -kMaxPitch, kMaxPitch);
}

void OrbitCamera::Zoom(float scrollDelta) noexcept {
    if (scrollDelta == 0.0f) {
        return;
    }
    const float factor = std::pow(0.88f, scrollDelta);
    distance_ = std::clamp(distance_ * factor, minDistance_, maxDistance_);
}

void OrbitCamera::Pan(float deltaX, float deltaY) noexcept {
    const glm::vec3 eye = GetEyePosition();
    const glm::vec3 forward = glm::normalize(target_ - eye);
    const glm::vec3 worldUp(0.0f, 1.0f, 0.0f);
    const glm::vec3 right = glm::normalize(glm::cross(forward, worldUp));
    const glm::vec3 up = glm::normalize(glm::cross(right, forward));

    const float scale = distance_ * kPanSensitivity;
    target_ -= right * (deltaX * scale);
    target_ += up * (deltaY * scale);
}

glm::vec3 OrbitCamera::GetEyePosition() const noexcept {
    const float cosPitch = std::cos(pitch_);
    const glm::vec3 offset{
        std::sin(yaw_) * cosPitch,
        std::sin(pitch_),
        std::cos(yaw_) * cosPitch,
    };
    return target_ + offset * distance_;
}

renderer::RenderView OrbitCamera::BuildRenderView(
    uint32_t viewportWidth,
    uint32_t viewportHeight,
    float exposure) const noexcept {
    const float nearPlane = std::clamp(distance_ * 0.01f, 0.01f, 1.0f);
    const float farPlane = std::max(distance_ + sceneRadius_ * 20.0f, nearPlane + 100.0f);
    return renderer::RenderView::Create(
        GetEyePosition(),
        target_,
        glm::vec3(0.0f, 1.0f, 0.0f),
        fovYRadians_,
        viewportWidth,
        viewportHeight,
        nearPlane,
        farPlane,
        exposure);
}

} // namespace host
