#include <renderer/graph/render_graph.hpp>
#include <renderer/profiling/gpu_profiler.hpp>
#include <renderer/profiling/profiler_hooks.hpp>

#include <algorithm>
#include <cassert>
#include <functional>
#include <queue>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace renderer {

namespace {

[[nodiscard]] constexpr bool IsWriteState(rhi::ResourceState state) noexcept {
    switch (state) {
    case rhi::ResourceState::ShaderWrite:
    case rhi::ResourceState::ColorAttachment:
    case rhi::ResourceState::DepthStencilWrite:
    case rhi::ResourceState::TransferDst:
        return true;
    default:
        return false;
    }
}

[[nodiscard]] constexpr const char* QueueTypeToString(rhi::QueueType queue) noexcept {
    switch (queue) {
    case rhi::QueueType::Graphics:
        return "Graphics";
    case rhi::QueueType::Compute:
        return "Compute";
    case rhi::QueueType::Transfer:
        return "Transfer";
    }
    return "Unknown";
}

[[nodiscard]] constexpr const char* ResourceStateToString(rhi::ResourceState state) noexcept {
    switch (state) {
    case rhi::ResourceState::Undefined:
        return "Undefined";
    case rhi::ResourceState::Common:
        return "Common";
    case rhi::ResourceState::VertexBuffer:
        return "VertexBuffer";
    case rhi::ResourceState::IndexBuffer:
        return "IndexBuffer";
    case rhi::ResourceState::UniformBuffer:
        return "UniformBuffer";
    case rhi::ResourceState::ShaderRead:
        return "ShaderRead";
    case rhi::ResourceState::ShaderWrite:
        return "ShaderWrite";
    case rhi::ResourceState::ColorAttachment:
        return "ColorAttachment";
    case rhi::ResourceState::DepthStencilRead:
        return "DepthStencilRead";
    case rhi::ResourceState::DepthStencilWrite:
        return "DepthStencilWrite";
    case rhi::ResourceState::TransferSrc:
        return "TransferSrc";
    case rhi::ResourceState::TransferDst:
        return "TransferDst";
    case rhi::ResourceState::IndirectArgument:
        return "IndirectArgument";
    case rhi::ResourceState::Present:
        return "Present";
    }
    return "Unknown";
}

[[nodiscard]] bool TextureDescMatchesPool(const rhi::TextureDesc& a, const rhi::TextureDesc& b) noexcept {
    return a.width == b.width &&
           a.height == b.height &&
           a.depth == b.depth &&
           a.mipLevels == b.mipLevels &&
           a.arrayLayers == b.arrayLayers &&
           a.sampleCount == b.sampleCount &&
           a.format == b.format &&
           a.usage == b.usage &&
           a.memoryUsage == b.memoryUsage;
}

[[nodiscard]] bool BufferDescMatchesPool(const rhi::BufferDesc& a, const rhi::BufferDesc& b) noexcept {
    return a.size == b.size &&
           a.usage == b.usage &&
           a.memoryUsage == b.memoryUsage;
}

[[nodiscard]] uint64_t PackHandleKey(uint32_t index, uint32_t generation) noexcept {
    return (static_cast<uint64_t>(generation) << 32u) | static_cast<uint64_t>(index);
}

void AddUniqueEdge(std::vector<uint32_t>& list, uint32_t value) {
    if (std::find(list.begin(), list.end(), value) == list.end()) {
        list.push_back(value);
    }
}

[[nodiscard]] std::string EscapeDotLabel(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (const char ch : text) {
        if (ch == '"' || ch == '\\') {
            out.push_back('\\');
        }
        out.push_back(ch);
    }
    return out;
}

} // namespace

// -----------------------------------------------------------------------------
// RenderGraphContext
// -----------------------------------------------------------------------------

rhi::TextureHandle RenderGraphContext::GetTexture(RGTextureHandle handle) const {
    return graph_.ResolveTexture(handle);
}

rhi::BufferHandle RenderGraphContext::GetBuffer(RGBufferHandle handle) const {
    return graph_.ResolveBuffer(handle);
}

const rhi::TextureDesc& RenderGraphContext::GetTextureDesc(RGTextureHandle handle) const {
    return graph_.GetTextureDesc(handle);
}

const rhi::BufferDesc& RenderGraphContext::GetBufferDesc(RGBufferHandle handle) const {
    return graph_.GetBufferDesc(handle);
}

// -----------------------------------------------------------------------------
// RenderGraph
// -----------------------------------------------------------------------------

RenderGraph::RenderGraph(
    rhi::RhiDevice& device,
    rhi::DiagnosticSink* diagnostics,
    TaskScheduler* scheduler)
    : device_(device),
      diagnostics_(diagnostics),
      scheduler_(scheduler != nullptr ? scheduler : &defaultScheduler_) {}

RenderGraph::~RenderGraph() {
    Reset();
    ReleaseTransientPool();
}

void RenderGraph::Reset() {
    threadAffinity_.AssertOwnerThread("RenderGraph::Reset");
    passes_.clear();
    textures_.clear();
    buffers_.clear();
    executionOrder_.clear();
    compiledSummaries_.clear();
    epilogueBarriers_ = {};
    stats_ = {};
    compiled_ = false;
    blackboard_.Reset();
    arena_.Reset();

    for (auto& entry : texturePool_) {
        entry.inUse = false;
        entry.lastOrder = 0u;
    }
    for (auto& entry : bufferPool_) {
        entry.inUse = false;
        entry.lastOrder = 0u;
    }
}

void RenderGraph::ReleaseTransientPool() {
    threadAffinity_.AssertOwnerThread("RenderGraph::ReleaseTransientPool");
    for (auto& entry : texturePool_) {
        if (entry.handle.IsValid()) {
            device_.DestroyTexture(entry.handle);
            entry.handle = {};
        }
    }
    texturePool_.clear();

    for (auto& entry : bufferPool_) {
        if (entry.handle.IsValid()) {
            device_.DestroyBuffer(entry.handle);
            entry.handle = {};
        }
    }
    bufferPool_.clear();
}

void RenderGraph::SetTaskScheduler(TaskScheduler* scheduler) noexcept {
    scheduler_ = scheduler != nullptr ? scheduler : &defaultScheduler_;
}

