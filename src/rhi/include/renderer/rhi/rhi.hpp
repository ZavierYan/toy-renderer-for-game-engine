#pragma once

#include <renderer/rhi/handle.hpp>
#include <renderer/rhi/types.hpp>

#include <cstdint>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

namespace renderer::rhi {

class RhiCommandList {
public:
    virtual ~RhiCommandList() = default;

    virtual void Begin() = 0;
    virtual void End() = 0;

    virtual void BeginRendering(const RenderingScopeDesc& desc) = 0;
    virtual void EndRendering() = 0;

    virtual void SetViewport(const Viewport& viewport) = 0;
    virtual void SetScissor(const ScissorRect& scissor) = 0;

    virtual void BindPipeline(PipelineHandle pipeline) = 0;
    virtual void BindDescriptorSet(
        PipelineLayoutHandle layout,
        uint32_t setIndex,
        DescriptorSetHandle set,
        std::span<const uint32_t> dynamicOffsets = {}) = 0;
    virtual void BindVertexBuffer(uint32_t slot, BufferHandle buffer, uint64_t offset = 0) = 0;
    virtual void BindIndexBuffer(BufferHandle buffer, IndexType indexType, uint64_t offset = 0) = 0;
    virtual void PushConstants(PipelineLayoutHandle layout, uint32_t offset, uint32_t size, const void* data) = 0;

    virtual void Draw(uint32_t vertexCount, uint32_t instanceCount = 1, uint32_t firstVertex = 0, uint32_t firstInstance = 0) = 0;
    virtual void DrawIndexed(
        uint32_t indexCount,
        uint32_t instanceCount = 1,
        uint32_t firstIndex = 0,
        int32_t vertexOffset = 0,
        uint32_t firstInstance = 0) = 0;
    virtual void DrawIndexedIndirect(
        BufferHandle argBuffer,
        uint64_t offset,
        uint32_t drawCount,
        uint32_t stride) = 0;
    virtual void DrawIndexedIndirectCount(
        BufferHandle argBuffer,
        uint64_t argOffset,
        BufferHandle countBuffer,
        uint64_t countOffset,
        uint32_t maxDrawCount,
        uint32_t stride) = 0;
    virtual void Dispatch(uint32_t groupCountX, uint32_t groupCountY, uint32_t groupCountZ) = 0;
    virtual void DispatchIndirect(BufferHandle argBuffer, uint64_t offset) = 0;

    virtual void CopyBuffer(BufferHandle src, BufferHandle dst, const BufferCopyRegion& region) = 0;
    virtual void CopyBufferToTexture(
        BufferHandle src,
        TextureHandle dst,
        const BufferToTextureCopyRegion& region) = 0;
    virtual void PipelineBarrier(const BarrierBatch& barriers) = 0;

    virtual void ResetQueryPool(QueryPoolHandle queryPool, uint32_t firstQuery, uint32_t queryCount) = 0;
    virtual void WriteTimestamp(QueryPoolHandle queryPool, uint32_t queryIndex) = 0;

    virtual void BeginDebugLabel(std::string_view name, const float color[4] = nullptr) = 0;
    virtual void EndDebugLabel() = 0;
    virtual void InsertDebugMarker(std::string_view name, const float color[4] = nullptr) = 0;

    [[nodiscard]] virtual const CommandListStats& GetStats() const noexcept = 0;
};

class RhiCommandPool {
public:
    virtual ~RhiCommandPool() = default;

    [[nodiscard]] virtual QueueType GetQueueType() const noexcept = 0;
    [[nodiscard]] virtual RhiCommandList* AllocateCommandList() = 0;
    virtual void Reset() = 0;
};

class RhiDescriptorPool {
public:
    virtual ~RhiDescriptorPool() = default;

    [[nodiscard]] virtual DescriptorSetHandle AllocateDescriptorSet(
        DescriptorSetLayoutHandle layout,
        uint32_t variableDescriptorCount = 0) = 0;
    virtual void UpdateDescriptorSet(
        DescriptorSetHandle set,
        std::span<const DescriptorWrite> writes) = 0;
    virtual void Reset() = 0;
};

class RhiSwapchain {
public:
    virtual ~RhiSwapchain() = default;

