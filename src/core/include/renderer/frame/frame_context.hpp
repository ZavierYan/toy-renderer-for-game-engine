#pragma once

#include <renderer/frame/deferred_deletion_queue.hpp>
#include <renderer/frame/frame_timeline.hpp>
#include <renderer/frame/thread_affinity.hpp>
#include <renderer/frame/thread_frame_context.hpp>
#include <renderer/rhi/rhi.hpp>

#include <cstdint>
#include <vector>

namespace renderer::frame {

constexpr uint32_t kDefaultFramesInFlight = 2u;

struct FrameContextDesc {
    uint32_t framesInFlight = kDefaultFramesInFlight;
    uint32_t workerCount = 1u;
    rhi::QueueType queueType = rhi::QueueType::Graphics;
    bool createPerFrameDescriptorPool = true;
    uint32_t descriptorPoolMaxSets = 64u;
};

struct FrameContext {
    uint32_t slotIndex = 0u;
    uint64_t frameTimelineValue = 0u;
    std::vector<ThreadFrameContext> threadContexts;

    [[nodiscard]] ThreadFrameContext& GetThreadContext(uint32_t workerIndex = 0u) {
        return threadContexts.at(workerIndex);
    }

    [[nodiscard]] const ThreadFrameContext& GetThreadContext(uint32_t workerIndex = 0u) const {
        return threadContexts.at(workerIndex);
    }

    void Reset() {
        for (auto& ctx : threadContexts) {
            ctx.Reset();
        }
    }
};

class FrameContextRing {
public:
    FrameContextRing(
        rhi::RhiDevice& device,
        FrameTimeline& timeline,
        DeferredDeletionQueue& deletionQueue,
        const FrameContextDesc& desc = {});
    ~FrameContextRing();

    FrameContextRing(const FrameContextRing&) = delete;
    FrameContextRing& operator=(const FrameContextRing&) = delete;

    // Render-Owner thread only: waits for the next slot's prior GPU work, flushes completed
    // deferred deletions, resets the slot's command/descriptor pools, and advances the timeline.
    [[nodiscard]] FrameContext& BeginFrame();

    [[nodiscard]] uint32_t GetFramesInFlight() const noexcept { return static_cast<uint32_t>(slots_.size()); }
    [[nodiscard]] uint32_t GetWorkerCount() const noexcept { return workerCount_; }

    // Drains the device, flushes all deferred deletions, and releases per-frame RHI pools.
    void Shutdown();

private:
    rhi::RhiDevice& device_;
    FrameTimeline& timeline_;
    DeferredDeletionQueue& deletionQueue_;
    ThreadAffinityGuard threadAffinity_{};

    std::vector<FrameContext> slots_;
    uint32_t workerCount_ = 1u;
    uint32_t nextSlotIndex_ = 0u;
    bool shutdown_ = false;
};

} // namespace renderer::frame
