#pragma once

#include <renderer/frame/deferred_deletion_queue.hpp>
#include <renderer/frame/frame_timeline.hpp>
#include <renderer/frame/thread_affinity.hpp>
#include <renderer/rhi/diagnostics.hpp>
#include <renderer/rhi/rhi.hpp>
#include <renderer/shader/material.hpp>
#include <renderer/shader/material_instance.hpp>
#include <renderer/shader/pipeline_cache.hpp>
#include <renderer/shader/shader_compiler.hpp>
#include <renderer/shader/shader_program.hpp>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace renderer {

struct ShaderHotReloaderConfig {
    rhi::RhiDevice* device = nullptr;
    ShaderCompiler* compiler = nullptr;
    PipelineCache* pipelineCache = nullptr;
    frame::DeferredDeletionQueue* deletionQueue = nullptr;
    const frame::FrameTimeline* timeline = nullptr;
    rhi::DiagnosticSink* diagnostics = nullptr;
    bool autoPollEnabled = false;
    double autoPollIntervalSeconds = 0.5;
};

struct HotReloadReport {
    uint32_t checkedPrograms = 0u;
    uint32_t reloadedPrograms = 0u;
    uint32_t failedPrograms = 0u;
    uint32_t updatedMaterials = 0u;
    uint32_t updatedInstances = 0u;
    std::vector<std::string> reloadedNames;
    std::vector<std::string> failedNames;
};

// Frame-boundary safe Slang shader hot-reloader (ADR-0003 & ADR-0004):
// - Tracks ShaderPrograms + all imported dependency files and their mtimes
// - Cascades recompilation when any shared imported Slang module changes
// - Retires old pipelines, shader modules, layouts, UBOs, and descriptor pools into DeferredDeletionQueue
// - Preserves type-compatible MaterialInstance parameters by name across layout changes
// - Safely retains the previous valid ShaderProgram & pipelines on compilation error
class ShaderHotReloader {
public:
    explicit ShaderHotReloader(const ShaderHotReloaderConfig& config);
    ~ShaderHotReloader();

    ShaderHotReloader(const ShaderHotReloader&) = delete;
    ShaderHotReloader& operator=(const ShaderHotReloader&) = delete;

    void RegisterProgram(
        const ShaderCompileRequest& request,
        std::shared_ptr<ShaderProgram> program,
        std::function<void(std::shared_ptr<ShaderProgram>)> onProgramReplaced = {});

    void TrackMaterial(
        std::shared_ptr<Material> material,
        PassTag pass = PassTag::MainForward);

    void TrackMaterialInstance(MaterialInstance* instance);
    void UntrackMaterialInstance(MaterialInstance* instance);

    // Must be called strictly at frame boundaries (never mid-command-buffer recording).
    HotReloadReport ReloadProgram(std::string_view name);
    HotReloadReport ReloadAll();
    HotReloadReport PollAndReload();

    // Helper for host frame loops: accumulates dt and runs PollAndReload() when auto-poll is enabled.
    HotReloadReport PollAndReloadIfDue(double deltaSeconds);

    void SetAutoPollEnabled(bool enabled) noexcept { autoPollEnabled_ = enabled; }
    [[nodiscard]] bool IsAutoPollEnabled() const noexcept { return autoPollEnabled_; }
    void SetAutoPollInterval(double seconds) noexcept { autoPollIntervalSeconds_ = seconds; }
    [[nodiscard]] double GetAutoPollInterval() const noexcept { return autoPollIntervalSeconds_; }

    [[nodiscard]] std::shared_ptr<ShaderProgram> GetProgram(std::string_view name) const;
    [[nodiscard]] size_t GetTrackedProgramCount() const noexcept { return programs_.size(); }

    void Clear();
    void BindOwnerThread() noexcept { threadAffinity_.BindCurrentThread(); }

private:
    struct RetireContext {
        rhi::RhiDevice* device = nullptr;
        frame::DeferredDeletionQueue* deletionQueue = nullptr;
        const frame::FrameTimeline* timeline = nullptr;

        [[nodiscard]] uint64_t CurrentRetireTimeline() const noexcept {
            return (timeline != nullptr) ? timeline->GetCurrentValue() : 0u;
        }
    };

    struct DependencyStamp {
        std::filesystem::path path;
        std::filesystem::file_time_type lastWriteTime{};
        bool exists = false;
    };

    struct TrackedProgram {
        std::string name;
        ShaderCompileRequest request;
        std::shared_ptr<ShaderProgram> currentProgram;
        std::vector<DependencyStamp> dependencies;
        std::function<void(std::shared_ptr<ShaderProgram>)> onProgramReplaced;
    };

    struct TrackedMaterial {
        std::weak_ptr<Material> material;
        PassTag pass = PassTag::MainForward;
    };

    void AttachProgramRetireCallbacks(ShaderProgram& program) const;
    void AttachInstanceRetireCallbacks(MaterialInstance& instance) const;
    static std::vector<DependencyStamp> SnapshotDependencies(
        const ShaderCompileRequest& request,
        const ShaderProgram& program);
    static bool HasAnyDependencyChanged(const TrackedProgram& entry);
    static void RefreshDependencyTimestamps(TrackedProgram& entry);

    bool ReloadEntry(TrackedProgram& entry, HotReloadReport& report);
    void EmitDiagnostic(rhi::DiagnosticSeverity severity, std::string_view message) const;

    rhi::RhiDevice* device_ = nullptr;
    ShaderCompiler* compiler_ = nullptr;
    PipelineCache* pipelineCache_ = nullptr;
    rhi::DiagnosticSink* diagnostics_ = nullptr;
    std::shared_ptr<RetireContext> retireCtx_;

    bool autoPollEnabled_ = false;
    double autoPollIntervalSeconds_ = 0.5;
    double autoPollAccumSeconds_ = 0.0;

    std::vector<TrackedProgram> programs_;
    std::vector<TrackedMaterial> materials_;
    std::vector<MaterialInstance*> instances_;
    frame::ThreadAffinityGuard threadAffinity_{};
};

} // namespace renderer
