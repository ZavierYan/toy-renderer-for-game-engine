#include "vk_command.hpp"

#include <algorithm>
#include <string>

namespace renderer::rhi::vk {

// -----------------------------------------------------------------------------
// VulkanCommandList
// -----------------------------------------------------------------------------
VulkanCommandList::VulkanCommandList(VulkanRhiDevice& device, VkCommandBuffer cmdBuf)
    : device_(device)
    , cmdBuf_(cmdBuf) {}

void VulkanCommandList::Begin() {
    currentBindPoint_ = VK_PIPELINE_BIND_POINT_GRAPHICS;
    stats_.Reset();
    VkCommandBufferBeginInfo beginInfo{};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmdBuf_, &beginInfo);
}

void VulkanCommandList::End() {
    vkEndCommandBuffer(cmdBuf_);
}

void VulkanCommandList::BeginRendering(const RenderingScopeDesc& desc) {
    std::vector<VkRenderingAttachmentInfo> colorAttachments;
    colorAttachments.reserve(desc.colorAttachments.size());

    for (const auto& color : desc.colorAttachments) {
        VulkanTextureEntry texEntry{};
        if (!device_.TryGetTexture(color.texture, texEntry) || texEntry.imageView == VK_NULL_HANDLE) {
            device_.EmitDiagnostic(
                DiagnosticSubsystem::Rhi,
                DiagnosticSeverity::Error,
                "VulkanCommandList::BeginRendering received invalid color attachment handle");
            continue;
        }

        VkRenderingAttachmentInfo attachment{};
        attachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        attachment.imageView = texEntry.imageView;
        attachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        attachment.loadOp = ToVkLoadOp(color.loadOp);
        attachment.storeOp = ToVkStoreOp(color.storeOp);
        attachment.clearValue.color.float32[0] = color.clearColor.rgba[0];
        attachment.clearValue.color.float32[1] = color.clearColor.rgba[1];
        attachment.clearValue.color.float32[2] = color.clearColor.rgba[2];
        attachment.clearValue.color.float32[3] = color.clearColor.rgba[3];
        colorAttachments.push_back(attachment);
    }

    VkRenderingAttachmentInfo depthAttachment{};
    bool hasValidDepth = false;
    if (desc.hasDepthAttachment) {
        VulkanTextureEntry depthEntry{};
        if (device_.TryGetTexture(desc.depthAttachment.texture, depthEntry) &&
            depthEntry.imageView != VK_NULL_HANDLE) {
            depthAttachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            depthAttachment.imageView = depthEntry.imageView;
            depthAttachment.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
            depthAttachment.loadOp = ToVkLoadOp(desc.depthAttachment.loadOp);
            depthAttachment.storeOp = ToVkStoreOp(desc.depthAttachment.storeOp);
            depthAttachment.clearValue.depthStencil.depth = desc.depthAttachment.clearDepthStencil.depth;
            depthAttachment.clearValue.depthStencil.stencil = desc.depthAttachment.clearDepthStencil.stencil;
            hasValidDepth = true;
        }
    }

    VkRenderingInfo renderingInfo{};
    renderingInfo.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    renderingInfo.renderArea.offset = {0, 0};
    renderingInfo.renderArea.extent = {desc.renderAreaWidth, desc.renderAreaHeight};
    renderingInfo.layerCount = 1u;
    renderingInfo.colorAttachmentCount = static_cast<uint32_t>(colorAttachments.size());
    renderingInfo.pColorAttachments = colorAttachments.empty() ? nullptr : colorAttachments.data();
    renderingInfo.pDepthAttachment = hasValidDepth ? &depthAttachment : nullptr;

    vkCmdBeginRendering(cmdBuf_, &renderingInfo);
    ++stats_.renderPassScopes;
}

void VulkanCommandList::EndRendering() {
    vkCmdEndRendering(cmdBuf_);
}

void VulkanCommandList::SetViewport(const Viewport& viewport) {
    VkViewport vp{};
    vp.x = viewport.x;
    vp.y = viewport.y;
    vp.width = viewport.width;
    vp.height = viewport.height;
    vp.minDepth = viewport.minDepth;
    vp.maxDepth = viewport.maxDepth;
    vkCmdSetViewport(cmdBuf_, 0u, 1u, &vp);
}

