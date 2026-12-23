#pragma once

#include <renderer/rhi/diagnostics.hpp>
#include <renderer/rhi/handle.hpp>

#include <array>
#include <cstdint>
#include <span>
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
    IndirectArgument,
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

struct DeviceCapabilities {
    float timestampPeriodNs = 1.0f;
    uint64_t minUniformBufferOffsetAlignment = 256;
    uint64_t minStorageBufferOffsetAlignment = 64;
    uint32_t maxPushConstantsSize = 128;
    uint32_t maxDescriptorSetSampledImages = 4096;
    uint32_t maxDrawIndirectCount = 65536;
    bool supportsTimestampQueries = true;
    bool supportsIndirectDraw = true;
    bool supportsDrawIndirectCount = true;
    bool supportsDescriptorIndexing = true;
    bool supportsBufferDeviceAddress = true;
    bool supportsMeshShaders = false;
    bool supportsRayTracing = false;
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

enum class ShaderStage : uint8_t {
    Vertex = 0,
    Fragment,
    Compute,
};

enum class ShaderStageFlags : uint32_t {
    None = 0u,
    Vertex = 1u << 0u,
    Fragment = 1u << 1u,
    Compute = 1u << 2u,
    AllGraphics = Vertex | Fragment,
    All = Vertex | Fragment | Compute,
};

[[nodiscard]] constexpr ShaderStageFlags operator|(ShaderStageFlags a, ShaderStageFlags b) noexcept {
    return static_cast<ShaderStageFlags>(static_cast<uint32_t>(a) | static_cast<uint32_t>(b));
}

[[nodiscard]] constexpr ShaderStageFlags operator&(ShaderStageFlags a, ShaderStageFlags b) noexcept {
    return static_cast<ShaderStageFlags>(static_cast<uint32_t>(a) & static_cast<uint32_t>(b));
}

[[nodiscard]] constexpr bool HasFlag(ShaderStageFlags value, ShaderStageFlags flag) noexcept {
    return static_cast<uint32_t>(value & flag) != 0u;
}

enum class DescriptorType : uint8_t {
    UniformBuffer = 0,
    StorageBuffer,
    SampledImage,
    CombinedImageSampler,
    Sampler,
    StorageImage,
};

enum class DescriptorBindingFlags : uint32_t {
    None = 0u,
    UpdateAfterBind = 1u << 0u,
    PartiallyBound = 1u << 1u,
    VariableDescriptorCount = 1u << 2u,
};

[[nodiscard]] constexpr DescriptorBindingFlags operator|(
    DescriptorBindingFlags a,
    DescriptorBindingFlags b) noexcept {
    return static_cast<DescriptorBindingFlags>(static_cast<uint32_t>(a) | static_cast<uint32_t>(b));
}

[[nodiscard]] constexpr DescriptorBindingFlags operator&(
    DescriptorBindingFlags a,
    DescriptorBindingFlags b) noexcept {
    return static_cast<DescriptorBindingFlags>(static_cast<uint32_t>(a) & static_cast<uint32_t>(b));
}

[[nodiscard]] constexpr bool HasFlag(DescriptorBindingFlags value, DescriptorBindingFlags flag) noexcept {
    return static_cast<uint32_t>(value & flag) != 0u;
}

struct DescriptorBindingDesc {
    uint32_t binding = 0;
    DescriptorType type = DescriptorType::UniformBuffer;
    uint32_t count = 1;
    ShaderStageFlags stageFlags = ShaderStageFlags::All;
    DescriptorBindingFlags flags = DescriptorBindingFlags::None;
    SamplerHandle immutableSampler{};
};

struct DescriptorSetLayoutDesc {
    std::vector<DescriptorBindingDesc> bindings;
    bool updateAfterBindPool = false;
    std::string_view debugName;
};

struct DescriptorPoolSize {
    DescriptorType type = DescriptorType::UniformBuffer;
    uint32_t count = 0;
};

struct DescriptorPoolDesc {
    uint32_t maxSets = 64;
    std::vector<DescriptorPoolSize> poolSizes;
    bool allowUpdateAfterBind = false;
    std::string_view debugName;
};

struct DescriptorWrite {
    uint32_t binding = 0;
    uint32_t arrayElement = 0;
    DescriptorType type = DescriptorType::UniformBuffer;
    BufferHandle buffer{};
    uint64_t bufferOffset = 0;
    uint64_t bufferRange = UINT64_MAX;
    TextureHandle texture{};
    SamplerHandle sampler{};
};

enum class FilterMode : uint8_t {
    Nearest = 0,
    Linear,
};

enum class MipmapMode : uint8_t {
    Nearest = 0,
    Linear,
};

enum class AddressMode : uint8_t {
    Repeat = 0,
    MirroredRepeat,
    ClampToEdge,
    ClampToBorder,
};

struct SamplerDesc {
    FilterMode minFilter = FilterMode::Linear;
    FilterMode magFilter = FilterMode::Linear;
    MipmapMode mipmapMode = MipmapMode::Linear;
    AddressMode addressModeU = AddressMode::ClampToEdge;
    AddressMode addressModeV = AddressMode::ClampToEdge;
    AddressMode addressModeW = AddressMode::ClampToEdge;
    float mipLodBias = 0.0f;
    float minLod = 0.0f;
    float maxLod = 1000.0f;
    bool anisotropyEnable = false;
    float maxAnisotropy = 1.0f;
    std::string_view debugName;
};

struct ShaderModuleDesc {
    ShaderStage stage = ShaderStage::Vertex;
    std::span<const uint32_t> spirv{};
    const uint32_t* spirvCode = nullptr;
    size_t spirvWordCount = 0;
    std::string_view entryPoint = "main";
    std::string_view debugName;