TaskScheduler& RenderGraph::GetTaskScheduler() const noexcept {
    return *scheduler_;
}

RGTextureHandle RenderGraph::CreateTexture(const rhi::TextureDesc& desc) {
    threadAffinity_.AssertOwnerThread("RenderGraph::CreateTexture");
    TextureResourceNode node{};
    node.desc = desc;
    node.name = desc.debugName.empty()
                    ? arena_.CopyString("TransientTexture_" + std::to_string(textures_.size()))
                    : arena_.CopyString(desc.debugName);
    node.desc.debugName = node.name;
    node.imported = false;
    node.extracted = false;
    node.initialState = rhi::ResourceState::Undefined;
    node.finalState = rhi::ResourceState::Undefined;

    const uint32_t index = static_cast<uint32_t>(textures_.size());
    textures_.push_back(std::move(node));
    return RGTextureHandle{index, 0u};
}

RGBufferHandle RenderGraph::CreateBuffer(const rhi::BufferDesc& desc) {
    threadAffinity_.AssertOwnerThread("RenderGraph::CreateBuffer");
    BufferResourceNode node{};
    node.desc = desc;
    node.name = desc.debugName.empty()
                    ? arena_.CopyString("TransientBuffer_" + std::to_string(buffers_.size()))
                    : arena_.CopyString(desc.debugName);
    node.desc.debugName = node.name;
    node.imported = false;
    node.extracted = false;
    node.initialState = rhi::ResourceState::Undefined;
    node.finalState = rhi::ResourceState::Undefined;

    const uint32_t index = static_cast<uint32_t>(buffers_.size());
    buffers_.push_back(std::move(node));
    return RGBufferHandle{index, 0u};
}

RGTextureHandle RenderGraph::ImportTexture(
    rhi::TextureHandle handle,
    const rhi::TextureDesc& desc,
    rhi::ResourceState initialState,
    rhi::ResourceState finalState) {
    threadAffinity_.AssertOwnerThread("RenderGraph::ImportTexture");
    TextureResourceNode node{};
    node.desc = desc;
    node.name = desc.debugName.empty()
                    ? arena_.CopyString("ImportedTexture_" + std::to_string(textures_.size()))
                    : arena_.CopyString(desc.debugName);
    node.desc.debugName = node.name;
    node.imported = true;
    node.extracted = false;
    node.physicalHandle = handle;
    node.initialState = initialState;
    node.finalState = finalState;

    const uint32_t index = static_cast<uint32_t>(textures_.size());
    textures_.push_back(std::move(node));
    return RGTextureHandle{index, 0u};
}

RGBufferHandle RenderGraph::ImportBuffer(
    rhi::BufferHandle handle,
    const rhi::BufferDesc& desc,
    rhi::ResourceState initialState,
    rhi::ResourceState finalState) {
    threadAffinity_.AssertOwnerThread("RenderGraph::ImportBuffer");
    BufferResourceNode node{};
    node.desc = desc;
    node.name = desc.debugName.empty()
                    ? arena_.CopyString("ImportedBuffer_" + std::to_string(buffers_.size()))
                    : arena_.CopyString(desc.debugName);
    node.desc.debugName = node.name;
    node.imported = true;
    node.extracted = false;
    node.physicalHandle = handle;
    node.initialState = initialState;
    node.finalState = finalState;

    const uint32_t index = static_cast<uint32_t>(buffers_.size());
    buffers_.push_back(std::move(node));
    return RGBufferHandle{index, 0u};
}

void RenderGraph::ExtractTexture(RGTextureHandle texture, rhi::ResourceState finalState) {
    threadAffinity_.AssertOwnerThread("RenderGraph::ExtractTexture");
    if (!texture.IsValid() || texture.index >= textures_.size()) {
        EmitDiagnostic(rhi::DiagnosticSeverity::Warn, "ExtractTexture called with invalid handle");
        return;
    }
    TextureResourceNode& node = textures_[texture.index];
    node.extracted = true;
    node.finalState = finalState;
}

void RenderGraph::ExtractBuffer(RGBufferHandle buffer, rhi::ResourceState finalState) {
    threadAffinity_.AssertOwnerThread("RenderGraph::ExtractBuffer");
    if (!buffer.IsValid() || buffer.index >= buffers_.size()) {
        EmitDiagnostic(rhi::DiagnosticSeverity::Warn, "ExtractBuffer called with invalid handle");
        return;
    }
    BufferResourceNode& node = buffers_[buffer.index];
    node.extracted = true;
    node.finalState = finalState;
}

uint32_t RenderGraph::RegisterPass(
    std::string_view name,
    rhi::QueueType queueType,
    PassFlags flags,
    void* executorObject,
    ExecuteThunk executeThunk) {
    threadAffinity_.AssertOwnerThread("RenderGraph::AddPass");
    PassNode node{};
    node.name = name.empty()
                    ? arena_.CopyString("Pass_" + std::to_string(passes_.size()))
                    : arena_.CopyString(name);
    node.index = static_cast<uint32_t>(passes_.size());
    node.queueType = queueType;
    node.flags = flags;
    node.executorObject = executorObject;
    node.executeThunk = executeThunk;

    passes_.push_back(std::move(node));
    compiled_ = false;
    return node.index;
}

RGTextureHandle RenderGraph::AddTextureUsage(
    uint32_t passIndex,
    RGTextureHandle handle,
    rhi::ResourceState state,
    RGSubresourceRange subresource,
    bool isWrite) {
    assert(passIndex < passes_.size());
    if (!handle.IsValid() || handle.index >= textures_.size()) {
        EmitDiagnostic(rhi::DiagnosticSeverity::Error, "Pass declared usage on invalid RGTextureHandle");
        return handle;
    }

    TextureResourceNode& res = textures_[handle.index];
    if (isWrite) {
        ++res.version;
    }

    passes_[passIndex].textureUsages.push_back(TextureUsage{
        .resourceIndex = handle.index,
        .state = state,
        .subresource = subresource,
        .isWrite = isWrite,
    });

    return RGTextureHandle{handle.index, res.version};
}

