#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>

namespace renderer::rhi {

template <typename Tag>
struct ResourceHandle {
    uint32_t index = 0;
    uint32_t generation = 0;

    [[nodiscard]] constexpr bool IsValid() const noexcept { return generation != 0u; }
    [[nodiscard]] explicit constexpr operator bool() const noexcept { return IsValid(); }
    constexpr bool operator==(const ResourceHandle&) const noexcept = default;
};

struct BufferTag {};
struct TextureTag {};
struct SamplerTag {};
struct ShaderModuleTag {};
struct PipelineLayoutTag {};
struct PipelineTag {};
struct DescriptorSetLayoutTag {};
struct DescriptorSetTag {};
struct QueryPoolTag {};
struct FenceTag {};
struct TimelineSemaphoreTag {};

using BufferHandle = ResourceHandle<BufferTag>;
using TextureHandle = ResourceHandle<TextureTag>;
using SamplerHandle = ResourceHandle<SamplerTag>;
using ShaderModuleHandle = ResourceHandle<ShaderModuleTag>;
using PipelineLayoutHandle = ResourceHandle<PipelineLayoutTag>;
using PipelineHandle = ResourceHandle<PipelineTag>;
using DescriptorSetLayoutHandle = ResourceHandle<DescriptorSetLayoutTag>;
using DescriptorSetHandle = ResourceHandle<DescriptorSetTag>;
using QueryPoolHandle = ResourceHandle<QueryPoolTag>;
using FenceHandle = ResourceHandle<FenceTag>;
using TimelineSemaphoreHandle = ResourceHandle<TimelineSemaphoreTag>;

} // namespace renderer::rhi

template <typename Tag>
struct std::hash<renderer::rhi::ResourceHandle<Tag>> {
    size_t operator()(const renderer::rhi::ResourceHandle<Tag>& handle) const noexcept {
        const uint64_t packed =
            (static_cast<uint64_t>(handle.generation) << 32u) | static_cast<uint64_t>(handle.index);
        return std::hash<uint64_t>{}(packed);
    }
};
