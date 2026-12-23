#include <renderer/frame/deferred_deletion_queue.hpp>

#include <algorithm>

namespace renderer::frame {

DeferredDeletionQueue::DeferredDeletionQueue(rhi::RhiDevice& device)
    : device_(device) {}

DeferredDeletionQueue::~DeferredDeletionQueue() {
    FlushAll();
}

void DeferredDeletionQueue::Enqueue(rhi::BufferHandle handle, uint64_t retireTimeline) {
    if (!handle.IsValid()) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    pending_.push_back(PendingEntry{retireTimeline, handle});
}

void DeferredDeletionQueue::Enqueue(rhi::TextureHandle handle, uint64_t retireTimeline) {
    if (!handle.IsValid()) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    pending_.push_back(PendingEntry{retireTimeline, handle});
}

void DeferredDeletionQueue::Enqueue(rhi::SamplerHandle handle, uint64_t retireTimeline) {
    if (!handle.IsValid()) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    pending_.push_back(PendingEntry{retireTimeline, handle});
}

void DeferredDeletionQueue::Enqueue(rhi::ShaderModuleHandle handle, uint64_t retireTimeline) {
    if (!handle.IsValid()) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    pending_.push_back(PendingEntry{retireTimeline, handle});
}

void DeferredDeletionQueue::Enqueue(rhi::DescriptorSetLayoutHandle handle, uint64_t retireTimeline) {
    if (!handle.IsValid()) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    pending_.push_back(PendingEntry{retireTimeline, handle});
}

void DeferredDeletionQueue::Enqueue(rhi::PipelineLayoutHandle handle, uint64_t retireTimeline) {
    if (!handle.IsValid()) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    pending_.push_back(PendingEntry{retireTimeline, handle});
}

void DeferredDeletionQueue::Enqueue(rhi::PipelineHandle handle, uint64_t retireTimeline) {
    if (!handle.IsValid()) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    pending_.push_back(PendingEntry{retireTimeline, handle});
}

void DeferredDeletionQueue::Enqueue(rhi::QueryPoolHandle handle, uint64_t retireTimeline) {
    if (!handle.IsValid()) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    pending_.push_back(PendingEntry{retireTimeline, handle});
}

void DeferredDeletionQueue::Enqueue(rhi::TimelineSemaphoreHandle handle, uint64_t retireTimeline) {
    if (!handle.IsValid()) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    pending_.push_back(PendingEntry{retireTimeline, handle});
}

void DeferredDeletionQueue::EnqueueCallback(std::function<void()> callback, uint64_t retireTimeline) {
    if (!callback) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    pending_.push_back(PendingEntry{retireTimeline, std::move(callback)});
}

size_t DeferredDeletionQueue::Flush(uint64_t completedTimeline) {
    std::vector<EntryPayload> ready;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = std::stable_partition(
            pending_.begin(),
            pending_.end(),
            [completedTimeline](const PendingEntry& entry) {
                return entry.retireTimeline > completedTimeline;
            });
        ready.reserve(static_cast<size_t>(std::distance(it, pending_.end())));
        for (auto readyIt = it; readyIt != pending_.end(); ++readyIt) {
            ready.push_back(std::move(readyIt->payload));
        }
        pending_.erase(it, pending_.end());
    }

    for (auto& payload : ready) {
        DestroyPayload(payload);
    }
    return ready.size();
}

size_t DeferredDeletionQueue::FlushAll() {
    std::vector<PendingEntry> allEntries;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        allEntries.swap(pending_);
    }

    for (auto& entry : allEntries) {
        DestroyPayload(entry.payload);
    }
    return allEntries.size();
}

size_t DeferredDeletionQueue::GetPendingCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return pending_.size();
}

void DeferredDeletionQueue::DestroyPayload(EntryPayload& payload) {
    std::visit(
        [this](auto& item) {
            using T = std::decay_t<decltype(item)>;
            if constexpr (std::is_same_v<T, rhi::BufferHandle>) {
                device_.DestroyBuffer(item);
            } else if constexpr (std::is_same_v<T, rhi::TextureHandle>) {
                device_.DestroyTexture(item);
            } else if constexpr (std::is_same_v<T, rhi::SamplerHandle>) {
                device_.DestroySampler(item);
            } else if constexpr (std::is_same_v<T, rhi::ShaderModuleHandle>) {
                device_.DestroyShaderModule(item);
            } else if constexpr (std::is_same_v<T, rhi::DescriptorSetLayoutHandle>) {
                device_.DestroyDescriptorSetLayout(item);
            } else if constexpr (std::is_same_v<T, rhi::PipelineLayoutHandle>) {
                device_.DestroyPipelineLayout(item);
            } else if constexpr (std::is_same_v<T, rhi::PipelineHandle>) {
                device_.DestroyPipeline(item);
            } else if constexpr (std::is_same_v<T, rhi::QueryPoolHandle>) {
                device_.DestroyQueryPool(item);
            } else if constexpr (std::is_same_v<T, rhi::TimelineSemaphoreHandle>) {
                device_.DestroyTimelineSemaphore(item);
            } else if constexpr (std::is_same_v<T, std::function<void()>>) {
                if (item) {
                    item();
                }
            }
        },
        payload);
}

} // namespace renderer::frame
