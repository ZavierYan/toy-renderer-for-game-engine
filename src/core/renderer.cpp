#include <renderer/renderer.hpp>
#include <renderer/rhi/null_backend.hpp>

#include <slang-com-ptr.h>
#include <slang.h>

#include <algorithm>
#include <string>

#if defined(__has_include)
#if __has_include(<vulkan/vulkan.h>)
#error "renderer_core must not have access to Vulkan headers"
#endif
#if __has_include(<volk.h>)
#error "renderer_core must not have access to volk headers"
#endif
#if __has_include(<vk_mem_alloc.h>)
#error "renderer_core must not have access to VMA headers"
#endif
#if __has_include(<GLFW/glfw3.h>)
#error "renderer_core must not depend on GLFW"
#endif
#if __has_include(<fastgltf/core.hpp>)
#error "renderer_core must not depend on fastgltf"
#endif
#if __has_include(<stb_image.h>)
#error "renderer_core must not depend on stb_image"
#endif
#endif

namespace renderer {

BuildConfigInfo GetBuildConfigInfo() noexcept {
    BuildConfigInfo info{};
#if defined(RENDERER_BUILD_DEBUG) && RENDERER_BUILD_DEBUG
    info.tierName = "Debug";
#elif defined(RENDERER_BUILD_DEVELOPMENT) && RENDERER_BUILD_DEVELOPMENT
    info.tierName = "Development";
#elif defined(RENDERER_BUILD_RELEASE) && RENDERER_BUILD_RELEASE
    info.tierName = "Release";
#else
    info.tierName = "Unknown";
#endif

#if defined(RENDERER_ENABLE_VALIDATION) && RENDERER_ENABLE_VALIDATION
    info.validationEnabled = true;
#endif
#if defined(RENDERER_ENABLE_DEBUG_UTILS) && RENDERER_ENABLE_DEBUG_UTILS
    info.debugUtilsEnabled = true;
#endif
#if defined(RENDERER_ENABLE_PROFILING) && RENDERER_ENABLE_PROFILING
    info.profilingEnabled = true;
#endif
#if defined(RENDERER_ENABLE_THREAD_ASSERTIONS) && RENDERER_ENABLE_THREAD_ASSERTIONS
    info.threadAssertionsEnabled = true;
#endif
    return info;
}

std::unique_ptr<rhi::RhiDevice> CreateNullDevice(const rhi::DeviceDesc& desc) {
    return std::make_unique<rhi::NullRhiDevice>(desc);
}

bool VerifySlangRuntimeAvailable(rhi::DiagnosticSink* diagnostics) {
    Slang::ComPtr<slang::IGlobalSession> globalSession;
    const SlangResult result = slang::createGlobalSession(globalSession.writeRef());
    if (SLANG_FAILED(result) || !globalSession) {
        if (diagnostics != nullptr) {
            diagnostics->Emit(
                rhi::DiagnosticSubsystem::Shader,
                rhi::DiagnosticSeverity::Error,
                "Failed to initialize Slang global session");
        }
        return false;
    }
    return true;
}

// -----------------------------------------------------------------------------
// Renderer Facade
// -----------------------------------------------------------------------------

Renderer::Renderer(rhi::RhiDevice& device, const RendererConfig& config)
    : device_(device)
    , diagnostics_(config.diagnostics) {
    const uint32_t framesInFlight = std::max(1u, config.framesInFlight);

    swapchain_ = device_.CreateSwapchain(config.swapchainDesc);
    if (!swapchain_) {
        if (diagnostics_ != nullptr) {
            diagnostics_->Emit(
                rhi::DiagnosticSubsystem::Rhi,
                rhi::DiagnosticSeverity::Error,
                "Renderer failed to create Swapchain");
        }
        return;
    }

    timeline_ = std::make_unique<frame::FrameTimeline>(device_, "Renderer_MainTimeline");
    deletionQueue_ = std::make_unique<frame::DeferredDeletionQueue>(device_);
    frameRing_ = std::make_unique<frame::FrameContextRing>(
        device_,
        *timeline_,
        *deletionQueue_,
        frame::FrameContextDesc{
            .framesInFlight = framesInFlight,
            .workerCount = 1u,
            .queueType = rhi::QueueType::Graphics,
            .createPerFrameDescriptorPool = true,
            .descriptorPoolMaxSets = config.descriptorPoolMaxSets,
        });

    linearUploads_.reserve(framesInFlight);
    renderGraphs_.reserve(framesInFlight);
    for (uint32_t slot = 0u; slot < framesInFlight; ++slot) {
        linearUploads_.push_back(std::make_unique<frame::LinearUploadBuffer>(
            device_,
            config.linearUploadPageSize,
            "Renderer_LinearUpload_" + std::to_string(slot)));
        renderGraphs_.push_back(std::make_unique<RenderGraph>(
            device_,
            diagnostics_,
            config.taskScheduler));
    }

    uploadManager_ = std::make_unique<frame::UploadManager>(
        device_,
        config.uploadChunkSize,
        "Renderer_UploadManager");

    pipelineCache_ = std::make_unique<PipelineCache>(
        device_,
        config.shaderCompiler,
        diagnostics_);

    gpuProfiler_ = std::make_unique<GpuProfiler>(
        device_,
        GpuProfilerConfig{
            .framesInFlight = framesInFlight,
            .maxTimestampsPerFrame = config.profilerMaxTimestamps,
            .enabled = config.enableProfiling,
            .diagnostics = diagnostics_,
        });

    initialized_ = true;
}

Renderer::~Renderer() {
    Shutdown();
}

void Renderer::BindOwnerThread() noexcept {
    threadAffinity_.BindCurrentThread();
    for (auto& g : renderGraphs_) {
        if (g != nullptr) {
            g->BindOwnerThread();
        }
    }
}

void Renderer::ReleaseAllTransientPools() {
    for (auto& g : renderGraphs_) {
        if (g != nullptr) {
            g->ReleaseTransientPool();
        }
    }
}

bool Renderer::BeginFrame(double deltaTimeMs) {
    threadAffinity_.AssertOwnerThread("Renderer::BeginFrame");
    if (!initialized_ || shutdown_ || frameActive_ || device_.IsDeviceLost() || swapchain_ == nullptr) {
        return false;
    }

    if (swapchain_->GetWidth() == 0u || swapchain_->GetHeight() == 0u) {
        return false;
    }

    frame::FrameContext& frame = frameRing_->BeginFrame();
    linearUploads_[frame.slotIndex]->Reset();
    (void)uploadManager_->Reclaim(timeline_->GetCompletedValue());

    uint32_t imageIndex = 0u;
    rhi::TextureHandle swapchainTexture{};
    if (!swapchain_->AcquireNextImage(frame.slotIndex, imageIndex, swapchainTexture)) {
        // Release the timeline value we reserved in BeginFrame so future frames do not stall.
        device_.SignalTimeline(timeline_->GetSemaphore(), frame.frameTimelineValue);
        return false;
    }

    rhi::RhiCommandList* cmd = frame.GetThreadContext(0u).AllocateCommandList();
    if (cmd == nullptr) {
        device_.SignalTimeline(timeline_->GetSemaphore(), frame.frameTimelineValue);
        return false;
    }

    cmd->Begin();
    (void)uploadManager_->RecordPendingUploads(*cmd, frame.frameTimelineValue);
    gpuProfiler_->BeginFrame(
        frame.slotIndex,
        frame.frameTimelineValue,
        timeline_->GetCompletedValue(),
        *cmd);

    activeFrame_ = &frame;
    activeCmd_ = cmd;
    activeImageIndex_ = imageIndex;
    activeSwapchainTexture_ = swapchainTexture;
    pendingDeltaTimeMs_ = deltaTimeMs;
    activePassList_.clear();
    ++frameIndex_;
    frameActive_ = true;
    return true;
}

bool Renderer::Render(const RenderScene& scene, const RenderView& view, RenderPath& path) {
    threadAffinity_.AssertOwnerThread("Renderer::Render");
    if (!frameActive_ || activeFrame_ == nullptr || activeCmd_ == nullptr || swapchain_ == nullptr) {
        return false;
    }

    const uint32_t slot = activeFrame_->slotIndex;
    RenderPathContext pathCtx{};
    pathCtx.device = &device_;
    pathCtx.pipelineCache = pipelineCache_.get();
    pathCtx.linearUpload = linearUploads_[slot].get();
    pathCtx.transientDescriptorPool = activeFrame_->GetThreadContext(0u).descriptorPool.get();
    pathCtx.swapchainTexture = activeSwapchainTexture_;
    pathCtx.swapchainFormat = swapchain_->GetFormat();
    pathCtx.swapchainWidth = swapchain_->GetWidth();
    pathCtx.swapchainHeight = swapchain_->GetHeight();
    pathCtx.frameSlot = slot;

    RenderGraph& activeGraph = *renderGraphs_[slot];
    activeGraph.Reset();
    path.BuildGraph(activeGraph, scene, view, pathCtx);
    if (!activeGraph.Compile()) {
        if (diagnostics_ != nullptr) {
            diagnostics_->Emit(
                rhi::DiagnosticSubsystem::RenderGraph,
                rhi::DiagnosticSeverity::Error,
                "Renderer::Render failed: RenderGraph::Compile() returned false");
        }
        return false;
    }

    activeGraph.Execute(*activeCmd_, gpuProfiler_.get());
    activePassList_ = activeGraph.FormatActivePassList();
    lastExecutedSlot_ = slot;
    hasExecutedGraph_ = true;
    return true;
}

bool Renderer::EndFrame() {
    threadAffinity_.AssertOwnerThread("Renderer::EndFrame");
    if (!frameActive_ || activeFrame_ == nullptr || activeCmd_ == nullptr || swapchain_ == nullptr) {
        return false;
    }

    const uint32_t slot = activeFrame_->slotIndex;
    const uint64_t timelineValue = activeFrame_->frameTimelineValue;
    const uint32_t imageIndex = activeImageIndex_;
    rhi::RhiCommandList* cmd = activeCmd_;

    cmd->End();

    frameStats_.BeginFrame(frameIndex_, pendingDeltaTimeMs_);
    frameStats_.AddCommandListStats(cmd->GetStats());
    if (slot < renderGraphs_.size() && renderGraphs_[slot] != nullptr) {
        frameStats_.SetRenderGraphStats(renderGraphs_[slot]->GetCompileStats());
    }
    frameStats_.SetGpuTimings(gpuProfiler_->GetLastResults(), gpuProfiler_->GetLastTotalGpuMs());
    lastSnapshot_ = frameStats_.BuildSnapshot();

    device_.SetDeviceLostContext(timelineValue, activePassList_);

    rhi::SubmitInfo submit{};
    submit.queue = rhi::QueueType::Graphics;
    submit.commandLists = {cmd};
    submit.signalTimelines.push_back(timeline_->MakeSignalOp(timelineValue));
    submit.swapchainSync = rhi::SwapchainSyncToken{
        .swapchain = swapchain_.get(),
        .frameSlot = slot,
        .imageIndex = imageIndex,
    };
    device_.Submit(submit);

    frameActive_ = false;
    activeFrame_ = nullptr;
    activeCmd_ = nullptr;
    activeSwapchainTexture_ = {};

    if (device_.IsDeviceLost()) {
        return false;
    }

    return swapchain_->Present(imageIndex);
}

bool Renderer::Resize(uint32_t width, uint32_t height) {
    threadAffinity_.AssertOwnerThread("Renderer::Resize");
    if (!initialized_ || shutdown_ || swapchain_ == nullptr) {
        return false;
    }
    device_.WaitIdle();
    ReleaseAllTransientPools();
    return swapchain_->Resize(width, height);
}

void Renderer::WaitIdle() {
    threadAffinity_.AssertOwnerThread("Renderer::WaitIdle");
    if (!initialized_ || shutdown_) {
        return;
    }
    device_.WaitIdle();
    if (deletionQueue_ != nullptr) {
        deletionQueue_->FlushAll();
    }
    if (uploadManager_ != nullptr && timeline_ != nullptr) {
        (void)uploadManager_->Reclaim(timeline_->GetCurrentValue());
    }
}

void Renderer::Shutdown() {
    if (shutdown_) {
        return;
    }
    shutdown_ = true;
    frameActive_ = false;
    activeFrame_ = nullptr;
    activeCmd_ = nullptr;
    activeSwapchainTexture_ = {};

    if (initialized_) {
        device_.WaitIdle();
    }
    if (gpuProfiler_ != nullptr) {
        gpuProfiler_->Shutdown();
        gpuProfiler_.reset();
    }
    ReleaseAllTransientPools();
    renderGraphs_.clear();
    if (pipelineCache_ != nullptr) {
        pipelineCache_->Clear();
        pipelineCache_.reset();
    }
    uploadManager_.reset();
    if (frameRing_ != nullptr) {
        frameRing_->Shutdown();
        frameRing_.reset();
    }
    linearUploads_.clear();
    if (deletionQueue_ != nullptr) {
        deletionQueue_->FlushAll();
        deletionQueue_.reset();
    }
    swapchain_.reset();
    timeline_.reset();
    initialized_ = false;
}

std::string Renderer::DumpLastRenderGraphText() const {
    if (!hasExecutedGraph_ || lastExecutedSlot_ >= renderGraphs_.size() ||
        renderGraphs_[lastExecutedSlot_] == nullptr) {
        return {};
    }
    return renderGraphs_[lastExecutedSlot_]->DumpText();
}

} // namespace renderer