    [[nodiscard]] virtual uint32_t GetWidth() const noexcept = 0;
    [[nodiscard]] virtual uint32_t GetHeight() const noexcept = 0;
    [[nodiscard]] virtual Format GetFormat() const noexcept = 0;
    [[nodiscard]] virtual uint32_t GetImageCount() const noexcept = 0;

    virtual bool Resize(uint32_t width, uint32_t height) = 0;
    virtual bool AcquireNextImage(uint32_t frameSlot, uint32_t& outImageIndex, TextureHandle& outTexture) = 0;
    bool AcquireNextImage(uint32_t& outImageIndex, TextureHandle& outTexture) {
        return AcquireNextImage(0u, outImageIndex, outTexture);
    }
    virtual bool Present(uint32_t imageIndex) = 0;
};

class RhiDevice {
public:
    virtual ~RhiDevice() = default;

    [[nodiscard]] virtual BufferHandle CreateBuffer(const BufferDesc& desc) = 0;
    virtual void DestroyBuffer(BufferHandle handle) = 0;
    [[nodiscard]] virtual void* MapBuffer(BufferHandle handle) = 0;
    virtual void UnmapBuffer(BufferHandle handle) = 0;

    [[nodiscard]] virtual TextureHandle CreateTexture(const TextureDesc& desc) = 0;
    virtual void DestroyTexture(TextureHandle handle) = 0;

    [[nodiscard]] virtual SamplerHandle CreateSampler(const SamplerDesc& desc) = 0;
    virtual void DestroySampler(SamplerHandle handle) = 0;

    [[nodiscard]] virtual ShaderModuleHandle CreateShaderModule(const ShaderModuleDesc& desc) = 0;
    virtual void DestroyShaderModule(ShaderModuleHandle handle) = 0;

    [[nodiscard]] virtual DescriptorSetLayoutHandle CreateDescriptorSetLayout(
        const DescriptorSetLayoutDesc& desc) = 0;
    virtual void DestroyDescriptorSetLayout(DescriptorSetLayoutHandle handle) = 0;

    [[nodiscard]] virtual PipelineLayoutHandle CreatePipelineLayout(const PipelineLayoutDesc& desc) = 0;
    virtual void DestroyPipelineLayout(PipelineLayoutHandle handle) = 0;

    [[nodiscard]] virtual PipelineHandle CreatePipeline(const PipelineDesc& desc) = 0;
    virtual void DestroyPipeline(PipelineHandle handle) = 0;

    [[nodiscard]] virtual QueryPoolHandle CreateQueryPool(const QueryPoolDesc& desc) = 0;
    virtual void DestroyQueryPool(QueryPoolHandle handle) = 0;

    [[nodiscard]] virtual TimelineSemaphoreHandle CreateTimelineSemaphore(
        uint64_t initialValue = 0,
        std::string_view debugName = {}) = 0;
    virtual void DestroyTimelineSemaphore(TimelineSemaphoreHandle handle) = 0;

    [[nodiscard]] virtual uint64_t GetTimelineValue(TimelineSemaphoreHandle handle) const = 0;
    virtual void SignalTimeline(TimelineSemaphoreHandle handle, uint64_t value) = 0;
    virtual void WaitTimeline(TimelineSemaphoreHandle handle, uint64_t value) = 0;

    virtual bool GetQueryPoolResults(
        QueryPoolHandle handle,
        uint32_t firstQuery,
        uint32_t queryCount,
        std::vector<uint64_t>& outResults) const = 0;

    [[nodiscard]] virtual std::unique_ptr<RhiCommandPool> CreateCommandPool(QueueType queueType) = 0;
    [[nodiscard]] virtual std::unique_ptr<RhiDescriptorPool> CreateDescriptorPool(
        const DescriptorPoolDesc& desc) = 0;
    [[nodiscard]] virtual std::unique_ptr<RhiSwapchain> CreateSwapchain(const SwapchainDesc& desc) = 0;

    virtual void Submit(const SubmitInfo& submitInfo) = 0;
    virtual void WaitIdle() = 0;

    [[nodiscard]] virtual DeviceCapabilities GetCapabilities() const noexcept = 0;
    [[nodiscard]] virtual uint32_t GetLiveResourceCount() const noexcept = 0;
    [[nodiscard]] virtual bool IsDeviceLost() const noexcept { return false; }
    virtual void SetDeviceLostContext(uint64_t /*lastTimelineValue*/, std::string_view /*activePasses*/) {}
};

} // namespace renderer::rhi
