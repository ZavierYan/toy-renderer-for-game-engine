#pragma once

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#ifdef DeviceCapabilities
#undef DeviceCapabilities
#endif
#ifdef CreateSemaphore
#undef CreateSemaphore
#endif
#endif

#include <volk.h>

#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4100 4127 4189 4324)
#endif
#define VMA_STATIC_VULKAN_FUNCTIONS 0
#define VMA_DYNAMIC_VULKAN_FUNCTIONS 1
#include <vk_mem_alloc.h>
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

#include <renderer/rhi/types.hpp>

#include <string>
#include <string_view>

namespace renderer::rhi::vk {

[[nodiscard]] inline VkFormat ToVkFormat(Format format) noexcept {
    switch (format) {
    case Format::R8_UNORM: return VK_FORMAT_R8_UNORM;
    case Format::R8G8_UNORM: return VK_FORMAT_R8G8_UNORM;
    case Format::R8G8B8A8_UNORM: return VK_FORMAT_R8G8B8A8_UNORM;
    case Format::R8G8B8A8_SRGB: return VK_FORMAT_R8G8B8A8_SRGB;
    case Format::B8G8R8A8_UNORM: return VK_FORMAT_B8G8R8A8_UNORM;
    case Format::B8G8R8A8_SRGB: return VK_FORMAT_B8G8R8A8_SRGB;
    case Format::R16G16B16A16_SFLOAT: return VK_FORMAT_R16G16B16A16_SFLOAT;
    case Format::R32G32_SFLOAT: return VK_FORMAT_R32G32_SFLOAT;
    case Format::R32G32B32_SFLOAT: return VK_FORMAT_R32G32B32_SFLOAT;
    case Format::R32G32B32A32_SFLOAT: return VK_FORMAT_R32G32B32A32_SFLOAT;
    case Format::D32_SFLOAT: return VK_FORMAT_D32_SFLOAT;
    case Format::D24_UNORM_S8_UINT: return VK_FORMAT_D24_UNORM_S8_UINT;
    case Format::Unknown:
    default:
        return VK_FORMAT_UNDEFINED;
    }
}

[[nodiscard]] inline Format FromVkFormat(VkFormat format) noexcept {
    switch (format) {
    case VK_FORMAT_R8_UNORM: return Format::R8_UNORM;
    case VK_FORMAT_R8G8_UNORM: return Format::R8G8_UNORM;
    case VK_FORMAT_R8G8B8A8_UNORM: return Format::R8G8B8A8_UNORM;
    case VK_FORMAT_R8G8B8A8_SRGB: return Format::R8G8B8A8_SRGB;
    case VK_FORMAT_B8G8R8A8_UNORM: return Format::B8G8R8A8_UNORM;
    case VK_FORMAT_B8G8R8A8_SRGB: return Format::B8G8R8A8_SRGB;
    case VK_FORMAT_R16G16B16A16_SFLOAT: return Format::R16G16B16A16_SFLOAT;
    case VK_FORMAT_R32G32_SFLOAT: return Format::R32G32_SFLOAT;
    case VK_FORMAT_R32G32B32_SFLOAT: return Format::R32G32B32_SFLOAT;
    case VK_FORMAT_R32G32B32A32_SFLOAT: return Format::R32G32B32A32_SFLOAT;
    case VK_FORMAT_D32_SFLOAT: return Format::D32_SFLOAT;
    case VK_FORMAT_D24_UNORM_S8_UINT: return Format::D24_UNORM_S8_UINT;
    default:
        return Format::Unknown;
    }
}

[[nodiscard]] inline bool IsDepthFormat(Format format) noexcept {
    return format == Format::D32_SFLOAT || format == Format::D24_UNORM_S8_UINT;
}

[[nodiscard]] inline VkImageAspectFlags GetImageAspectFlags(Format format) noexcept {
    if (format == Format::D32_SFLOAT) {
        return VK_IMAGE_ASPECT_DEPTH_BIT;
    }
    if (format == Format::D24_UNORM_S8_UINT) {
        return VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
    }
    return VK_IMAGE_ASPECT_COLOR_BIT;
}

[[nodiscard]] inline VkShaderStageFlags ToVkShaderStageFlags(ShaderStageFlags flags) noexcept {
    VkShaderStageFlags result = 0;
    if (HasFlag(flags, ShaderStageFlags::Vertex)) {
        result |= VK_SHADER_STAGE_VERTEX_BIT;
    }
    if (HasFlag(flags, ShaderStageFlags::Fragment)) {
        result |= VK_SHADER_STAGE_FRAGMENT_BIT;
    }
    if (HasFlag(flags, ShaderStageFlags::Compute)) {
        result |= VK_SHADER_STAGE_COMPUTE_BIT;
    }
    return result;
}

[[nodiscard]] inline VkShaderStageFlagBits ToVkShaderStage(ShaderStage stage) noexcept {
    switch (stage) {
    case ShaderStage::Vertex: return VK_SHADER_STAGE_VERTEX_BIT;
    case ShaderStage::Fragment: return VK_SHADER_STAGE_FRAGMENT_BIT;
    case ShaderStage::Compute: return VK_SHADER_STAGE_COMPUTE_BIT;
    default: return VK_SHADER_STAGE_VERTEX_BIT;
    }
}

[[nodiscard]] inline VkDescriptorType ToVkDescriptorType(DescriptorType type) noexcept {
    switch (type) {
    case DescriptorType::UniformBuffer: return VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    case DescriptorType::StorageBuffer: return VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    case DescriptorType::SampledImage: return VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    case DescriptorType::CombinedImageSampler: return VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    case DescriptorType::Sampler: return VK_DESCRIPTOR_TYPE_SAMPLER;
    case DescriptorType::StorageImage: return VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    default: return VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    }
}

[[nodiscard]] inline VkFilter ToVkFilter(FilterMode mode) noexcept {
    return (mode == FilterMode::Nearest) ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
}

[[nodiscard]] inline VkSamplerMipmapMode ToVkMipmapMode(MipmapMode mode) noexcept {
    return (mode == MipmapMode::Nearest) ? VK_SAMPLER_MIPMAP_MODE_NEAREST : VK_SAMPLER_MIPMAP_MODE_LINEAR;
}

[[nodiscard]] inline VkSamplerAddressMode ToVkAddressMode(AddressMode mode) noexcept {
    switch (mode) {
    case AddressMode::Repeat: return VK_SAMPLER_ADDRESS_MODE_REPEAT;
    case AddressMode::MirroredRepeat: return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
    case AddressMode::ClampToEdge: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    case AddressMode::ClampToBorder: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    default: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    }
}

[[nodiscard]] inline VkAttachmentLoadOp ToVkLoadOp(LoadOp op) noexcept {
    switch (op) {
    case LoadOp::Load: return VK_ATTACHMENT_LOAD_OP_LOAD;
    case LoadOp::Clear: return VK_ATTACHMENT_LOAD_OP_CLEAR;
    case LoadOp::DontCare: return VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    default: return VK_ATTACHMENT_LOAD_OP_CLEAR;
    }
}

[[nodiscard]] inline VkAttachmentStoreOp ToVkStoreOp(StoreOp op) noexcept {
    switch (op) {
    case StoreOp::Store: return VK_ATTACHMENT_STORE_OP_STORE;
    case StoreOp::DontCare: return VK_ATTACHMENT_STORE_OP_DONT_CARE;
    default: return VK_ATTACHMENT_STORE_OP_STORE;
    }
}

[[nodiscard]] inline VkPrimitiveTopology ToVkTopology(PrimitiveTopology topo) noexcept {
    switch (topo) {
    case PrimitiveTopology::TriangleList: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    case PrimitiveTopology::TriangleStrip: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
    case PrimitiveTopology::LineList: return VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
    case PrimitiveTopology::PointList: return VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
    default: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    }
}

[[nodiscard]] inline VkCullModeFlags ToVkCullMode(CullMode mode) noexcept {
    switch (mode) {
    case CullMode::None: return VK_CULL_MODE_NONE;
    case CullMode::Front: return VK_CULL_MODE_FRONT_BIT;
    case CullMode::Back: return VK_CULL_MODE_BACK_BIT;
    default: return VK_CULL_MODE_BACK_BIT;
    }
}

[[nodiscard]] inline VkFrontFace ToVkFrontFace(FrontFace face) noexcept {
    return (face == FrontFace::Clockwise) ? VK_FRONT_FACE_CLOCKWISE : VK_FRONT_FACE_COUNTER_CLOCKWISE;
}

[[nodiscard]] inline VkCompareOp ToVkCompareOp(CompareOp op) noexcept {
    switch (op) {
    case CompareOp::Never: return VK_COMPARE_OP_NEVER;
    case CompareOp::Less: return VK_COMPARE_OP_LESS;
    case CompareOp::Equal: return VK_COMPARE_OP_EQUAL;
    case CompareOp::LessOrEqual: return VK_COMPARE_OP_LESS_OR_EQUAL;
    case CompareOp::Greater: return VK_COMPARE_OP_GREATER;
    case CompareOp::NotEqual: return VK_COMPARE_OP_NOT_EQUAL;
    case CompareOp::GreaterOrEqual: return VK_COMPARE_OP_GREATER_OR_EQUAL;
    case CompareOp::Always: return VK_COMPARE_OP_ALWAYS;
    default: return VK_COMPARE_OP_GREATER_OR_EQUAL;
    }
}

struct SyncStateMapping {
    VkPipelineStageFlags2 stageMask = VK_PIPELINE_STAGE_2_NONE;
    VkAccessFlags2 accessMask = VK_ACCESS_2_NONE;
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
};

[[nodiscard]] inline SyncStateMapping MapResourceState(ResourceState state, bool isSource) noexcept {
    switch (state) {
    case ResourceState::Undefined:
        return SyncStateMapping{
            isSource ? VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT : VK_PIPELINE_STAGE_2_NONE,
            VK_ACCESS_2_NONE,
            VK_IMAGE_LAYOUT_UNDEFINED,
        };
    case ResourceState::Common:
        return SyncStateMapping{
            VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
            isSource ? (VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT)
                     : (VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT),
            VK_IMAGE_LAYOUT_GENERAL,
        };
    case ResourceState::VertexBuffer:
        return SyncStateMapping{
            VK_PIPELINE_STAGE_2_VERTEX_ATTRIBUTE_INPUT_BIT,
            VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT,
            VK_IMAGE_LAYOUT_GENERAL,
        };
    case ResourceState::IndexBuffer:
        return SyncStateMapping{
            VK_PIPELINE_STAGE_2_INDEX_INPUT_BIT,
            VK_ACCESS_2_INDEX_READ_BIT,
            VK_IMAGE_LAYOUT_GENERAL,
        };
    case ResourceState::UniformBuffer:
        return SyncStateMapping{
            VK_PIPELINE_STAGE_2_ALL_GRAPHICS_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
            VK_ACCESS_2_UNIFORM_READ_BIT,
            VK_IMAGE_LAYOUT_GENERAL,
        };
    case ResourceState::ShaderRead:
        return SyncStateMapping{
            VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
                VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
            VK_ACCESS_2_SHADER_READ_BIT,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        };
    case ResourceState::ShaderWrite:
        return SyncStateMapping{
            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
            VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_SHADER_READ_BIT,
            VK_IMAGE_LAYOUT_GENERAL,
        };
    case ResourceState::ColorAttachment:
        return SyncStateMapping{
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT,
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        };
    case ResourceState::DepthStencilRead:
        return SyncStateMapping{
            VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
            VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT,
            VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
        };
    case ResourceState::DepthStencilWrite:
        return SyncStateMapping{
            VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
            VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT,
            VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
        };
    case ResourceState::TransferSrc:
        return SyncStateMapping{
            VK_PIPELINE_STAGE_2_TRANSFER_BIT,
            VK_ACCESS_2_TRANSFER_READ_BIT,
            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        };
    case ResourceState::TransferDst:
        return SyncStateMapping{
            VK_PIPELINE_STAGE_2_TRANSFER_BIT,
            VK_ACCESS_2_TRANSFER_WRITE_BIT,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        };
    case ResourceState::IndirectArgument:
        return SyncStateMapping{
            VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT,
            VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT,
            VK_IMAGE_LAYOUT_GENERAL,
        };
    case ResourceState::Present:
        return SyncStateMapping{
            isSource ? VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT : VK_PIPELINE_STAGE_2_NONE,
            VK_ACCESS_2_NONE,
            VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
        };
    default:
        return SyncStateMapping{};
    }
}

inline void SetDebugObjectName(
    VkDevice device,
    VkObjectType objectType,
    uint64_t objectHandle,
    std::string_view name,
    bool enableDebugUtils) {
#if defined(RENDERER_ENABLE_DEBUG_UTILS) && RENDERER_ENABLE_DEBUG_UTILS
    if (!enableDebugUtils || name.empty() || vkSetDebugUtilsObjectNameEXT == nullptr || objectHandle == 0u) {
        return;
    }
    const std::string nullTerminated(name);
    VkDebugUtilsObjectNameInfoEXT nameInfo{};
    nameInfo.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_OBJECT_NAME_INFO_EXT;
    nameInfo.objectType = objectType;
    nameInfo.objectHandle = objectHandle;
    nameInfo.pObjectName = nullTerminated.c_str();
    vkSetDebugUtilsObjectNameEXT(device, &nameInfo);
#else
    (void)device;
    (void)objectType;
    (void)objectHandle;
    (void)name;
    (void)enableDebugUtils;
#endif
}

} // namespace renderer::rhi::vk