RGBufferHandle RenderGraph::AddBufferUsage(
    uint32_t passIndex,
    RGBufferHandle handle,
    rhi::ResourceState state,
    uint64_t offset,
    uint64_t size,
    bool isWrite) {
    assert(passIndex < passes_.size());
    if (!handle.IsValid() || handle.index >= buffers_.size()) {
        EmitDiagnostic(rhi::DiagnosticSeverity::Error, "Pass declared usage on invalid RGBufferHandle");
        return handle;
    }

    BufferResourceNode& res = buffers_[handle.index];
    if (isWrite) {
        ++res.version;
    }

    passes_[passIndex].bufferUsages.push_back(BufferUsage{
        .resourceIndex = handle.index,
        .state = state,
        .offset = offset,
        .size = size,
        .isWrite = isWrite,
    });

    return RGBufferHandle{handle.index, res.version};
}

RGTextureHandle RenderGraph::AddColorAttachment(
    uint32_t passIndex,
    RGTextureHandle handle,
    const RGColorAttachmentDesc& desc) {
    assert(passIndex < passes_.size());
    RGTextureHandle updated = AddTextureUsage(
        passIndex,
        handle,
        rhi::ResourceState::ColorAttachment,
        RGSubresourceRange::All(),
        true);
    if (handle.IsValid() && handle.index < textures_.size()) {
        passes_[passIndex].colorAttachments.push_back(ColorAttachmentBinding{
            .resourceIndex = handle.index,
            .desc = desc,
        });
    }
    return updated;
}

RGTextureHandle RenderGraph::AddDepthAttachment(
    uint32_t passIndex,
    RGTextureHandle handle,
    const RGDepthAttachmentDesc& desc) {
    assert(passIndex < passes_.size());
    const rhi::ResourceState state = desc.readOnly
                                         ? rhi::ResourceState::DepthStencilRead
                                         : rhi::ResourceState::DepthStencilWrite;
    RGTextureHandle updated = AddTextureUsage(
        passIndex,
        handle,
        state,
        RGSubresourceRange::All(),
        !desc.readOnly);
    if (handle.IsValid() && handle.index < textures_.size()) {
        passes_[passIndex].hasDepthAttachment = true;
        passes_[passIndex].depthAttachment = DepthAttachmentBinding{
            .resourceIndex = handle.index,
            .desc = desc,
        };
    }
    return updated;
}

void RenderGraph::SetPassRenderArea(uint32_t passIndex, uint32_t width, uint32_t height) {
    assert(passIndex < passes_.size());
    passes_[passIndex].explicitRenderWidth = width;
    passes_[passIndex].explicitRenderHeight = height;
}

void RenderGraph::SetPassSideEffect(uint32_t passIndex, bool enable) {
    assert(passIndex < passes_.size());
    if (enable) {
        passes_[passIndex].flags = passes_[passIndex].flags | PassFlags::SideEffect;
    } else {
        passes_[passIndex].flags = static_cast<PassFlags>(
            static_cast<uint32_t>(passes_[passIndex].flags) & ~static_cast<uint32_t>(PassFlags::SideEffect));
    }
}

void RenderGraph::AddPassFlags(uint32_t passIndex, PassFlags flags) {
    assert(passIndex < passes_.size());
    passes_[passIndex].flags = passes_[passIndex].flags | flags;
}

