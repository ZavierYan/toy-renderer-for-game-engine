#include <renderer/frame/frame_timeline.hpp>

namespace renderer::frame {

FrameTimeline::FrameTimeline(rhi::RhiDevice& device, std::string_view debugName)
    : device_(device)
    , semaphore_(device_.CreateTimelineSemaphore(0u, debugName)) {}

FrameTimeline::~FrameTimeline() {
    if (semaphore_.IsValid()) {
        device_.DestroyTimelineSemaphore(semaphore_);
        semaphore_ = {};
    }
}

uint64_t FrameTimeline::Advance() {
    threadAffinity_.AssertOwnerThread("FrameTimeline::Advance");
    return ++currentValue_;
}

uint64_t FrameTimeline::GetCompletedValue() const {
    if (!semaphore_.IsValid()) {
        return currentValue_;
    }
    return device_.GetTimelineValue(semaphore_);
}

bool FrameTimeline::IsComplete(uint64_t value) const {
    return GetCompletedValue() >= value;
}

void FrameTimeline::WaitFor(uint64_t value) const {
    if (value == 0u || !semaphore_.IsValid()) {
        return;
    }
    if (device_.GetTimelineValue(semaphore_) < value) {
        device_.WaitTimeline(semaphore_, value);
    }
}

} // namespace renderer::frame
