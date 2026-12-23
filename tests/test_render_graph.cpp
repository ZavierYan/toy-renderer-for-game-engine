#include <doctest/doctest.h>

#include <renderer/graph/frame_arena.hpp>
#include <renderer/graph/frame_blackboard.hpp>
#include <renderer/graph/pass_builder.hpp>
#include <renderer/graph/render_graph.hpp>
#include <renderer/graph/task_scheduler.hpp>
#include <renderer/rhi/null_backend.hpp>

#include <cstdint>
#include <ostream>
#include <string>
#include <vector>

using namespace renderer;
using namespace renderer::rhi;

namespace {

// Forwarding spy around a real RhiCommandList (NullCommandList) to inspect exact
// BarrierBatch and RenderingScopeDesc payloads passed through the RHI seam.
class SpyCommandList final : public RhiCommandList {
public:
    enum class EventKind : uint8_t {
        BeginDebugLabel,
        EndDebugLabel,
        PipelineBarrier,
        BeginRendering,
        EndRendering,
        Draw,
        DrawIndexedIndirect,
        Dispatch,
        CopyBuffer,
    };

    struct Event {
        EventKind kind = EventKind::Draw;
        std::string label;
        BarrierBatch barriers{};
        RenderingScopeDesc renderingScope{};
    };

    explicit SpyCommandList(RhiCommandList& inner) : inner_(inner) {}

    void Begin() override {
        events.clear();
        inner_.Begin();
    }
    void End() override { inner_.End(); }

    void BeginRendering(const RenderingScopeDesc& desc) override {
        events.push_back(Event{.kind = EventKind::BeginRendering, .renderingScope = desc});
        inner_.BeginRendering(desc);
    }
    void EndRendering() override {
        events.push_back(Event{.kind = EventKind::EndRendering});
        inner_.EndRendering();
    }

    void SetViewport(const Viewport& v) override { inner_.SetViewport(v); }
    void SetScissor(const ScissorRect& s) override { inner_.SetScissor(s); }
    void BindPipeline(PipelineHandle p) override { inner_.BindPipeline(p); }
    void BindDescriptorSet(
        PipelineLayoutHandle l,
        uint32_t s,
        DescriptorSetHandle d,
        std::span<const uint32_t> dyn) override {
        inner_.BindDescriptorSet(l, s, d, dyn);
    }
    void BindVertexBuffer(uint32_t slot, BufferHandle b, uint64_t off) override {
        inner_.BindVertexBuffer(slot, b, off);
    }
    void BindIndexBuffer(BufferHandle b, IndexType t, uint64_t off) override {
        inner_.BindIndexBuffer(b, t, off);
    }
    void PushConstants(PipelineLayoutHandle l, uint32_t o, uint32_t s, const void* d) override {
        inner_.PushConstants(l, o, s, d);
    }
    void Draw(uint32_t vc, uint32_t ic, uint32_t fv, uint32_t fi) override {
        events.push_back(Event{.kind = EventKind::Draw});
        inner_.Draw(vc, ic, fv, fi);
    }
    void DrawIndexed(uint32_t ic, uint32_t inst, uint32_t fi, int32_t vo, uint32_t finst) override {
        inner_.DrawIndexed(ic, inst, fi, vo, finst);
    }
    void DrawIndexedIndirect(BufferHandle arg, uint64_t off, uint32_t cnt, uint32_t stride) override {
        events.push_back(Event{.kind = EventKind::DrawIndexedIndirect});
        inner_.DrawIndexedIndirect(arg, off, cnt, stride);
    }
    void DrawIndexedIndirectCount(
        BufferHandle arg,
        uint64_t ao,
        BufferHandle cnt,
        uint64_t co,
        uint32_t maxCnt,
        uint32_t stride) override {
        inner_.DrawIndexedIndirectCount(arg, ao, cnt, co, maxCnt, stride);
    }
    void Dispatch(uint32_t x, uint32_t y, uint32_t z) override {
        events.push_back(Event{.kind = EventKind::Dispatch});
        inner_.Dispatch(x, y, z);
    }
    void DispatchIndirect(BufferHandle arg, uint64_t off) override { inner_.DispatchIndirect(arg, off); }
    void CopyBuffer(BufferHandle s, BufferHandle d, const BufferCopyRegion& r) override {
        events.push_back(Event{.kind = EventKind::CopyBuffer});
        inner_.CopyBuffer(s, d, r);
    }
    void CopyBufferToTexture(BufferHandle s, TextureHandle d, const BufferToTextureCopyRegion& r) override {
        inner_.CopyBufferToTexture(s, d, r);
    }
    void PipelineBarrier(const BarrierBatch& barriers) override {
        events.push_back(Event{.kind = EventKind::PipelineBarrier, .barriers = barriers});
        inner_.PipelineBarrier(barriers);
    }
    void ResetQueryPool(QueryPoolHandle q, uint32_t f, uint32_t c) override { inner_.ResetQueryPool(q, f, c); }
    void WriteTimestamp(QueryPoolHandle q, uint32_t idx) override { inner_.WriteTimestamp(q, idx); }
    void BeginDebugLabel(std::string_view name, const float color[4] = nullptr) override {
        events.push_back(Event{.kind = EventKind::BeginDebugLabel, .label = std::string(name)});
        inner_.BeginDebugLabel(name, color);
    }
    void EndDebugLabel() override {
        events.push_back(Event{.kind = EventKind::EndDebugLabel});
        inner_.EndDebugLabel();
    }
    void InsertDebugMarker(std::string_view name, const float color[4] = nullptr) override {
        inner_.InsertDebugMarker(name, color);
    }
    [[nodiscard]] const CommandListStats& GetStats() const noexcept override { return inner_.GetStats(); }

    std::vector<Event> events;

private:
    RhiCommandList& inner_;
};

} // namespace