bool RenderGraph::Compile() {
    threadAffinity_.AssertOwnerThread("RenderGraph::Compile");
    compiled_ = false;
    executionOrder_.clear();
    compiledSummaries_.clear();
    epilogueBarriers_ = {};
    stats_ = {};

    const uint32_t passCount = static_cast<uint32_t>(passes_.size());
    stats_.totalPassCount = passCount;

    for (PassNode& pass : passes_) {
        pass.producers.clear();
        pass.consumers.clear();
        pass.culled = true;
        pass.executionOrder = std::numeric_limits<uint32_t>::max();
        pass.preBarriers = {};
        pass.autoRenderingScope =
            pass.queueType == rhi::QueueType::Graphics &&
            !HasFlag(pass.flags, PassFlags::RawGraphics) &&
            (!pass.colorAttachments.empty() || pass.hasDepthAttachment);
    }

    for (TextureResourceNode& tex : textures_) {
        tex.firstExecutionOrder = std::numeric_limits<uint32_t>::max();
        tex.lastExecutionOrder = 0u;
        tex.active = false;
        if (!tex.imported) {
            tex.physicalHandle = {};
        }
    }
    for (BufferResourceNode& buf : buffers_) {
        buf.firstExecutionOrder = std::numeric_limits<uint32_t>::max();
        buf.lastExecutionOrder = 0u;
        buf.active = false;
        if (!buf.imported) {
            buf.physicalHandle = {};
        }
    }

    // 1. Build dependency graph (RAW, WAR, WAW) using implicit declaration-order versioning.
    constexpr uint32_t kNoPass = std::numeric_limits<uint32_t>::max();
    std::vector<uint32_t> texLastWriter(textures_.size(), kNoPass);
    std::vector<std::vector<uint32_t>> texReaders(textures_.size());

    std::vector<uint32_t> bufLastWriter(buffers_.size(), kNoPass);
    std::vector<std::vector<uint32_t>> bufReaders(buffers_.size());

    auto linkPasses = [&](uint32_t producer, uint32_t consumer) {
        if (producer == consumer || producer == kNoPass || consumer == kNoPass) {
            return;
        }
        AddUniqueEdge(passes_[producer].consumers, consumer);
        AddUniqueEdge(passes_[consumer].producers, producer);
    };

    for (uint32_t p = 0u; p < passCount; ++p) {
        const PassNode& pass = passes_[p];
        for (const TextureUsage& usage : pass.textureUsages) {
            const uint32_t r = usage.resourceIndex;
            if (!usage.isWrite) {
                if (texLastWriter[r] != kNoPass && texLastWriter[r] != p) {
                    linkPasses(texLastWriter[r], p);
                }
                texReaders[r].push_back(p);
            } else {
                if (texLastWriter[r] != kNoPass && texLastWriter[r] != p) {
                    linkPasses(texLastWriter[r], p);
                }
                for (uint32_t reader : texReaders[r]) {
                    if (reader != p) {
                        linkPasses(reader, p);
                    }
                }
                texReaders[r].clear();
                texLastWriter[r] = p;
            }
        }

        for (const BufferUsage& usage : pass.bufferUsages) {
            const uint32_t r = usage.resourceIndex;
            if (!usage.isWrite) {
                if (bufLastWriter[r] != kNoPass && bufLastWriter[r] != p) {
                    linkPasses(bufLastWriter[r], p);
                }
                bufReaders[r].push_back(p);
            } else {
                if (bufLastWriter[r] != kNoPass && bufLastWriter[r] != p) {
                    linkPasses(bufLastWriter[r], p);
                }
                for (uint32_t reader : bufReaders[r]) {
                    if (reader != p) {
                        linkPasses(reader, p);
                    }
                }
                bufReaders[r].clear();
                bufLastWriter[r] = p;
            }
        }
    }

    // 2. Dead-pass culling: backward reachability from SideEffect passes and writers to Imported/Extracted resources.
    std::queue<uint32_t> aliveQueue;
    auto markAlive = [&](uint32_t passIndex) {
        if (passIndex < passCount && passes_[passIndex].culled) {
            passes_[passIndex].culled = false;
            aliveQueue.push(passIndex);
        }
    };

    for (uint32_t p = 0u; p < passCount; ++p) {
        const PassNode& pass = passes_[p];
        if (HasFlag(pass.flags, PassFlags::SideEffect)) {
            markAlive(p);
            continue;
        }
        bool writesExternal = false;
        for (const TextureUsage& usage : pass.textureUsages) {
            if (usage.isWrite) {
                const TextureResourceNode& res = textures_[usage.resourceIndex];
                if (res.imported || res.extracted) {
                    writesExternal = true;
                    break;
                }
            }
        }
        if (!writesExternal) {
            for (const BufferUsage& usage : pass.bufferUsages) {
                if (usage.isWrite) {
                    const BufferResourceNode& res = buffers_[usage.resourceIndex];
                    if (res.imported || res.extracted) {
                        writesExternal = true;
                        break;
                    }
                }
            }
        }
        if (writesExternal) {
            markAlive(p);
        }
    }

    while (!aliveQueue.empty()) {
        const uint32_t current = aliveQueue.front();
        aliveQueue.pop();
        for (uint32_t producer : passes_[current].producers) {
            markAlive(producer);
        }
    }

    // 3. Topological sort over non-culled passes (Kahn's algorithm with declaration-order tie-breaker).
    std::vector<uint32_t> inDegree(passCount, 0u);
    uint32_t aliveCount = 0u;
    for (uint32_t p = 0u; p < passCount; ++p) {
        if (passes_[p].culled) {
            continue;
        }
        ++aliveCount;
        for (uint32_t producer : passes_[p].producers) {
            if (!passes_[producer].culled) {
                ++inDegree[p];
            }
        }
    }

    std::priority_queue<uint32_t, std::vector<uint32_t>, std::greater<uint32_t>> ready;
    for (uint32_t p = 0u; p < passCount; ++p) {
        if (!passes_[p].culled && inDegree[p] == 0u) {
            ready.push(p);
        }
    }

    executionOrder_.reserve(aliveCount);
    while (!ready.empty()) {
        const uint32_t p = ready.top();
        ready.pop();
        passes_[p].executionOrder = static_cast<uint32_t>(executionOrder_.size());
        executionOrder_.push_back(p);

        for (uint32_t consumer : passes_[p].consumers) {
            if (passes_[consumer].culled) {
                continue;
            }
            if (--inDegree[consumer] == 0u) {
                ready.push(consumer);
            }
        }
    }

    if (executionOrder_.size() != aliveCount) {
        EmitDiagnostic(rhi::DiagnosticSeverity::Error, "Cycle detected during RenderGraph compilation");
        return false;
    }

    stats_.executedPassCount = aliveCount;
    stats_.culledPassCount = passCount - aliveCount;

    // 4. Compute active transient resource lifetimes and allocate/reuse pooled RHI handles.
    for (uint32_t order = 0u; order < executionOrder_.size(); ++order) {
        const PassNode& pass = passes_[executionOrder_[order]];
        for (const TextureUsage& usage : pass.textureUsages) {
            TextureResourceNode& tex = textures_[usage.resourceIndex];
            tex.active = true;
            tex.firstExecutionOrder = std::min(tex.firstExecutionOrder, order);
            tex.lastExecutionOrder = std::max(tex.lastExecutionOrder, order);
        }
        for (const BufferUsage& usage : pass.bufferUsages) {
            BufferResourceNode& buf = buffers_[usage.resourceIndex];
            buf.active = true;
            buf.firstExecutionOrder = std::min(buf.firstExecutionOrder, order);
            buf.lastExecutionOrder = std::max(buf.lastExecutionOrder, order);
        }
    }

    // Extracted resources remain live through the end of the frame so no later pass aliases them.
    for (TextureResourceNode& tex : textures_) {
        if (tex.extracted && tex.active) {
            tex.lastExecutionOrder = std::numeric_limits<uint32_t>::max();
        }
    }
    for (BufferResourceNode& buf : buffers_) {
        if (buf.extracted && buf.active) {
            buf.lastExecutionOrder = std::numeric_limits<uint32_t>::max();
        }
    }

    AllocateTransientResources();
    DeduceBarriers();

    compiledSummaries_.reserve(executionOrder_.size());
    for (uint32_t passIndex : executionOrder_) {
        const PassNode& pass = passes_[passIndex];
        compiledSummaries_.push_back(CompiledPassSummary{
            .name = pass.name,
            .passIndex = pass.index,
            .queueType = pass.queueType,
            .flags = pass.flags,
            .autoRenderingScope = pass.autoRenderingScope,
            .preBarriers = pass.preBarriers,
        });
    }

    compiled_ = true;
    return true;
}

