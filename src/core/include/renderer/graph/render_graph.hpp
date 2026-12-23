#pragma once

#include <renderer/frame/thread_affinity.hpp>
#include <renderer/graph/frame_arena.hpp>
#include <renderer/graph/frame_blackboard.hpp>
#include <renderer/graph/pass_builder.hpp>
#include <renderer/graph/task_scheduler.hpp>
#include <renderer/rhi/diagnostics.hpp>
#include <renderer/rhi/rhi.hpp>

#include <cstdint>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace renderer {

class GpuProfiler;
class RenderGraph;

class RenderGraphContext {
public:
    RenderGraphContext(const RenderGraph& graph, uint32_t workerIndex = 0u) noexcept
        : graph_(graph), workerIndex_(workerIndex) {}

    [[nodiscard]] rhi::TextureHandle GetTexture(RGTextureHandle handle) const;
    [[nodiscard]] rhi::BufferHandle GetBuffer(RGBufferHandle handle) const;
    [[nodiscard]] const rhi::TextureDesc& GetTextureDesc(RGTextureHandle handle) const;
    [[nodiscard]] const rhi::BufferDesc& GetBufferDesc(RGBufferHandle handle) const;
    [[nodiscard]] uint32_t GetWorkerIndex() const noexcept { return workerIndex_; }

private:
    const RenderGraph& graph_;
    uint32_t workerIndex_ = 0u;
};

struct RenderGraphCompileStats {
    uint32_t totalPassCount = 0u;
    uint32_t executedPassCount = 0u;
    uint32_t culledPassCount = 0u;
    uint32_t transientTexturesRequested = 0u;
    uint32_t transientTexturesAllocated = 0u;
    uint32_t transientTexturesReused = 0u;
    uint32_t transientBuffersRequested = 0u;
    uint32_t transientBuffersAllocated = 0u;
    uint32_t transientBuffersReused = 0u;
    uint32_t barrierBatchCount = 0u;
    uint32_t textureBarrierCount = 0u;
    uint32_t bufferBarrierCount = 0u;
};

struct CompiledPassSummary {
    std::string_view name;
    uint32_t passIndex = 0u;
    rhi::QueueType queueType = rhi::QueueType::Graphics;
    PassFlags flags = PassFlags::None;
    bool autoRenderingScope = false;
    rhi::BarrierBatch preBarriers{};
};

// Per-frame dynamically rebuilt declarative RenderGraph (Setup / Compile / Execute + FrameArena).
class RenderGraph {
public:
    explicit RenderGraph(
        rhi::RhiDevice& device,
        rhi::DiagnosticSink* diagnostics = nullptr,
        TaskScheduler* scheduler = nullptr);
    ~RenderGraph();

    RenderGraph(const RenderGraph&) = delete;
    RenderGraph& operator=(const RenderGraph&) = delete;

    // Resets per-frame nodes, FrameArena, and FrameBlackboard while retaining the transient pool.
    void Reset();

    // Destroys all pooled transient RHI resources immediately (also invoked by ~RenderGraph).
    void ReleaseTransientPool();

    void SetTaskScheduler(TaskScheduler* scheduler) noexcept;
    [[nodiscard]] TaskScheduler& GetTaskScheduler() const noexcept;
    void BindOwnerThread() noexcept { threadAffinity_.BindCurrentThread(); }

    [[nodiscard]] FrameBlackboard& GetBlackboard() noexcept { return blackboard_; }
    [[nodiscard]] const FrameBlackboard& GetBlackboard() const noexcept { return blackboard_; }
    [[nodiscard]] const FrameArena& GetArena() const noexcept { return arena_; }

    [[nodiscard]] RGTextureHandle CreateTexture(const rhi::TextureDesc& desc);
    [[nodiscard]] RGBufferHandle CreateBuffer(const rhi::BufferDesc& desc);

    [[nodiscard]] RGTextureHandle ImportTexture(
        rhi::TextureHandle handle,
        const rhi::TextureDesc& desc,
        rhi::ResourceState initialState,
        rhi::ResourceState finalState);

    [[nodiscard]] RGBufferHandle ImportBuffer(
        rhi::BufferHandle handle,
        const rhi::BufferDesc& desc,
        rhi::ResourceState initialState,
        rhi::ResourceState finalState);

    void ExtractTexture(
        RGTextureHandle texture,
        rhi::ResourceState finalState = rhi::ResourceState::ShaderRead);

    void ExtractBuffer(
        RGBufferHandle buffer,
        rhi::ResourceState finalState = rhi::ResourceState::Common);