TEST_CASE("FrameArena allocates aligned objects, runs non-trivial destructors on Reset, and reuses chunks") {
    FrameArena arena(256);

    int destroyedCount = 0;
    struct TrackedObject {
        int* counter = nullptr;
        int value = 0;
        std::string payload;

        TrackedObject(int* c, int v, std::string p) : counter(c), value(v), payload(std::move(p)) {}
        ~TrackedObject() {
            if (counter != nullptr) {
                ++(*counter);
            }
        }
    };

    auto* obj1 = arena.Emplace<TrackedObject>(&destroyedCount, 42, "hello-render-graph");
    REQUIRE(obj1 != nullptr);
    CHECK(obj1->value == 42);
    CHECK(obj1->payload == "hello-render-graph");

    void* aligned64 = arena.Allocate(32, 64);
    REQUIRE(aligned64 != nullptr);
    CHECK((reinterpret_cast<uintptr_t>(aligned64) % 64u) == 0u);

    const std::string_view copied = arena.CopyString("MainForwardPass");
    CHECK(copied == "MainForwardPass");

    const size_t capacityBeforeReset = arena.GetCapacityBytes();
    CHECK(arena.GetUsedBytes() > 0u);
    CHECK(destroyedCount == 0);

    arena.Reset();
    CHECK(destroyedCount == 1);
    CHECK(arena.GetUsedBytes() == 0u);
    CHECK(arena.GetCapacityBytes() == capacityBeforeReset);
}

TEST_CASE("FrameBlackboard stores typed and named per-frame entries and clears on Reset") {
    struct SceneTargets {
        uint32_t colorIndex = 0;
        uint32_t depthIndex = 0;
    };

    FrameBlackboard blackboard;
    CHECK_FALSE(blackboard.Has<SceneTargets>());
    CHECK(blackboard.TryGet<SceneTargets>() == nullptr);

    auto& targets = blackboard.Add<SceneTargets>(SceneTargets{.colorIndex = 3, .depthIndex = 4});
    CHECK(targets.colorIndex == 3u);
    CHECK(blackboard.Has<SceneTargets>());
    REQUIRE(blackboard.TryGet<SceneTargets>() != nullptr);
    CHECK(blackboard.Get<SceneTargets>().depthIndex == 4u);

    blackboard.Set<uint32_t>("ExposureSlot", 7u);
    REQUIRE(blackboard.TryGet<uint32_t>("ExposureSlot") != nullptr);
    CHECK(*blackboard.TryGet<uint32_t>("ExposureSlot") == 7u);
    CHECK(blackboard.TryGet<uint32_t>("MissingSlot") == nullptr);

    blackboard.Reset();
    CHECK_FALSE(blackboard.Has<SceneTargets>());
    CHECK(blackboard.TryGet<uint32_t>("ExposureSlot") == nullptr);
}

TEST_CASE("TaskScheduler defaults to inline synchronous execution and supports host injection") {
    InlineTaskScheduler inlineScheduler;
    CHECK(inlineScheduler.GetWorkerCount() == 1u);

    std::vector<uint32_t> visited;
    inlineScheduler.ParallelFor(5u, [&](uint32_t itemIndex, uint32_t workerIndex) {
        CHECK(workerIndex == 0u);
        visited.push_back(itemIndex);
    });
    CHECK(visited == std::vector<uint32_t>{0u, 1u, 2u, 3u, 4u});

    class CustomScheduler final : public TaskScheduler {
    public:
        void ParallelFor(uint32_t count, const ParallelForFn& fn) override {
            ++dispatchCalls;
            for (uint32_t i = 0; i < count; ++i) {
                fn(i, i % workerCount);
            }
        }

        [[nodiscard]] uint32_t GetWorkerCount() const noexcept override { return workerCount; }

        uint32_t workerCount = 4u;
        uint32_t dispatchCalls = 0u;
    };

    CustomScheduler custom;
    TaskScheduler& iface = custom;
    CHECK(iface.GetWorkerCount() == 4u);
    std::vector<uint32_t> workerIds;
    iface.ParallelFor(4u, [&](uint32_t, uint32_t workerIndex) { workerIds.push_back(workerIndex); });
    CHECK(custom.dispatchCalls == 1u);
    CHECK(workerIds == std::vector<uint32_t>{0u, 1u, 2u, 3u});
}