void RenderGraph::AllocateTransientResources() {
    // Reset pool in-use flags for this compilation pass.
    for (auto& entry : texturePool_) {
        entry.inUse = false;
        entry.lastOrder = 0u;
    }
    for (auto& entry : bufferPool_) {
        entry.inUse = false;
        entry.lastOrder = 0u;
    }

    // Avoid handing out any physical handle that is currently imported into this frame.
    std::unordered_set<uint64_t> importedTextures;
    for (const TextureResourceNode& tex : textures_) {
        if (tex.imported && tex.physicalHandle.IsValid()) {
            importedTextures.insert(PackHandleKey(tex.physicalHandle.index, tex.physicalHandle.generation));
        }
    }
    std::unordered_set<uint64_t> importedBuffers;
    for (const BufferResourceNode& buf : buffers_) {
        if (buf.imported && buf.physicalHandle.IsValid()) {
            importedBuffers.insert(PackHandleKey(buf.physicalHandle.index, buf.physicalHandle.generation));
        }
    }

    // Sort active transient textures by firstExecutionOrder for greedy interval-graph pooling.
    std::vector<uint32_t> activeTransientTextures;
    for (uint32_t i = 0u; i < textures_.size(); ++i) {
        if (!textures_[i].imported && textures_[i].active) {
            activeTransientTextures.push_back(i);
        }
    }
    std::sort(activeTransientTextures.begin(), activeTransientTextures.end(), [&](uint32_t a, uint32_t b) {
        if (textures_[a].firstExecutionOrder != textures_[b].firstExecutionOrder) {
            return textures_[a].firstExecutionOrder < textures_[b].firstExecutionOrder;
        }
        return a < b;
    });

    for (uint32_t texIndex : activeTransientTextures) {
        TextureResourceNode& tex = textures_[texIndex];
        ++stats_.transientTexturesRequested;

        // Release pool entries whose lifetime ended strictly before this resource's first use.
        for (auto& entry : texturePool_) {
            if (entry.inUse && entry.lastOrder < tex.firstExecutionOrder) {
                entry.inUse = false;
            }
        }

        PooledTextureEntry* found = nullptr;
        for (auto& entry : texturePool_) {
            if (entry.inUse || !entry.handle.IsValid()) {
                continue;
            }
            if (importedTextures.count(PackHandleKey(entry.handle.index, entry.handle.generation)) > 0u) {
                continue;
            }
            if (TextureDescMatchesPool(entry.desc, tex.desc)) {
                found = &entry;
                break;
            }
        }

        if (found != nullptr) {
            found->inUse = true;
            found->lastOrder = tex.lastExecutionOrder;
            tex.physicalHandle = found->handle;
            ++stats_.transientTexturesReused;
        } else {
            rhi::TextureHandle created = device_.CreateTexture(tex.desc);
            texturePool_.push_back(PooledTextureEntry{
                .desc = tex.desc,
                .handle = created,
                .inUse = true,
                .lastOrder = tex.lastExecutionOrder,
            });
            tex.physicalHandle = created;
            ++stats_.transientTexturesAllocated;
        }
    }

    // Sort active transient buffers by firstExecutionOrder for greedy interval-graph pooling.
    std::vector<uint32_t> activeTransientBuffers;
    for (uint32_t i = 0u; i < buffers_.size(); ++i) {
        if (!buffers_[i].imported && buffers_[i].active) {
            activeTransientBuffers.push_back(i);
        }
    }
    std::sort(activeTransientBuffers.begin(), activeTransientBuffers.end(), [&](uint32_t a, uint32_t b) {
        if (buffers_[a].firstExecutionOrder != buffers_[b].firstExecutionOrder) {
            return buffers_[a].firstExecutionOrder < buffers_[b].firstExecutionOrder;
        }
        return a < b;
    });

    for (uint32_t bufIndex : activeTransientBuffers) {
        BufferResourceNode& buf = buffers_[bufIndex];
        ++stats_.transientBuffersRequested;

        for (auto& entry : bufferPool_) {
            if (entry.inUse && entry.lastOrder < buf.firstExecutionOrder) {
                entry.inUse = false;
            }
        }

        PooledBufferEntry* found = nullptr;
        for (auto& entry : bufferPool_) {
            if (entry.inUse || !entry.handle.IsValid()) {
                continue;
            }
            if (importedBuffers.count(PackHandleKey(entry.handle.index, entry.handle.generation)) > 0u) {
                continue;
            }
            if (BufferDescMatchesPool(entry.desc, buf.desc)) {
                found = &entry;
                break;
            }
        }

        if (found != nullptr) {
            found->inUse = true;
            found->lastOrder = buf.lastExecutionOrder;
            buf.physicalHandle = found->handle;
            ++stats_.transientBuffersReused;
        } else {
            rhi::BufferHandle created = device_.CreateBuffer(buf.desc);
            bufferPool_.push_back(PooledBufferEntry{
                .desc = buf.desc,
                .handle = created,
                .inUse = true,
                .lastOrder = buf.lastExecutionOrder,
            });
            buf.physicalHandle = created;
            ++stats_.transientBuffersAllocated;
        }
    }
}

