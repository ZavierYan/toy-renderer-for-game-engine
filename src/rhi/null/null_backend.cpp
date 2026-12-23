#include <renderer/rhi/null_backend.hpp>

#include <algorithm>
#include <string>
#include <utility>

#if defined(__has_include)
#if __has_include(<GLFW/glfw3.h>)
#error "renderer_rhi must not depend on GLFW or any windowing library"
#endif
#if __has_include(<slang.h>)
#error "renderer_rhi must not depend on Slang"
#endif
#endif

namespace renderer::rhi {

namespace {

class NullCommandList final : public RhiCommandList {
public:
    void Begin() override {
        commands_.clear();
        stats_.Reset();
    }

    void End() override {}

    void BeginRendering(const RenderingScopeDesc& desc) override {
        ++stats_.renderPassScopes;
        NullRecordedCommand cmd{};
        cmd.type = NullCommandType::BeginRendering;
        cmd.colorAttachmentCount = desc.colorAttachments.size();
        cmd.hasDepthAttachment = desc.hasDepthAttachment;
        commands_.push_back(std::move(cmd));
    }

    void EndRendering() override {
        NullRecordedCommand cmd{};
        cmd.type = NullCommandType::EndRendering;
        commands_.push_back(std::move(cmd));
    }

    void SetViewport(const Viewport&) override {
        NullRecordedCommand cmd{};
        cmd.type = NullCommandType::SetViewport;
        commands_.push_back(std::move(cmd));
    }

    void SetScissor(const ScissorRect&) override {
        NullRecordedCommand cmd{};
        cmd.type = NullCommandType::SetScissor;
        commands_.push_back(std::move(cmd));
    }

    void BindPipeline(PipelineHandle pipeline) override {
        ++stats_.pipelineBinds;
        NullRecordedCommand cmd{};
        cmd.type = NullCommandType::BindPipeline;
        cmd.pipeline = pipeline;
        commands_.push_back(std::move(cmd));
    }

    void BindDescriptorSet(
        PipelineLayoutHandle layout,
        uint32_t setIndex,
        DescriptorSetHandle set,
        std::span<const uint32_t>) override {
        ++stats_.descriptorSetBinds;
        NullRecordedCommand cmd{};
        cmd.type = NullCommandType::BindDescriptorSet;
        cmd.pipelineLayout = layout;
        cmd.setIndex = setIndex;
        cmd.descriptorSet = set;
        commands_.push_back(std::move(cmd));
    }

    void BindVertexBuffer(uint32_t slot, BufferHandle buffer, uint64_t) override {
        NullRecordedCommand cmd{};
        cmd.type = NullCommandType::BindVertexBuffer;
        cmd.slot = slot;
        cmd.buffer = buffer;
        commands_.push_back(std::move(cmd));
    }

    void BindIndexBuffer(BufferHandle buffer, IndexType, uint64_t) override {
        NullRecordedCommand cmd{};
        cmd.type = NullCommandType::BindIndexBuffer;
        cmd.buffer = buffer;
        commands_.push_back(std::move(cmd));
    }

    void PushConstants(PipelineLayoutHandle, uint32_t, uint32_t size, const void*) override {
        NullRecordedCommand cmd{};
        cmd.type = NullCommandType::PushConstants;
        cmd.pushConstantSize = size;
        commands_.push_back(std::move(cmd));
    }

    void Draw(uint32_t vertexCount, uint32_t instanceCount, uint32_t, uint32_t) override {
        ++stats_.drawCalls;
        stats_.verticesSubmitted += static_cast<uint64_t>(vertexCount) * instanceCount;
        stats_.trianglesSubmitted += (static_cast<uint64_t>(vertexCount) / 3u) * instanceCount;
        NullRecordedCommand cmd{};
        cmd.type = NullCommandType::Draw;
        cmd.vertexCount = vertexCount;
        cmd.instanceCount = instanceCount;
        commands_.push_back(std::move(cmd));
    }

    void DrawIndexed(uint32_t indexCount, uint32_t instanceCount, uint32_t, int32_t, uint32_t) override {
        ++stats_.drawCalls;
        stats_.verticesSubmitted += static_cast<uint64_t>(indexCount) * instanceCount;
        stats_.trianglesSubmitted += (static_cast<uint64_t>(indexCount) / 3u) * instanceCount;
        NullRecordedCommand cmd{};
        cmd.type = NullCommandType::DrawIndexed;
        cmd.indexCount = indexCount;
        cmd.instanceCount = instanceCount;
        commands_.push_back(std::move(cmd));
    }

