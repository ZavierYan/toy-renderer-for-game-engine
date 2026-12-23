#pragma once

#include <renderer/frame/frame_timeline.hpp>
#include <renderer/rhi/handle.hpp>
#include <renderer/rhi/rhi.hpp>
#include <renderer/rhi/types.hpp>

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace renderer::frame {

class UploadManager {
public:
    static constexpr uint64_t kDefaultChunkSize = 4u * 1024u * 1024u; // 4 MiB

    explicit UploadManager(
        rhi::RhiDevice& device,
        uint64_t chunkSize = kDefaultChunkSize,
        std::string_view debugName = "UploadManager");
    ~UploadManager();

    UploadManager(const UploadManager&) = delete;
    UploadManager& operator=(const UploadManager&) = delete;

    // Thread-safe enqueue from any worker or main thread.
    // Returns a non-zero monotonic upload ticket on success, or 0 if inputs are invalid/empty.
    [[nodiscard]] uint64_t EnqueueBufferUpload(
        rhi::BufferHandle dst,
        uint64_t dstOffset,
        const void* data,
        uint64_t size,
        rhi::ResourceState dstAfterState = rhi::ResourceState::Common);

    [[nodiscard]] uint64_t EnqueueBufferUpload(
        rhi::BufferHandle dst,
        uint64_t dstOffset,
        std::span<const uint8_t> data,
        rhi::ResourceState dstAfterState = rhi::ResourceState::Common) {
        return EnqueueBufferUpload(dst, dstOffset, data.data(), data.size(), dstAfterState);
    }

    [[nodiscard]] uint64_t EnqueueTextureUpload(
        rhi::TextureHandle dst,
        uint32_t width,
        uint32_t height,
        rhi::Format format,
        const void* data,
        uint64_t size,
        uint32_t mipLevel = 0,
        uint32_t arrayLayer = 0,
        rhi::ResourceState dstAfterState = rhi::ResourceState::ShaderRead);

    [[nodiscard]] uint64_t EnqueueTextureUpload(
        rhi::TextureHandle dst,
        uint32_t width,
        uint32_t height,
        rhi::Format format,
        std::span<const uint8_t> data,
        uint32_t mipLevel = 0,
        uint32_t arrayLayer = 0,
        rhi::ResourceState dstAfterState = rhi::ResourceState::ShaderRead) {
        return EnqueueTextureUpload(
            dst, width, height, format, data.data(), data.size(), mipLevel, arrayLayer, dstAfterState);
    }

    // Called at frame start on the render thread to record all pending copies into 'cmd'.
    // Seals active staging chunks with 'submitTimeline' for later reclamation.
    // Returns the number of recorded copy operations.
    size_t RecordPendingUploads(rhi::RhiCommandList& cmd, uint64_t submitTimeline);

    // Reclaims all in-flight staging chunks with retireTimeline <= completedTimeline back to the free ring.
    // Returns the number of reclaimed chunks.
    size_t Reclaim(uint64_t completedTimeline);

    // Startup/test helper: records all pending uploads, submits on Graphics queue, waits, and reclaims.
    // If timelineSemaphore is valid, signals and waits on it; otherwise falls back to WaitIdle().
    void FlushAndWait(rhi::TimelineSemaphoreHandle timelineSemaphore = {});

    // FrameTimeline-synchronized FlushAndWait: advances FrameTimeline::currentValue_ cleanly so
    // the timeline counter stays in sync with GPU signals.
    void FlushAndWait(FrameTimeline& timeline);

    [[nodiscard]] size_t GetPendingUploadCount() const;
    [[nodiscard]] size_t GetActiveChunkCount() const;
    [[nodiscard]] size_t GetInFlightChunkCount() const;
    [[nodiscard]] size_t GetFreeChunkCount() const;
    [[nodiscard]] size_t GetTotalChunkCount() const;

private:
    struct StagingChunk {
        rhi::BufferHandle buffer{};
        uint64_t capacity = 0;
        uint64_t offset = 0;
        uint8_t* mappedPtr = nullptr;
        uint64_t retireTimeline = 0;
    };

    struct PendingBufferCopy {
        rhi::BufferHandle srcBuffer{};
        uint64_t srcOffset = 0;
        rhi::BufferHandle dstBuffer{};
        uint64_t dstOffset = 0;
        uint64_t size = 0;
        rhi::ResourceState dstAfterState = rhi::ResourceState::Common;
    };

    struct PendingTextureCopy {
        rhi::BufferHandle srcBuffer{};
        uint64_t srcOffset = 0;
        rhi::TextureHandle dstTexture{};
        uint32_t width = 0;
        uint32_t height = 0;
        uint32_t mipLevel = 0;
        uint32_t arrayLayer = 0;
        rhi::ResourceState dstAfterState = rhi::ResourceState::ShaderRead;
    };

    struct StagingSlice {
        rhi::BufferHandle buffer{};
        uint64_t offset = 0;
        uint8_t* mappedPtr = nullptr;
    };

    // Must be called with mutex_ held.
    StagingSlice AllocateStagingLocked(uint64_t size, uint64_t alignment);
    void DestroyChunksLocked(std::vector<StagingChunk>& chunks);

    rhi::RhiDevice& device_;
    uint64_t chunkSize_ = kDefaultChunkSize;
    std::string debugName_;

    mutable std::mutex mutex_;
    std::vector<StagingChunk> activeChunks_;
    std::vector<StagingChunk> inFlightChunks_;
    std::vector<StagingChunk> freeChunks_;
    std::vector<PendingBufferCopy> pendingBufferCopies_;
    std::vector<PendingTextureCopy> pendingTextureCopies_;
    uint64_t nextTicket_ = 1;
    uint64_t totalChunksCreated_ = 0;
    uint64_t internalFlushTimeline_ = 0;
};

} // namespace renderer::frame
