#pragma once

#include <renderer/graph/render_graph.hpp>
#include <renderer/profiling/gpu_profiler.hpp>
#include <renderer/rhi/types.hpp>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace renderer {

struct FrameProfileSnapshot {
    uint64_t frameIndex = 0u;
    double cpuFrameTimeMs = 0.0;
    double fps = 0.0;

    uint32_t drawCalls = 0u;
    uint32_t dispatchCalls = 0u;
    uint32_t pipelineBinds = 0u;
    uint32_t descriptorSetBinds = 0u;
    uint32_t barriers = 0u;
    uint32_t renderPassScopes = 0u;
    uint64_t verticesSubmitted = 0u;
    uint64_t trianglesSubmitted = 0u;

    uint32_t renderGraphCompiledPasses = 0u;
    uint32_t renderGraphCulledPasses = 0u;
    uint32_t transientTextures = 0u;
    uint32_t transientTexturesReused = 0u;

    double gpuTotalMs = 0.0;
    std::vector<GpuPassTiming> gpuPasses;

    [[nodiscard]] double FindGpuPassMs(std::string_view passName) const noexcept;
    [[nodiscard]] std::string FormatSummary() const;
};

// Per-frame lock-free statistics aggregator merging CommandListStats, RenderGraphCompileStats,
// and GpuProfiler results into a pure-data FrameProfileSnapshot (ADR-0007).
class FrameStats {
public:
    void BeginFrame(uint64_t frameIndex, double cpuFrameTimeMs) noexcept;
    void AddCommandListStats(const rhi::CommandListStats& stats) noexcept;
    void SetRenderGraphStats(const RenderGraphCompileStats& stats) noexcept;
    void SetGpuTimings(const std::vector<GpuPassTiming>& gpuPasses, double gpuTotalMs);

    [[nodiscard]] FrameProfileSnapshot BuildSnapshot() const;

private:
    uint64_t frameIndex_ = 0u;
    double cpuFrameTimeMs_ = 0.0;
    double smoothedFrameTimeMs_ = 0.0;
    rhi::CommandListStats cmdStats_{};
    RenderGraphCompileStats graphStats_{};
    std::vector<GpuPassTiming> gpuPasses_;
    double gpuTotalMs_ = 0.0;
};

} // namespace renderer