TEST_CASE("RenderGraph culls unreachable dead passes and executes live passes in topological order") {
    NullRhiDevice device;
    TextureHandle swapchainTex = device.CreateTexture(TextureDesc{
        .width = 1280,
        .height = 720,
        .format = Format::B8G8R8A8_SRGB,
        .usage = TextureUsageFlags::ColorAttachment,
        .debugName = "SwapchainBackbuffer",
    });

    {
        RenderGraph graph(device);
        std::vector<std::string> executionLog;

        RGTextureHandle swapchainRG = graph.ImportTexture(
            swapchainTex,
            TextureDesc{
                .width = 1280,
                .height = 720,
                .format = Format::B8G8R8A8_SRGB,
                .usage = TextureUsageFlags::ColorAttachment,
                .debugName = "SwapchainBackbuffer",
            },
            ResourceState::Undefined,
            ResourceState::Present);

        // Dead chain: DeadA -> DeadB, neither feeds imported/extracted outputs nor has SideEffect.
        struct DeadPassData {
            RGTextureHandle tex{};
        };
        const auto& deadA = graph.AddPass<DeadPassData>(
            "DeadProducer",
            QueueType::Graphics,
            [](PassBuilder& builder, DeadPassData& data) {
                data.tex = builder.CreateTexture(TextureDesc{
                    .width = 256,
                    .height = 256,
                    .format = Format::R8G8B8A8_UNORM,
                    .usage = TextureUsageFlags::ColorAttachment | TextureUsageFlags::Sampled,
                    .debugName = "DeadTex",
                });
                builder.SetColorAttachment(data.tex);
            },
            [&](const DeadPassData&, const RenderGraphContext&, RhiCommandList&) {
                executionLog.emplace_back("DeadProducer");
            });

        graph.AddPass<DeadPassData>(
            "DeadConsumer",
            QueueType::Graphics,
            [&](PassBuilder& builder, DeadPassData& data) {
                builder.Read(deadA.tex, ResourceState::ShaderRead);
                data.tex = builder.CreateTexture(TextureDesc{
                    .width = 256,
                    .height = 256,
                    .format = Format::R8G8B8A8_UNORM,
                    .usage = TextureUsageFlags::ColorAttachment,
                    .debugName = "DeadTex2",
                });
                builder.SetColorAttachment(data.tex);
            },
            [&](const DeadPassData&, const RenderGraphContext&, RhiCommandList&) {
                executionLog.emplace_back("DeadConsumer");
            });

        // Live chain feeding ImportedResource: ProducerA -> ConsumerOutput (writes SwapchainBackbuffer).
        struct ColorPassData {
            RGTextureHandle color{};
        };
        const auto& producerA = graph.AddPass<ColorPassData>(
            "MainForwardPass",
            QueueType::Graphics,
            [](PassBuilder& builder, ColorPassData& data) {
                data.color = builder.CreateTexture(TextureDesc{
                    .width = 1280,
                    .height = 720,
                    .format = Format::R16G16B16A16_SFLOAT,
                    .usage = TextureUsageFlags::ColorAttachment | TextureUsageFlags::Sampled,
                    .debugName = "SceneColorHDR",
                });
                builder.SetColorAttachment(data.color);
            },
            [&](const ColorPassData&, const RenderGraphContext&, RhiCommandList&) {
                executionLog.emplace_back("MainForwardPass");
            });

        graph.AddPass<ColorPassData>(
            "PostProcessPass",
            QueueType::Graphics,
            [&](PassBuilder& builder, ColorPassData& data) {
                builder.Read(producerA.color, ResourceState::ShaderRead);
                data.color = builder.SetColorAttachment(swapchainRG);
            },
            [&](const ColorPassData&, const RenderGraphContext&, RhiCommandList&) {
                executionLog.emplace_back("PostProcessPass");
            });

        // Extracted transient output chain: ExtractProducer -> ExtractTexture
        struct ExtractData {
            RGTextureHandle history{};
        };
        graph.AddPass<ExtractData>(
            "HistoryExtractPass",
            QueueType::Compute,
            [](PassBuilder& builder, ExtractData& data) {
                data.history = builder.CreateTexture(TextureDesc{
                    .width = 640,
                    .height = 360,
                    .format = Format::R16G16B16A16_SFLOAT,
                    .usage = TextureUsageFlags::Storage | TextureUsageFlags::Sampled,
                    .debugName = "ExtractedHistory",
                });
                builder.Write(data.history, ResourceState::ShaderWrite);
                builder.ExtractTexture(data.history, ResourceState::ShaderRead);
            },
            [&](const ExtractData&, const RenderGraphContext&, RhiCommandList&) {
                executionLog.emplace_back("HistoryExtractPass");
            });

        // SideEffect pass with no external outputs must still be kept.
        struct EmptyData {};
        graph.AddPass<EmptyData>(
            "TelemetrySideEffectPass",
            QueueType::Compute,
            [](PassBuilder& builder, EmptyData&) { builder.SetSideEffect(true); },
            [&](const EmptyData&, const RenderGraphContext&, RhiCommandList&) {
                executionLog.emplace_back("TelemetrySideEffectPass");
            });

        REQUIRE(graph.Compile());
        const RenderGraphCompileStats& stats = graph.GetCompileStats();
        CHECK(stats.totalPassCount == 6u);
        CHECK(stats.executedPassCount == 4u);
        CHECK(stats.culledPassCount == 2u);
        // Dead textures were never allocated!
        CHECK(stats.transientTexturesRequested == 2u);

        auto pool = device.CreateCommandPool(QueueType::Graphics);
        RhiCommandList* cmd = pool->AllocateCommandList();
        cmd->Begin();
        graph.Execute(*cmd);
        cmd->End();

        REQUIRE(executionLog.size() == 4u);
        CHECK(executionLog[0] == "MainForwardPass");
        CHECK(executionLog[1] == "PostProcessPass");
        CHECK(executionLog[2] == "HistoryExtractPass");
        CHECK(executionLog[3] == "TelemetrySideEffectPass");
    }

    device.DestroyTexture(swapchainTex);
    CHECK(device.GetLiveResourceCount() == 0u);
}