    void DrawIndexedIndirect(BufferHandle argBuffer, uint64_t offset, uint32_t drawCount, uint32_t stride) override {
        stats_.drawCalls += drawCount;
        NullRecordedCommand cmd{};
        cmd.type = NullCommandType::DrawIndexedIndirect;
        cmd.buffer = argBuffer;
        cmd.indirectOffset = offset;
        cmd.drawCount = drawCount;
        cmd.stride = stride;
        commands_.push_back(std::move(cmd));
    }

    void DrawIndexedIndirectCount(
        BufferHandle argBuffer,
        uint64_t argOffset,
        BufferHandle countBuffer,
        uint64_t countOffset,
        uint32_t maxDrawCount,
        uint32_t stride) override {
        ++stats_.drawCalls;
        NullRecordedCommand cmd{};
        cmd.type = NullCommandType::DrawIndexedIndirectCount;
        cmd.buffer = argBuffer;
        cmd.indirectOffset = argOffset;
        cmd.countBuffer = countBuffer;
        cmd.indirectCountOffset = countOffset;
        cmd.drawCount = maxDrawCount;
        cmd.stride = stride;
        commands_.push_back(std::move(cmd));
    }

    void Dispatch(uint32_t groupCountX, uint32_t groupCountY, uint32_t groupCountZ) override {
        ++stats_.dispatchCalls;
        NullRecordedCommand cmd{};
        cmd.type = NullCommandType::Dispatch;
        cmd.groupCountX = groupCountX;
        cmd.groupCountY = groupCountY;
        cmd.groupCountZ = groupCountZ;
        commands_.push_back(std::move(cmd));
    }

    void DispatchIndirect(BufferHandle argBuffer, uint64_t offset) override {
        ++stats_.dispatchCalls;
        NullRecordedCommand cmd{};
        cmd.type = NullCommandType::DispatchIndirect;
        cmd.buffer = argBuffer;
        cmd.indirectOffset = offset;
        commands_.push_back(std::move(cmd));
    }

    void CopyBuffer(BufferHandle src, BufferHandle dst, const BufferCopyRegion& region) override {
        NullRecordedCommand cmd{};
        cmd.type = NullCommandType::CopyBuffer;
        cmd.srcBuffer = src;
        cmd.dstBuffer = dst;
        cmd.copySize = region.size;
        commands_.push_back(std::move(cmd));
    }

    void CopyBufferToTexture(
        BufferHandle src,
        TextureHandle dst,
        const BufferToTextureCopyRegion& region) override {
        NullRecordedCommand cmd{};
        cmd.type = NullCommandType::CopyBufferToTexture;
        cmd.srcBuffer = src;
        cmd.dstTexture = dst;
        cmd.mipLevel = region.mipLevel;
        cmd.extentWidth = region.extentWidth;
        cmd.extentHeight = region.extentHeight;
        cmd.extentDepth = region.extentDepth;
        commands_.push_back(std::move(cmd));
    }

    void PipelineBarrier(const BarrierBatch& barriers) override {
        stats_.barriers += static_cast<uint32_t>(barriers.bufferBarriers.size() + barriers.textureBarriers.size());
        NullRecordedCommand cmd{};
        cmd.type = NullCommandType::PipelineBarrier;
        cmd.bufferBarrierCount = barriers.bufferBarriers.size();
        cmd.textureBarrierCount = barriers.textureBarriers.size();
        commands_.push_back(std::move(cmd));
    }

    void ResetQueryPool(QueryPoolHandle queryPool, uint32_t firstQuery, uint32_t queryCount) override {
        NullRecordedCommand cmd{};
        cmd.type = NullCommandType::ResetQueryPool;
        cmd.queryPool = queryPool;
        cmd.firstQuery = firstQuery;
        cmd.queryCount = queryCount;
        commands_.push_back(std::move(cmd));
    }

    void WriteTimestamp(QueryPoolHandle queryPool, uint32_t queryIndex) override {
        NullRecordedCommand cmd{};
        cmd.type = NullCommandType::WriteTimestamp;
        cmd.queryPool = queryPool;
        cmd.queryIndex = queryIndex;
        commands_.push_back(std::move(cmd));
    }

