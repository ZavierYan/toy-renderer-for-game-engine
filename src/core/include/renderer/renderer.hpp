#pragma once

#include <renderer/frame/deferred_deletion_queue.hpp>
#include <renderer/frame/frame_context.hpp>
#include <renderer/frame/frame_timeline.hpp>
#include <renderer/frame/linear_upload_buffer.hpp>
#include <renderer/frame/thread_affinity.hpp>
#include <renderer/frame/upload_manager.hpp>
#include <renderer/graph/render_graph.hpp>
#include <renderer/graph/task_scheduler.hpp>
#include <renderer/path/render_path.hpp>
#include <renderer/profiling/frame_stats.hpp>
#include <renderer/profiling/gpu_profiler.hpp>
#include <renderer/rhi/diagnostics.hpp>
#include <renderer/rhi/rhi.hpp>
#include <renderer/scene/render_scene.hpp>
#include <renderer/scene/render_view.hpp>
#include <renderer/shader/pipeline_cache.hpp>
#include <renderer/shader/shader_compiler.hpp>

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace renderer {

struct BuildConfigInfo {
    std::string_view tierName;
    bool validationEnabled = false;
    bool debugUtilsEnabled = false;
    bool profilingEnabled = false;
    bool threadAssertionsEnabled = false;
};

[[nodiscard]] BuildConfigInfo GetBuildConfigInfo() noexcept;
[[nodiscard]] std::unique_ptr<rhi::RhiDevice> CreateNullDevice(const rhi::DeviceDesc& desc = {});
[[nodiscard]] bool VerifySlangRuntimeAvailable(rhi::DiagnosticSink* diagnostics = nullptr);

struct RendererConfig {
    rhi::SwapchainDesc swapchainDesc{};
    uint32_t framesInFlight = frame::kDefaultFramesInFlight;
    uint32_t descriptorPoolMaxSets = 64u;
    uint64_t linearUploadPageSize = frame::LinearUploadBuffer::kDefaultPageSize;
    uint64_t uploadChunkSize = frame::UploadManager::kDefaultChunkSize;
    uint32_t profilerMaxTimestamps = 256u;
    bool enableProfiling =
#if defined(RENDERER_ENABLE_PROFILING) && RENDERER_ENABLE_PROFILING
        true;
#else
        false;
#endif
    ShaderCompiler* shaderCompiler = nullptr;
    TaskScheduler* taskScheduler = nullptr;
    rhi::DiagnosticSink* diagnostics = nullptr;
};

// Top-level Renderer facade encapsulating frame synchronization, upload management,
// per-slot RenderGraphs, PipelineCache, GpuProfiler, FrameStats, and Swapchain.
class Renderer {
public:
    explicit Renderer(rhi::RhiDevice& device, const RendererConfig& config = {});
    ~Renderer();

    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    [[nodiscard]] bool IsValid() const noexcept { return initialized_ && swapchain_ != nullptr; }

    // Begins a new frame: synchronizes FrameContextRing, resets per-slot LinearUploadBuffer,
    // reclaims completed UploadManager chunks, acquires SwapchainImage, records pending uploads,
    // and starts GpuProfiler. Returns false if minimized (0x0), swapchain needs resize, or device lost.
    [[nodiscard]] bool BeginFrame(double deltaTimeMs = 16.666);

    // Builds, compiles, and executes the RenderPath's RenderGraph onto the active frame command list.
    [[nodiscard]] bool Render(const RenderScene& scene, const RenderView& view, RenderPath& path);

    // Ends command recording, updates FrameStats/FrameProfileSnapshot, submits to GPU with
    // FrameTimeline + Swapchain sync, and presents the acquired SwapchainImage.
    [[nodiscard]] bool EndFrame();

    // Drains GPU, releases transient RenderGraph pools, and resizes the Swapchain.
    bool Resize(uint32_t width, uint32_t height);

    // Waits for GPU idle, flushes DeferredDeletionQueue, and reclaims UploadManager staging chunks.
    void WaitIdle();

    // Ordered teardown (idempotent; automatically invoked by ~Renderer()).
    void Shutdown();

    [[nodiscard]] const FrameProfileSnapshot& GetLastProfileSnapshot() const noexcept { return lastSnapshot_; }
    [[nodiscard]] std::string DumpLastRenderGraphText() const;

    [[nodiscard]] rhi::RhiDevice& GetDevice() noexcept { return device_; }
    [[nodiscard]] rhi::RhiSwapchain* GetSwapchain() noexcept { return swapchain_.get(); }
    [[nodiscard]] const rhi::RhiSwapchain* GetSwapchain() const noexcept { return swapchain_.get(); }
    [[nodiscard]] frame::FrameTimeline& GetTimeline() noexcept { return *timeline_; }
    [[nodiscard]] frame::DeferredDeletionQueue& GetDeletionQueue() noexcept { return *deletionQueue_; }
    [[nodiscard]] frame::UploadManager& GetUploadManager() noexcept { return *uploadManager_; }
    [[nodiscard]] PipelineCache& GetPipelineCache() noexcept { return *pipelineCache_; }
    [[nodiscard]] GpuProfiler& GetGpuProfiler() noexcept { return *gpuProfiler_; }
    [[nodiscard]] bool IsFrameActive() const noexcept { return frameActive_; }
    [[nodiscard]] uint32_t GetActiveFrameSlot() const noexcept {
        return (activeFrame_ != nullptr) ? activeFrame_->slotIndex : 0u;
    }

    void BindOwnerThread() noexcept;

private:
    void ReleaseAllTransientPools();

    rhi::RhiDevice& device_;
    rhi::DiagnosticSink* diagnostics_ = nullptr;
    frame::ThreadAffinityGuard threadAffinity_{};

    std::unique_ptr<rhi::RhiSwapchain> swapchain_;
    std::unique_ptr<frame::FrameTimeline> timeline_;
    std::unique_ptr<frame::DeferredDeletionQueue> deletionQueue_;
    std::unique_ptr<frame::FrameContextRing> frameRing_;
    std::vector<std::unique_ptr<frame::LinearUploadBuffer>> linearUploads_;
    std::unique_ptr<frame::UploadManager> uploadManager_;
    std::vector<std::unique_ptr<RenderGraph>> renderGraphs_;
    std::unique_ptr<PipelineCache> pipelineCache_;
    std::unique_ptr<GpuProfiler> gpuProfiler_;

    FrameStats frameStats_{};
    FrameProfileSnapshot lastSnapshot_{};

    bool initialized_ = false;
    bool shutdown_ = false;
    bool frameActive_ = false;
    frame::FrameContext* activeFrame_ = nullptr;
    rhi::RhiCommandList* activeCmd_ = nullptr;
    uint32_t activeImageIndex_ = 0u;
    rhi::TextureHandle activeSwapchainTexture_{};
    uint32_t lastExecutedSlot_ = 0u;
    bool hasExecutedGraph_ = false;
    uint64_t frameIndex_ = 0u;
    double pendingDeltaTimeMs_ = 0.0;
    std::string activePassList_;
};

} // namespace renderer
