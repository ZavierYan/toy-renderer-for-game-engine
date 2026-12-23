#pragma once

#include <renderer/rhi/types.hpp>

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace renderer {

enum class ShaderValueType : uint8_t {
    Unknown = 0,
    Bool,
    Int,
    Uint,
    Float,
    Vec2,
    Vec3,
    Vec4,
    Mat3,
    Mat4,
    Texture2D,
    Sampler,
};

[[nodiscard]] std::string_view ToString(ShaderValueType type) noexcept;

struct ReflectedBinding {
    uint32_t set = 0;
    uint32_t binding = 0;
    std::string name;
    rhi::DescriptorType descriptorType = rhi::DescriptorType::UniformBuffer;
    uint32_t count = 1;
    rhi::ShaderStageFlags stageFlags = rhi::ShaderStageFlags::All;
    rhi::DescriptorBindingFlags bindingFlags = rhi::DescriptorBindingFlags::None;

    [[nodiscard]] bool operator==(const ReflectedBinding&) const noexcept = default;
};

struct ReflectedDescriptorSet {
    uint32_t setIndex = 0;
    std::vector<ReflectedBinding> bindings;
    bool hasUpdateAfterBind = false;

    [[nodiscard]] const ReflectedBinding* FindBinding(uint32_t bindingIndex) const noexcept;
    [[nodiscard]] const ReflectedBinding* FindBindingByName(std::string_view name) const noexcept;
    [[nodiscard]] bool operator==(const ReflectedDescriptorSet&) const noexcept = default;
};

struct ReflectedPushConstantRange {
    std::string name;
    uint32_t offset = 0;
    uint32_t size = 0;
    rhi::ShaderStageFlags stageFlags = rhi::ShaderStageFlags::All;

    [[nodiscard]] bool operator==(const ReflectedPushConstantRange&) const noexcept = default;
};

struct ReflectedVertexInput {
    uint32_t location = 0;
    std::string name;
    std::string semanticName;
    uint32_t semanticIndex = 0;
    rhi::Format format = rhi::Format::Unknown;

    [[nodiscard]] bool operator==(const ReflectedVertexInput&) const noexcept = default;
};

struct ReflectedMaterialParam {
    std::string name;
    ShaderValueType type = ShaderValueType::Unknown;
    uint32_t set = 2;
    uint32_t binding = 0;
    uint32_t byteOffset = 0;
    uint32_t byteSize = 0;

    [[nodiscard]] bool IsUniformData() const noexcept {
        return type != ShaderValueType::Unknown &&
               type != ShaderValueType::Texture2D &&
               type != ShaderValueType::Sampler;
    }

    [[nodiscard]] bool operator==(const ReflectedMaterialParam&) const noexcept = default;
};

struct ShaderReflection {
    std::vector<ReflectedDescriptorSet> descriptorSets;
    std::vector<ReflectedPushConstantRange> pushConstantRanges;
    std::vector<ReflectedVertexInput> vertexInputs;
    std::vector<ReflectedMaterialParam> materialParams;
    bool hasMaterialUniformBuffer = false;
    uint32_t materialUniformSet = 2;
    uint32_t materialUniformBinding = 0;
    uint32_t materialUniformBufferSize = 0;

    [[nodiscard]] const ReflectedDescriptorSet* FindSet(uint32_t setIndex) const noexcept;
    [[nodiscard]] const ReflectedMaterialParam* FindMaterialParam(std::string_view name) const noexcept;
    [[nodiscard]] bool HasEmptyVertexInput() const noexcept { return vertexInputs.empty(); }

    [[nodiscard]] rhi::DescriptorSetLayoutDesc BuildDescriptorSetLayoutDesc(
        uint32_t setIndex,
        std::string_view debugName = {}) const;

    // Validates vertex inputs against the glTF 2.0 standard slots:
    // location 0: POSITION (R32G32B32_SFLOAT)
    // location 1: NORMAL   (R32G32B32_SFLOAT)
    // location 2: TANGENT  (R32G32B32A32_SFLOAT)
    // location 3: TEXCOORD0 (R32G32_SFLOAT)
    // Empty vertex input (fullscreen passes) is also valid.
    [[nodiscard]] bool ValidateGltfVertexInputs(std::vector<std::string>* outErrors = nullptr) const;

    // Produces empty bindings/attributes for fullscreen passes, or standard interleaved
    // glTF vertex layout matching the reflected vertex input slots.
    void BuildGltfVertexInputLayout(
        std::vector<rhi::VertexBindingDesc>& outBindings,
        std::vector<rhi::VertexAttributeDesc>& outAttributes) const;

    void Serialize(std::vector<uint8_t>& outBytes) const;
    [[nodiscard]] static bool Deserialize(std::span<const uint8_t> bytes, ShaderReflection& outReflection);

    [[nodiscard]] bool operator==(const ShaderReflection&) const noexcept = default;
};

} // namespace renderer
