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
        recording_ = true;
    }

    void End() override {
        recording_ = false;
    }

    void BeginRendering(const RenderingScopeDesc& desc) override {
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
        NullRecordedCommand cmd{};
        cmd.type = NullCommandType::BindPipeline;
        cmd.pipeline = pipeline;
        commands_.push_back(std::move(cmd));
    }

    void BindVertexBuffer(uint32_t slot, BufferHandle buffer, uint64_t) override {
        NullRecordedCommand cmd{};
        cmd.type = NullCommandType::BindVertexBuffer;
        cmd.slot = slot;
        cmd.srcBuffer = buffer;
        commands_.push_back(std::move(cmd));
    }

    void BindIndexBuffer(BufferHandle buffer, IndexType, uint64_t) override {
        NullRecordedCommand cmd{};
        cmd.type = NullCommandType::BindIndexBuffer;
        cmd.srcBuffer = buffer;
        commands_.push_back(std::move(cmd));
    }

    void PushConstants(PipelineLayoutHandle, uint32_t, uint32_t size, const void*) override {
        NullRecordedCommand cmd{};
        cmd.type = NullCommandType::PushConstants;
        cmd.pushConstantSize = size;
        commands_.push_back(std::move(cmd));
    }

    void Draw(uint32_t vertexCount, uint32_t instanceCount, uint32_t, uint32_t) override {
        NullRecordedCommand cmd{};
        cmd.type = NullCommandType::Draw;
        cmd.vertexCount = vertexCount;
        cmd.instanceCount = instanceCount;
        commands_.push_back(std::move(cmd));
    }

    void DrawIndexed(uint32_t indexCount, uint32_t instanceCount, uint32_t, int32_t, uint32_t) override {
        NullRecordedCommand cmd{};
        cmd.type = NullCommandType::DrawIndexed;
        cmd.indexCount = indexCount;
        cmd.instanceCount = instanceCount;
        commands_.push_back(std::move(cmd));
    }

    void Dispatch(uint32_t groupCountX, uint32_t groupCountY, uint32_t groupCountZ) override {
        NullRecordedCommand cmd{};
        cmd.type = NullCommandType::Dispatch;
        cmd.groupCountX = groupCountX;
        cmd.groupCountY = groupCountY;
        cmd.groupCountZ = groupCountZ;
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

    void PipelineBarrier(const BarrierBatch& barriers) override {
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

    [[nodiscard]] const std::vector<NullRecordedCommand>& GetCommands() const noexcept { return commands_; }
    void ResetCommands() noexcept {
        commands_.clear();
        recording_ = false;
    }

private:
    std::vector<NullRecordedCommand> commands_;
    bool recording_ = false;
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

    bool AcquireNextImage(uint32_t& outImageIndex, TextureHandle& outTexture) override {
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

BufferHandle NullRhiDevice::CreateBuffer(const BufferDesc& desc) {
    std::lock_guard<std::mutex> lock(resourceMutex_);
    return buffers_.Allocate(BufferEntry{
        desc.size,
        desc.usage,
        desc.memoryUsage,
        std::string(desc.debugName),
    });
}

void NullRhiDevice::DestroyBuffer(BufferHandle handle) {
    std::lock_guard<std::mutex> lock(resourceMutex_);
    if (!buffers_.Release(handle)) {
        EmitDiagnostic(DiagnosticSubsystem::Resource, DiagnosticSeverity::Warn, "Attempted to destroy invalid or stale BufferHandle");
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
    std::lock_guard<std::mutex> lock(resourceMutex_);
    if (!textures_.Release(handle)) {
        EmitDiagnostic(DiagnosticSubsystem::Resource, DiagnosticSeverity::Warn, "Attempted to destroy invalid or stale TextureHandle");
    }
}

SamplerHandle NullRhiDevice::CreateSampler(const SamplerDesc& desc) {
    std::lock_guard<std::mutex> lock(resourceMutex_);
    return samplers_.Allocate(NamedEntry{std::string(desc.debugName)});
}

void NullRhiDevice::DestroySampler(SamplerHandle handle) {
    std::lock_guard<std::mutex> lock(resourceMutex_);
    if (!samplers_.Release(handle)) {
        EmitDiagnostic(DiagnosticSubsystem::Resource, DiagnosticSeverity::Warn, "Attempted to destroy invalid or stale SamplerHandle");
    }
}

ShaderModuleHandle NullRhiDevice::CreateShaderModule(const ShaderModuleDesc& desc) {
    std::lock_guard<std::mutex> lock(resourceMutex_);
    return shaderModules_.Allocate(NamedEntry{std::string(desc.debugName)});
}

void NullRhiDevice::DestroyShaderModule(ShaderModuleHandle handle) {
    std::lock_guard<std::mutex> lock(resourceMutex_);
    if (!shaderModules_.Release(handle)) {
        EmitDiagnostic(DiagnosticSubsystem::Resource, DiagnosticSeverity::Warn, "Attempted to destroy invalid or stale ShaderModuleHandle");
    }
}

PipelineLayoutHandle NullRhiDevice::CreatePipelineLayout(const PipelineLayoutDesc& desc) {
    std::lock_guard<std::mutex> lock(resourceMutex_);
    return pipelineLayouts_.Allocate(NamedEntry{std::string(desc.debugName)});
}

void NullRhiDevice::DestroyPipelineLayout(PipelineLayoutHandle handle) {
    std::lock_guard<std::mutex> lock(resourceMutex_);
    if (!pipelineLayouts_.Release(handle)) {
        EmitDiagnostic(DiagnosticSubsystem::Resource, DiagnosticSeverity::Warn, "Attempted to destroy invalid or stale PipelineLayoutHandle");
    }
}

PipelineHandle NullRhiDevice::CreatePipeline(const PipelineDesc& desc) {
    std::lock_guard<std::mutex> lock(resourceMutex_);
    return pipelines_.Allocate(NamedEntry{std::string(desc.debugName)});
}

void NullRhiDevice::DestroyPipeline(PipelineHandle handle) {
    std::lock_guard<std::mutex> lock(resourceMutex_);
    if (!pipelines_.Release(handle)) {
        EmitDiagnostic(DiagnosticSubsystem::Resource, DiagnosticSeverity::Warn, "Attempted to destroy invalid or stale PipelineHandle");
    }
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
    std::lock_guard<std::mutex> lock(resourceMutex_);
    if (!queryPools_.Release(handle)) {
        EmitDiagnostic(DiagnosticSubsystem::Resource, DiagnosticSeverity::Warn, "Attempted to destroy invalid or stale QueryPoolHandle");
    }
}

TimelineSemaphoreHandle NullRhiDevice::CreateTimelineSemaphore(uint64_t initialValue, std::string_view debugName) {
    std::lock_guard<std::mutex> lock(resourceMutex_);
    return timelines_.Allocate(TimelineEntry{initialValue, std::string(debugName)});
}

void NullRhiDevice::DestroyTimelineSemaphore(TimelineSemaphoreHandle handle) {
    std::lock_guard<std::mutex> lock(resourceMutex_);
    if (!timelines_.Release(handle)) {
        EmitDiagnostic(
            DiagnosticSubsystem::Resource,
            DiagnosticSeverity::Warn,
            "Attempted to destroy invalid or stale TimelineSemaphoreHandle");
    }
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
    std::lock_guard<std::mutex> lock(resourceMutex_);
    TimelineEntry* entry = timelines_.Get(handle);
    if (entry != nullptr && value > entry->value) {
        entry->value = value;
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

uint32_t NullRhiDevice::GetLiveResourceCount() const noexcept {
    std::lock_guard<std::mutex> lock(resourceMutex_);
    return buffers_.LiveCount() + textures_.LiveCount() + samplers_.LiveCount() + shaderModules_.LiveCount() +
           pipelineLayouts_.LiveCount() + pipelines_.LiveCount() + queryPools_.LiveCount() + timelines_.LiveCount();
}

} // namespace renderer::rhi