void RenderGraph::DeduceBarriers() {
    // Track state by physical RHI handle so transient resources aliasing the same pooled handle
    // within one frame transition from the physical handle's true prior state (preventing SyncVal hazards).
    std::unordered_map<uint64_t, rhi::ResourceState> physicalTexStates;
    physicalTexStates.reserve(textures_.size());
    for (const TextureResourceNode& tex : textures_) {
        if (!tex.physicalHandle.IsValid()) {
            continue;
        }
        const uint64_t key = PackHandleKey(tex.physicalHandle.index, tex.physicalHandle.generation);
        if (tex.imported) {
            physicalTexStates[key] = tex.initialState;
        } else {
            physicalTexStates.try_emplace(key, rhi::ResourceState::Undefined);
        }
    }

    std::unordered_map<uint64_t, rhi::ResourceState> physicalBufStates;
    physicalBufStates.reserve(buffers_.size());
    for (const BufferResourceNode& buf : buffers_) {
        if (!buf.physicalHandle.IsValid()) {
            continue;
        }
        const uint64_t key = PackHandleKey(buf.physicalHandle.index, buf.physicalHandle.generation);
        if (buf.imported) {
            physicalBufStates[key] = buf.initialState;
        } else {
            physicalBufStates.try_emplace(key, rhi::ResourceState::Undefined);
        }
    }

    for (uint32_t passIndex : executionOrder_) {
        PassNode& pass = passes_[passIndex];

        for (const TextureUsage& usage : pass.textureUsages) {
            const TextureResourceNode& tex = textures_[usage.resourceIndex];
            if (!tex.physicalHandle.IsValid()) {
                continue;
            }
            const uint64_t key = PackHandleKey(tex.physicalHandle.index, tex.physicalHandle.generation);
            const rhi::ResourceState beforeState = physicalTexStates[key];
            const rhi::ResourceState afterState = usage.state;

            const bool needsBarrier =
                (beforeState != afterState) ||
                (beforeState == afterState && IsWriteState(beforeState));

            if (needsBarrier) {
                const uint32_t baseMip = std::min(usage.subresource.baseMipLevel, tex.desc.mipLevels - 1u);
                const uint32_t maxMips = tex.desc.mipLevels - baseMip;
                const uint32_t mipCount = usage.subresource.mipLevelCount == RGSubresourceRange::kRemaining
                                              ? maxMips
                                              : std::min(usage.subresource.mipLevelCount, maxMips);

                const uint32_t baseLayer = std::min(usage.subresource.baseArrayLayer, tex.desc.arrayLayers - 1u);
                const uint32_t maxLayers = tex.desc.arrayLayers - baseLayer;
                const uint32_t layerCount = usage.subresource.arrayLayerCount == RGSubresourceRange::kRemaining
                                                ? maxLayers
                                                : std::min(usage.subresource.arrayLayerCount, maxLayers);

                pass.preBarriers.textureBarriers.push_back(rhi::TextureBarrier{
                    .texture = tex.physicalHandle,
                    .beforeState = beforeState,
                    .afterState = afterState,
                    .baseMipLevel = baseMip,
                    .mipLevelCount = mipCount,
                    .baseArrayLayer = baseLayer,
                    .arrayLayerCount = layerCount,
                });
                ++stats_.textureBarrierCount;
            }
            physicalTexStates[key] = afterState;
        }

        for (const BufferUsage& usage : pass.bufferUsages) {
            const BufferResourceNode& buf = buffers_[usage.resourceIndex];
            if (!buf.physicalHandle.IsValid()) {
                continue;
            }
            const uint64_t key = PackHandleKey(buf.physicalHandle.index, buf.physicalHandle.generation);
            const rhi::ResourceState beforeState = physicalBufStates[key];
            const rhi::ResourceState afterState = usage.state;

            const bool needsBarrier =
                (beforeState != afterState) ||
                (beforeState == afterState && IsWriteState(beforeState));

            if (needsBarrier) {
                pass.preBarriers.bufferBarriers.push_back(rhi::BufferBarrier{
                    .buffer = buf.physicalHandle,
                    .beforeState = beforeState,
                    .afterState = afterState,
                    .offset = usage.offset,
                    .size = usage.size,
                });
                ++stats_.bufferBarrierCount;
            }
            physicalBufStates[key] = afterState;
        }

        if (!pass.preBarriers.textureBarriers.empty() || !pass.preBarriers.bufferBarriers.empty()) {
            ++stats_.barrierBatchCount;
        }
    }

    // Epilogue transitions for ImportedResource finalState contracts and Extracted resources.
    for (const TextureResourceNode& tex : textures_) {
        if (!(tex.imported || tex.extracted)) {
            continue;
        }
        if (tex.finalState == rhi::ResourceState::Undefined || !tex.physicalHandle.IsValid()) {
            continue;
        }
        const uint64_t key = PackHandleKey(tex.physicalHandle.index, tex.physicalHandle.generation);
        const rhi::ResourceState currentState = physicalTexStates[key];
        if (currentState != tex.finalState) {
            epilogueBarriers_.textureBarriers.push_back(rhi::TextureBarrier{
                .texture = tex.physicalHandle,
                .beforeState = currentState,
                .afterState = tex.finalState,
                .baseMipLevel = 0u,
                .mipLevelCount = tex.desc.mipLevels,
                .baseArrayLayer = 0u,
                .arrayLayerCount = tex.desc.arrayLayers,
            });
            physicalTexStates[key] = tex.finalState;
            ++stats_.textureBarrierCount;
        }
    }

    for (const BufferResourceNode& buf : buffers_) {
        if (!(buf.imported || buf.extracted)) {
            continue;
        }
        if (buf.finalState == rhi::ResourceState::Undefined || !buf.physicalHandle.IsValid()) {
            continue;
        }
        const uint64_t key = PackHandleKey(buf.physicalHandle.index, buf.physicalHandle.generation);
        const rhi::ResourceState currentState = physicalBufStates[key];
        if (currentState != buf.finalState) {
            epilogueBarriers_.bufferBarriers.push_back(rhi::BufferBarrier{
                .buffer = buf.physicalHandle,
                .beforeState = currentState,
                .afterState = buf.finalState,
                .offset = 0u,
                .size = std::numeric_limits<uint64_t>::max(),
            });
            physicalBufStates[key] = buf.finalState;
            ++stats_.bufferBarrierCount;
        }
    }

    if (!epilogueBarriers_.textureBarriers.empty() || !epilogueBarriers_.bufferBarriers.empty()) {
        ++stats_.barrierBatchCount;
    }
}