    void BeginDebugLabel(std::string_view name, const float[4]) override {
        NullRecordedCommand cmd{};
        cmd.type = NullCommandType::BeginDebugLabel;
        cmd.label = std::string(name);
        commands_.push_back(std::move(cmd));
    }

    void EndDebugLabel() override {
        NullRecordedCommand cmd{};
        cmd.type = NullCommandType::EndDebugLabel;
        commands_.push_back(std::move(cmd));
    }

    void InsertDebugMarker(std::string_view name, const float[4]) override {
        NullRecordedCommand cmd{};
        cmd.type = NullCommandType::InsertDebugMarker;
        cmd.label = std::string(name);
        commands_.push_back(std::move(cmd));
    }

    [[nodiscard]] const CommandListStats& GetStats() const noexcept override { return stats_; }

    [[nodiscard]] const std::vector<NullRecordedCommand>& GetCommands() const noexcept { return commands_; }
    void ResetCommands() noexcept {
        commands_.clear();
        stats_.Reset();
    }

private:
    std::vector<NullRecordedCommand> commands_;
    CommandListStats stats_{};
};

class NullCommandPool final : public RhiCommandPool {
public:
    explicit NullCommandPool(QueueType queueType) : queueType_(queueType) {}

    [[nodiscard]] QueueType GetQueueType() const noexcept override { return queueType_; }

    [[nodiscard]] RhiCommandList* AllocateCommandList() override {
        if (nextFreeIndex_ < commandLists_.size()) {
            NullCommandList* cmd = commandLists_[nextFreeIndex_++].get();
            cmd->ResetCommands();
            return cmd;
        }
        auto cmd = std::make_unique<NullCommandList>();
        NullCommandList* raw = cmd.get();
        commandLists_.push_back(std::move(cmd));
        ++nextFreeIndex_;
        return raw;
    }

    void Reset() override {
        for (auto& cmd : commandLists_) {
            cmd->ResetCommands();
        }
        nextFreeIndex_ = 0;
    }

private:
    QueueType queueType_ = QueueType::Graphics;
    std::vector<std::unique_ptr<NullCommandList>> commandLists_;
    size_t nextFreeIndex_ = 0;
};

class NullDescriptorPool final : public RhiDescriptorPool {
public:
    NullDescriptorPool(NullRhiDevice& device, const DescriptorPoolDesc& desc)
        : device_(device)
        , maxSets_(desc.maxSets)
        , debugName_(desc.debugName) {}

    [[nodiscard]] DescriptorSetHandle AllocateDescriptorSet(
        DescriptorSetLayoutHandle layout,
        uint32_t variableDescriptorCount) override {
        if (!device_.IsDescriptorSetLayoutAlive(layout)) {
            device_.ReportDiagnostic(
                DiagnosticSubsystem::Resource,
                DiagnosticSeverity::Warn,
                "NullDescriptorPool::AllocateDescriptorSet called with invalid or stale DescriptorSetLayoutHandle");
            return DescriptorSetHandle{};
        }
        if (sets_.LiveCount() >= maxSets_) {
            device_.ReportDiagnostic(
                DiagnosticSubsystem::Resource,
                DiagnosticSeverity::Warn,
                "NullDescriptorPool::AllocateDescriptorSet exhausted maxSets (" + std::to_string(maxSets_) + ")");
            return DescriptorSetHandle{};
        }
        return sets_.Allocate(DescriptorSetEntry{layout, variableDescriptorCount, {}});
    }

    void UpdateDescriptorSet(
        DescriptorSetHandle set,
        std::span<const DescriptorWrite> writes) override {
        DescriptorSetEntry* entry = sets_.Get(set);
        if (entry == nullptr) {
            device_.ReportDiagnostic(
                DiagnosticSubsystem::Resource,
                DiagnosticSeverity::Warn,
                "NullDescriptorPool::UpdateDescriptorSet called with invalid or stale DescriptorSetHandle");
            return;
        }
        entry->writes.assign(writes.begin(), writes.end());
    }

    void Reset() override {
        std::vector<DescriptorSetHandle> liveHandles;
        liveHandles.reserve(sets_.LiveCount());
        sets_.ForEachLive([&](DescriptorSetHandle handle, DescriptorSetEntry&) {
            liveHandles.push_back(handle);
        });
        for (DescriptorSetHandle handle : liveHandles) {
            sets_.Release(handle);
        }
    }

private:
    struct DescriptorSetEntry {
        DescriptorSetLayoutHandle layout{};
        uint32_t variableDescriptorCount = 0;
        std::vector<DescriptorWrite> writes;
    };