TEST_CASE("RenderGraph deduces Synchronization2 barriers for Color, Depth, Compute->IndirectArgument, and Imported states") {
    NullRhiDevice device;
    TextureHandle swapchainTex = device.CreateTexture(TextureDesc{
        .width = 1280,
        .height = 720,
        .format = Format::B8G8R8A8_SRGB,
        .usage = TextureUsageFlags::ColorAttachment,
        .debugName = "SwapchainBackbuffer",
    });

    {
        RenderGraph graph(device);

        RGTextureHandle swapchainRG = graph.ImportTexture(
            swapchainTex,
            TextureDesc{
                .width = 1280,
                .height = 720,
                .format = Format::B8G8R8A8_SRGB,
                .usage = TextureUsageFlags::ColorAttachment,
                .debugName = "SwapchainBackbuffer",
            },
            ResourceState::Undefined,
            ResourceState::Present);

        // Pass 0 (Compute): writes IndirectArgs buffer in ShaderWrite
        struct CullPassData {
            RGBufferHandle indirectArgs{};
        };
        const auto& cullPass = graph.AddPass<CullPassData>(
            "GpuCullComputePass",
            QueueType::Compute,
            [](PassBuilder& builder, CullPassData& data) {
                data.indirectArgs = builder.CreateBuffer(BufferDesc{
                    .size = 4096,
                    .usage = BufferUsageFlags::Storage | BufferUsageFlags::Indirect,
                    .memoryUsage = MemoryUsage::GpuOnly,
                    .debugName = "IndirectDrawArgs",
                });
                builder.Write(data.indirectArgs, ResourceState::ShaderWrite);
            },
            [](const CullPassData& data, const RenderGraphContext& ctx, RhiCommandList& cmd) {
                CHECK(ctx.GetBuffer(data.indirectArgs).IsValid());
                cmd.Dispatch(4, 1, 1);
            });

        // Pass 1 (Graphics): reads IndirectArgs as IndirectArgument, writes SceneColorHDR & SceneDepth
        struct MainPassData {
            RGTextureHandle sceneColor{};
            RGTextureHandle sceneDepth{};
            RGBufferHandle indirectArgs{};
        };
        const auto& mainPass = graph.AddPass<MainPassData>(
            "MainForwardPass",
            QueueType::Graphics,
            [&](PassBuilder& builder, MainPassData& data) {
                data.indirectArgs = builder.Read(cullPass.indirectArgs, ResourceState::IndirectArgument);
                data.sceneColor = builder.CreateTexture(TextureDesc{
                    .width = 1280,
                    .height = 720,
                    .format = Format::R16G16B16A16_SFLOAT,
                    .usage = TextureUsageFlags::ColorAttachment | TextureUsageFlags::Sampled,
                    .debugName = "SceneColorHDR",
                });
                data.sceneDepth = builder.CreateTexture(TextureDesc{
                    .width = 1280,
                    .height = 720,
                    .format = Format::D32_SFLOAT,
                    .usage = TextureUsageFlags::DepthStencilAttachment | TextureUsageFlags::Sampled,
                    .debugName = "SceneDepth",
                });
                builder.SetColorAttachment(data.sceneColor);
                builder.SetDepthAttachment(data.sceneDepth);
            },
            [](const MainPassData& data, const RenderGraphContext& ctx, RhiCommandList& cmd) {
                cmd.DrawIndexedIndirect(ctx.GetBuffer(data.indirectArgs), 0, 16, 20);
            });

        // Pass 2 (Graphics): reads SceneColorHDR (ShaderRead) and SceneDepth (DepthStencilRead), writes Swapchain
        struct PostPassData {
            RGTextureHandle colorIn{};
            RGTextureHandle depthIn{};
            RGTextureHandle backbuffer{};
        };
        graph.AddPass<PostPassData>(
            "PostProcessPass",
            QueueType::Graphics,
            [&](PassBuilder& builder, PostPassData& data) {
                data.colorIn = builder.Read(mainPass.sceneColor, ResourceState::ShaderRead);
                data.depthIn = builder.SetDepthAttachment(
                    mainPass.sceneDepth,
                    RGDepthAttachmentDesc{.loadOp = LoadOp::Load, .storeOp = StoreOp::DontCare, .readOnly = true});
                data.backbuffer = builder.SetColorAttachment(swapchainRG);
            },
            [](const PostPassData&, const RenderGraphContext&, RhiCommandList& cmd) { cmd.Draw(3, 1, 0, 0); });

        REQUIRE(graph.Compile());

        auto pool = device.CreateCommandPool(QueueType::Graphics);
        RhiCommandList* rawCmd = pool->AllocateCommandList();
        SpyCommandList spy(*rawCmd);

        spy.Begin();
        graph.Execute(spy);
        spy.End();

        // Collect all PipelineBarrier events emitted through RhiCommandList.
        std::vector<BarrierBatch> recordedBarriers;
        for (const auto& ev : spy.events) {
            if (ev.kind == SpyCommandList::EventKind::PipelineBarrier) {
                recordedBarriers.push_back(ev.barriers);
            }
        }

        // Expect 4 barrier batches: Pass 0 pre, Pass 1 pre, Pass 2 pre, Epilogue.
        REQUIRE(recordedBarriers.size() == 4u);

        // Pass 0 pre: IndirectDrawArgs Undefined -> ShaderWrite
        REQUIRE(recordedBarriers[0].bufferBarriers.size() == 1u);
        CHECK(recordedBarriers[0].bufferBarriers[0].beforeState == ResourceState::Undefined);
        CHECK(recordedBarriers[0].bufferBarriers[0].afterState == ResourceState::ShaderWrite);

        // Pass 1 pre:
        // - IndirectDrawArgs: ShaderWrite -> IndirectArgument
        // - SceneColorHDR: Undefined -> ColorAttachment
        // - SceneDepth: Undefined -> DepthStencilWrite
        REQUIRE(recordedBarriers[1].bufferBarriers.size() == 1u);
        CHECK(recordedBarriers[1].bufferBarriers[0].beforeState == ResourceState::ShaderWrite);
        CHECK(recordedBarriers[1].bufferBarriers[0].afterState == ResourceState::IndirectArgument);
        REQUIRE(recordedBarriers[1].textureBarriers.size() == 2u);
        CHECK(recordedBarriers[1].textureBarriers[0].beforeState == ResourceState::Undefined);
        CHECK(recordedBarriers[1].textureBarriers[0].afterState == ResourceState::ColorAttachment);
        CHECK(recordedBarriers[1].textureBarriers[1].beforeState == ResourceState::Undefined);
        CHECK(recordedBarriers[1].textureBarriers[1].afterState == ResourceState::DepthStencilWrite);

        // Pass 2 pre:
        // - SceneColorHDR: ColorAttachment -> ShaderRead
        // - SceneDepth: DepthStencilWrite -> DepthStencilRead
        // - SwapchainBackbuffer: Undefined (initialState) -> ColorAttachment
        REQUIRE(recordedBarriers[2].textureBarriers.size() == 3u);
        CHECK(recordedBarriers[2].textureBarriers[0].beforeState == ResourceState::ColorAttachment);
        CHECK(recordedBarriers[2].textureBarriers[0].afterState == ResourceState::ShaderRead);
        CHECK(recordedBarriers[2].textureBarriers[1].beforeState == ResourceState::DepthStencilWrite);
        CHECK(recordedBarriers[2].textureBarriers[1].afterState == ResourceState::DepthStencilRead);
        CHECK(recordedBarriers[2].textureBarriers[2].texture == swapchainTex);
        CHECK(recordedBarriers[2].textureBarriers[2].beforeState == ResourceState::Undefined);
        CHECK(recordedBarriers[2].textureBarriers[2].afterState == ResourceState::ColorAttachment);

        // Epilogue: SwapchainBackbuffer ColorAttachment -> Present (finalState contract)
        REQUIRE(recordedBarriers[3].textureBarriers.size() == 1u);
        CHECK(recordedBarriers[3].textureBarriers[0].texture == swapchainTex);
        CHECK(recordedBarriers[3].textureBarriers[0].beforeState == ResourceState::ColorAttachment);
        CHECK(recordedBarriers[3].textureBarriers[0].afterState == ResourceState::Present);

        // Also submit to NullRhiDevice to verify the underlying Null Backend recorded everything cleanly.
        SubmitInfo submit{};
        submit.queue = QueueType::Graphics;
        submit.commandLists = {rawCmd};
        device.Submit(submit);
        REQUIRE(device.GetSubmissions().size() == 1u);
    }

    device.DestroyTexture(swapchainTex);
    CHECK(device.GetLiveResourceCount() == 0u);
}