void RenderGraph::ExecuteSinglePass(
    const PassNode& pass,
    uint32_t workerIndex,
    rhi::RhiCommandList& cmd,
    GpuProfiler* profiler,
    bool useReservedProfilerScope,
    uint32_t reservedProfilerScope) const {
    RENDERER_PROFILE_ZONE(pass.name);
    cmd.BeginDebugLabel(pass.name);

    uint32_t profileScope = GpuProfiler::kInvalidScope;
    if (profiler != nullptr) {
        if (useReservedProfilerScope) {
            profileScope = reservedProfilerScope;
            if (profileScope != GpuProfiler::kInvalidScope) {
                profiler->WriteReservedPassBegin(cmd, profileScope);
            }
        } else {
            profileScope = profiler->BeginPass(cmd, pass.name);
        }
    }

    if (!pass.preBarriers.textureBarriers.empty() || !pass.preBarriers.bufferBarriers.empty()) {
        cmd.PipelineBarrier(pass.preBarriers);
    }

    const RenderGraphContext ctx(*this, workerIndex);

    if (pass.autoRenderingScope) {
        rhi::RenderingScopeDesc scope{};
        scope.renderAreaWidth = pass.explicitRenderWidth;
        scope.renderAreaHeight = pass.explicitRenderHeight;

        scope.colorAttachments.reserve(pass.colorAttachments.size());
        for (const ColorAttachmentBinding& binding : pass.colorAttachments) {
            const TextureResourceNode& tex = textures_[binding.resourceIndex];
            if (scope.renderAreaWidth == 0u || scope.renderAreaHeight == 0u) {
                scope.renderAreaWidth = tex.desc.width;
                scope.renderAreaHeight = tex.desc.height;
            }
            scope.colorAttachments.push_back(rhi::RenderingAttachmentInfo{
                .texture = tex.physicalHandle,
                .loadOp = binding.desc.loadOp,
                .storeOp = binding.desc.storeOp,
                .clearColor = binding.desc.clearColor,
            });
        }

        if (pass.hasDepthAttachment) {
            const TextureResourceNode& depthTex = textures_[pass.depthAttachment.resourceIndex];
            if (scope.renderAreaWidth == 0u || scope.renderAreaHeight == 0u) {
                scope.renderAreaWidth = depthTex.desc.width;
                scope.renderAreaHeight = depthTex.desc.height;
            }
            scope.hasDepthAttachment = true;
            scope.depthAttachment = rhi::RenderingAttachmentInfo{
                .texture = depthTex.physicalHandle,
                .loadOp = pass.depthAttachment.desc.loadOp,
                .storeOp = pass.depthAttachment.desc.storeOp,
                .clearDepthStencil = pass.depthAttachment.desc.clearDepthStencil,
            };
        }

        cmd.BeginRendering(scope);
        if (pass.executeThunk != nullptr) {
            pass.executeThunk(pass.executorObject, ctx, cmd);
        }
        cmd.EndRendering();
    } else {
        if (pass.executeThunk != nullptr) {
            pass.executeThunk(pass.executorObject, ctx, cmd);
        }
    }

    if (profiler != nullptr && profileScope != GpuProfiler::kInvalidScope) {
        if (useReservedProfilerScope) {
            profiler->WriteReservedPassEnd(cmd, profileScope);
        } else {
            profiler->EndPass(cmd, profileScope);
        }
    }

    cmd.EndDebugLabel();
}

void RenderGraph::Execute(rhi::RhiCommandList& cmd, GpuProfiler* profiler) {
    threadAffinity_.AssertOwnerThread("RenderGraph::Execute");
    if (!compiled_) {
        EmitDiagnostic(rhi::DiagnosticSeverity::Warn, "RenderGraph::Execute called before Compile()");
        return;
    }

    // Dispatch single-command-list execution through the active TaskScheduler (1 item).
    scheduler_->ParallelFor(1u, [&](uint32_t, uint32_t workerIndex) {
        for (uint32_t passIndex : executionOrder_) {
            ExecuteSinglePass(passes_[passIndex], workerIndex, cmd, profiler, false, GpuProfiler::kInvalidScope);
        }
        if (!epilogueBarriers_.textureBarriers.empty() || !epilogueBarriers_.bufferBarriers.empty()) {
            cmd.PipelineBarrier(epilogueBarriers_);
        }
    });
}

void RenderGraph::Execute(std::span<rhi::RhiCommandList*> workerCommandLists, GpuProfiler* profiler) {
    threadAffinity_.AssertOwnerThread("RenderGraph::Execute");
    if (!compiled_) {
        EmitDiagnostic(rhi::DiagnosticSeverity::Warn, "RenderGraph::Execute called before Compile()");
        return;
    }
    if (workerCommandLists.empty()) {
        EmitDiagnostic(rhi::DiagnosticSeverity::Warn, "RenderGraph::Execute called with empty command list span");
        return;
    }

    const uint32_t passCount = static_cast<uint32_t>(executionOrder_.size());
    const uint32_t cmdCount = static_cast<uint32_t>(workerCommandLists.size());
    const uint32_t workerCount = scheduler_->GetWorkerCount();

    // Fall back to sequential execution on workerCommandLists[0] whenever we cannot guarantee
    // exclusive per-pass command lists or when workerCount exceeds available command lists,
    // preserving compiled topological order and preventing concurrent writes to the same RhiCommandList.
    if (cmdCount == 1u || workerCount <= 1u || cmdCount < passCount || workerCount > cmdCount) {
        Execute(*workerCommandLists[0], profiler);
        return;
    }

    // Pre-assign deterministic GpuProfiler scope/query indices on the owner thread before parallel recording.
    std::vector<uint32_t> reservedScopes;
    if (profiler != nullptr && profiler->IsActive()) {
        reservedScopes.resize(passCount, GpuProfiler::kInvalidScope);
        for (uint32_t i = 0u; i < passCount; ++i) {
            reservedScopes[i] = profiler->ReservePassScope(passes_[executionOrder_[i]].name);
        }
    }

    // Record passes onto exclusive per-pass primary command lists via TaskScheduler.
    scheduler_->ParallelFor(passCount, [&](uint32_t itemIndex, uint32_t workerIndex) {
        rhi::RhiCommandList* targetCmd = workerCommandLists[itemIndex];
        assert(targetCmd != nullptr);
        const uint32_t scopeIdx = reservedScopes.empty() ? GpuProfiler::kInvalidScope : reservedScopes[itemIndex];
        ExecuteSinglePass(
            passes_[executionOrder_[itemIndex]],
            workerIndex,
            *targetCmd,
            profiler,
            true,
            scopeIdx);
    });

    if (!epilogueBarriers_.textureBarriers.empty() || !epilogueBarriers_.bufferBarriers.empty()) {
        rhi::RhiCommandList* lastCmd = (passCount > 0u) ? workerCommandLists[passCount - 1u] : workerCommandLists[0];
        assert(lastCmd != nullptr);
        lastCmd->PipelineBarrier(epilogueBarriers_);
    }
}

rhi::TextureHandle RenderGraph::ResolveTexture(RGTextureHandle handle) const {
    if (!handle.IsValid() || handle.index >= textures_.size()) {
        return {};
    }
    return textures_[handle.index].physicalHandle;
}

rhi::BufferHandle RenderGraph::ResolveBuffer(RGBufferHandle handle) const {
    if (!handle.IsValid() || handle.index >= buffers_.size()) {
        return {};
    }
    return buffers_[handle.index].physicalHandle;
}

const rhi::TextureDesc& RenderGraph::GetTextureDesc(RGTextureHandle handle) const {
    assert(handle.IsValid() && handle.index < textures_.size());
    return textures_[handle.index].desc;
}