    NullRhiDevice& device_;
    uint32_t maxSets_ = 64;
    std::string debugName_;
    HandlePool<DescriptorSetHandle, DescriptorSetEntry> sets_;
};

class NullSwapchain final : public RhiSwapchain {
public:
    NullSwapchain(NullRhiDevice& device, const SwapchainDesc& desc)
        : device_(device)
        , width_(desc.width)
        , height_(desc.height)
        , format_(desc.format)
        , imageCount_(std::max(1u, desc.imageCount)) {
        RecreateImages();
    }

    ~NullSwapchain() override {
        DestroyImages();
    }

    [[nodiscard]] uint32_t GetWidth() const noexcept override { return width_; }
    [[nodiscard]] uint32_t GetHeight() const noexcept override { return height_; }
    [[nodiscard]] Format GetFormat() const noexcept override { return format_; }
    [[nodiscard]] uint32_t GetImageCount() const noexcept override { return imageCount_; }

    bool Resize(uint32_t width, uint32_t height) override {
        width_ = width;
        height_ = height;
        nextImageIndex_ = 0;
        DestroyImages();
        RecreateImages();
        return true;
    }

    bool AcquireNextImage(uint32_t /*frameSlot*/, uint32_t& outImageIndex, TextureHandle& outTexture) override {
        if (width_ == 0u || height_ == 0u || images_.empty()) {
            outImageIndex = 0u;
            outTexture = TextureHandle{};
            return false;
        }
        outImageIndex = nextImageIndex_;
        outTexture = images_[nextImageIndex_];
        nextImageIndex_ = (nextImageIndex_ + 1u) % static_cast<uint32_t>(images_.size());
        return true;
    }

    bool Present(uint32_t imageIndex) override {
        return imageIndex < images_.size();
    }

private:
    void RecreateImages() {
        if (width_ == 0u || height_ == 0u) {
            return;
        }
        images_.reserve(imageCount_);
        for (uint32_t i = 0; i < imageCount_; ++i) {
            TextureDesc texDesc{};
            texDesc.width = width_;
            texDesc.height = height_;
            texDesc.format = format_;
            texDesc.usage = TextureUsageFlags::ColorAttachment | TextureUsageFlags::TransferDst;
            texDesc.memoryUsage = MemoryUsage::GpuOnly;
            texDesc.debugName = "NullSwapchainImage";
            images_.push_back(device_.CreateTexture(texDesc));
        }
    }

    void DestroyImages() {
        for (TextureHandle handle : images_) {
            device_.DestroyTexture(handle);
        }
        images_.clear();
    }