    template <typename PassData, typename SetupFn, typename ExecuteFn>
    const PassData& AddPass(
        std::string_view name,
        rhi::QueueType queueType,
        SetupFn&& setup,
        ExecuteFn&& execute,
        PassFlags flags = PassFlags::None) {
        PassData* passData = arena_.Emplace<PassData>();

        using DecayExec = std::decay_t<ExecuteFn>;
        struct ArenaExecutor final {
            PassData* data = nullptr;
            DecayExec fn;

            ArenaExecutor(PassData* d, DecayExec f) : data(d), fn(std::move(f)) {}
        };

        auto* executorObj = arena_.Emplace<ArenaExecutor>(passData, std::forward<ExecuteFn>(execute));
        auto invokeFn = [](void* rawExec, const RenderGraphContext& ctx, rhi::RhiCommandList& cmd) {
            auto* exec = static_cast<ArenaExecutor*>(rawExec);
            exec->fn(*exec->data, ctx, cmd);
        };

        const uint32_t passIndex = RegisterPass(name, queueType, flags, executorObj, invokeFn);
        PassBuilder builder(*this, passIndex);
        setup(builder, *passData);
        return *passData;
    }

    // Compiles dependencies, culls dead passes, sorts topologically, allocates transient resources,
    // and deduces Synchronization2 barriers. Returns false if a cycle or invalid graph is detected.
    bool Compile();

    // Executes all compiled passes onto a single Primary RhiCommandList, optionally
    // instrumenting each pass with GpuProfiler timestamp scopes.
    void Execute(rhi::RhiCommandList& cmd, GpuProfiler* profiler = nullptr);

    // Executes compiled passes using per-worker Primary RhiCommandLists via TaskScheduler.
    void Execute(std::span<rhi::RhiCommandList*> workerCommandLists, GpuProfiler* profiler = nullptr);

    [[nodiscard]] rhi::TextureHandle ResolveTexture(RGTextureHandle handle) const;
    [[nodiscard]] rhi::BufferHandle ResolveBuffer(RGBufferHandle handle) const;
    [[nodiscard]] const rhi::TextureDesc& GetTextureDesc(RGTextureHandle handle) const;
    [[nodiscard]] const rhi::BufferDesc& GetBufferDesc(RGBufferHandle handle) const;

    [[nodiscard]] bool IsCompiled() const noexcept { return compiled_; }
    [[nodiscard]] const RenderGraphCompileStats& GetCompileStats() const noexcept { return stats_; }
    [[nodiscard]] const std::vector<CompiledPassSummary>& GetCompiledPasses() const noexcept {
        return compiledSummaries_;
    }
    [[nodiscard]] const rhi::BarrierBatch& GetEpilogueBarriers() const noexcept { return epilogueBarriers_; }

    [[nodiscard]] std::string DumpText() const;
    [[nodiscard]] std::string DumpDot() const;
    [[nodiscard]] std::string FormatActivePassList() const;

private:
    friend class PassBuilder;

    using ExecuteThunk = void (*)(void*, const RenderGraphContext&, rhi::RhiCommandList&);

    enum class ResourceKind : uint8_t {
        Texture = 0,
        Buffer,
    };

    struct TextureResourceNode {
        std::string_view name;
        rhi::TextureDesc desc{};
        bool imported = false;
        bool extracted = false;
        rhi::TextureHandle physicalHandle{};
        rhi::ResourceState initialState = rhi::ResourceState::Undefined;
        rhi::ResourceState finalState = rhi::ResourceState::Undefined;
        uint32_t version = 0u;
        uint32_t firstExecutionOrder = std::numeric_limits<uint32_t>::max();
        uint32_t lastExecutionOrder = 0u;
        bool active = false;
    };

    struct BufferResourceNode {
        std::string_view name;
        rhi::BufferDesc desc{};
        bool imported = false;
        bool extracted = false;
        rhi::BufferHandle physicalHandle{};
        rhi::ResourceState initialState = rhi::ResourceState::Undefined;
        rhi::ResourceState finalState = rhi::ResourceState::Undefined;
        uint32_t version = 0u;
        uint32_t firstExecutionOrder = std::numeric_limits<uint32_t>::max();
        uint32_t lastExecutionOrder = 0u;
        bool active = false;
    };

    struct TextureUsage {
        uint32_t resourceIndex = 0u;
        rhi::ResourceState state = rhi::ResourceState::ShaderRead;
        RGSubresourceRange subresource = RGSubresourceRange::All();
        bool isWrite = false;
    };