    [[nodiscard]] std::span<const uint32_t> GetSpirvWords() const noexcept {
        if (!spirv.empty()) {
            return spirv;
        }
        if (spirvCode != nullptr && spirvWordCount > 0u) {
            return {spirvCode, spirvWordCount};
        }
        return {};
    }
};

struct PushConstantRange {
    ShaderStageFlags stageFlags = ShaderStageFlags::All;
    uint32_t offset = 0;
    uint32_t size = 0;
};

struct PipelineLayoutDesc {
    std::vector<DescriptorSetLayoutHandle> setLayouts;
    std::vector<PushConstantRange> pushConstantRanges;
    uint32_t pushConstantSize = 0;
    std::string_view debugName;
};

enum class VertexInputRate : uint8_t {
    PerVertex = 0,
    PerInstance,
};

struct VertexBindingDesc {
    uint32_t binding = 0;
    uint32_t stride = 0;
    VertexInputRate inputRate = VertexInputRate::PerVertex;
};

struct VertexAttributeDesc {
    uint32_t location = 0;
    uint32_t binding = 0;
    Format format = Format::Unknown;
    uint32_t offset = 0;
};

enum class PrimitiveTopology : uint8_t {
    TriangleList = 0,
    TriangleStrip,
    LineList,
    PointList,
};

enum class CullMode : uint8_t {
    None = 0,
    Front,
    Back,
};

enum class FrontFace : uint8_t {
    CounterClockwise = 0,
    Clockwise,
};

enum class CompareOp : uint8_t {
    Never = 0,
    Less,
    Equal,
    LessOrEqual,
    Greater,
    NotEqual,
    GreaterOrEqual,
    Always,
};

enum class BlendMode : uint8_t {
    Opaque = 0,
    AlphaBlend,
    Additive,
};

struct PipelineDesc {
    PipelineLayoutHandle layout{};
    ShaderModuleHandle vertexShader{};
    ShaderModuleHandle fragmentShader{};
    ShaderModuleHandle computeShader{};
    std::vector<VertexBindingDesc> vertexBindings;
    std::vector<VertexAttributeDesc> vertexAttributes;
    PrimitiveTopology topology = PrimitiveTopology::TriangleList;
    CullMode cullMode = CullMode::Back;
    FrontFace frontFace = FrontFace::CounterClockwise;
    bool depthTestEnable = true;
    bool depthWriteEnable = true;
    CompareOp depthCompareOp = CompareOp::GreaterOrEqual; // Reverse-Z default (ADR-0005)
    BlendMode blendMode = BlendMode::Opaque;
    std::vector<Format> colorAttachmentFormats;
    Format depthAttachmentFormat = Format::Unknown;
    uint32_t sampleCount = 1;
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

struct BufferToTextureCopyRegion {
    uint64_t bufferOffset = 0;
    uint32_t bufferRowLength = 0;   // in texels; 0 means tightly packed
    uint32_t bufferImageHeight = 0; // in texels; 0 means tightly packed
    uint32_t mipLevel = 0;
    uint32_t baseArrayLayer = 0;
    uint32_t layerCount = 1;
    int32_t textureOffsetX = 0;
    int32_t textureOffsetY = 0;
    int32_t textureOffsetZ = 0;
    uint32_t extentWidth = 0;
    uint32_t extentHeight = 0;
    uint32_t extentDepth = 1;
};

struct TimelineSubmitOp {
    TimelineSemaphoreHandle semaphore{};
    uint64_t value = 0;
};

class RhiCommandList;
class RhiSwapchain;

struct SwapchainSyncToken {
    RhiSwapchain* swapchain = nullptr;
    uint32_t frameSlot = 0;
    uint32_t imageIndex = 0;

    [[nodiscard]] constexpr bool IsValid() const noexcept { return swapchain != nullptr; }
};

struct CommandListStats {
    uint32_t drawCalls = 0u;
    uint32_t dispatchCalls = 0u;
    uint32_t pipelineBinds = 0u;
    uint32_t descriptorSetBinds = 0u;
    uint32_t barriers = 0u;
    uint32_t renderPassScopes = 0u;
    uint64_t verticesSubmitted = 0u;
    uint64_t trianglesSubmitted = 0u;

    void Reset() noexcept {
        *this = {};
    }

    void Accumulate(const CommandListStats& other) noexcept {
        drawCalls += other.drawCalls;
        dispatchCalls += other.dispatchCalls;
        pipelineBinds += other.pipelineBinds;
        descriptorSetBinds += other.descriptorSetBinds;
        barriers += other.barriers;
        renderPassScopes += other.renderPassScopes;
        verticesSubmitted += other.verticesSubmitted;
        trianglesSubmitted += other.trianglesSubmitted;
    }
};

struct SubmitInfo {
    QueueType queue = QueueType::Graphics;
    std::vector<RhiCommandList*> commandLists;
    std::vector<TimelineSubmitOp> waitTimelines;
    std::vector<TimelineSubmitOp> signalTimelines;
    SwapchainSyncToken swapchainSync{};
};

} // namespace renderer::rhi
