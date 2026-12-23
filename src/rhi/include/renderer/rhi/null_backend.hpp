#pragma once

#include <renderer/rhi/diagnostics.hpp>
#include <renderer/rhi/handle_pool.hpp>
#include <renderer/rhi/rhi.hpp>

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace renderer::rhi {

enum class NullCommandType : uint8_t {
    BeginRendering = 0,
    EndRendering,
    SetViewport,
    SetScissor,
    BindPipeline,
    BindDescriptorSet,
    BindVertexBuffer,
    BindIndexBuffer,
    PushConstants,
    Draw,
    DrawIndexed,
    DrawIndexedIndirect,
    DrawIndexedIndirectCount,
    Dispatch,
    DispatchIndirect,
    CopyBuffer,
    CopyBufferToTexture,
    PipelineBarrier,
    ResetQueryPool,
    WriteTimestamp,
    BeginDebugLabel,
    EndDebugLabel,
    InsertDebugMarker,
};

struct NullRecordedCommand {
    NullCommandType type = NullCommandType::Draw;
    std::string label;
    PipelineHandle pipeline{};
    PipelineLayoutHandle pipelineLayout{};
    DescriptorSetHandle descriptorSet{};
    BufferHandle buffer{};
    BufferHandle countBuffer{};
    BufferHandle srcBuffer{};
    BufferHandle dstBuffer{};
    TextureHandle dstTexture{};
    QueryPoolHandle queryPool{};
    uint32_t setIndex = 0;
    uint32_t slot = 0;
    uint32_t vertexCount = 0;
    uint32_t indexCount = 0;
    uint32_t instanceCount = 0;
    uint32_t drawCount = 0;
    uint32_t stride = 0;
    uint64_t indirectOffset = 0;
    uint64_t indirectCountOffset = 0;
    uint32_t groupCountX = 0;
    uint32_t groupCountY = 0;
    uint32_t groupCountZ = 0;
    uint32_t mipLevel = 0;
    uint32_t extentWidth = 0;
    uint32_t extentHeight = 0;
    uint32_t extentDepth = 0;
    uint32_t firstQuery = 0;
    uint32_t queryCount = 0;
    uint32_t queryIndex = 0;
    uint32_t pushConstantSize = 0;
    uint64_t copySize = 0;
    size_t bufferBarrierCount = 0;
    size_t textureBarrierCount = 0;
    size_t colorAttachmentCount = 0;
    bool hasDepthAttachment = false;
};

struct NullSubmissionRecord {
    QueueType queue = QueueType::Graphics;
    size_t commandListCount = 0;
    std::vector<NullRecordedCommand> commands;
    std::vector<TimelineSubmitOp> waitTimelines;
    std::vector<TimelineSubmitOp> signalTimelines;
    bool hasSwapchainSync = false;
    uint32_t swapchainFrameSlot = 0;
    uint32_t swapchainImageIndex = 0;
};

class NullRhiDevice final : public RhiDevice {
public:
    explicit NullRhiDevice(const DeviceDesc& desc = {});
    ~NullRhiDevice() override;

    NullRhiDevice(const NullRhiDevice&) = delete;
    NullRhiDevice& operator=(const NullRhiDevice&) = delete;

    [[nodiscard]] BufferHandle CreateBuffer(const BufferDesc& desc) override;
    void DestroyBuffer(BufferHandle handle) override;
    [[nodiscard]] void* MapBuffer(BufferHandle handle) override;
    void UnmapBuffer(BufferHandle handle) override;

    [[nodiscard]] TextureHandle CreateTexture(const TextureDesc& desc) override;
    void DestroyTexture(TextureHandle handle) override;

    [[nodiscard]] SamplerHandle CreateSampler(const SamplerDesc& desc) override;
    void DestroySampler(SamplerHandle handle) override;

    [[nodiscard]] ShaderModuleHandle CreateShaderModule(const ShaderModuleDesc& desc) override;
    void DestroyShaderModule(ShaderModuleHandle handle) override;

    [[nodiscard]] DescriptorSetLayoutHandle CreateDescriptorSetLayout(
        const DescriptorSetLayoutDesc& desc) override;
    void DestroyDescriptorSetLayout(DescriptorSetLayoutHandle handle) override;

    [[nodiscard]] PipelineLayoutHandle CreatePipelineLayout(const PipelineLayoutDesc& desc) override;
    void DestroyPipelineLayout(PipelineLayoutHandle handle) override;

    [[nodiscard]] PipelineHandle CreatePipeline(const PipelineDesc& desc) override;
    void DestroyPipeline(PipelineHandle handle) override;

    [[nodiscard]] QueryPoolHandle CreateQueryPool(const QueryPoolDesc& desc) override;
    void DestroyQueryPool(QueryPoolHandle handle) override;

    [[nodiscard]] TimelineSemaphoreHandle CreateTimelineSemaphore(
        uint64_t initialValue = 0,
        std::string_view debugName = {}) override;
    void DestroyTimelineSemaphore(TimelineSemaphoreHandle handle) override;

    [[nodiscard]] uint64_t GetTimelineValue(TimelineSemaphoreHandle handle) const override;
    void SignalTimeline(TimelineSemaphoreHandle handle, uint64_t value) override;
    void WaitTimeline(TimelineSemaphoreHandle handle, uint64_t value) override;

    bool GetQueryPoolResults(
        QueryPoolHandle handle,
        uint32_t firstQuery,
        uint32_t queryCount,
        std::vector<uint64_t>& outResults) const override;

    [[nodiscard]] std::unique_ptr<RhiCommandPool> CreateCommandPool(QueueType queueType) override;
    [[nodiscard]] std::unique_ptr<RhiDescriptorPool> CreateDescriptorPool(
        const DescriptorPoolDesc& desc) override;
    [[nodiscard]] std::unique_ptr<RhiSwapchain> CreateSwapchain(const SwapchainDesc& desc) override;

    void Submit(const SubmitInfo& submitInfo) override;
    void WaitIdle() override;

    [[nodiscard]] DeviceCapabilities GetCapabilities() const noexcept override;
    [[nodiscard]] uint32_t GetLiveResourceCount() const noexcept override;

    // Headless test inspection helpers
    [[nodiscard]] const std::vector<NullSubmissionRecord>& GetSubmissions() const noexcept { return submissions_; }
    void ClearSubmissions() noexcept { submissions_.clear(); }
    [[nodiscard]] uint64_t GetWaitIdleCount() const noexcept { return waitIdleCount_; }
    void SetCapabilitiesForTesting(const DeviceCapabilities& caps) noexcept { capabilities_ = caps; }

    // Internal helpers for NullDescriptorPool
    [[nodiscard]] bool IsDescriptorSetLayoutAlive(DescriptorSetLayoutHandle handle) const noexcept;
    void ReportDiagnostic(DiagnosticSubsystem subsystem, DiagnosticSeverity severity, std::string_view message) const;

private:
    struct BufferEntry {
        uint64_t size = 0;
        BufferUsageFlags usage = BufferUsageFlags::None;
        MemoryUsage memoryUsage = MemoryUsage::GpuOnly;
        std::vector<uint8_t> cpuStorage;
        bool mapped = false;
        std::string debugName;
    };

    struct TextureEntry {
        uint32_t width = 1;
        uint32_t height = 1;
        Format format = Format::Unknown;
        TextureUsageFlags usage = TextureUsageFlags::None;
        MemoryUsage memoryUsage = MemoryUsage::GpuOnly;
        std::string debugName;
    };

    struct NamedEntry {
        std::string debugName;
    };

    struct QueryPoolEntry {
        QueryType type = QueryType::Timestamp;
        std::vector<uint64_t> values;
        std::string debugName;
    };

    struct TimelineEntry {
        uint64_t value = 0;
        std::string debugName;
    };

    template <typename HandleT, typename EntryT>
    void DestroyResource(HandlePool<HandleT, EntryT>& pool, HandleT handle, std::string_view handleTypeName);

    void EmitDiagnostic(DiagnosticSubsystem subsystem, DiagnosticSeverity severity, std::string_view message) const;
    void RecordTimestampWrite(QueryPoolHandle queryPool, uint32_t queryIndex);
    void RecordQueryPoolReset(QueryPoolHandle queryPool, uint32_t firstQuery, uint32_t queryCount);

    DiagnosticSink* diagnostics_ = nullptr;
    mutable std::mutex resourceMutex_;

    HandlePool<BufferHandle, BufferEntry> buffers_;
    HandlePool<TextureHandle, TextureEntry> textures_;
    HandlePool<SamplerHandle, NamedEntry> samplers_;
    HandlePool<ShaderModuleHandle, NamedEntry> shaderModules_;
    HandlePool<DescriptorSetLayoutHandle, NamedEntry> descriptorSetLayouts_;
    HandlePool<PipelineLayoutHandle, NamedEntry> pipelineLayouts_;
    HandlePool<PipelineHandle, NamedEntry> pipelines_;
    HandlePool<QueryPoolHandle, QueryPoolEntry> queryPools_;
    HandlePool<TimelineSemaphoreHandle, TimelineEntry> timelines_;

    std::vector<NullSubmissionRecord> submissions_;
    DeviceCapabilities capabilities_{};
    uint64_t timestampCounter_ = 1000u;
    uint64_t waitIdleCount_ = 0u;
};

} // namespace renderer::rhi
