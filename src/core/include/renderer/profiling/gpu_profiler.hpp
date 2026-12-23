#pragma once

#include <renderer/rhi/diagnostics.hpp>
#include <renderer/rhi/rhi.hpp>

#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace renderer {

struct GpuPassTiming {
    std::string name;
    double durationMs = 0.0;
    uint32_t depth = 0u;
};

struct GpuProfilerConfig {
    uint32_t framesInFlight = 2u;
    uint32_t maxTimestampsPerFrame = 256u; // 128 begin/end scopes per FrameContext slot (ADR-0007)
    bool enabled =
#if defined(RENDERER_ENABLE_PROFILING) && RENDERER_ENABLE_PROFILING
        true;
#else
        false;
#endif
    rhi::DiagnosticSink* diagnostics = nullptr;
};

// Zero-stall per-FrameContext GPU timestamp profiler (ADR-0007).
// Reads back completed slot results after FrameTimeline synchronization in BeginFrame()
// before resetting the slot's QueryPool. Silently degrades when disabled or unsupported.
class GpuProfiler {
public:
    static constexpr uint32_t kInvalidScope = std::numeric_limits<uint32_t>::max();

    explicit GpuProfiler(rhi::RhiDevice& device, const GpuProfilerConfig& config = {});
    ~GpuProfiler();

    GpuProfiler(const GpuProfiler&) = delete;
    GpuProfiler& operator=(const GpuProfiler&) = delete;

    // Reads back completed results for slotIndex (if completedTimelineValue >= slot's last submit)
    // and issues ResetQueryPool on cmd for the new frame's recordings.
    void BeginFrame(
        uint32_t slotIndex,
        uint64_t frameTimelineValue,
        uint64_t completedTimelineValue,
        rhi::RhiCommandList& cmd);

    // Records a start timestamp for a named GPU scope; returns a scope handle for EndPass().
    [[nodiscard]] uint32_t BeginPass(rhi::RhiCommandList& cmd, std::string_view passName);

    // Records an end timestamp for the scope returned by BeginPass().
    void EndPass(rhi::RhiCommandList& cmd, uint32_t scopeIndex);

    // Pre-reserves a deterministic scope and query pair on the Render-Owner thread before parallel recording.
    [[nodiscard]] uint32_t ReservePassScope(std::string_view passName);

    // Thread-safe timestamp writes for a pre-reserved scope (reads immutable slot metadata only).
    void WriteReservedPassBegin(rhi::RhiCommandList& cmd, uint32_t scopeIndex) const;
    void WriteReservedPassEnd(rhi::RhiCommandList& cmd, uint32_t scopeIndex) const;

    // Destroys owned QueryPools immediately (also invoked automatically by ~GpuProfiler).
    void Shutdown();

    [[nodiscard]] bool IsActive() const noexcept { return active_; }
    [[nodiscard]] uint32_t GetMaxTimestampsPerFrame() const noexcept { return maxTimestampsPerFrame_; }
    [[nodiscard]] const std::vector<GpuPassTiming>& GetLastResults() const noexcept { return lastResults_; }
    [[nodiscard]] double GetLastTotalGpuMs() const noexcept { return lastTotalGpuMs_; }
    [[nodiscard]] uint64_t GetLastResolvedTimelineValue() const noexcept { return lastResolvedTimelineValue_; }

private:
    struct ScopeRecord {
        std::string name;
        uint32_t startQuery = kInvalidScope;
        uint32_t endQuery = kInvalidScope;
        uint32_t depth = 0u;
    };

    struct SlotState {
        rhi::QueryPoolHandle queryPool{};
        std::vector<ScopeRecord> scopes;
        uint32_t nextQueryIndex = 0u;
        uint32_t reservedQueries = 0u;
        uint64_t submittedTimelineValue = 0u;
        bool hasPendingResults = false;
        bool overflowWarned = false;
    };

    void ResolveSlot(SlotState& slot);
    void EmitDiagnostic(rhi::DiagnosticSeverity severity, std::string_view message) const;

    rhi::RhiDevice& device_;
    rhi::DiagnosticSink* diagnostics_ = nullptr;
    uint32_t maxTimestampsPerFrame_ = 256u;
    float timestampPeriodNs_ = 1.0f;
    bool active_ = false;
    bool shutdown_ = false;

    std::vector<SlotState> slots_;
    uint32_t activeSlotIndex_ = kInvalidScope;
    uint32_t currentDepth_ = 0u;

    std::vector<GpuPassTiming> lastResults_;
    double lastTotalGpuMs_ = 0.0;
    uint64_t lastResolvedTimelineValue_ = 0u;
};

} // namespace renderer
