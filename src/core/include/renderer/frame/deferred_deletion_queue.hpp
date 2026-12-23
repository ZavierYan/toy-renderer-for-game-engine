#pragma once

#include <renderer/frame/frame_timeline.hpp>
#include <renderer/rhi/rhi.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <utility>
#include <variant>
#include <vector>

namespace renderer::frame {

class DeferredDeletionQueue {
public:
    explicit DeferredDeletionQueue(rhi::RhiDevice& device);
    ~DeferredDeletionQueue();

    DeferredDeletionQueue(const DeferredDeletionQueue&) = delete;
    DeferredDeletionQueue& operator=(const DeferredDeletionQueue&) = delete;

    // Thread-safe retirement ingress (callable from any worker thread per ADR-0008).
    void Enqueue(rhi::BufferHandle handle, uint64_t retireTimeline);
    void Enqueue(rhi::TextureHandle handle, uint64_t retireTimeline);
    void Enqueue(rhi::SamplerHandle handle, uint64_t retireTimeline);
    void Enqueue(rhi::ShaderModuleHandle handle, uint64_t retireTimeline);
    void Enqueue(rhi::DescriptorSetLayoutHandle handle, uint64_t retireTimeline);
    void Enqueue(rhi::PipelineLayoutHandle handle, uint64_t retireTimeline);
    void Enqueue(rhi::PipelineHandle handle, uint64_t retireTimeline);
    void Enqueue(rhi::QueryPoolHandle handle, uint64_t retireTimeline);
    void Enqueue(rhi::TimelineSemaphoreHandle handle, uint64_t retireTimeline);
    void EnqueueCallback(std::function<void()> callback, uint64_t retireTimeline);

    // Strictly destroys only entries with retireTimeline <= completedTimeline.
    size_t Flush(uint64_t completedTimeline);

    // Destroys all pending entries immediately (for shutdown after device.WaitIdle()).
    size_t FlushAll();

    [[nodiscard]] size_t GetPendingCount() const;

private:
    using EntryPayload = std::variant<
        rhi::BufferHandle,
        rhi::TextureHandle,
        rhi::SamplerHandle,
        rhi::ShaderModuleHandle,
        rhi::DescriptorSetLayoutHandle,
        rhi::PipelineLayoutHandle,
        rhi::PipelineHandle,
        rhi::QueryPoolHandle,
        rhi::TimelineSemaphoreHandle,
        std::function<void()>>;

    struct PendingEntry {
        uint64_t retireTimeline = 0u;
        EntryPayload payload;
    };

    void DestroyPayload(EntryPayload& payload);

    rhi::RhiDevice& device_;
    mutable std::mutex mutex_;
    std::vector<PendingEntry> pending_;
};

// Lightweight RAII shell (ADR-0004) that retires a GPU handle into DeferredDeletionQueue on destruction.
template <typename HandleT>
class UniqueResource {
public:
    UniqueResource() noexcept = default;

    UniqueResource(
        HandleT handle,
        DeferredDeletionQueue* queue,
        const FrameTimeline* timeline = nullptr) noexcept
        : handle_(handle)
        , queue_(queue)
        , timeline_(timeline) {}

    ~UniqueResource() { Reset(); }

    UniqueResource(const UniqueResource&) = delete;
    UniqueResource& operator=(const UniqueResource&) = delete;

    UniqueResource(UniqueResource&& other) noexcept
        : handle_(std::exchange(other.handle_, HandleT{}))
        , queue_(std::exchange(other.queue_, nullptr))
        , timeline_(std::exchange(other.timeline_, nullptr)) {}

    UniqueResource& operator=(UniqueResource&& other) noexcept {
        if (this != &other) {
            Reset();
            handle_ = std::exchange(other.handle_, HandleT{});
            queue_ = std::exchange(other.queue_, nullptr);
            timeline_ = std::exchange(other.timeline_, nullptr);
        }
        return *this;
    }

    void Reset(HandleT newHandle = HandleT{}) {
        if (handle_.IsValid() && queue_ != nullptr) {
            const uint64_t retireValue = (timeline_ != nullptr) ? timeline_->GetCurrentValue() : 0u;
            queue_->Enqueue(handle_, retireValue);
        }
        handle_ = newHandle;
    }

    [[nodiscard]] HandleT Release() noexcept { return std::exchange(handle_, HandleT{}); }
    [[nodiscard]] HandleT Get() const noexcept { return handle_; }
    [[nodiscard]] bool IsValid() const noexcept { return handle_.IsValid(); }
    [[nodiscard]] explicit operator bool() const noexcept { return handle_.IsValid(); }

private:
    HandleT handle_{};
    DeferredDeletionQueue* queue_ = nullptr;
    const FrameTimeline* timeline_ = nullptr;
};

using UniqueBuffer = UniqueResource<rhi::BufferHandle>;
using UniqueTexture = UniqueResource<rhi::TextureHandle>;
using UniqueSampler = UniqueResource<rhi::SamplerHandle>;
using UniqueShaderModule = UniqueResource<rhi::ShaderModuleHandle>;
using UniqueDescriptorSetLayout = UniqueResource<rhi::DescriptorSetLayoutHandle>;
using UniquePipelineLayout = UniqueResource<rhi::PipelineLayoutHandle>;
using UniquePipeline = UniqueResource<rhi::PipelineHandle>;
using UniqueQueryPool = UniqueResource<rhi::QueryPoolHandle>;

} // namespace renderer::frame