void VulkanCommandList::SetScissor(const ScissorRect& scissor) {
    VkRect2D rect{};
    rect.offset = {scissor.x, scissor.y};
    rect.extent = {scissor.width, scissor.height};
    vkCmdSetScissor(cmdBuf_, 0u, 1u, &rect);
}

void VulkanCommandList::BindPipeline(PipelineHandle pipeline) {
    VulkanPipelineEntry entry{};
    if (!device_.TryGetPipeline(pipeline, entry)) {
        return;
    }
    currentBindPoint_ = entry.bindPoint;
    vkCmdBindPipeline(cmdBuf_, entry.bindPoint, entry.pipeline);
    ++stats_.pipelineBinds;
}

void VulkanCommandList::BindDescriptorSet(
    PipelineLayoutHandle layout,
    uint32_t setIndex,
    DescriptorSetHandle set,
    std::span<const uint32_t> dynamicOffsets) {
    VulkanPipelineLayoutEntry layoutEntry{};
    VkDescriptorSet vkSet = VK_NULL_HANDLE;
    if (!device_.TryGetPipelineLayout(layout, layoutEntry) || !device_.TryGetDescriptorSet(set, vkSet)) {
        return;
    }
    vkCmdBindDescriptorSets(
        cmdBuf_,
        currentBindPoint_,
        layoutEntry.layout,
        setIndex,
        1u,
        &vkSet,
        static_cast<uint32_t>(dynamicOffsets.size()),
        dynamicOffsets.empty() ? nullptr : dynamicOffsets.data());
    ++stats_.descriptorSetBinds;
}

void VulkanCommandList::BindVertexBuffer(uint32_t slot, BufferHandle buffer, uint64_t offset) {
    VulkanBufferEntry entry{};
    if (!device_.TryGetBuffer(buffer, entry)) {
        return;
    }
    const VkDeviceSize vkOffset = static_cast<VkDeviceSize>(offset);
    vkCmdBindVertexBuffers(cmdBuf_, slot, 1u, &entry.buffer, &vkOffset);
}

void VulkanCommandList::BindIndexBuffer(BufferHandle buffer, IndexType indexType, uint64_t offset) {
    VulkanBufferEntry entry{};
    if (!device_.TryGetBuffer(buffer, entry)) {
        return;
    }
    const VkIndexType vkIndexType =
        (indexType == IndexType::Uint16) ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32;
    vkCmdBindIndexBuffer(cmdBuf_, entry.buffer, static_cast<VkDeviceSize>(offset), vkIndexType);
}

void VulkanCommandList::PushConstants(
    PipelineLayoutHandle layout,
    uint32_t offset,
    uint32_t size,
    const void* data) {
    VulkanPipelineLayoutEntry entry{};
    if (!device_.TryGetPipelineLayout(layout, entry) || data == nullptr || size == 0u) {
        return;
    }
    vkCmdPushConstants(cmdBuf_, entry.layout, entry.pushConstantStages, offset, size, data);
}

void VulkanCommandList::Draw(
    uint32_t vertexCount,
    uint32_t instanceCount,
    uint32_t firstVertex,
    uint32_t firstInstance) {
    vkCmdDraw(cmdBuf_, vertexCount, instanceCount, firstVertex, firstInstance);
    ++stats_.drawCalls;
    stats_.verticesSubmitted += static_cast<uint64_t>(vertexCount) * instanceCount;
    stats_.trianglesSubmitted += (static_cast<uint64_t>(vertexCount) / 3u) * instanceCount;
}

void VulkanCommandList::DrawIndexed(
    uint32_t indexCount,
    uint32_t instanceCount,
    uint32_t firstIndex,
    int32_t vertexOffset,
    uint32_t firstInstance) {
    vkCmdDrawIndexed(cmdBuf_, indexCount, instanceCount, firstIndex, vertexOffset, firstInstance);
    ++stats_.drawCalls;
    stats_.verticesSubmitted += static_cast<uint64_t>(indexCount) * instanceCount;
    stats_.trianglesSubmitted += (static_cast<uint64_t>(indexCount) / 3u) * instanceCount;
}