    NullRhiDevice& device_;
    uint32_t width_ = 0;
    uint32_t height_ = 0;
    Format format_ = Format::B8G8R8A8_SRGB;
    uint32_t imageCount_ = 3;
    uint32_t nextImageIndex_ = 0;
    std::vector<TextureHandle> images_;
};

} // namespace

NullRhiDevice::NullRhiDevice(const DeviceDesc& desc) : diagnostics_(desc.diagnostics) {}

NullRhiDevice::~NullRhiDevice() {
    const uint32_t liveCount = GetLiveResourceCount();
    if (liveCount > 0u) {
        EmitDiagnostic(
            DiagnosticSubsystem::Resource,
            DiagnosticSeverity::Error,
            "NullRhiDevice destroyed with " + std::to_string(liveCount) + " unreleased resource handle(s) (leak detected)");
    }
}

void NullRhiDevice::EmitDiagnostic(
    DiagnosticSubsystem subsystem,
    DiagnosticSeverity severity,
    std::string_view message) const {
    if (diagnostics_ != nullptr) {
        diagnostics_->Emit(subsystem, severity, message);
    } else {
        DefaultStderrDiagnosticCallback(DiagnosticMessage{subsystem, severity, message});
    }
}

template <typename HandleT, typename EntryT>
void NullRhiDevice::DestroyResource(
    HandlePool<HandleT, EntryT>& pool,
    HandleT handle,
    std::string_view handleTypeName) {
    bool released = false;
    {
        std::lock_guard<std::mutex> lock(resourceMutex_);
        released = pool.Release(handle);
    }
    if (!released) {
        EmitDiagnostic(
            DiagnosticSubsystem::Resource,
            DiagnosticSeverity::Warn,
            "Attempted to destroy invalid or stale " + std::string(handleTypeName));
    }
}

BufferHandle NullRhiDevice::CreateBuffer(const BufferDesc& desc) {
    std::lock_guard<std::mutex> lock(resourceMutex_);
    std::vector<uint8_t> cpuStorage;
    if (desc.memoryUsage != MemoryUsage::GpuOnly && desc.size > 0u) {
        cpuStorage.resize(static_cast<size_t>(desc.size), 0u);
    }
    return buffers_.Allocate(BufferEntry{
        desc.size,
        desc.usage,
        desc.memoryUsage,
        std::move(cpuStorage),
        false,
        std::string(desc.debugName),
    });
}

void NullRhiDevice::DestroyBuffer(BufferHandle handle) {
    DestroyResource(buffers_, handle, "BufferHandle");
}

void* NullRhiDevice::MapBuffer(BufferHandle handle) {
    enum class MapFailure : uint8_t { None, InvalidHandle, GpuOnly, ZeroSize };
    MapFailure failure = MapFailure::None;
    void* ptr = nullptr;
    {
        std::lock_guard<std::mutex> lock(resourceMutex_);
        BufferEntry* entry = buffers_.Get(handle);
        if (entry == nullptr) {
            failure = MapFailure::InvalidHandle;
        } else if (entry->memoryUsage == MemoryUsage::GpuOnly) {
            failure = MapFailure::GpuOnly;
        } else if (entry->cpuStorage.empty()) {
            failure = MapFailure::ZeroSize;
        } else {
            entry->mapped = true;
            ptr = entry->cpuStorage.data();
        }
    }
    if (failure == MapFailure::InvalidHandle) {
        EmitDiagnostic(
            DiagnosticSubsystem::Resource,
            DiagnosticSeverity::Warn,
            "NullRhiDevice::MapBuffer called with invalid or stale BufferHandle");
    } else if (failure == MapFailure::GpuOnly) {
        EmitDiagnostic(
            DiagnosticSubsystem::Resource,
            DiagnosticSeverity::Warn,
            "NullRhiDevice::MapBuffer called on GpuOnly buffer");
    }
    return ptr;
}

void NullRhiDevice::UnmapBuffer(BufferHandle handle) {
    bool valid = false;
    {
        std::lock_guard<std::mutex> lock(resourceMutex_);
        BufferEntry* entry = buffers_.Get(handle);
        if (entry != nullptr) {
            entry->mapped = false;
            valid = true;
        }
    }
    if (!valid) {
        EmitDiagnostic(
            DiagnosticSubsystem::Resource,
            DiagnosticSeverity::Warn,
            "NullRhiDevice::UnmapBuffer called with invalid or stale BufferHandle");
    }
}

TextureHandle NullRhiDevice::CreateTexture(const TextureDesc& desc) {
    std::lock_guard<std::mutex> lock(resourceMutex_);
    return textures_.Allocate(TextureEntry{
        desc.width,
        desc.height,
        desc.format,
        desc.usage,
        desc.memoryUsage,
        std::string(desc.debugName),
    });
}

void NullRhiDevice::DestroyTexture(TextureHandle handle) {
    DestroyResource(textures_, handle, "TextureHandle");
}

SamplerHandle NullRhiDevice::CreateSampler(const SamplerDesc& desc) {
    std::lock_guard<std::mutex> lock(resourceMutex_);
    return samplers_.Allocate(NamedEntry{std::string(desc.debugName)});
}

void NullRhiDevice::DestroySampler(SamplerHandle handle) {
    DestroyResource(samplers_, handle, "SamplerHandle");
}

ShaderModuleHandle NullRhiDevice::CreateShaderModule(const ShaderModuleDesc& desc) {
    std::lock_guard<std::mutex> lock(resourceMutex_);
    return shaderModules_.Allocate(NamedEntry{std::string(desc.debugName)});
}

void NullRhiDevice::DestroyShaderModule(ShaderModuleHandle handle) {
    DestroyResource(shaderModules_, handle, "ShaderModuleHandle");
}

DescriptorSetLayoutHandle NullRhiDevice::CreateDescriptorSetLayout(const DescriptorSetLayoutDesc& desc) {
    std::lock_guard<std::mutex> lock(resourceMutex_);
    return descriptorSetLayouts_.Allocate(NamedEntry{std::string(desc.debugName)});
}

void NullRhiDevice::DestroyDescriptorSetLayout(DescriptorSetLayoutHandle handle) {
    DestroyResource(descriptorSetLayouts_, handle, "DescriptorSetLayoutHandle");
}

bool NullRhiDevice::IsDescriptorSetLayoutAlive(DescriptorSetLayoutHandle handle) const noexcept {
    std::lock_guard<std::mutex> lock(resourceMutex_);
    return descriptorSetLayouts_.IsAlive(handle);
}

void NullRhiDevice::ReportDiagnostic(
    DiagnosticSubsystem subsystem,
    DiagnosticSeverity severity,
    std::string_view message) const {
    EmitDiagnostic(subsystem, severity, message);
}

PipelineLayoutHandle NullRhiDevice::CreatePipelineLayout(const PipelineLayoutDesc& desc) {
    std::lock_guard<std::mutex> lock(resourceMutex_);
    return pipelineLayouts_.Allocate(NamedEntry{std::string(desc.debugName)});
}

void NullRhiDevice::DestroyPipelineLayout(PipelineLayoutHandle handle) {
    DestroyResource(pipelineLayouts_, handle, "PipelineLayoutHandle");
}

PipelineHandle NullRhiDevice::CreatePipeline(const PipelineDesc& desc) {
    std::lock_guard<std::mutex> lock(resourceMutex_);
    return pipelines_.Allocate(NamedEntry{std::string(desc.debugName)});
}

void NullRhiDevice::DestroyPipeline(PipelineHandle handle) {
    DestroyResource(pipelines_, handle, "PipelineHandle");
}

QueryPoolHandle NullRhiDevice::CreateQueryPool(const QueryPoolDesc& desc) {
    std::lock_guard<std::mutex> lock(resourceMutex_);
    return queryPools_.Allocate(QueryPoolEntry{
        desc.type,
        std::vector<uint64_t>(desc.queryCount, 0u),
        std::string(desc.debugName),
    });
}

void NullRhiDevice::DestroyQueryPool(QueryPoolHandle handle) {
    DestroyResource(queryPools_, handle, "QueryPoolHandle");
}

TimelineSemaphoreHandle NullRhiDevice::CreateTimelineSemaphore(uint64_t initialValue, std::string_view debugName) {
    std::lock_guard<std::mutex> lock(resourceMutex_);
    return timelines_.Allocate(TimelineEntry{initialValue, std::string(debugName)});
}

void NullRhiDevice::DestroyTimelineSemaphore(TimelineSemaphoreHandle handle) {
    DestroyResource(timelines_, handle, "TimelineSemaphoreHandle");
}

uint64_t NullRhiDevice::GetTimelineValue(TimelineSemaphoreHandle handle) const {
    std::lock_guard<std::mutex> lock(resourceMutex_);
    const TimelineEntry* entry = timelines_.Get(handle);
    return entry != nullptr ? entry->value : 0u;
}

void NullRhiDevice::SignalTimeline(TimelineSemaphoreHandle handle, uint64_t value) {
    std::lock_guard<std::mutex> lock(resourceMutex_);
    TimelineEntry* entry = timelines_.Get(handle);
    if (entry != nullptr && value > entry->value) {
        entry->value = value;
    }
}

void NullRhiDevice::WaitTimeline(TimelineSemaphoreHandle handle, uint64_t value) {
    bool unsignaled = false;
    uint64_t currentValue = 0u;
    {
        std::lock_guard<std::mutex> lock(resourceMutex_);
        const TimelineEntry* entry = timelines_.Get(handle);
        if (entry == nullptr) {
            return;
        }
        currentValue = entry->value;
        unsignaled = value > currentValue;
    }
    if (unsignaled) {
        EmitDiagnostic(
            DiagnosticSubsystem::Rhi,
            DiagnosticSeverity::Warn,
            "NullRhiDevice::WaitTimeline waited on unsignaled value " + std::to_string(value) +
                " (current=" + std::to_string(currentValue) + ")");
    }
}

bool NullRhiDevice::GetQueryPoolResults(
    QueryPoolHandle handle,
    uint32_t firstQuery,
    uint32_t queryCount,
    std::vector<uint64_t>& outResults) const {
    std::lock_guard<std::mutex> lock(resourceMutex_);
    const QueryPoolEntry* entry = queryPools_.Get(handle);
    if (entry == nullptr || firstQuery + queryCount > entry->values.size()) {
        outResults.clear();
        return false;
    }
    outResults.assign(
        entry->values.begin() + static_cast<std::ptrdiff_t>(firstQuery),
        entry->values.begin() + static_cast<std::ptrdiff_t>(firstQuery + queryCount));
    return true;
}

std::unique_ptr<RhiCommandPool> NullRhiDevice::CreateCommandPool(QueueType queueType) {
    return std::make_unique<NullCommandPool>(queueType);
}

std::unique_ptr<RhiDescriptorPool> NullRhiDevice::CreateDescriptorPool(const DescriptorPoolDesc& desc) {
    return std::make_unique<NullDescriptorPool>(*this, desc);
}

std::unique_ptr<RhiSwapchain> NullRhiDevice::CreateSwapchain(const SwapchainDesc& desc) {
    return std::make_unique<NullSwapchain>(*this, desc);
}

void NullRhiDevice::RecordQueryPoolReset(QueryPoolHandle queryPool, uint32_t firstQuery, uint32_t queryCount) {
    std::lock_guard<std::mutex> lock(resourceMutex_);
    QueryPoolEntry* entry = queryPools_.Get(queryPool);
    if (entry == nullptr) {
        return;
    }
    const uint32_t end = std::min<uint32_t>(firstQuery + queryCount, static_cast<uint32_t>(entry->values.size()));
    for (uint32_t i = firstQuery; i < end; ++i) {
        entry->values[i] = 0u;
    }
}

void NullRhiDevice::RecordTimestampWrite(QueryPoolHandle queryPool, uint32_t queryIndex) {
    std::lock_guard<std::mutex> lock(resourceMutex_);
    QueryPoolEntry* entry = queryPools_.Get(queryPool);
    if (entry == nullptr || queryIndex >= entry->values.size()) {
        return;
    }
    timestampCounter_ += 100u;
    entry->values[queryIndex] = timestampCounter_;
}

void NullRhiDevice::Submit(const SubmitInfo& submitInfo) {
    NullSubmissionRecord record{};
    record.queue = submitInfo.queue;
    record.commandListCount = submitInfo.commandLists.size();
    record.waitTimelines = submitInfo.waitTimelines;
    record.signalTimelines = submitInfo.signalTimelines;
    record.hasSwapchainSync = submitInfo.swapchainSync.IsValid();
    record.swapchainFrameSlot = submitInfo.swapchainSync.frameSlot;
    record.swapchainImageIndex = submitInfo.swapchainSync.imageIndex;

    for (RhiCommandList* baseCmd : submitInfo.commandLists) {
        const auto* nullCmd = dynamic_cast<const NullCommandList*>(baseCmd);
        if (nullCmd == nullptr) {
            continue;
        }
        for (const NullRecordedCommand& cmd : nullCmd->GetCommands()) {
            if (cmd.type == NullCommandType::ResetQueryPool) {
                RecordQueryPoolReset(cmd.queryPool, cmd.firstQuery, cmd.queryCount);
            } else if (cmd.type == NullCommandType::WriteTimestamp) {
                RecordTimestampWrite(cmd.queryPool, cmd.queryIndex);
            }
            record.commands.push_back(cmd);
        }
    }

    for (const TimelineSubmitOp& sig : submitInfo.signalTimelines) {
        SignalTimeline(sig.semaphore, sig.value);
    }

    submissions_.push_back(std::move(record));
}

void NullRhiDevice::WaitIdle() {
    ++waitIdleCount_;
}

DeviceCapabilities NullRhiDevice::GetCapabilities() const noexcept {
    return capabilities_;
}

uint32_t NullRhiDevice::GetLiveResourceCount() const noexcept {
    std::lock_guard<std::mutex> lock(resourceMutex_);
    return buffers_.LiveCount() + textures_.LiveCount() + samplers_.LiveCount() + shaderModules_.LiveCount() +
           descriptorSetLayouts_.LiveCount() + pipelineLayouts_.LiveCount() + pipelines_.LiveCount() +
           queryPools_.LiveCount() + timelines_.LiveCount();
}

} // namespace renderer::rhi
