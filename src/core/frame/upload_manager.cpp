#include <renderer/frame/upload_manager.hpp>

#include <algorithm>
#include <cstring>
#include <utility>

namespace renderer::frame {

namespace {

constexpr uint64_t kStagingCopyAlignment = 16u;

[[nodiscard]] constexpr uint64_t AlignUp(uint64_t value, uint64_t alignment) noexcept {
    if (alignment <= 1u) {
        return value;
    }
    const uint64_t remainder = value % alignment;
    return remainder == 0u ? value : (value + (alignment - remainder));
}

} // namespace

UploadManager::UploadManager(
    rhi::RhiDevice& device,
    uint64_t chunkSize,
    std::string_view debugName)
    : device_(device)
    , chunkSize_(std::max<uint64_t>(chunkSize, 1024u))
    , debugName_(debugName) {}

UploadManager::~UploadManager() {
    std::lock_guard<std::mutex> lock(mutex_);
    pendingBufferCopies_.clear();
    pendingTextureCopies_.clear();
    DestroyChunksLocked(activeChunks_);
    DestroyChunksLocked(inFlightChunks_);
    DestroyChunksLocked(freeChunks_);
}

void UploadManager::DestroyChunksLocked(std::vector<StagingChunk>& chunks) {
    for (StagingChunk& chunk : chunks) {
        if (chunk.buffer.IsValid()) {
            if (chunk.mappedPtr != nullptr) {
                device_.UnmapBuffer(chunk.buffer);
            }
            device_.DestroyBuffer(chunk.buffer);
        }
    }
    chunks.clear();
}

UploadManager::StagingSlice UploadManager::AllocateStagingLocked(uint64_t size, uint64_t alignment) {
    const uint64_t effectiveAlign = std::max<uint64_t>(alignment, 1u);

    if (!activeChunks_.empty()) {
        StagingChunk& tail = activeChunks_.back();
        const uint64_t alignedOffset = AlignUp(tail.offset, effectiveAlign);
        if (alignedOffset + size <= tail.capacity) {
            tail.offset = alignedOffset + size;
            return StagingSlice{tail.buffer, alignedOffset, tail.mappedPtr + alignedOffset};
        }
    }

    // Try to reuse a free chunk with sufficient capacity (prefer smallest fitting chunk)
    size_t bestIndex = freeChunks_.size();
    for (size_t i = 0; i < freeChunks_.size(); ++i) {
        if (freeChunks_[i].capacity >= size) {
            if (bestIndex == freeChunks_.size() || freeChunks_[i].capacity < freeChunks_[bestIndex].capacity) {
                bestIndex = i;
            }
        }
    }

    if (bestIndex < freeChunks_.size()) {
        StagingChunk reused = freeChunks_[bestIndex];
        freeChunks_.erase(freeChunks_.begin() + static_cast<std::ptrdiff_t>(bestIndex));
        reused.offset = size;
        reused.retireTimeline = 0;
        activeChunks_.push_back(reused);
        return StagingSlice{reused.buffer, 0u, reused.mappedPtr};
    }

    // Allocate a new staging chunk
    const uint64_t capacity = std::max(chunkSize_, size);
    const std::string chunkName = debugName_ + "_Chunk" + std::to_string(totalChunksCreated_++);

    rhi::BufferDesc desc{};
    desc.size = capacity;
    desc.usage = rhi::BufferUsageFlags::TransferSrc;
    desc.memoryUsage = rhi::MemoryUsage::CpuToGpu;
    desc.debugName = chunkName;

    rhi::BufferHandle buffer = device_.CreateBuffer(desc);
    if (!buffer.IsValid()) {
        return StagingSlice{};
    }

    auto* mapped = static_cast<uint8_t*>(device_.MapBuffer(buffer));
    if (mapped == nullptr) {
        device_.DestroyBuffer(buffer);
        return StagingSlice{};
    }

    StagingChunk chunk{buffer, capacity, size, mapped, 0u};
    activeChunks_.push_back(chunk);
    return StagingSlice{chunk.buffer, 0u, chunk.mappedPtr};
}

uint64_t UploadManager::EnqueueBufferUpload(
    rhi::BufferHandle dst,
    uint64_t dstOffset,
    const void* data,
    uint64_t size,
    rhi::ResourceState dstAfterState) {
    if (!dst.IsValid() || data == nullptr || size == 0u) {
        return 0u;
    }

    std::lock_guard<std::mutex> lock(mutex_);
    const StagingSlice slice = AllocateStagingLocked(size, kStagingCopyAlignment);
    if (!slice.buffer.IsValid() || slice.mappedPtr == nullptr) {
        return 0u;
    }

    std::memcpy(slice.mappedPtr, data, static_cast<size_t>(size));
    pendingBufferCopies_.push_back(PendingBufferCopy{
        slice.buffer,
        slice.offset,
        dst,
        dstOffset,
        size,
        dstAfterState,
    });
    return nextTicket_++;
}

uint64_t UploadManager::EnqueueTextureUpload(
    rhi::TextureHandle dst,
    uint32_t width,
    uint32_t height,
    rhi::Format /*format*/,
    const void* data,
    uint64_t size,
    uint32_t mipLevel,
    uint32_t arrayLayer,
    rhi::ResourceState dstAfterState) {
    if (!dst.IsValid() || width == 0u || height == 0u || data == nullptr || size == 0u) {
        return 0u;
    }

    std::lock_guard<std::mutex> lock(mutex_);
    const StagingSlice slice = AllocateStagingLocked(size, kStagingCopyAlignment);
    if (!slice.buffer.IsValid() || slice.mappedPtr == nullptr) {
        return 0u;
    }

    std::memcpy(slice.mappedPtr, data, static_cast<size_t>(size));
    pendingTextureCopies_.push_back(PendingTextureCopy{
        slice.buffer,
        slice.offset,
        dst,
        width,
        height,
        mipLevel,
        arrayLayer,
        dstAfterState,
    });
    return nextTicket_++;
}

size_t UploadManager::RecordPendingUploads(rhi::RhiCommandList& cmd, uint64_t submitTimeline) {
    std::vector<PendingBufferCopy> bufferCopies;
    std::vector<PendingTextureCopy> textureCopies;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (pendingBufferCopies_.empty() && pendingTextureCopies_.empty()) {
            return 0u;
        }
        bufferCopies.swap(pendingBufferCopies_);
        textureCopies.swap(pendingTextureCopies_);

        for (StagingChunk& chunk : activeChunks_) {
            chunk.retireTimeline = submitTimeline;
            inFlightChunks_.push_back(chunk);
        }
        activeChunks_.clear();
    }