void VulkanCommandList::DrawIndexedIndirect(
    BufferHandle argBuffer,
    uint64_t offset,
    uint32_t drawCount,
    uint32_t stride) {
    VulkanBufferEntry entry{};
    if (!device_.TryGetBuffer(argBuffer, entry)) {
        return;
    }
    vkCmdDrawIndexedIndirect(cmdBuf_, entry.buffer, static_cast<VkDeviceSize>(offset), drawCount, stride);
    stats_.drawCalls += drawCount;
}

void VulkanCommandList::DrawIndexedIndirectCount(
    BufferHandle argBuffer,
    uint64_t argOffset,
    BufferHandle countBuffer,
    uint64_t countOffset,
    uint32_t maxDrawCount,
    uint32_t stride) {
    VulkanBufferEntry argEntry{};
    VulkanBufferEntry countEntry{};
    if (!device_.TryGetBuffer(argBuffer, argEntry) || !device_.TryGetBuffer(countBuffer, countEntry)) {
        return;
    }
    vkCmdDrawIndexedIndirectCount(
        cmdBuf_,
        argEntry.buffer,
        static_cast<VkDeviceSize>(argOffset),
        countEntry.buffer,
        static_cast<VkDeviceSize>(countOffset),
        maxDrawCount,
        stride);
    ++stats_.drawCalls;
}

void VulkanCommandList::Dispatch(uint32_t groupCountX, uint32_t groupCountY, uint32_t groupCountZ) {
    vkCmdDispatch(cmdBuf_, groupCountX, groupCountY, groupCountZ);
    ++stats_.dispatchCalls;
}

void VulkanCommandList::DispatchIndirect(BufferHandle argBuffer, uint64_t offset) {
    VulkanBufferEntry entry{};
    if (!device_.TryGetBuffer(argBuffer, entry)) {
        return;
    }
    vkCmdDispatchIndirect(cmdBuf_, entry.buffer, static_cast<VkDeviceSize>(offset));
    ++stats_.dispatchCalls;
}

void VulkanCommandList::CopyBuffer(BufferHandle src, BufferHandle dst, const BufferCopyRegion& region) {
    VulkanBufferEntry srcEntry{};
    VulkanBufferEntry dstEntry{};
    if (!device_.TryGetBuffer(src, srcEntry) || !device_.TryGetBuffer(dst, dstEntry)) {
        return;
    }
    VkBufferCopy2 copy{};
    copy.sType = VK_STRUCTURE_TYPE_BUFFER_COPY_2;
    copy.srcOffset = region.srcOffset;
    copy.dstOffset = region.dstOffset;
    copy.size = region.size;

    VkCopyBufferInfo2 info{};
    info.sType = VK_STRUCTURE_TYPE_COPY_BUFFER_INFO_2;
    info.srcBuffer = srcEntry.buffer;
    info.dstBuffer = dstEntry.buffer;
    info.regionCount = 1u;
    info.pRegions = &copy;
    vkCmdCopyBuffer2(cmdBuf_, &info);
}

void VulkanCommandList::CopyBufferToTexture(
    BufferHandle src,
    TextureHandle dst,
    const BufferToTextureCopyRegion& region) {
    VulkanBufferEntry srcEntry{};
    VulkanTextureEntry dstEntry{};
    if (!device_.TryGetBuffer(src, srcEntry) || !device_.TryGetTexture(dst, dstEntry)) {
        return;
    }

    VkBufferImageCopy2 copy{};
    copy.sType = VK_STRUCTURE_TYPE_BUFFER_IMAGE_COPY_2;
    copy.bufferOffset = region.bufferOffset;
    copy.bufferRowLength = region.bufferRowLength;
    copy.bufferImageHeight = region.bufferImageHeight;
    copy.imageSubresource.aspectMask = GetImageAspectFlags(dstEntry.format);
    copy.imageSubresource.mipLevel = region.mipLevel;
    copy.imageSubresource.baseArrayLayer = region.baseArrayLayer;
    copy.imageSubresource.layerCount = region.layerCount;
    copy.imageOffset = {region.textureOffsetX, region.textureOffsetY, region.textureOffsetZ};
    copy.imageExtent = {
        region.extentWidth > 0u ? region.extentWidth : dstEntry.width,
        region.extentHeight > 0u ? region.extentHeight : dstEntry.height,
        region.extentDepth > 0u ? region.extentDepth : 1u,
    };

    VkCopyBufferToImageInfo2 info{};
    info.sType = VK_STRUCTURE_TYPE_COPY_BUFFER_TO_IMAGE_INFO_2;
    info.srcBuffer = srcEntry.buffer;
    info.dstImage = dstEntry.image;
    info.dstImageLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    info.regionCount = 1u;
    info.pRegions = &copy;
    vkCmdCopyBufferToImage2(cmdBuf_, &info);
}

