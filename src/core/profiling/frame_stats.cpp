#include <renderer/profiling/frame_stats.hpp>

#include <iomanip>
#include <sstream>

namespace renderer {

double FrameProfileSnapshot::FindGpuPassMs(std::string_view passName) const noexcept {
    for (const GpuPassTiming& pass : gpuPasses) {
        if (pass.name == passName) {
            return pass.durationMs;
        }
    }
    return 0.0;
}

std::string FrameProfileSnapshot::FormatSummary() const {
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(3);
    oss << "=== FrameProfileSnapshot (Frame #" << frameIndex << ") ===\n";
    oss << "  FPS: " << std::setprecision(1) << fps
        << " | CPU Frame: " << std::setprecision(3) << cpuFrameTimeMs << " ms"
        << " | GPU Total: " << gpuTotalMs << " ms\n";
    oss << "  Commands: draws=" << drawCalls
        << ", dispatches=" << dispatchCalls
        << ", pipelines=" << pipelineBinds
        << ", descriptorSets=" << descriptorSetBinds
        << ", barriers=" << barriers
        << ", renderScopes=" << renderPassScopes
        << ", triangles=" << trianglesSubmitted << "\n";
    oss << "  RenderGraph: compiledPasses=" << renderGraphCompiledPasses
        << ", culledPasses=" << renderGraphCulledPasses
        << ", transientTextures=" << transientTextures
        << " (reused=" << transientTexturesReused << ")\n";
    if (!gpuPasses.empty()) {
        oss << "  GPU Passes:\n";
        for (const GpuPassTiming& pass : gpuPasses) {
            oss << "    ";
            for (uint32_t d = 0u; d < pass.depth; ++d) {
                oss << "  ";
            }
            oss << pass.name << ": " << pass.durationMs << " ms\n";
        }
    } else {
        oss << "  GPU Passes: (none / unavailable)\n";
    }
    return oss.str();
}

void FrameStats::BeginFrame(uint64_t frameIndex, double cpuFrameTimeMs) noexcept {
    frameIndex_ = frameIndex;
    cpuFrameTimeMs_ = (cpuFrameTimeMs > 0.0) ? cpuFrameTimeMs : 0.0;
    if (smoothedFrameTimeMs_ <= 0.0) {
        smoothedFrameTimeMs_ = cpuFrameTimeMs_;
    } else if (cpuFrameTimeMs_ > 0.0) {
        constexpr double kAlpha = 0.1;
        smoothedFrameTimeMs_ = (1.0 - kAlpha) * smoothedFrameTimeMs_ + kAlpha * cpuFrameTimeMs_;
    }
    cmdStats_.Reset();
    graphStats_ = {};
    gpuPasses_.clear();
    gpuTotalMs_ = 0.0;
}

void FrameStats::AddCommandListStats(const rhi::CommandListStats& stats) noexcept {
    cmdStats_.Accumulate(stats);
}

void FrameStats::SetRenderGraphStats(const RenderGraphCompileStats& stats) noexcept {
    graphStats_ = stats;
}

void FrameStats::SetGpuTimings(const std::vector<GpuPassTiming>& gpuPasses, double gpuTotalMs) {
    gpuPasses_ = gpuPasses;
    gpuTotalMs_ = gpuTotalMs;
}

FrameProfileSnapshot FrameStats::BuildSnapshot() const {
    FrameProfileSnapshot snap{};
    snap.frameIndex = frameIndex_;
    snap.cpuFrameTimeMs = cpuFrameTimeMs_;
    snap.fps = (smoothedFrameTimeMs_ > 0.0001) ? (1000.0 / smoothedFrameTimeMs_) : 0.0;

    snap.drawCalls = cmdStats_.drawCalls;
    snap.dispatchCalls = cmdStats_.dispatchCalls;
    snap.pipelineBinds = cmdStats_.pipelineBinds;
    snap.descriptorSetBinds = cmdStats_.descriptorSetBinds;
    snap.barriers = cmdStats_.barriers;
    snap.renderPassScopes = cmdStats_.renderPassScopes;
    snap.verticesSubmitted = cmdStats_.verticesSubmitted;
    snap.trianglesSubmitted = cmdStats_.trianglesSubmitted;

    snap.renderGraphCompiledPasses = graphStats_.executedPassCount;
    snap.renderGraphCulledPasses = graphStats_.culledPassCount;
    snap.transientTextures = graphStats_.transientTexturesAllocated;
    snap.transientTexturesReused = graphStats_.transientTexturesReused;

    snap.gpuTotalMs = gpuTotalMs_;
    snap.gpuPasses = gpuPasses_;
    return snap;
}

} // namespace renderer
