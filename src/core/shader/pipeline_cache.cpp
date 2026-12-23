#include <renderer/shader/pipeline_cache.hpp>

#include <mutex>

namespace renderer {

namespace {

void HashCombine(size_t& seed, size_t value) noexcept {
    seed ^= value + 0x9e3779b97f4a7c15ull + (seed << 6u) + (seed >> 2u);
}

} // namespace

size_t PipelineCacheKeyHash::operator()(const PipelineCacheKey& key) const noexcept {
    size_t seed = 0u;
    HashCombine(seed, std::hash<uint64_t>{}(key.shaderProgramId));
    HashCombine(seed, std::hash<uint8_t>{}(static_cast<uint8_t>(key.renderState.topology)));
    HashCombine(seed, std::hash<uint8_t>{}(static_cast<uint8_t>(key.renderState.cullMode)));
    HashCombine(seed, std::hash<uint8_t>{}(static_cast<uint8_t>(key.renderState.frontFace)));
    HashCombine(seed, std::hash<bool>{}(key.renderState.depthTestEnable));
    HashCombine(seed, std::hash<bool>{}(key.renderState.depthWriteEnable));
    HashCombine(seed, std::hash<uint8_t>{}(static_cast<uint8_t>(key.renderState.depthCompareOp)));
    HashCombine(seed, std::hash<uint8_t>{}(static_cast<uint8_t>(key.renderState.blendMode)));
    HashCombine(seed, std::hash<size_t>{}(key.attachments.colorFormats.size()));
    for (const auto fmt : key.attachments.colorFormats) {
        HashCombine(seed, std::hash<uint16_t>{}(static_cast<uint16_t>(fmt)));
    }
    HashCombine(seed, std::hash<uint16_t>{}(static_cast<uint16_t>(key.attachments.depthFormat)));
    HashCombine(seed, std::hash<uint32_t>{}(key.attachments.sampleCount));
    return seed;
}

PipelineCache::PipelineCache(
    rhi::RhiDevice& device,
    ShaderCompiler* compiler,
    rhi::DiagnosticSink* diagnostics)
    : device_(device), compiler_(compiler), diagnostics_(diagnostics) {}

PipelineCache::~PipelineCache() {
    Clear();
}

void PipelineCache::SetPipelineRetireCallback(std::function<void(rhi::PipelineHandle)> callback) {
    std::unique_lock lock(mutex_);
    retirePipelineCallback_ = std::move(callback);
}

void PipelineCache::RetirePipelineLocked(rhi::PipelineHandle handle) {
    if (!handle.IsValid()) {
        return;
    }
    if (retirePipelineCallback_) {
        retirePipelineCallback_(handle);
    } else {
        device_.DestroyPipeline(handle);
    }
}

std::shared_ptr<ShaderProgram> PipelineCache::EnsureErrorFallbackLocked() {
    if (errorFallbackProgram_ != nullptr && errorFallbackProgram_->IsValid()) {
        return errorFallbackProgram_;
    }

    if (compiler_ == nullptr) {
        ownedCompiler_ = std::make_unique<ShaderCompiler>(ShaderCompilerConfig{
            .enableDiskCache = false,
            .diagnostics = diagnostics_,
        });
        compiler_ = ownedCompiler_.get();
    }

    const ShaderCompileResult compiled = compiler_->CompileErrorFallback();
    if (!compiled.success) {
        if (diagnostics_ != nullptr) {
            diagnostics_->Emit(
                rhi::DiagnosticSubsystem::Shader,
                rhi::DiagnosticSeverity::Error,
                "Failed to compile built-in ErrorFallback shader: " + compiled.diagnostics);
        }
        return nullptr;
    }

    errorFallbackProgram_ = ShaderProgram::Create(device_, compiled, diagnostics_);
    return errorFallbackProgram_;
}

std::shared_ptr<ShaderProgram> PipelineCache::GetErrorFallbackProgram() {
    {
        std::shared_lock readLock(mutex_);
        if (errorFallbackProgram_ != nullptr && errorFallbackProgram_->IsValid()) {
            return errorFallbackProgram_;
        }
    }
    std::unique_lock writeLock(mutex_);
    return EnsureErrorFallbackLocked();
}

rhi::PipelineHandle PipelineCache::GetOrCreate(
    const Material& material,
    PassTag pass,
    const PipelineAttachmentFormats& attachments) {
    return GetOrCreate(material.GetShaderProgram(pass), material.GetRenderState(), attachments);
}

rhi::PipelineHandle PipelineCache::GetOrCreate(
    const std::shared_ptr<ShaderProgram>& program,
    const RenderState& renderState,
    const PipelineAttachmentFormats& attachments) {
    std::shared_ptr<ShaderProgram> activeProgram = program;
    if (activeProgram == nullptr || !activeProgram->IsValid()) {
        if (diagnostics_ != nullptr) {
            diagnostics_->Emit(
                rhi::DiagnosticSubsystem::Shader,
                rhi::DiagnosticSeverity::Warn,
                "PipelineCache received invalid or null ShaderProgram; falling back to ErrorFallback");
        }
        activeProgram = GetErrorFallbackProgram();
        if (activeProgram == nullptr || !activeProgram->IsValid()) {
            return {};
        }
    }

    PipelineCacheKey key{};
    key.shaderProgramId = activeProgram->GetId();
    key.renderState = renderState;
    key.attachments = attachments;

    // Fast path: shared read lock
    {
        std::shared_lock readLock(mutex_);
        const auto it = cache_.find(key);
        if (it != cache_.end()) {
            hitCount_.fetch_add(1u, std::memory_order_relaxed);
            return it->second;
        }
    }

    // Slow path: unique write lock + double-check
    std::unique_lock writeLock(mutex_);
    if (const auto it = cache_.find(key); it != cache_.end()) {
        hitCount_.fetch_add(1u, std::memory_order_relaxed);
        return it->second;
    }

    rhi::PipelineDesc desc{};
    desc.layout = activeProgram->GetPipelineLayout();
    desc.vertexShader = activeProgram->GetVertexShader();
    desc.fragmentShader = activeProgram->GetFragmentShader();
    desc.computeShader = activeProgram->GetComputeShader();

    activeProgram->GetReflection().BuildGltfVertexInputLayout(desc.vertexBindings, desc.vertexAttributes);

    desc.topology = renderState.topology;
    desc.cullMode = renderState.cullMode;
    desc.frontFace = renderState.frontFace;
    desc.depthTestEnable = renderState.depthTestEnable;
    desc.depthWriteEnable = renderState.depthWriteEnable;
    desc.depthCompareOp = renderState.depthCompareOp;
    desc.blendMode = renderState.blendMode;
    desc.colorAttachmentFormats = attachments.colorFormats;
    desc.depthAttachmentFormat = attachments.depthFormat;
    desc.sampleCount = attachments.sampleCount;
    desc.debugName = activeProgram->GetName();

    const rhi::PipelineHandle handle = device_.CreatePipeline(desc);
    if (handle.IsValid()) {
        cache_.emplace(std::move(key), handle);
        missCount_.fetch_add(1u, std::memory_order_relaxed);
    }
    return handle;
}

void PipelineCache::InvalidateProgram(uint64_t shaderProgramId) {
    std::unique_lock lock(mutex_);
    for (auto it = cache_.begin(); it != cache_.end();) {
        if (it->first.shaderProgramId == shaderProgramId) {
            RetirePipelineLocked(it->second);
            it = cache_.erase(it);
        } else {
            ++it;
        }
    }
}

void PipelineCache::Clear() {
    std::unique_lock lock(mutex_);
    for (auto& [key, handle] : cache_) {
        RetirePipelineLocked(handle);
    }
    cache_.clear();
    errorFallbackProgram_.reset();
}

size_t PipelineCache::GetCachedPipelineCount() const {
    std::shared_lock lock(mutex_);
    return cache_.size();
}

} // namespace renderer