void VulkanCommandList::PipelineBarrier(const BarrierBatch& barriers) {
    if (barriers.bufferBarriers.empty() && barriers.textureBarriers.empty()) {
        return;
    }

    std::vector<VkBufferMemoryBarrier2> vkBufferBarriers;
    vkBufferBarriers.reserve(barriers.bufferBarriers.size());
    for (const auto& b : barriers.bufferBarriers) {
        VulkanBufferEntry entry{};
        if (!device_.TryGetBuffer(b.buffer, entry)) {
            continue;
        }
        const SyncStateMapping src = MapResourceState(b.beforeState, true);
        const SyncStateMapping dst = MapResourceState(b.afterState, false);

        VkBufferMemoryBarrier2 barrier{};
        barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
        barrier.srcStageMask = src.stageMask;
        barrier.srcAccessMask = src.accessMask;
        barrier.dstStageMask = dst.stageMask;
        barrier.dstAccessMask = dst.accessMask;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.buffer = entry.buffer;
        barrier.offset = b.offset;
        barrier.size = (b.size == UINT64_MAX) ? VK_WHOLE_SIZE : b.size;
        vkBufferBarriers.push_back(barrier);
    }

    std::vector<VkImageMemoryBarrier2> vkImageBarriers;
    vkImageBarriers.reserve(barriers.textureBarriers.size());
    for (const auto& t : barriers.textureBarriers) {
        VulkanTextureEntry entry{};
        if (!device_.TryGetTexture(t.texture, entry)) {
            continue;
        }
        const SyncStateMapping src = MapResourceState(t.beforeState, true);
        const SyncStateMapping dst = MapResourceState(t.afterState, false);

        VkImageMemoryBarrier2 barrier{};
        barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
        barrier.srcStageMask = src.stageMask;
        barrier.srcAccessMask = src.accessMask;
        barrier.dstStageMask = dst.stageMask;
        barrier.dstAccessMask = dst.accessMask;
        barrier.oldLayout = src.layout;
        barrier.newLayout = dst.layout;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = entry.image;
        barrier.subresourceRange.aspectMask = GetImageAspectFlags(entry.format);
        barrier.subresourceRange.baseMipLevel = t.baseMipLevel;
        barrier.subresourceRange.levelCount = t.mipLevelCount;
        barrier.subresourceRange.baseArrayLayer = t.baseArrayLayer;
        barrier.subresourceRange.layerCount = t.arrayLayerCount;
        vkImageBarriers.push_back(barrier);
    }

    if (vkBufferBarriers.empty() && vkImageBarriers.empty()) {
        return;
    }

    VkDependencyInfo depInfo{};
    depInfo.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    depInfo.bufferMemoryBarrierCount = static_cast<uint32_t>(vkBufferBarriers.size());
    depInfo.pBufferMemoryBarriers = vkBufferBarriers.empty() ? nullptr : vkBufferBarriers.data();
    depInfo.imageMemoryBarrierCount = static_cast<uint32_t>(vkImageBarriers.size());
    depInfo.pImageMemoryBarriers = vkImageBarriers.empty() ? nullptr : vkImageBarriers.data();
    vkCmdPipelineBarrier2(cmdBuf_, &depInfo);
    stats_.barriers += static_cast<uint32_t>(vkBufferBarriers.size() + vkImageBarriers.size());
}

void VulkanCommandList::ResetQueryPool(QueryPoolHandle queryPool, uint32_t firstQuery, uint32_t queryCount) {
    VulkanQueryPoolEntry entry{};
    if (!device_.TryGetQueryPool(queryPool, entry)) {
        return;
    }
    vkCmdResetQueryPool(cmdBuf_, entry.queryPool, firstQuery, queryCount);
}

