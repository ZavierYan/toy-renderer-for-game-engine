#pragma once

#include <renderer/rhi/diagnostics.hpp>
#include <renderer/rhi/rhi.hpp>
#include <renderer/shader/material.hpp>
#include <renderer/shader/shader_compiler.hpp>
#include <renderer/shader/shader_program.hpp>

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <shared_mutex>
#include <unordered_map>
#include <vector>

namespace renderer {

struct PipelineAttachmentFormats {
    std::vector<rhi::Format> colorFormats;
    rhi::Format depthFormat = rhi::Format::Unknown;
    uint32_t sampleCount = 1u;

    [[nodiscard]] bool operator==(const PipelineAttachmentFormats&) const noexcept = default;
};

struct PipelineCacheKey {
    uint64_t shaderProgramId = 0u;
    RenderState renderState{};
    PipelineAttachmentFormats attachments{};

    [[nodiscard]] bool operator==(const PipelineCacheKey&) const noexcept = default;
};

struct PipelineCacheKeyHash {
    [[nodiscard]] size_t operator()(const PipelineCacheKey& key) const noexcept;
};

class PipelineCache {
public:
    explicit PipelineCache(
        rhi::RhiDevice& device,
        ShaderCompiler* compiler = nullptr,
        rhi::DiagnosticSink* diagnostics = nullptr);
    ~PipelineCache();

    PipelineCache(const PipelineCache&) = delete;
    PipelineCache& operator=(const PipelineCache&) = delete;

    // Lazily creates or reuses a pipeline keyed by (ShaderProgram, RenderState, AttachmentFormats, SampleCount).
    // If program is null or invalid, safely falls back to the built-in ErrorFallback ShaderProgram.
    [[nodiscard]] rhi::PipelineHandle GetOrCreate(
        const std::shared_ptr<ShaderProgram>& program,
        const RenderState& renderState,
        const PipelineAttachmentFormats& attachments);

    [[nodiscard]] rhi::PipelineHandle GetOrCreate(
        const Material& material,
        PassTag pass,
        const PipelineAttachmentFormats& attachments);

    [[nodiscard]] std::shared_ptr<ShaderProgram> GetErrorFallbackProgram();

    void InvalidateProgram(uint64_t shaderProgramId);
    void Clear();

    void SetPipelineRetireCallback(std::function<void(rhi::PipelineHandle)> callback);

    [[nodiscard]] size_t GetCachedPipelineCount() const;
    [[nodiscard]] uint64_t GetHitCount() const noexcept { return hitCount_.load(std::memory_order_relaxed); }
    [[nodiscard]] uint64_t GetMissCount() const noexcept { return missCount_.load(std::memory_order_relaxed); }

private:
    void RetirePipelineLocked(rhi::PipelineHandle handle);
    [[nodiscard]] std::shared_ptr<ShaderProgram> EnsureErrorFallbackLocked();

    rhi::RhiDevice& device_;
    ShaderCompiler* compiler_ = nullptr;
    std::unique_ptr<ShaderCompiler> ownedCompiler_;
    rhi::DiagnosticSink* diagnostics_ = nullptr;

    mutable std::shared_mutex mutex_;
    std::unordered_map<PipelineCacheKey, rhi::PipelineHandle, PipelineCacheKeyHash> cache_;
    std::shared_ptr<ShaderProgram> errorFallbackProgram_;
    std::function<void(rhi::PipelineHandle)> retirePipelineCallback_;

    std::atomic<uint64_t> hitCount_{0u};
    std::atomic<uint64_t> missCount_{0u};
};

} // namespace renderer
