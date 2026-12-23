#pragma once

#include <renderer/frame/thread_affinity.hpp>
#include <renderer/rhi/rhi.hpp>

#include <cstdint>
#include <string_view>

namespace renderer::frame {

class FrameTimeline {
public:
    explicit FrameTimeline(rhi::RhiDevice& device, std::string_view debugName = "FrameTimeline");
    ~FrameTimeline();

    FrameTimeline(const FrameTimeline&) = delete;
    FrameTimeline& operator=(const FrameTimeline&) = delete;

    // Monotonically advances the timeline target value (Render-Owner thread only).
    [[nodiscard]] uint64_t Advance();

    [[nodiscard]] uint64_t GetCurrentValue() const noexcept { return currentValue_; }
    [[nodiscard]] uint64_t GetCompletedValue() const;
    [[nodiscard]] bool IsComplete(uint64_t value) const;
    void WaitFor(uint64_t value) const;

    [[nodiscard]] rhi::TimelineSemaphoreHandle GetSemaphore() const noexcept { return semaphore_; }

    [[nodiscard]] rhi::TimelineSubmitOp MakeSignalOp(uint64_t value) const noexcept {
        return rhi::TimelineSubmitOp{.semaphore = semaphore_, .value = value};
    }

    [[nodiscard]] rhi::TimelineSubmitOp MakeWaitOp(uint64_t value) const noexcept {
        return rhi::TimelineSubmitOp{.semaphore = semaphore_, .value = value};
    }

    [[nodiscard]] const ThreadAffinityGuard& GetThreadAffinity() const noexcept { return threadAffinity_; }

private:
    rhi::RhiDevice& device_;
    rhi::TimelineSemaphoreHandle semaphore_{};
    uint64_t currentValue_ = 0u;
    ThreadAffinityGuard threadAffinity_{};
};

} // namespace renderer::frame