void VulkanCommandList::WriteTimestamp(QueryPoolHandle queryPool, uint32_t queryIndex) {
    VulkanQueryPoolEntry entry{};
    if (!device_.TryGetQueryPool(queryPool, entry)) {
        return;
    }
    vkCmdWriteTimestamp2(cmdBuf_, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, entry.queryPool, queryIndex);
}

void VulkanCommandList::BeginDebugLabel(std::string_view name, const float color[4]) {
#if defined(RENDERER_ENABLE_DEBUG_UTILS) && RENDERER_ENABLE_DEBUG_UTILS
    if (!device_.IsDebugUtilsEnabled() || vkCmdBeginDebugUtilsLabelEXT == nullptr) {
        return;
    }
    const std::string label(name);
    VkDebugUtilsLabelEXT info{};
    info.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_LABEL_EXT;
    info.pLabelName = label.c_str();
    if (color != nullptr) {
        info.color[0] = color[0];
        info.color[1] = color[1];
        info.color[2] = color[2];
        info.color[3] = color[3];
    } else {
        info.color[0] = 0.25f;
        info.color[1] = 0.65f;
        info.color[2] = 0.95f;
        info.color[3] = 1.0f;
    }
    vkCmdBeginDebugUtilsLabelEXT(cmdBuf_, &info);
#else
    (void)name;
    (void)color;
#endif
}

void VulkanCommandList::EndDebugLabel() {
#if defined(RENDERER_ENABLE_DEBUG_UTILS) && RENDERER_ENABLE_DEBUG_UTILS
    if (!device_.IsDebugUtilsEnabled() || vkCmdEndDebugUtilsLabelEXT == nullptr) {
        return;
    }
    vkCmdEndDebugUtilsLabelEXT(cmdBuf_);
#endif
}

void VulkanCommandList::InsertDebugMarker(std::string_view name, const float color[4]) {
#if defined(RENDERER_ENABLE_DEBUG_UTILS) && RENDERER_ENABLE_DEBUG_UTILS
    if (!device_.IsDebugUtilsEnabled() || vkCmdInsertDebugUtilsLabelEXT == nullptr) {
        return;
    }
    const std::string label(name);
    VkDebugUtilsLabelEXT info{};
    info.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_LABEL_EXT;
    info.pLabelName = label.c_str();
    if (color != nullptr) {
        info.color[0] = color[0];
        info.color[1] = color[1];
        info.color[2] = color[2];
        info.color[3] = color[3];
    } else {
        info.color[0] = 0.95f;
        info.color[1] = 0.75f;
        info.color[2] = 0.25f;
        info.color[3] = 1.0f;
    }
    vkCmdInsertDebugUtilsLabelEXT(cmdBuf_, &info);
#else
    (void)name;
    (void)color;
#endif
}

// -----------------------------------------------------------------------------
// VulkanCommandPool
// -----------------------------------------------------------------------------
VulkanCommandPool::VulkanCommandPool(VulkanRhiDevice& device, QueueType queueType)
    : device_(device)
    , queueType_(queueType) {
    VkCommandPoolCreateInfo poolInfo{};
    poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    poolInfo.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    poolInfo.queueFamilyIndex = device_.GetQueueFamilyIndex(queueType_);

    if (vkCreateCommandPool(device_.GetVkDevice(), &poolInfo, nullptr, &pool_) != VK_SUCCESS) {
        pool_ = VK_NULL_HANDLE;
        device_.EmitDiagnostic(
            DiagnosticSubsystem::Rhi,
            DiagnosticSeverity::Error,
            "Failed to create VkCommandPool");
    }
}

VulkanCommandPool::~VulkanCommandPool() {
    commandLists_.clear();
    if (pool_ != VK_NULL_HANDLE) {
        vkDestroyCommandPool(device_.GetVkDevice(), pool_, nullptr);
        pool_ = VK_NULL_HANDLE;
    }
}

