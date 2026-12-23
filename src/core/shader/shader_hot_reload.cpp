#include <renderer/shader/shader_hot_reload.hpp>

#include <algorithm>
#include <set>

namespace renderer {

namespace {

std::string NormalizeDepPath(const std::filesystem::path& p) {
    std::error_code ec;
    const auto canonical = std::filesystem::weakly_canonical(p, ec);
    if (!ec) {
        return canonical.generic_string();
    }
    return p.lexically_normal().generic_string();
}

} // namespace

ShaderHotReloader::ShaderHotReloader(const ShaderHotReloaderConfig& config)
    : device_(config.device)
    , compiler_(config.compiler)
    , pipelineCache_(config.pipelineCache)
    , diagnostics_(config.diagnostics)
    , retireCtx_(std::make_shared<RetireContext>(RetireContext{
          .device = config.device,
          .deletionQueue = config.deletionQueue,
          .timeline = config.timeline,
      }))
    , autoPollEnabled_(config.autoPollEnabled)
    , autoPollIntervalSeconds_(config.autoPollIntervalSeconds > 0.0 ? config.autoPollIntervalSeconds : 0.5) {
    if (pipelineCache_ != nullptr && retireCtx_->deletionQueue != nullptr) {
        auto ctx = retireCtx_;
        pipelineCache_->SetPipelineRetireCallback([ctx](rhi::PipelineHandle handle) {
            if (ctx->deletionQueue != nullptr) {
                ctx->deletionQueue->Enqueue(handle, ctx->CurrentRetireTimeline());
            } else if (ctx->device != nullptr) {
                ctx->device->DestroyPipeline(handle);
            }
        });
    }
}

ShaderHotReloader::~ShaderHotReloader() {
    if (retireCtx_ != nullptr) {
        retireCtx_->deletionQueue = nullptr;
        retireCtx_->timeline = nullptr;
    }
    if (pipelineCache_ != nullptr) {
        pipelineCache_->SetPipelineRetireCallback({});
    }
}

void ShaderHotReloader::EmitDiagnostic(rhi::DiagnosticSeverity severity, std::string_view message) const {
    if (diagnostics_ != nullptr) {
        diagnostics_->Emit(rhi::DiagnosticSubsystem::Shader, severity, message);
    }
}

void ShaderHotReloader::AttachProgramRetireCallbacks(ShaderProgram& program) const {
    if (retireCtx_ == nullptr || retireCtx_->deletionQueue == nullptr) {
        return;
    }
    auto ctx = retireCtx_;
    ShaderProgramRetireCallbacks callbacks{};
    callbacks.retireShaderModule = [ctx](rhi::ShaderModuleHandle handle) {
        if (ctx->deletionQueue != nullptr) {
            ctx->deletionQueue->Enqueue(handle, ctx->CurrentRetireTimeline());
        } else if (ctx->device != nullptr) {
            ctx->device->DestroyShaderModule(handle);
        }
    };
    callbacks.retireDescriptorSetLayout = [ctx](rhi::DescriptorSetLayoutHandle handle) {
        if (ctx->deletionQueue != nullptr) {
            ctx->deletionQueue->Enqueue(handle, ctx->CurrentRetireTimeline());
        } else if (ctx->device != nullptr) {
            ctx->device->DestroyDescriptorSetLayout(handle);
        }
    };
    callbacks.retirePipelineLayout = [ctx](rhi::PipelineLayoutHandle handle) {
        if (ctx->deletionQueue != nullptr) {
            ctx->deletionQueue->Enqueue(handle, ctx->CurrentRetireTimeline());
        } else if (ctx->device != nullptr) {
            ctx->device->DestroyPipelineLayout(handle);
        }
    };
    program.SetRetireCallbacks(std::move(callbacks));
}

void ShaderHotReloader::AttachInstanceRetireCallbacks(MaterialInstance& instance) const {
    if (retireCtx_ == nullptr || retireCtx_->deletionQueue == nullptr) {
        return;
    }
    auto ctx = retireCtx_;
    instance.SetBufferRetireCallback([ctx](rhi::BufferHandle handle) {
        if (ctx->deletionQueue != nullptr) {
            ctx->deletionQueue->Enqueue(handle, ctx->CurrentRetireTimeline());
        } else if (ctx->device != nullptr) {
            ctx->device->DestroyBuffer(handle);
        }
    });
    instance.SetDescriptorPoolRetireCallback([ctx](std::unique_ptr<rhi::RhiDescriptorPool> pool) {
        if (ctx->deletionQueue != nullptr && pool != nullptr) {
            // Move into shared_ptr so std::function remains copyable while keeping pool alive until retired.
            auto sharedPool = std::shared_ptr<rhi::RhiDescriptorPool>(std::move(pool));
            ctx->deletionQueue->EnqueueCallback(
                [sharedPool = std::move(sharedPool)]() mutable {
                    sharedPool.reset();
                },
                ctx->CurrentRetireTimeline());
        } else {
            pool.reset();
        }
    });
}

std::vector<ShaderHotReloader::DependencyStamp> ShaderHotReloader::SnapshotDependencies(
    const ShaderCompileRequest& request,
    const ShaderProgram& program) {
    std::set<std::string> uniquePaths;
    if (!request.sourcePath.empty()) {
        uniquePaths.insert(NormalizeDepPath(request.sourcePath));
    }
    for (const auto& dep : program.GetDependencyFiles()) {
        if (!dep.empty()) {
            uniquePaths.insert(NormalizeDepPath(dep));
        }
    }

    std::vector<DependencyStamp> stamps;
    stamps.reserve(uniquePaths.size());
    for (const auto& pathStr : uniquePaths) {
        DependencyStamp stamp{};
        stamp.path = std::filesystem::path(pathStr);
        std::error_code ec;
        stamp.exists = std::filesystem::exists(stamp.path, ec) && !ec;
        if (stamp.exists) {
            stamp.lastWriteTime = std::filesystem::last_write_time(stamp.path, ec);
            if (ec) {
                stamp.exists = false;
            }
        }
        stamps.push_back(std::move(stamp));
    }
    return stamps;
}

bool ShaderHotReloader::HasAnyDependencyChanged(const TrackedProgram& entry) {
    for (const auto& dep : entry.dependencies) {
        std::error_code ec;
        const bool existsNow = std::filesystem::exists(dep.path, ec) && !ec;
        if (existsNow != dep.exists) {
            return true;
        }
        if (existsNow) {
            const auto currentTime = std::filesystem::last_write_time(dep.path, ec);
            if (ec || currentTime != dep.lastWriteTime) {
                return true;
            }
        }
    }
    return false;
}

void ShaderHotReloader::RefreshDependencyTimestamps(TrackedProgram& entry) {
    for (auto& dep : entry.dependencies) {
        std::error_code ec;
        dep.exists = std::filesystem::exists(dep.path, ec) && !ec;
        if (dep.exists) {
            dep.lastWriteTime = std::filesystem::last_write_time(dep.path, ec);
            if (ec) {
                dep.exists = false;
            }
        }
    }
}

void ShaderHotReloader::RegisterProgram(
    const ShaderCompileRequest& request,
    std::shared_ptr<ShaderProgram> program,
    std::function<void(std::shared_ptr<ShaderProgram>)> onProgramReplaced) {
    threadAffinity_.AssertOwnerThread("ShaderHotReloader::RegisterProgram");
    if (program == nullptr || !program->IsValid()) {
        EmitDiagnostic(
            rhi::DiagnosticSeverity::Warn,
            "ShaderHotReloader::RegisterProgram skipped invalid ShaderProgram '" + request.name + "'");
        return;
    }

    const std::string name = request.name.empty() ? std::string(program->GetName()) : request.name;
    AttachProgramRetireCallbacks(*program);

    TrackedProgram entry{};
    entry.name = name;
    entry.request = request;
    entry.request.name = name;
    entry.dependencies = SnapshotDependencies(entry.request, *program);
    entry.currentProgram = std::move(program);
    entry.onProgramReplaced = std::move(onProgramReplaced);

    for (auto& existing : programs_) {
        if (existing.name == name) {
            existing = std::move(entry);
            return;
        }
    }
    programs_.push_back(std::move(entry));
}

void ShaderHotReloader::TrackMaterial(std::shared_ptr<Material> material, PassTag pass) {
    threadAffinity_.AssertOwnerThread("ShaderHotReloader::TrackMaterial");
    if (material == nullptr) {
        return;
    }
    for (const auto& tracked : materials_) {
        if (tracked.pass == pass && tracked.material.lock() == material) {
            return;
        }
    }
    materials_.push_back(TrackedMaterial{
        .material = std::move(material),
        .pass = pass,
    });
}

void ShaderHotReloader::TrackMaterialInstance(MaterialInstance* instance) {
    threadAffinity_.AssertOwnerThread("ShaderHotReloader::TrackMaterialInstance");
    if (instance == nullptr) {
        return;
    }
    AttachInstanceRetireCallbacks(*instance);
    if (std::find(instances_.begin(), instances_.end(), instance) == instances_.end()) {
        instances_.push_back(instance);
    }
}

void ShaderHotReloader::UntrackMaterialInstance(MaterialInstance* instance) {
    threadAffinity_.AssertOwnerThread("ShaderHotReloader::UntrackMaterialInstance");
    instances_.erase(
        std::remove(instances_.begin(), instances_.end(), instance),
        instances_.end());
}

bool ShaderHotReloader::ReloadEntry(TrackedProgram& entry, HotReloadReport& report) {
    ++report.checkedPrograms;

    if (device_ == nullptr || compiler_ == nullptr) {
        ++report.failedPrograms;
        report.failedNames.push_back(entry.name);
        EmitDiagnostic(
            rhi::DiagnosticSeverity::Error,
            "ShaderHotReloader missing device or compiler while reloading '" + entry.name + "'");
        return false;
    }

    const ShaderCompileResult compiled = compiler_->Compile(entry.request);
    if (!compiled.success) {
        ++report.failedPrograms;
        report.failedNames.push_back(entry.name);
        // Update mtime snapshot so auto-poll does not spam compile errors every frame until the file is edited again.
        RefreshDependencyTimestamps(entry);
        EmitDiagnostic(
            rhi::DiagnosticSeverity::Error,
            "Hot-reload failed for shader '" + entry.name +
                "'; keeping previous valid pipeline. Diagnostics:\n" + compiled.diagnostics);
        return false;
    }

    auto newProgram = ShaderProgram::Create(*device_, compiled, diagnostics_);
    if (newProgram == nullptr || !newProgram->IsValid()) {
        ++report.failedPrograms;
        report.failedNames.push_back(entry.name);
        RefreshDependencyTimestamps(entry);
        EmitDiagnostic(
            rhi::DiagnosticSeverity::Error,
            "Hot-reload failed to create RHI ShaderProgram for '" + entry.name +
                "'; keeping previous valid pipeline.");
        return false;
    }

    AttachProgramRetireCallbacks(*newProgram);

    const std::shared_ptr<ShaderProgram> oldProgram = entry.currentProgram;
    const uint64_t oldProgramId = (oldProgram != nullptr) ? oldProgram->GetId() : 0u;

    // 1. Swap tracked program and refresh its dependency list (new imports may have been added!)
    entry.currentProgram = newProgram;
    entry.dependencies = SnapshotDependencies(entry.request, *newProgram);

    // 2. Notify direct callback (e.g., ForwardRenderPath::SetToneMapProgram)
    if (entry.onProgramReplaced) {
        entry.onProgramReplaced(newProgram);
    }

    // 3. Update all tracked Materials referencing oldProgram (prune expired weak_ptrs)
    for (auto it = materials_.begin(); it != materials_.end();) {
        auto mat = it->material.lock();
        if (!mat) {
            it = materials_.erase(it);
            continue;
        }
        const auto matProg = mat->GetShaderProgram(it->pass);
        if (matProg != nullptr && matProg->GetId() == oldProgramId) {
            mat->SetShaderProgram(it->pass, newProgram);
            ++report.updatedMaterials;
        }
        ++it;
    }

    // 4. Rebuild all tracked MaterialInstances referencing oldProgram (preserving compatible params by name)
    for (MaterialInstance* inst : instances_) {
        if (inst == nullptr) {
            continue;
        }
        const auto instProg = inst->GetPrimaryProgram();
        if (instProg != nullptr && instProg->GetId() == oldProgramId) {
            (void)inst->RebuildForProgram(newProgram);
            ++report.updatedInstances;
        }
    }

    // 5. Invalidate old pipelines in PipelineCache (retired via DeferredDeletionQueue callback)
    if (pipelineCache_ != nullptr && oldProgramId != 0u) {
        pipelineCache_->InvalidateProgram(oldProgramId);
    }

    ++report.reloadedPrograms;
    report.reloadedNames.push_back(entry.name);
    EmitDiagnostic(
        rhi::DiagnosticSeverity::Info,
        "Hot-reloaded shader '" + entry.name + "' (newProgramId=" +
            std::to_string(newProgram->GetId()) + ")");
    return true;
}

HotReloadReport ShaderHotReloader::ReloadProgram(std::string_view name) {
    threadAffinity_.AssertOwnerThread("ShaderHotReloader::ReloadProgram");
    HotReloadReport report{};
    for (auto& entry : programs_) {
        if (entry.name == name) {
            (void)ReloadEntry(entry, report);
            break;
        }
    }
    return report;
}

HotReloadReport ShaderHotReloader::ReloadAll() {
    threadAffinity_.AssertOwnerThread("ShaderHotReloader::ReloadAll");
    HotReloadReport report{};
    for (auto& entry : programs_) {
        (void)ReloadEntry(entry, report);
    }
    return report;
}

HotReloadReport ShaderHotReloader::PollAndReload() {
    threadAffinity_.AssertOwnerThread("ShaderHotReloader::PollAndReload");
    HotReloadReport report{};
    for (auto& entry : programs_) {
        if (HasAnyDependencyChanged(entry)) {
            (void)ReloadEntry(entry, report);
        }
    }
    return report;
}

HotReloadReport ShaderHotReloader::PollAndReloadIfDue(double deltaSeconds) {
    threadAffinity_.AssertOwnerThread("ShaderHotReloader::PollAndReloadIfDue");
    if (!autoPollEnabled_) {
        return {};
    }
    autoPollAccumSeconds_ += deltaSeconds;
    if (autoPollAccumSeconds_ < autoPollIntervalSeconds_) {
        return {};
    }
    autoPollAccumSeconds_ = 0.0;
    return PollAndReload();
}

std::shared_ptr<ShaderProgram> ShaderHotReloader::GetProgram(std::string_view name) const {
    for (const auto& entry : programs_) {
        if (entry.name == name) {
            return entry.currentProgram;
        }
    }
    return nullptr;
}

void ShaderHotReloader::Clear() {
    threadAffinity_.AssertOwnerThread("ShaderHotReloader::Clear");
    programs_.clear();
    materials_.clear();
    instances_.clear();
}

} // namespace renderer
