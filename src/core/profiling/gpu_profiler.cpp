#include <renderer/profiling/gpu_profiler.hpp>

#include <algorithm>
#include <string>

namespace renderer {

GpuProfiler::GpuProfiler(rhi::RhiDevice& device, const GpuProfilerConfig& config)
    : device_(device)
    , diagnostics_(config.diagnostics)
    , maxTimestampsPerFrame_(config.maxTimestampsPerFrame) {
    if (!config.enabled || config.framesInFlight == 0u || maxTimestampsPerFrame_ < 2u) {
        return;
    }

    const rhi::DeviceCapabilities caps = device_.GetCapabilities();
    if (!caps.supportsTimestampQueries || caps.timestampPeriodNs <= 0.0f) {
        // Silent degradation when timestamp queries are unsupported (ADR-0007).
        return;
    }

    timestampPeriodNs_ = caps.timestampPeriodNs;
    slots_.resize(config.framesInFlight);

    for (uint32_t i = 0u; i < config.framesInFlight; ++i) {
        const std::string debugName = "GpuProfiler_QueryPool_Slot" + std::to_string(i);
        rhi::QueryPoolDesc desc{};
        desc.type = rhi::QueryType::Timestamp;
        desc.queryCount = maxTimestampsPerFrame_;
        desc.debugName = debugName;

        slots_[i].queryPool = device_.CreateQueryPool(desc);
        if (!slots_[i].queryPool.IsValid()) {
            // Silent degradation if backend cannot allocate query pools.
            Shutdown();
            return;
        }
    }

    active_ = true;
}

GpuProfiler::~GpuProfiler() {
    Shutdown();
}

void GpuProfiler::Shutdown() {
    if (shutdown_) {
        return;
    }
    shutdown_ = true;
    active_ = false;
    activeSlotIndex_ = kInvalidScope;
    currentDepth_ = 0u;

    for (SlotState& slot : slots_) {
        if (slot.queryPool.IsValid()) {
            device_.DestroyQueryPool(slot.queryPool);
            slot.queryPool = {};
        }
        slot.scopes.clear();
        slot.hasPendingResults = false;
    }
    slots_.clear();
}

void GpuProfiler::BeginFrame(
    uint32_t slotIndex,
    uint64_t frameTimelineValue,
    uint64_t completedTimelineValue,
    rhi::RhiCommandList& cmd) {
    if (!active_ || slotIndex >= slots_.size()) {
        activeSlotIndex_ = kInvalidScope;
        return;
    }

    SlotState& slot = slots_[slotIndex];

    // Zero-stall readback: only read back if the GPU has completed this slot's prior frame.
    if (slot.hasPendingResults &&
        slot.submittedTimelineValue > 0u &&
        completedTimelineValue >= slot.submittedTimelineValue) {
        ResolveSlot(slot);
    }

    // Prepare slot for the new frame and reset its GPU query pool.
    activeSlotIndex_ = slotIndex;
    currentDepth_ = 0u;
    slot.scopes.clear();
    slot.nextQueryIndex = 0u;
    slot.reservedQueries = 0u;
    slot.overflowWarned = false;
    slot.submittedTimelineValue = frameTimelineValue;
    slot.hasPendingResults = true;

    cmd.ResetQueryPool(slot.queryPool, 0u, maxTimestampsPerFrame_);
}

uint32_t GpuProfiler::BeginPass(rhi::RhiCommandList& cmd, std::string_view passName) {
    if (!active_ || activeSlotIndex_ >= slots_.size()) {
        return kInvalidScope;
    }

    SlotState& slot = slots_[activeSlotIndex_];
    if (slot.reservedQueries + 2u > maxTimestampsPerFrame_) {
        if (!slot.overflowWarned) {
            slot.overflowWarned = true;
            EmitDiagnostic(
                rhi::DiagnosticSeverity::Warn,
                "GpuProfiler timestamp capacity (" + std::to_string(maxTimestampsPerFrame_) +
                    ") exceeded; truncating remaining pass scopes for this frame");
        }
        return kInvalidScope;
    }

    slot.reservedQueries += 2u;
    const uint32_t startQuery = slot.nextQueryIndex++;
    cmd.WriteTimestamp(slot.queryPool, startQuery);

    const uint32_t scopeIndex = static_cast<uint32_t>(slot.scopes.size());
    slot.scopes.push_back(ScopeRecord{
        .name = std::string(passName),
        .startQuery = startQuery,
        .endQuery = kInvalidScope,
        .depth = currentDepth_,
    });
    ++currentDepth_;
    return scopeIndex;
}

void GpuProfiler::EndPass(rhi::RhiCommandList& cmd, uint32_t scopeIndex) {
    if (!active_ || activeSlotIndex_ >= slots_.size() || scopeIndex == kInvalidScope) {
        return;
    }

    SlotState& slot = slots_[activeSlotIndex_];
    if (scopeIndex >= slot.scopes.size()) {
        return;
    }

    ScopeRecord& scope = slot.scopes[scopeIndex];
    if (scope.endQuery != kInvalidScope) {
        return;
    }

    const uint32_t endQuery = slot.nextQueryIndex++;
    cmd.WriteTimestamp(slot.queryPool, endQuery);
    scope.endQuery = endQuery;

    if (currentDepth_ > 0u) {
        --currentDepth_;
    }
}

uint32_t GpuProfiler::ReservePassScope(std::string_view passName) {
    if (!active_ || activeSlotIndex_ >= slots_.size()) {
        return kInvalidScope;
    }

    SlotState& slot = slots_[activeSlotIndex_];
    if (slot.reservedQueries + 2u > maxTimestampsPerFrame_) {
        if (!slot.overflowWarned) {
            slot.overflowWarned = true;
            EmitDiagnostic(
                rhi::DiagnosticSeverity::Warn,
                "GpuProfiler timestamp capacity (" + std::to_string(maxTimestampsPerFrame_) +
                    ") exceeded; truncating remaining pass scopes for this frame");
        }
        return kInvalidScope;
    }

    slot.reservedQueries += 2u;
    const uint32_t startQuery = slot.nextQueryIndex++;
    const uint32_t endQuery = slot.nextQueryIndex++;

    const uint32_t scopeIndex = static_cast<uint32_t>(slot.scopes.size());
    slot.scopes.push_back(ScopeRecord{
        .name = std::string(passName),
        .startQuery = startQuery,
        .endQuery = endQuery,
        .depth = currentDepth_,
    });
    return scopeIndex;
}

void GpuProfiler::WriteReservedPassBegin(rhi::RhiCommandList& cmd, uint32_t scopeIndex) const {
    if (!active_ || activeSlotIndex_ >= slots_.size() || scopeIndex == kInvalidScope) {
        return;
    }
    const SlotState& slot = slots_[activeSlotIndex_];
    if (scopeIndex >= slot.scopes.size()) {
        return;
    }
    const ScopeRecord& scope = slot.scopes[scopeIndex];
    if (scope.startQuery != kInvalidScope) {
        cmd.WriteTimestamp(slot.queryPool, scope.startQuery);
    }
}

void GpuProfiler::WriteReservedPassEnd(rhi::RhiCommandList& cmd, uint32_t scopeIndex) const {
    if (!active_ || activeSlotIndex_ >= slots_.size() || scopeIndex == kInvalidScope) {
        return;
    }
    const SlotState& slot = slots_[activeSlotIndex_];
    if (scopeIndex >= slot.scopes.size()) {
        return;
    }
    const ScopeRecord& scope = slot.scopes[scopeIndex];
    if (scope.endQuery != kInvalidScope) {
        cmd.WriteTimestamp(slot.queryPool, scope.endQuery);
    }
}

void GpuProfiler::ResolveSlot(SlotState& slot) {
    slot.hasPendingResults = false;
    if (slot.nextQueryIndex == 0u || slot.scopes.empty()) {
        return;
    }

    std::vector<uint64_t> timestamps;
    if (!device_.GetQueryPoolResults(slot.queryPool, 0u, slot.nextQueryIndex, timestamps)) {
        return;
    }

    const double nsToMs = static_cast<double>(timestampPeriodNs_) * 1e-6;
    std::vector<GpuPassTiming> resolved;
    resolved.reserve(slot.scopes.size());

    double totalTopLevelMs = 0.0;
    for (const ScopeRecord& scope : slot.scopes) {
        if (scope.startQuery >= timestamps.size() || scope.endQuery >= timestamps.size()) {
            continue;
        }
        const uint64_t t0 = timestamps[scope.startQuery];
        const uint64_t t1 = timestamps[scope.endQuery];
        const uint64_t delta = (t1 >= t0) ? (t1 - t0) : 0u;
        const double durationMs = static_cast<double>(delta) * nsToMs;

        resolved.push_back(GpuPassTiming{
            .name = scope.name,
            .durationMs = durationMs,
            .depth = scope.depth,
        });
        if (scope.depth == 0u) {
            totalTopLevelMs += durationMs;
        }
    }

    lastResults_ = std::move(resolved);
    lastTotalGpuMs_ = totalTopLevelMs;
    lastResolvedTimelineValue_ = slot.submittedTimelineValue;
}

void GpuProfiler::EmitDiagnostic(rhi::DiagnosticSeverity severity, std::string_view message) const {
    if (diagnostics_ != nullptr) {
        diagnostics_->Emit(rhi::DiagnosticSubsystem::Profiler, severity, message);
    }
}

} // namespace renderer
