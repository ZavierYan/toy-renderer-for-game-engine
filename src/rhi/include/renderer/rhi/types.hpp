#pragma once

#include <renderer/rhi/diagnostics.hpp>
#include <renderer/rhi/handle.hpp>

#include <array>
#include <cstdint>
#include <string_view>
#include <vector>

namespace renderer::rhi {

enum class QueueType : uint8_t {
    Graphics = 0,
    Compute,
    Transfer,
};

enum class MemoryUsage : uint8_t {
    GpuOnly = 0,
    CpuToGpu,
    GpuToCpu,
};

enum class Format : uint16_t {
    Unknown = 0,
    R8_UNORM,
    R8G8_UNORM,
    R8G8B8A8_UNORM,
    R8G8B8A8_SRGB,
    B8G8R8A8_UNORM,
    B8G8R8A8_SRGB,
    R16G16B16A16_SFLOAT,
    R32G32_SFLOAT,
    R32G32B32_SFLOAT,
    R32G32B32A32_SFLOAT,
    D32_SFLOAT,
    D24_UNORM_S8_UINT,
};

enum class BufferUsageFlags : uint32_t {
    None = 0u,
    Vertex = 1u << 0u,
    Index = 1u << 1u,
    Uniform = 1u << 2u,
    Storage = 1u << 3u,
    Indirect = 1u << 4u,
    TransferSrc = 1u << 5u,
    TransferDst = 1u << 6u,
};

[[nodiscard]] constexpr BufferUsageFlags operator|(BufferUsageFlags a, BufferUsageFlags b) noexcept {
    return static_cast<BufferUsageFlags>(static_cast<uint32_t>(a) | static_cast<uint32_t>(b));
}

[[nodiscard]] constexpr BufferUsageFlags operator&(BufferUsageFlags a, BufferUsageFlags b) noexcept {
    return static_cast<BufferUsageFlags>(static_cast<uint32_t>(a) & static_cast<uint32_t>(b));
}

[[nodiscard]] constexpr bool HasFlag(BufferUsageFlags value, BufferUsageFlags flag) noexcept {
    return static_cast<uint32_t>(value & flag) != 0u;
}

enum class TextureUsageFlags : uint32_t {
    None = 0u,
    Sampled = 1u << 0u,
    Storage = 1u << 1u,
    ColorAttachment = 1u << 2u,
    DepthStencilAttachment = 1u << 3u,
    TransferSrc = 1u << 4u,
    TransferDst = 1u << 5u,
};

[[nodiscard]] constexpr TextureUsageFlags operator|(TextureUsageFlags a, TextureUsageFlags b) noexcept {
    return static_cast<TextureUsageFlags>(static_cast<uint32_t>(a) | static_cast<uint32_t>(b));
}

[[nodiscard]] constexpr TextureUsageFlags operator&(TextureUsageFlags a, TextureUsageFlags b) noexcept {
    return static_cast<TextureUsageFlags>(static_cast<uint32_t>(a) & static_cast<uint32_t>(b));
}

[[nodiscard]] constexpr bool HasFlag(TextureUsageFlags value, TextureUsageFlags flag) noexcept {
    return static_cast<uint32_t>(value & flag) != 0u;
}

enum class ResourceState : uint8_t {
    Undefined = 0,
    Common,
    VertexBuffer,
    IndexBuffer,
    UniformBuffer,
    ShaderRead,
    ShaderWrite,
    ColorAttachment,
    DepthStencilRead,
    DepthStencilWrite,
    TransferSrc,
    TransferDst,
    Present,
};

enum class IndexType : uint8_t {
    Uint16 = 0,
    Uint32,
};

enum class LoadOp : uint8_t {
    Load = 0,
    Clear,
    DontCare,
};

enum class StoreOp : uint8_t {
    Store = 0,
    DontCare,
};

enum class QueryType : uint8_t {
    Timestamp = 0,
};

enum class NativeWindowPlatform : uint8_t {
    Headless = 0,
    Win32,
    Xlib,
    Wayland,
    Cocoa,
};

struct NativeWindowHandle {
    NativeWindowPlatform platform = NativeWindowPlatform::Headless;
    void* windowHandle = nullptr;
    void* displayOrInstance = nullptr;
};

enum class ValidationMode : uint8_t {
    Disabled = 0,
    EnabledBestEffort,
    Required,
};

enum class ValidationErrorAction : uint8_t {
    LogOnly = 0,
    BreakInDebugger,
    Assert,
};

struct DeviceDesc {
    DiagnosticSink* diagnostics = nullptr;
    ValidationMode validationMode =
#if defined(RENDERER_ENABLE_VALIDATION) && RENDERER_ENABLE_VALIDATION
        ValidationMode::EnabledBestEffort;
#else
        ValidationMode::Disabled;
#endif
    ValidationErrorAction validationErrorAction = ValidationErrorAction::LogOnly;
    bool enableDebugUtils =
#if defined(RENDERER_ENABLE_DEBUG_UTILS) && RENDERER_ENABLE_DEBUG_UTILS
        true;
#else
        false;
#endif
};

struct BufferDesc {
    uint64_t size = 0;
    BufferUsageFlags usage = BufferUsageFlags::None;
    MemoryUsage memoryUsage = MemoryUsage::GpuOnly;
    std::string_view debugName;
};

struct TextureDesc {
    uint32_t width = 1;
    uint32_t height = 1;
    uint32_t depth = 1;
    uint32_t mipLevels = 1;
    uint32_t arrayLayers = 1;
    uint32_t sampleCount = 1;
    Format format = Format::R8G8B8A8_UNORM;
    TextureUsageFlags usage = TextureUsageFlags::Sampled;
    MemoryUsage memoryUsage = MemoryUsage::GpuOnly;
    std::string_view debugName;
};

struct SamplerDesc {
    bool linearFilter = true;
    bool clampToEdge = true;
    float maxAnisotropy = 1.0f;
    std::string_view debugName;
};

struct ShaderModuleDesc {
    const uint32_t* spirvCode = nullptr;
    size_t spirvWordCount = 0;
    std::string_view entryPoint = "main";
    std::string_view debugName;
};

struct PipelineLayoutDesc {
    uint32_t pushConstantSize = 0;
    std::string_view debugName;
};

struct PipelineDesc {
    PipelineLayoutHandle layout{};
    ShaderModuleHandle vertexShader{};
    ShaderModuleHandle fragmentShader{};
    ShaderModuleHandle computeShader{};
    std::string_view debugName;
};

struct QueryPoolDesc {
    QueryType type = QueryType::Timestamp;
    uint32_t queryCount = 0;
    std::string_view debugName;
};

struct SwapchainDesc {
    NativeWindowHandle window{};
    uint32_t width = 0;
    uint32_t height = 0;
    Format format = Format::B8G8R8A8_SRGB;
    uint32_t imageCount = 3;
    bool vsync = true;
};

struct ClearColorValue {
    std::array<float, 4> rgba{0.0f, 0.0f, 0.0f, 1.0f};
};

struct ClearDepthStencilValue {
    float depth = 0.0f; // Reverse-Z default clear value (ADR-0005)
    uint32_t stencil = 0;
};

struct RenderingAttachmentInfo {
    TextureHandle texture{};
    LoadOp loadOp = LoadOp::Clear;
    StoreOp storeOp = StoreOp::Store;
    ClearColorValue clearColor{};
    ClearDepthStencilValue clearDepthStencil{};
};

struct RenderingScopeDesc {
    uint32_t renderAreaWidth = 0;
    uint32_t renderAreaHeight = 0;
    std::vector<RenderingAttachmentInfo> colorAttachments;
    bool hasDepthAttachment = false;
    RenderingAttachmentInfo depthAttachment{};
};

struct Viewport {
    float x = 0.0f;
    float y = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
    float minDepth = 0.0f;
    float maxDepth = 1.0f;
};

struct ScissorRect {
    int32_t x = 0;
    int32_t y = 0;
    uint32_t width = 0;
    uint32_t height = 0;
};

struct BufferBarrier {
    BufferHandle buffer{};
    ResourceState beforeState = ResourceState::Undefined;
    ResourceState afterState = ResourceState::Common;
    uint64_t offset = 0;
    uint64_t size = UINT64_MAX;
};

struct TextureBarrier {
    TextureHandle texture{};
    ResourceState beforeState = ResourceState::Undefined;
    ResourceState afterState = ResourceState::Common;
    uint32_t baseMipLevel = 0;
    uint32_t mipLevelCount = 1;
    uint32_t baseArrayLayer = 0;
    uint32_t arrayLayerCount = 1;
};

struct BarrierBatch {
    std::vector<BufferBarrier> bufferBarriers;
    std::vector<TextureBarrier> textureBarriers;
};

struct BufferCopyRegion {
    uint64_t srcOffset = 0;
    uint64_t dstOffset = 0;
    uint64_t size = 0;
};

struct TimelineSubmitOp {
    TimelineSemaphoreHandle semaphore{};
    uint64_t value = 0;
};

class RhiCommandList;

struct SubmitInfo {
    QueueType queue = QueueType::Graphics;
    std::vector<RhiCommandList*> commandLists;
    std::vector<TimelineSubmitOp> waitTimelines;
    std::vector<TimelineSubmitOp> signalTimelines;
};

} // namespace renderer::rhi