TEST_CASE("RenderGraph auto-wraps attachment Graphics passes in BeginRendering/EndRendering and skips Compute/Transfer/RawGraphics") {
    NullRhiDevice device;
    TextureHandle outTex = device.CreateTexture(TextureDesc{
        .width = 800,
        .height = 600,
        .format = Format::R8G8B8A8_UNORM,
        .usage = TextureUsageFlags::ColorAttachment | TextureUsageFlags::TransferDst,
        .debugName = "OutTex",
    });

    {
        RenderGraph graph(device);
        RGTextureHandle outRG = graph.ImportTexture(
            outTex,
            TextureDesc{
                .width = 800,
                .height = 600,
                .format = Format::R8G8B8A8_UNORM,
                .usage = TextureUsageFlags::ColorAttachment | TextureUsageFlags::TransferDst,
                .debugName = "OutTex",
            },
            ResourceState::Undefined,
            ResourceState::ShaderRead);

        struct EmptyData {};

        // 1. Graphics pass with color + depth attachments -> MUST be wrapped in BeginRendering/EndRendering.
        graph.AddPass<EmptyData>(
            "WrappedGraphicsPass",
            QueueType::Graphics,
            [&](PassBuilder& builder, EmptyData&) {
                RGTextureHandle depth = builder.CreateTexture(TextureDesc{
                    .width = 800,
                    .height = 600,
                    .format = Format::D32_SFLOAT,
                    .usage = TextureUsageFlags::DepthStencilAttachment,
                    .debugName = "Depth",
                });
                builder.SetColorAttachment(outRG);
                builder.SetDepthAttachment(depth);
            },
            [](const EmptyData&, const RenderGraphContext&, RhiCommandList& cmd) { cmd.Draw(3, 1, 0, 0); });

        // 2. Compute pass -> MUST NOT be wrapped.
        graph.AddPass<EmptyData>(
            "UnwrappedComputePass",
            QueueType::Compute,
            [](PassBuilder& builder, EmptyData&) { builder.SetSideEffect(true); },
            [](const EmptyData&, const RenderGraphContext&, RhiCommandList& cmd) { cmd.Dispatch(1, 1, 1); });

        // 3. Transfer pass -> MUST NOT be wrapped.
        graph.AddPass<EmptyData>(
            "UnwrappedTransferPass",
            QueueType::Transfer,
            [&](PassBuilder& builder, EmptyData&) {
                builder.SetSideEffect(true);
                builder.Write(outRG, ResourceState::TransferDst);
            },
            [](const EmptyData&, const RenderGraphContext&, RhiCommandList&) {});

        // 4. Explicit RawGraphics pass (even with color attachment declared) -> MUST NOT be wrapped.
        graph.AddPass<EmptyData>(
            "RawGraphicsPass",
            QueueType::Graphics,
            [&](PassBuilder& builder, EmptyData&) {
                builder.SetSideEffect(true);
                builder.SetColorAttachment(outRG);
            },
            [](const EmptyData&, const RenderGraphContext&, RhiCommandList& cmd) { cmd.Draw(6, 1, 0, 0); },
            PassFlags::RawGraphics);

        REQUIRE(graph.Compile());
        const auto& compiled = graph.GetCompiledPasses();
        REQUIRE(compiled.size() == 4u);
        CHECK(compiled[0].autoRenderingScope);
        CHECK_FALSE(compiled[1].autoRenderingScope);
        CHECK_FALSE(compiled[2].autoRenderingScope);
        CHECK_FALSE(compiled[3].autoRenderingScope);

        auto pool = device.CreateCommandPool(QueueType::Graphics);
        RhiCommandList* rawCmd = pool->AllocateCommandList();
        SpyCommandList spy(*rawCmd);

        spy.Begin();
        graph.Execute(spy);
        spy.End();

        uint32_t beginRenderingCount = 0u;
        uint32_t endRenderingCount = 0u;
        RenderingScopeDesc capturedScope{};
        for (const auto& ev : spy.events) {
            if (ev.kind == SpyCommandList::EventKind::BeginRendering) {
                ++beginRenderingCount;
                capturedScope = ev.renderingScope;
            } else if (ev.kind == SpyCommandList::EventKind::EndRendering) {
                ++endRenderingCount;
            }
        }

        CHECK(beginRenderingCount == 1u);
        CHECK(endRenderingCount == 1u);
        CHECK(capturedScope.renderAreaWidth == 800u);
        CHECK(capturedScope.renderAreaHeight == 600u);
        REQUIRE(capturedScope.colorAttachments.size() == 1u);
        CHECK(capturedScope.colorAttachments[0].texture == outTex);
        CHECK(capturedScope.hasDepthAttachment);
        CHECK(capturedScope.depthAttachment.texture.IsValid());
    }

    device.DestroyTexture(outTex);
    CHECK(device.GetLiveResourceCount() == 0u);
}

