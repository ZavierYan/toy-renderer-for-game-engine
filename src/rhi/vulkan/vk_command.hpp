#pragma once

#include "vk_device.hpp"

#include <memory>
#include <vector>

namespace renderer::rhi::vk {

class VulkanCommandList final : public RhiCommandList {
public:
    VulkanCommandList(VulkanRhiDevice& device, VkCommandBuffer cmdBuf);
    ~VulkanCommandList() override = default;

    [[nodiscard]] VkCommandBuffer GetVkCommandBuffer() const noexcept { return cmdBuf_; }

    void Begin() override;
    void End() override;

    void BeginRendering(const RenderingScopeDesc& desc) override;
    void EndRendering() override;

    void SetViewport(const Viewport& viewport) override;
    void SetScissor(const ScissorRect& scissor) override;

    void BindPipeline(PipelineHandle pipeline) override;
    void BindDescriptorSet(
        PipelineLayoutHandle layout,
        uint32_t setIndex,
        DescriptorSetHandle set,
        std::span<const uint32_t> dynamicOffsets = {}) override;
    void BindVertexBuffer(uint32_t slot, BufferHandle buffer, uint64_t offset = 0) override;
    void BindIndexBuffer(BufferHandle buffer, IndexType indexType, uint64_t offset = 0) override;
    void PushConstants(PipelineLayoutHandle layout, uint32_t offset, uint32_t size, const void* data) override;

    void Draw(
        uint32_t vertexCount,
        uint32_t instanceCount = 1,
        uint32_t firstVertex = 0,
        uint32_t firstInstance = 0) override;
    void DrawIndexed(
        uint32_t indexCount,
        uint32_t instanceCount = 1,
        uint32_t firstIndex = 0,
        int32_t vertexOffset = 0,
        uint32_t firstInstance = 0) override;
    void DrawIndexedIndirect(
        BufferHandle argBuffer,
        uint64_t offset,
        uint32_t drawCount,
        uint32_t stride) override;
    void DrawIndexedIndirectCount(
        BufferHandle argBuffer,
        uint64_t argOffset,
        BufferHandle countBuffer,
        uint64_t countOffset,
        uint32_t maxDrawCount,
        uint32_t stride) override;
    void Dispatch(uint32_t groupCountX, uint32_t groupCountY, uint32_t groupCountZ) override;
    void DispatchIndirect(BufferHandle argBuffer, uint64_t offset) override;

    void CopyBuffer(BufferHandle src, BufferHandle dst, const BufferCopyRegion& region) override;
    void CopyBufferToTexture(
        BufferHandle src,
        TextureHandle dst,
        const BufferToTextureCopyRegion& region) override;
    void PipelineBarrier(const BarrierBatch& barriers) override;

    void ResetQueryPool(QueryPoolHandle queryPool, uint32_t firstQuery, uint32_t queryCount) override;
    void WriteTimestamp(QueryPoolHandle queryPool, uint32_t queryIndex) override;

    void BeginDebugLabel(std::string_view name, const float color[4] = nullptr) override;
    void EndDebugLabel() override;
    void InsertDebugMarker(std::string_view name, const float color[4] = nullptr) override;

    [[nodiscard]] const CommandListStats& GetStats() const noexcept override { return stats_; }

private:
    VulkanRhiDevice& device_;
    VkCommandBuffer cmdBuf_ = VK_NULL_HANDLE;
    VkPipelineBindPoint currentBindPoint_ = VK_PIPELINE_BIND_POINT_GRAPHICS;
    CommandListStats stats_{};
};

class VulkanCommandPool final : public RhiCommandPool {
public:
    VulkanCommandPool(VulkanRhiDevice& device, QueueType queueType);
    ~VulkanCommandPool() override;

    VulkanCommandPool(const VulkanCommandPool&) = delete;
    VulkanCommandPool& operator=(const VulkanCommandPool&) = delete;

    [[nodiscard]] bool IsValid() const noexcept { return pool_ != VK_NULL_HANDLE; }
    [[nodiscard]] QueueType GetQueueType() const noexcept override { return queueType_; }
    [[nodiscard]] RhiCommandList* AllocateCommandList() override;
    void Reset() override;

private:
    VulkanRhiDevice& device_;
    QueueType queueType_ = QueueType::Graphics;
    VkCommandPool pool_ = VK_NULL_HANDLE;
    std::vector<std::unique_ptr<VulkanCommandList>> commandLists_;
    size_t nextIndex_ = 0u;
};

class VulkanDescriptorPool final : public RhiDescriptorPool {
public:
    VulkanDescriptorPool(VulkanRhiDevice& device, const DescriptorPoolDesc& desc);
    ~VulkanDescriptorPool() override;

    VulkanDescriptorPool(const VulkanDescriptorPool&) = delete;
    VulkanDescriptorPool& operator=(const VulkanDescriptorPool&) = delete;

    [[nodiscard]] bool IsValid() const noexcept { return pool_ != VK_NULL_HANDLE; }

    [[nodiscard]] DescriptorSetHandle AllocateDescriptorSet(
        DescriptorSetLayoutHandle layout,
        uint32_t variableDescriptorCount = 0) override;
    void UpdateDescriptorSet(
        DescriptorSetHandle set,
        std::span<const DescriptorWrite> writes) override;
    void Reset() override;

private:
    VulkanRhiDevice& device_;
    VkDescriptorPool pool_ = VK_NULL_HANDLE;
    std::vector<DescriptorSetHandle> allocatedSets_;
};

} // namespace renderer::rhi::vk
