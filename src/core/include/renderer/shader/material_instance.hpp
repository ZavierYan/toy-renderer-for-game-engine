#pragma once

#include <renderer/rhi/diagnostics.hpp>
#include <renderer/rhi/rhi.hpp>
#include <renderer/shader/material.hpp>

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace renderer {

enum class SamplerPreset : uint8_t {
    LinearClamp = 0,
    LinearRepeat,
    NearestClamp,
    NearestRepeat,
    AnisoRepeat,
    Count,
};

class ImmutableSamplerPool {
public:
    explicit ImmutableSamplerPool(rhi::RhiDevice& device);
    ~ImmutableSamplerPool();

    ImmutableSamplerPool(const ImmutableSamplerPool&) = delete;
    ImmutableSamplerPool& operator=(const ImmutableSamplerPool&) = delete;

    [[nodiscard]] rhi::SamplerHandle Get(SamplerPreset preset) const noexcept;

private:
    rhi::RhiDevice& device_;
    std::array<rhi::SamplerHandle, static_cast<size_t>(SamplerPreset::Count)> samplers_{};
};

struct MaterialRebuildStats {
    uint32_t preservedUniformParams = 0u;
    uint32_t preservedResourceParams = 0u;
    uint32_t droppedIncompatibleParams = 0u;
};

class MaterialInstance {
public:
    MaterialInstance(
        rhi::RhiDevice& device,
        std::shared_ptr<Material> material,
        uint32_t framesInFlight = 2u,
        rhi::DiagnosticSink* diagnostics = nullptr,
        ImmutableSamplerPool* samplerPool = nullptr,
        PassTag primaryPass = PassTag::MainForward);
    ~MaterialInstance();

    MaterialInstance(const MaterialInstance&) = delete;
    MaterialInstance& operator=(const MaterialInstance&) = delete;

    bool SetBool(std::string_view name, bool value);
    bool SetInt(std::string_view name, int32_t value);
    bool SetUint(std::string_view name, uint32_t value);
    bool SetFloat(std::string_view name, float value);
    bool SetVec2(std::string_view name, const glm::vec2& value);
    bool SetVec3(std::string_view name, const glm::vec3& value);
    bool SetVec4(std::string_view name, const glm::vec4& value);
    bool SetMat3(std::string_view name, const glm::mat3& value);
    bool SetMat4(std::string_view name, const glm::mat4& value);

    bool SetTexture(
        std::string_view name,
        rhi::TextureHandle texture,
        SamplerPreset samplerPreset = SamplerPreset::LinearRepeat);
    bool SetTexture(
        std::string_view name,
        rhi::TextureHandle texture,
        rhi::SamplerHandle customSampler);
    bool SetSampler(std::string_view name, rhi::SamplerHandle sampler);
    bool SetSampler(std::string_view name, SamplerPreset preset);

    // Syncs dirty CPU shadow buffer & Set 2 descriptor bindings for the active frame slot.
    void SyncFrameSlot(uint32_t frameSlot);

    [[nodiscard]] bool IsSlotDirty(uint32_t frameSlot) const noexcept;
    [[nodiscard]] rhi::DescriptorSetHandle GetDescriptorSet(uint32_t frameSlot) const noexcept;
    [[nodiscard]] rhi::BufferHandle GetUniformBuffer(uint32_t frameSlot) const noexcept;
    [[nodiscard]] std::span<const uint8_t> GetShadowBuffer() const noexcept { return shadowBuffer_; }
    [[nodiscard]] const std::shared_ptr<Material>& GetMaterial() const noexcept { return material_; }
    [[nodiscard]] const std::shared_ptr<ShaderProgram>& GetPrimaryProgram() const noexcept { return primaryProgram_; }
    [[nodiscard]] PassTag GetPrimaryPass() const noexcept { return primaryPass_; }
    [[nodiscard]] uint32_t GetFramesInFlight() const noexcept { return framesInFlight_; }

    // Rebuilds per-frame UBOs and Set 2 descriptors for a hot-reloaded ShaderProgram,
    // preserving type-compatible parameters by name and retiring old GPU resources safely.
    MaterialRebuildStats RebuildForProgram(std::shared_ptr<ShaderProgram> newProgram);

    void SetBufferRetireCallback(std::function<void(rhi::BufferHandle)> callback);
    void SetDescriptorPoolRetireCallback(
        std::function<void(std::unique_ptr<rhi::RhiDescriptorPool>)> callback);

private:
    void InitializeResourcesForProgram();
    void RetireActiveResources();
    struct FrameSlotState {
        rhi::BufferHandle uniformBuffer{};
        rhi::DescriptorSetHandle descriptorSet{};
        bool uniformDirty = false;
        bool descriptorDirty = false;
    };

    bool SetUniformRaw(
        std::string_view name,
        ShaderValueType expectedType,
        const void* data,
        size_t dataSize);

    void EmitDiagnostic(rhi::DiagnosticSeverity severity, std::string_view message) const;
    [[nodiscard]] const ShaderReflection* GetPrimaryReflection() const noexcept;

    rhi::RhiDevice& device_;
    std::shared_ptr<Material> material_;
    std::shared_ptr<ShaderProgram> primaryProgram_;
    PassTag primaryPass_ = PassTag::MainForward;
    uint32_t framesInFlight_ = 2u;
    rhi::DiagnosticSink* diagnostics_ = nullptr;
    ImmutableSamplerPool* samplerPool_ = nullptr;
    std::unique_ptr<ImmutableSamplerPool> ownedSamplerPool_;

    std::vector<uint8_t> shadowBuffer_;
    std::unique_ptr<rhi::RhiDescriptorPool> descriptorPool_;
    std::vector<FrameSlotState> frameSlots_;

    std::unordered_map<uint32_t, rhi::TextureHandle> boundTextures_;
    std::unordered_map<uint32_t, rhi::SamplerHandle> boundSamplers_;

    std::function<void(rhi::BufferHandle)> retireBufferCallback_;
    std::function<void(std::unique_ptr<rhi::RhiDescriptorPool>)> retireDescriptorPoolCallback_;
};

} // namespace renderer