TEST_CASE("RenderGraph pools non-overlapping same-spec TransientResources onto the same underlying Resource Handle") {
    NullRhiDevice device;
    TextureHandle finalTarget = device.CreateTexture(TextureDesc{
        .width = 512,
        .height = 512,
        .format = Format::R8G8B8A8_UNORM,
        .usage = TextureUsageFlags::ColorAttachment,
        .debugName = "FinalTarget",
    });

    {
        RenderGraph graph(device);

        const TextureDesc transientSpec{
            .width = 512,
            .height = 512,
            .format = Format::R16G16B16A16_SFLOAT,
            .usage = TextureUsageFlags::ColorAttachment | TextureUsageFlags::Sampled,
            .memoryUsage = MemoryUsage::GpuOnly,
            .debugName = "ScratchHDR",
        };
        const BufferDesc transientBufSpec{
            .size = 1024,
            .usage = BufferUsageFlags::Storage,
            .memoryUsage = MemoryUsage::GpuOnly,
            .debugName = "ScratchBuf",
        };

        RGTextureHandle finalRG = graph.ImportTexture(
            finalTarget,
            TextureDesc{
                .width = 512,
                .height = 512,
                .format = Format::R8G8B8A8_UNORM,
                .usage = TextureUsageFlags::ColorAttachment,
                .debugName = "FinalTarget",
            },
            ResourceState::Undefined,
            ResourceState::Present);

        // Chain: Pass0 writes T0, B0 -> Pass1 reads T0, B0 & writes T1 -> Pass2 reads T1 & writes T2, B1 -> Pass3 reads T2, B1 & writes Final.
        // Lifetimes:
        //   T0: [0, 1], T1: [1, 2], T2: [2, 3]  -> T0 and T2 do NOT overlap (1 < 2), so T2 MUST reuse T0's handle!
        //   B0: [0, 1], B1: [2, 3]              -> B0 and B1 do NOT overlap (1 < 2), so B1 MUST reuse B0's handle!
        struct Pass0Data {
            RGTextureHandle t0{};
            RGBufferHandle b0{};
        };
        const auto& p0 = graph.AddPass<Pass0Data>(
            "Pass0",
            QueueType::Graphics,
            [&](PassBuilder& builder, Pass0Data& data) {
                data.t0 = builder.CreateTexture(transientSpec);
                data.b0 = builder.CreateBuffer(transientBufSpec);
                builder.SetColorAttachment(data.t0);
                builder.Write(data.b0, ResourceState::ShaderWrite);
            },
            [](const Pass0Data&, const RenderGraphContext&, RhiCommandList&) {});

        struct Pass1Data {
            RGTextureHandle t1{};
        };
        const auto& p1 = graph.AddPass<Pass1Data>(
            "Pass1",
            QueueType::Graphics,
            [&](PassBuilder& builder, Pass1Data& data) {
                builder.Read(p0.t0, ResourceState::ShaderRead);
                builder.Read(p0.b0, ResourceState::ShaderRead);
                data.t1 = builder.CreateTexture(transientSpec);
                builder.SetColorAttachment(data.t1);
            },
            [](const Pass1Data&, const RenderGraphContext&, RhiCommandList&) {});

        struct Pass2Data {
            RGTextureHandle t2{};
            RGBufferHandle b1{};
        };
        const auto& p2 = graph.AddPass<Pass2Data>(
            "Pass2",
            QueueType::Graphics,
            [&](PassBuilder& builder, Pass2Data& data) {
                builder.Read(p1.t1, ResourceState::ShaderRead);
                data.t2 = builder.CreateTexture(transientSpec);
                data.b1 = builder.CreateBuffer(transientBufSpec);
                builder.SetColorAttachment(data.t2);
                builder.Write(data.b1, ResourceState::ShaderWrite);
            },
            [](const Pass2Data&, const RenderGraphContext&, RhiCommandList&) {});

        struct Pass3Data {};
        graph.AddPass<Pass3Data>(
            "Pass3",
            QueueType::Graphics,
            [&](PassBuilder& builder, Pass3Data&) {
                builder.Read(p2.t2, ResourceState::ShaderRead);
                builder.Read(p2.b1, ResourceState::ShaderRead);
                builder.SetColorAttachment(finalRG);
            },
            [](const Pass3Data&, const RenderGraphContext&, RhiCommandList&) {});

        REQUIRE(graph.Compile());

        const TextureHandle hT0 = graph.ResolveTexture(p0.t0);
        const TextureHandle hT1 = graph.ResolveTexture(p1.t1);
        const TextureHandle hT2 = graph.ResolveTexture(p2.t2);
        const BufferHandle hB0 = graph.ResolveBuffer(p0.b0);
        const BufferHandle hB1 = graph.ResolveBuffer(p2.b1);

        CHECK(hT0.IsValid());
        CHECK(hT1.IsValid());
        CHECK(hT2.IsValid());
        CHECK(hT0 != hT1); // Overlapping at Pass1
        CHECK(hT0 == hT2); // Non-overlapping ([0, 1] vs [2, 3]) -> pooled reuse!

        CHECK(hB0.IsValid());
        CHECK(hB1.IsValid());
        CHECK(hB0 == hB1); // Non-overlapping ([0, 1] vs [2, 3]) -> pooled reuse!

        const RenderGraphCompileStats& stats = graph.GetCompileStats();
        CHECK(stats.transientTexturesRequested == 3u);
        CHECK(stats.transientTexturesAllocated == 2u);
        CHECK(stats.transientTexturesReused == 1u);
        CHECK(stats.transientBuffersRequested == 2u);
        CHECK(stats.transientBuffersAllocated == 1u);
        CHECK(stats.transientBuffersReused == 1u);

        // Next frame after Reset(): pool retains handles so 0 new allocations occur.
        graph.Reset();
        RGTextureHandle nextFinal = graph.ImportTexture(
            finalTarget,
            TextureDesc{.width = 512, .height = 512, .format = Format::R8G8B8A8_UNORM},
            ResourceState::Undefined,
            ResourceState::Present);
        struct SimpleData {
            RGTextureHandle t{};
        };
        const auto& nextPass = graph.AddPass<SimpleData>(
            "Frame2Pass",
            QueueType::Graphics,
            [&](PassBuilder& builder, SimpleData& data) {
                data.t = builder.CreateTexture(transientSpec);
                builder.SetColorAttachment(data.t);
            },
            [](const SimpleData&, const RenderGraphContext&, RhiCommandList&) {});
        graph.AddPass<SimpleData>(
            "Frame2Present",
            QueueType::Graphics,
            [&](PassBuilder& builder, SimpleData&) {
                builder.Read(nextPass.t, ResourceState::ShaderRead);
                builder.SetColorAttachment(nextFinal);
            },
            [](const SimpleData&, const RenderGraphContext&, RhiCommandList&) {});

        REQUIRE(graph.Compile());
        CHECK(graph.GetCompileStats().transientTexturesAllocated == 0u);
        CHECK(graph.GetCompileStats().transientTexturesReused == 1u);
    }

    device.DestroyTexture(finalTarget);
    CHECK(device.GetLiveResourceCount() == 0u);
}