    // Pre-copy barriers for textures (Undefined -> TransferDst)
    if (!textureCopies.empty()) {
        rhi::BarrierBatch preBarriers{};
        preBarriers.textureBarriers.reserve(textureCopies.size());
        for (const PendingTextureCopy& copy : textureCopies) {
            rhi::TextureBarrier barrier{};
            barrier.texture = copy.dstTexture;
            barrier.beforeState = rhi::ResourceState::Undefined;
            barrier.afterState = rhi::ResourceState::TransferDst;
            barrier.baseMipLevel = copy.mipLevel;
            barrier.mipLevelCount = 1u;
            barrier.baseArrayLayer = copy.arrayLayer;
            barrier.arrayLayerCount = 1u;
            preBarriers.textureBarriers.push_back(barrier);
        }
        cmd.PipelineBarrier(preBarriers);
    }

    // Record buffer copies
    for (const PendingBufferCopy& copy : bufferCopies) {
        rhi::BufferCopyRegion region{};
        region.srcOffset = copy.srcOffset;
        region.dstOffset = copy.dstOffset;
        region.size = copy.size;
        cmd.CopyBuffer(copy.srcBuffer, copy.dstBuffer, region);
    }

    // Record texture copies
    for (const PendingTextureCopy& copy : textureCopies) {
        rhi::BufferToTextureCopyRegion region{};
        region.bufferOffset = copy.srcOffset;
        region.mipLevel = copy.mipLevel;
        region.baseArrayLayer = copy.arrayLayer;
        region.layerCount = 1u;
        region.extentWidth = copy.width;
        region.extentHeight = copy.height;
        region.extentDepth = 1u;
        cmd.CopyBufferToTexture(copy.srcBuffer, copy.dstTexture, region);
    }

    // Post-copy barriers (TransferDst -> requested dstAfterState)
    rhi::BarrierBatch postBarriers{};
    postBarriers.bufferBarriers.reserve(bufferCopies.size());
    for (const PendingBufferCopy& copy : bufferCopies) {
        if (copy.dstAfterState != rhi::ResourceState::TransferDst) {
            rhi::BufferBarrier barrier{};
            barrier.buffer = copy.dstBuffer;
            barrier.beforeState = rhi::ResourceState::TransferDst;
            barrier.afterState = copy.dstAfterState;
            barrier.offset = copy.dstOffset;
            barrier.size = copy.size;
            postBarriers.bufferBarriers.push_back(barrier);
        }
    }
    postBarriers.textureBarriers.reserve(textureCopies.size());
    for (const PendingTextureCopy& copy : textureCopies) {
        if (copy.dstAfterState != rhi::ResourceState::TransferDst) {
            rhi::TextureBarrier barrier{};
            barrier.texture = copy.dstTexture;
            barrier.beforeState = rhi::ResourceState::TransferDst;
            barrier.afterState = copy.dstAfterState;
            barrier.baseMipLevel = copy.mipLevel;
            barrier.mipLevelCount = 1u;
            barrier.baseArrayLayer = copy.arrayLayer;
            barrier.arrayLayerCount = 1u;
            postBarriers.textureBarriers.push_back(barrier);
        }
    }