    struct BufferUsage {
        uint32_t resourceIndex = 0u;
        rhi::ResourceState state = rhi::ResourceState::ShaderRead;
        uint64_t offset = 0u;
        uint64_t size = std::numeric_limits<uint64_t>::max();
        bool isWrite = false;
    };

    struct ColorAttachmentBinding {
        uint32_t resourceIndex = 0u;
        RGColorAttachmentDesc desc{};
    };

    struct DepthAttachmentBinding {
        uint32_t resourceIndex = 0u;
        RGDepthAttachmentDesc desc{};
    };

    struct PassNode {
        std::string_view name;
        uint32_t index = 0u;
        rhi::QueueType queueType = rhi::QueueType::Graphics;
        PassFlags flags = PassFlags::None;
        void* executorObject = nullptr;
        ExecuteThunk executeThunk = nullptr;

        std::vector<TextureUsage> textureUsages;
        std::vector<BufferUsage> bufferUsages;
        std::vector<ColorAttachmentBinding> colorAttachments;
        bool hasDepthAttachment = false;
        DepthAttachmentBinding depthAttachment{};
        uint32_t explicitRenderWidth = 0u;
        uint32_t explicitRenderHeight = 0u;

        std::vector<uint32_t> producers;
        std::vector<uint32_t> consumers;
        bool culled = true;
        uint32_t executionOrder = std::numeric_limits<uint32_t>::max();
        bool autoRenderingScope = false;
        rhi::BarrierBatch preBarriers{};
    };

    struct PooledTextureEntry {
        rhi::TextureDesc desc{};
        rhi::TextureHandle handle{};
        bool inUse = false;
        uint32_t lastOrder = 0u;
    };

    struct PooledBufferEntry {
        rhi::BufferDesc desc{};
        rhi::BufferHandle handle{};
        bool inUse = false;
        uint32_t lastOrder = 0u;
    };

    uint32_t RegisterPass(
        std::string_view name,
        rhi::QueueType queueType,
        PassFlags flags,
        void* executorObject,
        ExecuteThunk executeThunk);

    RGTextureHandle AddTextureUsage(
        uint32_t passIndex,
        RGTextureHandle handle,
        rhi::ResourceState state,
        RGSubresourceRange subresource,
        bool isWrite);

    RGBufferHandle AddBufferUsage(
        uint32_t passIndex,
        RGBufferHandle handle,
        rhi::ResourceState state,
        uint64_t offset,
        uint64_t size,
        bool isWrite);

    RGTextureHandle AddColorAttachment(
        uint32_t passIndex,
        RGTextureHandle handle,
        const RGColorAttachmentDesc& desc);

    RGTextureHandle AddDepthAttachment(
        uint32_t passIndex,
        RGTextureHandle handle,
        const RGDepthAttachmentDesc& desc);

    void SetPassRenderArea(uint32_t passIndex, uint32_t width, uint32_t height);
    void SetPassSideEffect(uint32_t passIndex, bool enable);
    void AddPassFlags(uint32_t passIndex, PassFlags flags);

    void AllocateTransientResources();
    void DeduceBarriers();
    void ExecuteSinglePass(
        const PassNode& pass,
        uint32_t workerIndex,
        rhi::RhiCommandList& cmd,
        GpuProfiler* profiler = nullptr,
        bool useReservedProfilerScope = false,
        uint32_t reservedProfilerScope = std::numeric_limits<uint32_t>::max()) const;
    void EmitDiagnostic(rhi::DiagnosticSeverity severity, std::string_view message) const;

    rhi::RhiDevice& device_;
    rhi::DiagnosticSink* diagnostics_ = nullptr;
    InlineTaskScheduler defaultScheduler_{};
    TaskScheduler* scheduler_ = nullptr;
    frame::ThreadAffinityGuard threadAffinity_{};

    FrameArena arena_{};
    FrameBlackboard blackboard_{};

    std::vector<TextureResourceNode> textures_;
    std::vector<BufferResourceNode> buffers_;
    std::vector<PassNode> passes_;
    std::vector<uint32_t> executionOrder_;
    std::vector<CompiledPassSummary> compiledSummaries_;
    rhi::BarrierBatch epilogueBarriers_{};
    RenderGraphCompileStats stats_{};
    bool compiled_ = false;

    // Transient resource pool (lifetime-pooled handles; clean seam for future VMA physical aliasing).
    std::vector<PooledTextureEntry> texturePool_;
    std::vector<PooledBufferEntry> bufferPool_;
};

} // namespace renderer