RhiCommandList* VulkanCommandPool::AllocateCommandList() {
    if (pool_ == VK_NULL_HANDLE) {
        return nullptr;
    }
    if (nextIndex_ < commandLists_.size()) {
        return commandLists_[nextIndex_++].get();
    }

    VkCommandBufferAllocateInfo allocInfo{};
    allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocInfo.commandPool = pool_;
    allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocInfo.commandBufferCount = 1u;

    VkCommandBuffer cmdBuf = VK_NULL_HANDLE;
    if (vkAllocateCommandBuffers(device_.GetVkDevice(), &allocInfo, &cmdBuf) != VK_SUCCESS) {
        device_.EmitDiagnostic(
            DiagnosticSubsystem::Rhi,
            DiagnosticSeverity::Error,
            "Failed to allocate VkCommandBuffer");
        return nullptr;
    }

    commandLists_.push_back(std::make_unique<VulkanCommandList>(device_, cmdBuf));
    return commandLists_[nextIndex_++].get();
}

void VulkanCommandPool::Reset() {
    if (pool_ != VK_NULL_HANDLE) {
        vkResetCommandPool(device_.GetVkDevice(), pool_, 0u);
    }
    nextIndex_ = 0u;
}

// -----------------------------------------------------------------------------
// VulkanDescriptorPool
// -----------------------------------------------------------------------------
VulkanDescriptorPool::VulkanDescriptorPool(VulkanRhiDevice& device, const DescriptorPoolDesc& desc)
    : device_(device) {
    std::vector<VkDescriptorPoolSize> vkPoolSizes;
    vkPoolSizes.reserve(desc.poolSizes.size());
    for (const auto& s : desc.poolSizes) {
        if (s.count == 0u) {
            continue;
        }
        VkDescriptorPoolSize poolSize{};
        poolSize.type = ToVkDescriptorType(s.type);
        poolSize.descriptorCount = s.count;
        vkPoolSizes.push_back(poolSize);
    }

    if (vkPoolSizes.empty()) {
        vkPoolSizes.push_back(VkDescriptorPoolSize{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, std::max(1u, desc.maxSets)});
    }

    VkDescriptorPoolCreateInfo poolInfo{};
    poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    poolInfo.flags = desc.allowUpdateAfterBind ? VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT : 0u;
    poolInfo.maxSets = std::max(1u, desc.maxSets);
    poolInfo.poolSizeCount = static_cast<uint32_t>(vkPoolSizes.size());
    poolInfo.pPoolSizes = vkPoolSizes.data();

    if (vkCreateDescriptorPool(device_.GetVkDevice(), &poolInfo, nullptr, &pool_) != VK_SUCCESS) {
        pool_ = VK_NULL_HANDLE;
        device_.EmitDiagnostic(
            DiagnosticSubsystem::Rhi,
            DiagnosticSeverity::Error,
            "Failed to create VkDescriptorPool");
        return;
    }

    SetDebugObjectName(
        device_.GetVkDevice(),
        VK_OBJECT_TYPE_DESCRIPTOR_POOL,
        reinterpret_cast<uint64_t>(pool_),
        desc.debugName,
        device_.IsDebugUtilsEnabled());
}

VulkanDescriptorPool::~VulkanDescriptorPool() {
    for (const DescriptorSetHandle handle : allocatedSets_) {
        device_.UnregisterDescriptorSet(handle);
    }
    allocatedSets_.clear();

    if (pool_ != VK_NULL_HANDLE) {
        vkDestroyDescriptorPool(device_.GetVkDevice(), pool_, nullptr);
        pool_ = VK_NULL_HANDLE;
    }
}

