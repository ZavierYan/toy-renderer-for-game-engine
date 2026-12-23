#include <renderer/frame/frame_context.hpp>

#include <algorithm>

namespace renderer::frame {

FrameContextRing::FrameContextRing(
    rhi::RhiDevice& device,
    FrameTimeline& timeline,
    DeferredDeletionQueue& deletionQueue,
    const FrameContextDesc& desc)
    : device_(device)
    , timeline_(timeline)
    , deletionQueue_(deletionQueue)
    , workerCount_(std::max(1u, desc.workerCount)) {
    const uint32_t frameCount = std::max(1u, desc.framesInFlight);
    slots_.resize(frameCount);

    for (uint32_t slotIdx = 0u; slotIdx < frameCount; ++slotIdx) {
        FrameContext& slot = slots_[slotIdx];
        slot.slotIndex = slotIdx;
        slot.frameTimelineValue = 0u;
        slot.threadContexts.resize(workerCount_);

        for (uint32_t workerIdx = 0u; workerIdx < workerCount_; ++workerIdx) {
            ThreadFrameContext& tctx = slot.threadContexts[workerIdx];
            tctx.workerIndex = workerIdx;
            tctx.commandPool = device_.CreateCommandPool(desc.queueType);

            if (desc.createPerFrameDescriptorPool && desc.descriptorPoolMaxSets > 0u) {
                rhi::DescriptorPoolDesc poolDesc{};
                poolDesc.maxSets = desc.descriptorPoolMaxSets;
                poolDesc.poolSizes = {
                    rhi::DescriptorPoolSize{rhi::DescriptorType::UniformBuffer, desc.descriptorPoolMaxSets * 2u},
                    rhi::DescriptorPoolSize{rhi::DescriptorType::StorageBuffer, desc.descriptorPoolMaxSets * 2u},
                    rhi::DescriptorPoolSize{rhi::DescriptorType::SampledImage, desc.descriptorPoolMaxSets * 4u},
                    rhi::DescriptorPoolSize{rhi::DescriptorType::CombinedImageSampler, desc.descriptorPoolMaxSets * 4u},
                    rhi::DescriptorPoolSize{rhi::DescriptorType::Sampler, desc.descriptorPoolMaxSets * 2u},
                    rhi::DescriptorPoolSize{rhi::DescriptorType::StorageImage, desc.descriptorPoolMaxSets},
                };
                tctx.descriptorPool = device_.CreateDescriptorPool(poolDesc);
            }
        }
    }
}

FrameContextRing::~FrameContextRing() {
    Shutdown();
}

FrameContext& FrameContextRing::BeginFrame() {
    threadAffinity_.AssertOwnerThread("FrameContextRing::BeginFrame");

    FrameContext& slot = slots_[nextSlotIndex_];
    nextSlotIndex_ = (nextSlotIndex_ + 1u) % static_cast<uint32_t>(slots_.size());

    if (slot.frameTimelineValue > 0u) {
        timeline_.WaitFor(slot.frameTimelineValue);
    }

    deletionQueue_.Flush(timeline_.GetCompletedValue());
    slot.Reset();
    slot.frameTimelineValue = timeline_.Advance();
    return slot;
}

void FrameContextRing::Shutdown() {
    if (shutdown_) {
        return;
    }
    threadAffinity_.AssertOwnerThread("FrameContextRing::Shutdown");
    shutdown_ = true;

    device_.WaitIdle();
    deletionQueue_.FlushAll();
    slots_.clear();
}

} // namespace renderer::frame