TEST_CASE("RenderGraph exports readable text and Graphviz DOT diagnostics and uses injected TaskScheduler") {
    class CountingScheduler final : public TaskScheduler {
    public:
        void ParallelFor(uint32_t count, const ParallelForFn& fn) override {
            ++callCount;
            lastItemCount = count;
            for (uint32_t i = 0u; i < count; ++i) {
                fn(i, i % 2u);
            }
        }
        [[nodiscard]] uint32_t GetWorkerCount() const noexcept override { return 2u; }

        uint32_t callCount = 0u;
        uint32_t lastItemCount = 0u;
    };

    NullRhiDevice device;
    TextureHandle swapchainTex = device.CreateTexture(TextureDesc{
        .width = 1280,
        .height = 720,
        .format = Format::B8G8R8A8_SRGB,
        .usage = TextureUsageFlags::ColorAttachment,
        .debugName = "SwapchainBackbuffer",
    });

    {
        RenderGraph graph(device);
        // Default scheduler is inline single-threaded.
        CHECK(graph.GetTaskScheduler().GetWorkerCount() == 1u);

        CountingScheduler customScheduler;
        graph.SetTaskScheduler(&customScheduler);
        CHECK(graph.GetTaskScheduler().GetWorkerCount() == 2u);

        RGTextureHandle swapchainRG = graph.ImportTexture(
            swapchainTex,
            TextureDesc{
                .width = 1280,
                .height = 720,
                .format = Format::B8G8R8A8_SRGB,
                .usage = TextureUsageFlags::ColorAttachment,
                .debugName = "SwapchainBackbuffer",
            },
            ResourceState::Undefined,
            ResourceState::Present);

        struct PassData {
            RGTextureHandle hdr{};
        };

        const auto& mainPass = graph.AddPass<PassData>(
            "MainForwardPass",
            QueueType::Graphics,
            [](PassBuilder& builder, PassData& data) {
                data.hdr = builder.CreateTexture(TextureDesc{
                    .width = 1280,
                    .height = 720,
                    .format = Format::R16G16B16A16_SFLOAT,
                    .usage = TextureUsageFlags::ColorAttachment | TextureUsageFlags::Sampled,
                    .debugName = "SceneColorHDR",
                });
                builder.SetColorAttachment(data.hdr);
            },
            [](const PassData&, const RenderGraphContext&, RhiCommandList& cmd) { cmd.Draw(3, 1, 0, 0); });

        graph.AddPass<PassData>(
            "PostProcessPass",
            QueueType::Graphics,
            [&](PassBuilder& builder, PassData&) {
                builder.Read(mainPass.hdr, ResourceState::ShaderRead);
                builder.SetColorAttachment(swapchainRG);
            },
            [](const PassData&, const RenderGraphContext&, RhiCommandList& cmd) { cmd.Draw(3, 1, 0, 0); });

        graph.AddPass<PassData>(
            "UnusedDebugPass",
            QueueType::Compute,
            [](PassBuilder&, PassData&) {},
            [](const PassData&, const RenderGraphContext&, RhiCommandList&) {});

        REQUIRE(graph.Compile());

        const std::string textDump = graph.DumpText();
        CHECK(textDump.find("MainForwardPass") != std::string::npos);
        CHECK(textDump.find("PostProcessPass") != std::string::npos);
        CHECK(textDump.find("ColorAttachment -> ShaderRead") != std::string::npos);
        CHECK(textDump.find("ColorAttachment -> Present") != std::string::npos);
        CHECK(textDump.find("[CULLED] UnusedDebugPass") != std::string::npos);

        const std::string dotDump = graph.DumpDot();
        CHECK(dotDump.find("digraph RenderGraph") != std::string::npos);
        CHECK(dotDump.find("MainForwardPass") != std::string::npos);
        CHECK(dotDump.find("PostProcessPass") != std::string::npos);
        CHECK(dotDump.find("pass_0 -> pass_1") != std::string::npos);
        CHECK(dotDump.find("CULLED") != std::string::npos);

        auto pool = device.CreateCommandPool(QueueType::Graphics);
        RhiCommandList* cmd0 = pool->AllocateCommandList();
        RhiCommandList* cmd1 = pool->AllocateCommandList();

        cmd0->Begin();
        graph.Execute(*cmd0);
        cmd0->End();
        CHECK(customScheduler.callCount == 1u);
        CHECK(customScheduler.lastItemCount == 1u);

        // Multi-command-list execution dispatches across the injected TaskScheduler.
        cmd0->Begin();
        cmd1->Begin();
        std::array<RhiCommandList*, 2> workerCmds{cmd0, cmd1};
        graph.Execute(workerCmds);
        cmd0->End();
        cmd1->End();
        CHECK(customScheduler.callCount == 2u);
        CHECK(customScheduler.lastItemCount == 2u);
    }

    device.DestroyTexture(swapchainTex);
    CHECK(device.GetLiveResourceCount() == 0u);
}

TEST_CASE("RenderGraph handles WAW barriers, skips redundant read-read barriers, and propagates SubresourceRange") {
    NullRhiDevice device;
    TextureHandle historyTex = device.CreateTexture(TextureDesc{
        .width = 256,
        .height = 256,
        .mipLevels = 4,
        .arrayLayers = 2,
        .format = Format::R16G16B16A16_SFLOAT,
        .usage = TextureUsageFlags::ColorAttachment | TextureUsageFlags::Sampled | TextureUsageFlags::Storage,
        .debugName = "HistoryMipTex",
    });

    {
        RenderGraph graph(device);
        RGTextureHandle historyRG = graph.ImportTexture(
            historyTex,
            TextureDesc{
                .width = 256,
                .height = 256,
                .mipLevels = 4,
                .arrayLayers = 2,
                .format = Format::R16G16B16A16_SFLOAT,
                .usage = TextureUsageFlags::ColorAttachment | TextureUsageFlags::Sampled | TextureUsageFlags::Storage,
                .debugName = "HistoryMipTex",
            },
            ResourceState::ShaderRead,
            ResourceState::ShaderRead);

        struct BufData {
            RGBufferHandle buf{};
        };

        // Two consecutive ShaderWrite passes on the same buffer must emit a WAW barrier.
        const auto& write1 = graph.AddPass<BufData>(
            "ComputeWrite1",
            QueueType::Compute,
            [](PassBuilder& builder, BufData& data) {
                data.buf = builder.CreateBuffer(BufferDesc{
                    .size = 512,
                    .usage = BufferUsageFlags::Storage,
                    .debugName = "UavBuf",
                });
                builder.Write(data.buf, ResourceState::ShaderWrite);
            },
            [](const BufData&, const RenderGraphContext&, RhiCommandList&) {});

        graph.AddPass<BufData>(
            "ComputeWrite2",
            QueueType::Compute,
            [&](PassBuilder& builder, BufData&) {
                builder.Write(write1.buf, ResourceState::ShaderWrite);
                builder.Write(
                    historyRG,
                    ResourceState::ShaderWrite,
                    RGSubresourceRange{.baseMipLevel = 1u, .mipLevelCount = 2u, .baseArrayLayer = 1u, .arrayLayerCount = 1u});
            },
            [](const BufData&, const RenderGraphContext&, RhiCommandList&) {});

        // Two consecutive ShaderRead passes on the same buffer: first transitions ShaderWrite->ShaderRead,
        // second emits NO redundant buffer barrier.
        struct EmptyData {};
        graph.AddPass<EmptyData>(
            "Reader1",
            QueueType::Compute,
            [&](PassBuilder& builder, EmptyData&) {
                builder.SetSideEffect(true);
                builder.Read(write1.buf, ResourceState::ShaderRead);
            },
            [](const EmptyData&, const RenderGraphContext&, RhiCommandList&) {});

        graph.AddPass<EmptyData>(
            "Reader2",
            QueueType::Compute,
            [&](PassBuilder& builder, EmptyData&) {
                builder.SetSideEffect(true);
                builder.Read(write1.buf, ResourceState::ShaderRead);
            },
            [](const EmptyData&, const RenderGraphContext&, RhiCommandList&) {});

        REQUIRE(graph.Compile());
        const auto& compiled = graph.GetCompiledPasses();
        REQUIRE(compiled.size() == 4u);

        // Pass 1 (ComputeWrite2): WAW buffer barrier ShaderWrite -> ShaderWrite + texture subresource barrier
        REQUIRE(compiled[1].preBarriers.bufferBarriers.size() == 1u);
        CHECK(compiled[1].preBarriers.bufferBarriers[0].beforeState == ResourceState::ShaderWrite);
        CHECK(compiled[1].preBarriers.bufferBarriers[0].afterState == ResourceState::ShaderWrite);

        REQUIRE(compiled[1].preBarriers.textureBarriers.size() == 1u);
        const TextureBarrier& tb = compiled[1].preBarriers.textureBarriers[0];
        CHECK(tb.beforeState == ResourceState::ShaderRead);
        CHECK(tb.afterState == ResourceState::ShaderWrite);
        CHECK(tb.baseMipLevel == 1u);
        CHECK(tb.mipLevelCount == 2u);
        CHECK(tb.baseArrayLayer == 1u);
        CHECK(tb.arrayLayerCount == 1u);

        // Pass 2 (Reader1): ShaderWrite -> ShaderRead
        REQUIRE(compiled[2].preBarriers.bufferBarriers.size() == 1u);
        CHECK(compiled[2].preBarriers.bufferBarriers[0].beforeState == ResourceState::ShaderWrite);
        CHECK(compiled[2].preBarriers.bufferBarriers[0].afterState == ResourceState::ShaderRead);

        // Pass 3 (Reader2): already ShaderRead -> zero redundant barriers
        CHECK(compiled[3].preBarriers.bufferBarriers.empty());

        // Epilogue: HistoryMipTex returns from ShaderWrite -> ShaderRead (finalState contract)
        REQUIRE(graph.GetEpilogueBarriers().textureBarriers.size() == 1u);
        CHECK(graph.GetEpilogueBarriers().textureBarriers[0].beforeState == ResourceState::ShaderWrite);
        CHECK(graph.GetEpilogueBarriers().textureBarriers[0].afterState == ResourceState::ShaderRead);
    }

    device.DestroyTexture(historyTex);
    CHECK(device.GetLiveResourceCount() == 0u);
}