const rhi::BufferDesc& RenderGraph::GetBufferDesc(RGBufferHandle handle) const {
    assert(handle.IsValid() && handle.index < buffers_.size());
    return buffers_[handle.index].desc;
}

std::string RenderGraph::DumpText() const {
    std::ostringstream oss;
    oss << "=== RenderGraph Dump ===\n";
    oss << "Passes: total=" << stats_.totalPassCount
        << ", executed=" << stats_.executedPassCount
        << ", culled=" << stats_.culledPassCount << "\n";
    oss << "Transient Textures: requested=" << stats_.transientTexturesRequested
        << ", allocated=" << stats_.transientTexturesAllocated
        << ", reused=" << stats_.transientTexturesReused << "\n";
    oss << "Transient Buffers: requested=" << stats_.transientBuffersRequested
        << ", allocated=" << stats_.transientBuffersAllocated
        << ", reused=" << stats_.transientBuffersReused << "\n";
    oss << "Barriers: batches=" << stats_.barrierBatchCount
        << ", textures=" << stats_.textureBarrierCount
        << ", buffers=" << stats_.bufferBarrierCount << "\n";

    auto findTextureName = [&](rhi::TextureHandle h) -> std::string_view {
        for (const TextureResourceNode& t : textures_) {
            if (t.physicalHandle == h) {
                return t.name;
            }
        }
        return "Texture";
    };

    auto findBufferName = [&](rhi::BufferHandle h) -> std::string_view {
        for (const BufferResourceNode& b : buffers_) {
            if (b.physicalHandle == h) {
                return b.name;
            }
        }
        return "Buffer";
    };

    oss << "\n-- Executed Passes --\n";
    for (uint32_t order = 0u; order < executionOrder_.size(); ++order) {
        const PassNode& pass = passes_[executionOrder_[order]];
        oss << "[" << order << "] " << pass.name
            << " (Queue=" << QueueTypeToString(pass.queueType);
        if (HasFlag(pass.flags, PassFlags::SideEffect)) {
            oss << ", SideEffect";
        }
        if (HasFlag(pass.flags, PassFlags::RawGraphics)) {
            oss << ", RawGraphics";
        }
        if (pass.autoRenderingScope) {
            oss << ", AutoRendering";
        }
        oss << ")\n";

        for (const rhi::TextureBarrier& tb : pass.preBarriers.textureBarriers) {
            oss << "    Barrier[Tex] " << findTextureName(tb.texture) << ": "
                << ResourceStateToString(tb.beforeState) << " -> "
                << ResourceStateToString(tb.afterState) << "\n";
        }
        for (const rhi::BufferBarrier& bb : pass.preBarriers.bufferBarriers) {
            oss << "    Barrier[Buf] " << findBufferName(bb.buffer) << ": "
                << ResourceStateToString(bb.beforeState) << " -> "
                << ResourceStateToString(bb.afterState) << "\n";
        }
    }

    if (stats_.culledPassCount > 0u) {
        oss << "\n-- Culled Passes --\n";
        for (const PassNode& pass : passes_) {
            if (pass.culled) {
                oss << "[CULLED] " << pass.name
                    << " (Queue=" << QueueTypeToString(pass.queueType) << ")\n";
            }
        }
    }

    if (!epilogueBarriers_.textureBarriers.empty() || !epilogueBarriers_.bufferBarriers.empty()) {
        oss << "\n-- Epilogue Barriers --\n";
        for (const rhi::TextureBarrier& tb : epilogueBarriers_.textureBarriers) {
            oss << "    Barrier[Tex] " << findTextureName(tb.texture) << ": "
                << ResourceStateToString(tb.beforeState) << " -> "
                << ResourceStateToString(tb.afterState) << "\n";
        }
        for (const rhi::BufferBarrier& bb : epilogueBarriers_.bufferBarriers) {
            oss << "    Barrier[Buf] " << findBufferName(bb.buffer) << ": "
                << ResourceStateToString(bb.beforeState) << " -> "
                << ResourceStateToString(bb.afterState) << "\n";
        }
    }

    return oss.str();
}

std::string RenderGraph::DumpDot() const {
    std::ostringstream oss;
    oss << "digraph RenderGraph {\n";
    oss << "  rankdir=LR;\n";
    oss << "  node [shape=box];\n";

    for (const PassNode& pass : passes_) {
        oss << "  pass_" << pass.index << " [label=\""
            << EscapeDotLabel(pass.name) << "\\n(" << QueueTypeToString(pass.queueType);
        if (pass.autoRenderingScope) {
            oss << ", AutoRender";
        }
        if (pass.culled) {
            oss << ", CULLED";
        }
        oss << ")\"";
        if (pass.culled) {
            oss << ", style=dashed, color=gray";
        }
        oss << "];\n";
    }

    for (const PassNode& pass : passes_) {
        for (uint32_t consumer : pass.consumers) {
            oss << "  pass_" << pass.index << " -> pass_" << consumer;
            if (pass.culled || passes_[consumer].culled) {
                oss << " [style=dashed, color=gray]";
            }
            oss << ";\n";
        }
    }

    if (!epilogueBarriers_.textureBarriers.empty() || !epilogueBarriers_.bufferBarriers.empty()) {
        oss << "  epilogue [shape=ellipse, label=\"Epilogue Barriers\\n(tex="
            << epilogueBarriers_.textureBarriers.size()
            << ", buf=" << epilogueBarriers_.bufferBarriers.size() << ")\"];\n";
        if (!executionOrder_.empty()) {
            oss << "  pass_" << executionOrder_.back() << " -> epilogue;\n";
        }
    }

    oss << "}\n";
    return oss.str();
}

std::string RenderGraph::FormatActivePassList() const {
    std::string out;
    for (size_t i = 0; i < executionOrder_.size(); ++i) {
        if (i > 0u) {
            out += ", ";
        }
        out += passes_[executionOrder_[i]].name;
    }
    return out;
}

void RenderGraph::EmitDiagnostic(rhi::DiagnosticSeverity severity, std::string_view message) const {
    if (diagnostics_ != nullptr) {
        diagnostics_->Emit(rhi::DiagnosticSubsystem::RenderGraph, severity, message);
    }
}

} // namespace renderer
