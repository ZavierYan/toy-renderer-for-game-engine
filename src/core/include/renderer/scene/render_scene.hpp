#pragma once

#include <renderer/asset/mesh_desc.hpp>
#include <renderer/frame/thread_affinity.hpp>
#include <renderer/rhi/handle.hpp>
#include <renderer/rhi/handle_pool.hpp>
#include <renderer/scene/mesh.hpp>
#include <renderer/scene/render_view.hpp>
#include <renderer/shader/material.hpp>
#include <renderer/shader/material_instance.hpp>

#include <glm/glm.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace renderer {

struct RenderObjectTag {};
using RenderObjectHandle = rhi::ResourceHandle<RenderObjectTag>;

enum class LightType : uint8_t {
    Directional = 0,
    Point,
    Spot,
};

struct LightDesc {
    LightType type = LightType::Directional;
    // Direction the light rays travel in world space (from light toward scene).
    glm::vec3 direction{-0.45f, -0.78f, -0.43f};
    glm::vec3 color{1.0f, 0.97f, 0.92f};
    float intensity = 3.2f;
};

struct SceneEnvironment {
    LightDesc mainLight{};
    glm::vec3 ambientColor{0.18f, 0.22f, 0.30f};
    float ambientIntensity = 0.28f;
};

// 16-byte std430-aligned per-object GPU transform record (Set 0 StructuredBuffer<ObjectData>).
struct alignas(16) ObjectData {
    glm::mat4 worldMatrix{1.0f};
    glm::mat4 normalMatrix{1.0f};
};
static_assert(sizeof(ObjectData) == 128u, "ObjectData must be 128 bytes (16-byte std430 aligned)");
static_assert(alignof(ObjectData) == 16u, "ObjectData must be 16-byte aligned");

// 16-byte std140/std430-aligned per-frame uniform block (Set 0 ConstantBuffer<FrameUniforms>).
struct alignas(16) FrameUniforms {
    glm::mat4 viewProj{1.0f};
    glm::mat4 invViewProj{1.0f};
    glm::vec4 cameraPosExposure{0.0f, 0.0f, 3.0f, 1.0f};    // xyz = cameraPos, w = exposure
    glm::vec4 lightDirIntensity{0.45f, 0.78f, 0.43f, 3.2f}; // xyz = L (toward light), w = intensity
    glm::vec4 lightColorAmbient{1.0f, 0.97f, 0.92f, 0.28f}; // xyz = lightColor, w = ambientIntensity
    glm::vec4 ambientColorPad{0.18f, 0.22f, 0.30f, 0.0f};   // xyz = ambientColor, w = reserved
};
static_assert(sizeof(FrameUniforms) == 192u, "FrameUniforms must be 192 bytes");
static_assert(alignof(FrameUniforms) == 16u, "FrameUniforms must be 16-byte aligned");

// Minimal 16-byte per-draw push constant payload (ADR-0005).
struct DrawPushConstants {
    uint32_t objectIndex = 0u;
    uint32_t _pad0 = 0u;
    uint32_t _pad1 = 0u;
    uint32_t _pad2 = 0u;
};
static_assert(sizeof(DrawPushConstants) == 16u, "DrawPushConstants must be 16 bytes");

struct RenderObjectDesc {
    std::string name;
    const Mesh* mesh = nullptr;
    glm::mat4 worldMatrix{1.0f};
    std::vector<MaterialInstance*> materialSlots;
    MaterialInstance* overrideMaterial = nullptr;
    bool visible = true;
};

struct DrawItem {
    RenderObjectHandle objectHandle{};
    uint32_t objectIndex = 0u;
    const Mesh* mesh = nullptr;
    uint32_t submeshIndex = 0u;
    MaterialInstance* materialInstance = nullptr;
    RenderBucket bucket = RenderBucket::Opaque;
    uint64_t sortKey = 0u;
};

struct ExtractedDrawList {
    std::vector<DrawItem> drawItems;
    std::vector<ObjectData> objectData;
};

// Flat retained RenderScene holding non-owning Mesh/MaterialInstance references (ADR-0005).
class RenderScene {
public:
    RenderScene() = default;
    ~RenderScene() = default;

    RenderScene(const RenderScene&) = delete;
    RenderScene& operator=(const RenderScene&) = delete;

    [[nodiscard]] RenderObjectHandle AddObject(const RenderObjectDesc& desc);
    bool RemoveObject(RenderObjectHandle handle);
    [[nodiscard]] bool IsAlive(RenderObjectHandle handle) const noexcept;

    bool SetWorldMatrix(RenderObjectHandle handle, const glm::mat4& worldMatrix);
    bool SetMaterialSlot(RenderObjectHandle handle, uint32_t slotIndex, MaterialInstance* materialInstance);
    bool SetOverrideMaterial(RenderObjectHandle handle, MaterialInstance* overrideMaterial);
    bool SetVisible(RenderObjectHandle handle, bool visible);

    void SetGlobalOverrideMaterial(MaterialInstance* overrideMaterial) noexcept;
    [[nodiscard]] MaterialInstance* GetGlobalOverrideMaterial() const noexcept {
        return globalOverrideMaterial_;
    }

    void SetEnvironment(const SceneEnvironment& env) noexcept;
    [[nodiscard]] const SceneEnvironment& GetEnvironment() const noexcept { return environment_; }
    [[nodiscard]] SceneEnvironment& GetEnvironment() noexcept;

    void BindOwnerThread() noexcept { threadAffinity_.BindCurrentThread(); }

    [[nodiscard]] uint32_t GetObjectCount() const noexcept { return objects_.LiveCount(); }
    [[nodiscard]] asset::Aabb ComputeWorldBounds() const noexcept;

    [[nodiscard]] FrameUniforms BuildFrameUniforms(const RenderView& view) const noexcept;

    [[nodiscard]] ExtractedDrawList ExtractDrawItems(
        const RenderView& view,
        PassTag pass = PassTag::MainForward) const;

    void Clear();

private:
    struct RenderObjectEntry {
        std::string name;
        const Mesh* mesh = nullptr;
        glm::mat4 worldMatrix{1.0f};
        std::vector<MaterialInstance*> materialSlots;
        MaterialInstance* overrideMaterial = nullptr;
        bool visible = true;
    };

    rhi::HandlePool<RenderObjectHandle, RenderObjectEntry> objects_;
    MaterialInstance* globalOverrideMaterial_ = nullptr;
    SceneEnvironment environment_{};
    frame::ThreadAffinityGuard threadAffinity_{};
};

} // namespace renderer