TEST_CASE("RenderGraph tracks physical handle state across aliased transient resources in the same frame") {
    NullRhiDevice device;
    {
        RenderGraph graph(device);

        const TextureDesc transientDesc{
            .width = 256u,
            .height = 256u,
            .format = Format::R16G16B16A16_SFLOAT,
            .usage = TextureUsageFlags::ColorAttachment | TextureUsageFlags::Sampled,
            .debugName = "TransientRT",
        };
        const BufferDesc transientBufDesc{
            .size = 1024u,
            .usage = BufferUsageFlags::Storage,
            .debugName = "TransientBuf",
        };

        struct PassData {
            RGTextureHandle tex{};
            RGBufferHandle buf{};
        };

        // Pass 0 writes texA (ColorAttachment) and bufA (ShaderWrite)
        const auto& p0 = graph.AddPass<PassData>(
            "WriteA",
            QueueType::Graphics,
            [&](PassBuilder& b, PassData& d) {
                d.tex = b.CreateTexture(transientDesc);
                d.buf = b.CreateBuffer(transientBufDesc);
                d.tex = b.SetColorAttachment(d.tex);
                d.buf = b.Write(d.buf, ResourceState::ShaderWrite);
                b.SetSideEffect(true);
            },
            [](const PassData&, const RenderGraphContext&, RhiCommandList&) {});

        // Pass 1 reads texA (ShaderRead) and bufA (ShaderRead) -> lifetime of A ends at order 1
        graph.AddPass<PassData>(
            "ReadA",
            QueueType::Graphics,
            [&](PassBuilder& b, PassData&) {
                (void)b.Read(p0.tex, ResourceState::ShaderRead);
                (void)b.Read(p0.buf, ResourceState::ShaderRead);
                b.SetSideEffect(true);
            },
            [](const PassData&, const RenderGraphContext&, RhiCommandList&) {});

        // Pass 2 creates texB & bufB with matching descriptors -> aliases A's physical handles at order 2!
        const auto& p2 = graph.AddPass<PassData>(
            "WriteB",
            QueueType::Graphics,
            [&](PassBuilder& b, PassData& d) {
                d.tex = b.CreateTexture(transientDesc);
                d.buf = b.CreateBuffer(transientBufDesc);
                d.tex = b.SetColorAttachment(d.tex);
                d.buf = b.Write(d.buf, ResourceState::ShaderWrite);
                b.SetSideEffect(true);
            },
            [](const PassData&, const RenderGraphContext&, RhiCommandList&) {});

        // Pass 3 reads texB & bufB
        graph.AddPass<PassData>(
            "ReadB",
            QueueType::Graphics,
            [&](PassBuilder& b, PassData&) {
                (void)b.Read(p2.tex, ResourceState::ShaderRead);
                (void)b.Read(p2.buf, ResourceState::ShaderRead);
                b.SetSideEffect(true);
            },
            [](const PassData&, const RenderGraphContext&, RhiCommandList&) {});

        REQUIRE(graph.Compile());
        CHECK(graph.GetCompileStats().transientTexturesAllocated == 1u);
        CHECK(graph.GetCompileStats().transientTexturesReused == 1u);
        CHECK(graph.GetCompileStats().transientBuffersAllocated == 1u);
        CHECK(graph.GetCompileStats().transientBuffersReused == 1u);
        CHECK(graph.ResolveTexture(p0.tex) == graph.ResolveTexture(p2.tex));
        CHECK(graph.ResolveBuffer(p0.buf) == graph.ResolveBuffer(p2.buf));

        const auto& compiled = graph.GetCompiledPasses();
        REQUIRE(compiled.size() == 4u);

        // Pass 2 (WriteB) MUST transition from ShaderRead (A's last state), NOT Undefined!
        REQUIRE(compiled[2].preBarriers.textureBarriers.size() == 1u);
        CHECK(compiled[2].preBarriers.textureBarriers[0].texture == graph.ResolveTexture(p2.tex));
        CHECK(compiled[2].preBarriers.textureBarriers[0].beforeState == ResourceState::ShaderRead);
        CHECK(compiled[2].preBarriers.textureBarriers[0].afterState == ResourceState::ColorAttachment);

        REQUIRE(compiled[2].preBarriers.bufferBarriers.size() == 1u);
        CHECK(compiled[2].preBarriers.bufferBarriers[0].buffer == graph.ResolveBuffer(p2.buf));
        CHECK(compiled[2].preBarriers.bufferBarriers[0].beforeState == ResourceState::ShaderRead);
        CHECK(compiled[2].preBarriers.bufferBarriers[0].afterState == ResourceState::ShaderWrite);
    }
    CHECK(device.GetLiveResourceCount() == 0u);
}