    if (!postBarriers.bufferBarriers.empty() || !postBarriers.textureBarriers.empty()) {
        cmd.PipelineBarrier(postBarriers);
    }

    return bufferCopies.size() + textureCopies.size();
}

size_t UploadManager::Reclaim(uint64_t completedTimeline) {
    std::lock_guard<std::mutex> lock(mutex_);
    size_t reclaimedCount = 0u;
    auto it = inFlightChunks_.begin();
    while (it != inFlightChunks_.end()) {
        if (it->retireTimeline <= completedTimeline) {
            StagingChunk chunk = *it;
            chunk.offset = 0u;
            chunk.retireTimeline = 0u;
            freeChunks_.push_back(chunk);
            it = inFlightChunks_.erase(it);
            ++reclaimedCount;
        } else {
            ++it;
        }
    }
    return reclaimedCount;
}

void UploadManager::FlushAndWait(rhi::TimelineSemaphoreHandle timelineSemaphore) {
    if (GetPendingUploadCount() == 0u) {
        return;
    }

    auto cmdPool = device_.CreateCommandPool(rhi::QueueType::Graphics);
    if (!cmdPool) {
        return;
    }

    rhi::RhiCommandList* cmd = cmdPool->AllocateCommandList();
    if (cmd == nullptr) {
        return;
    }

    uint64_t submitTimeline = 0u;
    if (timelineSemaphore.IsValid()) {
        submitTimeline = device_.GetTimelineValue(timelineSemaphore) + 1u;
    } else {
        std::lock_guard<std::mutex> lock(mutex_);
        submitTimeline = ++internalFlushTimeline_;
    }

    cmd->Begin();
    const size_t recorded = RecordPendingUploads(*cmd, submitTimeline);
    cmd->End();

    if (recorded == 0u) {
        return;
    }

    rhi::SubmitInfo submitInfo{};
    submitInfo.queue = rhi::QueueType::Graphics;
    submitInfo.commandLists.push_back(cmd);
    if (timelineSemaphore.IsValid()) {
        submitInfo.signalTimelines.push_back(rhi::TimelineSubmitOp{timelineSemaphore, submitTimeline});
    }

    device_.Submit(submitInfo);

    if (timelineSemaphore.IsValid()) {
        device_.WaitTimeline(timelineSemaphore, submitTimeline);
    } else {
        device_.WaitIdle();
    }

    Reclaim(submitTimeline);
}

void UploadManager::FlushAndWait(FrameTimeline& timeline) {
    if (GetPendingUploadCount() == 0u) {
        return;
    }

    auto cmdPool = device_.CreateCommandPool(rhi::QueueType::Graphics);
    if (!cmdPool) {
        return;
    }

    rhi::RhiCommandList* cmd = cmdPool->AllocateCommandList();
    if (cmd == nullptr) {
        return;
    }

    const uint64_t submitTimeline = timeline.Advance();

    cmd->Begin();
    const size_t recorded = RecordPendingUploads(*cmd, submitTimeline);
    cmd->End();

    if (recorded == 0u) {
        device_.SignalTimeline(timeline.GetSemaphore(), submitTimeline);
        return;
    }

    rhi::SubmitInfo submitInfo{};
    submitInfo.queue = rhi::QueueType::Graphics;
    submitInfo.commandLists.push_back(cmd);
    submitInfo.signalTimelines.push_back(timeline.MakeSignalOp(submitTimeline));

    device_.Submit(submitInfo);
    timeline.WaitFor(submitTimeline);
    Reclaim(submitTimeline);
}

size_t UploadManager::GetPendingUploadCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return pendingBufferCopies_.size() + pendingTextureCopies_.size();
}

size_t UploadManager::GetActiveChunkCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return activeChunks_.size();
}

size_t UploadManager::GetInFlightChunkCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return inFlightChunks_.size();
}

size_t UploadManager::GetFreeChunkCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return freeChunks_.size();
}

size_t UploadManager::GetTotalChunkCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return activeChunks_.size() + inFlightChunks_.size() + freeChunks_.size();
}

} // namespace renderer::frame