DescriptorSetHandle VulkanDescriptorPool::AllocateDescriptorSet(
    DescriptorSetLayoutHandle layout,
    uint32_t variableDescriptorCount) {
    if (pool_ == VK_NULL_HANDLE) {
        return {};
    }

    VulkanDescriptorSetLayoutEntry layoutEntry{};
    if (!device_.TryGetDescriptorSetLayout(layout, layoutEntry)) {
        device_.EmitDiagnostic(
            DiagnosticSubsystem::Rhi,
            DiagnosticSeverity::Warn,
            "VulkanDescriptorPool::AllocateDescriptorSet called with invalid DescriptorSetLayoutHandle");
        return {};
    }

    VkDescriptorSetVariableDescriptorCountAllocateInfo variableInfo{};
    variableInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_VARIABLE_DESCRIPTOR_COUNT_ALLOCATE_INFO;
    variableInfo.descriptorSetCount = 1u;
    variableInfo.pDescriptorCounts = &variableDescriptorCount;

    VkDescriptorSetAllocateInfo allocInfo{};
    allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    allocInfo.pNext = (variableDescriptorCount > 0u) ? &variableInfo : nullptr;
    allocInfo.descriptorPool = pool_;
    allocInfo.descriptorSetCount = 1u;
    allocInfo.pSetLayouts = &layoutEntry.layout;

    VkDescriptorSet vkSet = VK_NULL_HANDLE;
    if (vkAllocateDescriptorSets(device_.GetVkDevice(), &allocInfo, &vkSet) != VK_SUCCESS) {
        device_.EmitDiagnostic(
            DiagnosticSubsystem::Rhi,
            DiagnosticSeverity::Warn,
            "Failed to allocate VkDescriptorSet from VulkanDescriptorPool");
        return {};
    }

    const DescriptorSetHandle handle = device_.RegisterDescriptorSet(vkSet);
    allocatedSets_.push_back(handle);
    return handle;
}

void VulkanDescriptorPool::UpdateDescriptorSet(
    DescriptorSetHandle set,
    std::span<const DescriptorWrite> writes) {
    VkDescriptorSet vkSet = VK_NULL_HANDLE;
    if (!device_.TryGetDescriptorSet(set, vkSet) || writes.empty()) {
        return;
    }

    std::vector<VkDescriptorBufferInfo> bufferInfos;
    std::vector<VkDescriptorImageInfo> imageInfos;
    std::vector<VkWriteDescriptorSet> vkWrites;
    bufferInfos.reserve(writes.size());
    imageInfos.reserve(writes.size());
    vkWrites.reserve(writes.size());

    for (const auto& w : writes) {
        VkWriteDescriptorSet write{};
        write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        write.dstSet = vkSet;
        write.dstBinding = w.binding;
        write.dstArrayElement = w.arrayElement;
        write.descriptorCount = 1u;
        write.descriptorType = ToVkDescriptorType(w.type);

        if (w.type == DescriptorType::UniformBuffer || w.type == DescriptorType::StorageBuffer) {
            VulkanBufferEntry bufEntry{};
            if (!device_.TryGetBuffer(w.buffer, bufEntry)) {
                continue;
            }
            VkDescriptorBufferInfo info{};
            info.buffer = bufEntry.buffer;
            info.offset = w.bufferOffset;
            info.range = (w.bufferRange == UINT64_MAX) ? VK_WHOLE_SIZE : w.bufferRange;
            bufferInfos.push_back(info);
            write.pBufferInfo = &bufferInfos.back();
            vkWrites.push_back(write);
        } else {
            VkDescriptorImageInfo info{};
            if (w.sampler.IsValid()) {
                VulkanSamplerEntry sampEntry{};
                if (device_.TryGetSampler(w.sampler, sampEntry)) {
                    info.sampler = sampEntry.sampler;
                }
            }
            if (w.texture.IsValid()) {
                VulkanTextureEntry texEntry{};
                if (device_.TryGetTexture(w.texture, texEntry)) {
                    info.imageView = texEntry.imageView;
                    info.imageLayout = (w.type == DescriptorType::StorageImage)
                        ? VK_IMAGE_LAYOUT_GENERAL
                        : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                }
            }
            imageInfos.push_back(info);
            write.pImageInfo = &imageInfos.back();
            vkWrites.push_back(write);
        }
    }

    if (!vkWrites.empty()) {
        vkUpdateDescriptorSets(
            device_.GetVkDevice(),
            static_cast<uint32_t>(vkWrites.size()),
            vkWrites.data(),
            0u,
            nullptr);
    }
}

void VulkanDescriptorPool::Reset() {
    for (const DescriptorSetHandle handle : allocatedSets_) {
        device_.UnregisterDescriptorSet(handle);
    }
    allocatedSets_.clear();

    if (pool_ != VK_NULL_HANDLE) {
        vkResetDescriptorPool(device_.GetVkDevice(), pool_, 0u);
    }
}

} // namespace renderer::rhi::vk
