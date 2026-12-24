#include <doctest/doctest.h>

#include <renderer/graph/render_graph.hpp>
#include <renderer/profiling/frame_stats.hpp>
#include <renderer/profiling/gpu_profiler.hpp>
#include <renderer/profiling/profiler_hooks.hpp>
#include <renderer/rhi/null_backend.hpp>

#include <string>
#include <vector>

namespace {

using namespace renderer;
using namespace renderer::rhi;

} // namespace

TEST_CASE("CommandListStats tracks draw/dispatch/bind/barrier counts and resets on Begin") {
    NullRhiDevice device;
    auto pool = device.CreateCommandPool(QueueType::Graphics);
    REQUIRE(pool != nullptr);

    RhiCommandList* cmd = pool->AllocateCommandList();
    REQUIRE(cmd != nullptr);

    cmd->Begin();
    CHECK(cmd->GetStats().drawCalls == 0u);
    CHECK(cmd->GetStats().dispatchCalls == 0u);
    CHECK(cmd->GetStats().pipelineBinds == 0u);
    CHECK(cmd->GetStats().descriptorSetBinds == 0u);
    CHECK(cmd->GetStats().barriers == 0u);
    CHECK(cmd->GetStats().renderPassScopes == 0u);

    RenderingScopeDesc scope{};
    scope.renderAreaWidth = 64u;
    scope.renderAreaHeight = 64u;
    cmd->BeginRendering(scope);
    cmd->BindPipeline(PipelineHandle{1u, 1u});
    cmd->BindDescriptorSet(PipelineLayoutHandle{1u, 1u}, 0u, DescriptorSetHandle{1u, 1u});
    cmd->BindDescriptorSet(PipelineLayoutHandle{1u, 1u}, 2u, DescriptorSetHandle{2u, 1u});
    cmd->Draw(3u, 1u);
    cmd->DrawIndexed(36u, 2u);
    cmd->EndRendering();

    BarrierBatch batch{};
    batch.textureBarriers.push_back(TextureBarrier{});
    batch.bufferBarriers.push_back(BufferBarrier{});
    cmd->PipelineBarrier(batch);
    cmd->Dispatch(4u, 4u, 1u);
    cmd->End();

    const CommandListStats& stats = cmd->GetStats();
    CHECK(stats.renderPassScopes == 1u);
    CHECK(stats.pipelineBinds == 1u);
    CHECK(stats.descriptorSetBinds == 2u);
    CHECK(stats.drawCalls == 2u);
    CHECK(stats.dispatchCalls == 1u);
    CHECK(stats.barriers == 2u);
    CHECK(stats.verticesSubmitted == 3u + 72u);
    CHECK(stats.trianglesSubmitted == 1u + 24u);

    // Calling Begin() resets local stats for the next recording.
    cmd->Begin();
    CHECK(cmd->GetStats().drawCalls == 0u);
    CHECK(cmd->GetStats().barriers == 0u);
    CHECK(cmd->GetStats().trianglesSubmitted == 0u);
    cmd->End();
}

TEST_CASE("GpuProfiler performs zero-stall per-slot timestamp readback") {
    DiagnosticSink diagnostics;
    NullRhiDevice device(DeviceDesc{.diagnostics = &diagnostics});

    DeviceCapabilities caps = device.GetCapabilities();
    caps.supportsTimestampQueries = true;
    caps.timestampPeriodNs = 1000.0f; // 1 microsecond per tick -> 100 ticks = 0.1 ms
    device.SetCapabilitiesForTesting(caps);

    auto cmdPool = device.CreateCommandPool(QueueType::Graphics);
    const TimelineSemaphoreHandle timeline = device.CreateTimelineSemaphore(0u, "TestTimeline");

    {
        GpuProfiler profiler(device, GpuProfilerConfig{
            .framesInFlight = 2u,
            .maxTimestampsPerFrame = 256u,
            .enabled = true,
            .diagnostics = &diagnostics,
        });
        REQUIRE(profiler.IsActive());
        CHECK(device.GetLiveResourceCount() == 3u); // 2 QueryPools + 1 TimelineSemaphore

        // Frame 1 (slot 0, timeline=1, completed=0): no prior slot data yet.
        {
            RhiCommandList* cmd = cmdPool->AllocateCommandList();
            cmd->Begin();
            profiler.BeginFrame(0u, 1u, device.GetTimelineValue(timeline), *cmd);
            CHECK(profiler.GetLastResults().empty());

            const uint32_t s0 = profiler.BeginPass(*cmd, "MainForwardPass");
            const uint32_t s1 = profiler.BeginPass(*cmd, "ShadowSubPass"); // nested scope
            profiler.EndPass(*cmd, s1);
            profiler.EndPass(*cmd, s0);

            const uint32_t s2 = profiler.BeginPass(*cmd, "PostProcessPass");
            profiler.EndPass(*cmd, s2);
            cmd->End();

            SubmitInfo submit{};
            submit.commandLists = {cmd};
            submit.signalTimelines.push_back(TimelineSubmitOp{timeline, 1u});
            device.Submit(submit);
        }

        // Frame 2 (slot 1, timeline=2, completed=1): slot 1 has not been submitted before.
        {
            cmdPool->Reset();
            RhiCommandList* cmd = cmdPool->AllocateCommandList();
            cmd->Begin();
            profiler.BeginFrame(1u, 2u, device.GetTimelineValue(timeline), *cmd);
            CHECK(profiler.GetLastResults().empty());

            const uint32_t s0 = profiler.BeginPass(*cmd, "MainForwardPass");
            profiler.EndPass(*cmd, s0);
            cmd->End();

            SubmitInfo submit{};
            submit.commandLists = {cmd};
            submit.signalTimelines.push_back(TimelineSubmitOp{timeline, 2u});
            device.Submit(submit);
        }

        // Frame 3 (slot 0, timeline=3, completed=2): slot 0 (submitted at timeline=1) is complete!
        // NullRhiDevice increments timestamp by 100 ticks per WriteTimestamp:
        //   MainForwardPass: start=1100, ShadowSubPass: start=1200, end=1300 (100 ticks = 0.1ms),
        //   MainForwardPass: end=1400 (300 ticks = 0.3ms),
        //   PostProcessPass: start=1500, end=1600 (100 ticks = 0.1ms).
        {
            cmdPool->Reset();
            RhiCommandList* cmd = cmdPool->AllocateCommandList();
            cmd->Begin();
            profiler.BeginFrame(0u, 3u, device.GetTimelineValue(timeline), *cmd);
            cmd->End();

            const auto& results = profiler.GetLastResults();
            REQUIRE(results.size() == 3u);
            CHECK(results[0].name == "MainForwardPass");
            CHECK(results[0].depth == 0u);
            CHECK(results[0].durationMs == doctest::Approx(0.3));
            CHECK(results[1].name == "ShadowSubPass");
            CHECK(results[1].depth == 1u);
            CHECK(results[1].durationMs == doctest::Approx(0.1));
            CHECK(results[2].name == "PostProcessPass");
            CHECK(results[2].depth == 0u);
            CHECK(results[2].durationMs == doctest::Approx(0.1));
            // Total GPU time sums top-level (depth == 0) scopes without double-counting nested scopes.
            CHECK(profiler.GetLastTotalGpuMs() == doctest::Approx(0.4));
            CHECK(profiler.GetLastResolvedTimelineValue() == 1u);
        }
    }

    device.DestroyTimelineSemaphore(timeline);
    CHECK(device.GetLiveResourceCount() == 0u);
}

TEST_CASE("GpuProfiler silently degrades when timestamps unsupported or disabled") {
    uint32_t diagCount = 0u;
    DiagnosticSink diagnostics([&](const DiagnosticMessage&) {
        ++diagCount;
    });

    NullRhiDevice device(DeviceDesc{.diagnostics = &diagnostics});
    DeviceCapabilities caps = device.GetCapabilities();
    caps.supportsTimestampQueries = false;
    device.SetCapabilitiesForTesting(caps);

    auto cmdPool = device.CreateCommandPool(QueueType::Graphics);

    GpuProfiler profiler(device, GpuProfilerConfig{
        .framesInFlight = 2u,
        .maxTimestampsPerFrame = 256u,
        .enabled = true,
        .diagnostics = &diagnostics,
    });

    CHECK_FALSE(profiler.IsActive());
    CHECK(device.GetLiveResourceCount() == 0u);

    RhiCommandList* cmd = cmdPool->AllocateCommandList();
    cmd->Begin();
    profiler.BeginFrame(0u, 1u, 0u, *cmd);
    const uint32_t scope = profiler.BeginPass(*cmd, "MainForwardPass");
    CHECK(scope == GpuProfiler::kInvalidScope);
    profiler.EndPass(*cmd, scope);
    cmd->End();

    CHECK(profiler.GetLastResults().empty());
    CHECK(profiler.GetLastTotalGpuMs() == 0.0);
    CHECK(diagCount == 0u);
}

TEST_CASE("GpuProfiler warns once and truncates cleanly on timestamp capacity overflow") {
    uint32_t warnCount = 0u;
    DiagnosticSink diagnostics([&](const DiagnosticMessage& msg) {
        if (msg.subsystem == DiagnosticSubsystem::Profiler && msg.severity == DiagnosticSeverity::Warn) {
            ++warnCount;
        }
    });

    NullRhiDevice device(DeviceDesc{.diagnostics = &diagnostics});
    auto cmdPool = device.CreateCommandPool(QueueType::Graphics);

    GpuProfiler profiler(device, GpuProfilerConfig{
        .framesInFlight = 1u,
        .maxTimestampsPerFrame = 4u, // room for only 2 scopes
        .enabled = true,
        .diagnostics = &diagnostics,
    });
    REQUIRE(profiler.IsActive());

    RhiCommandList* cmd = cmdPool->AllocateCommandList();
    cmd->Begin();
    profiler.BeginFrame(0u, 1u, 0u, *cmd);

    const uint32_t s0 = profiler.BeginPass(*cmd, "Pass0");
    profiler.EndPass(*cmd, s0);
    const uint32_t s1 = profiler.BeginPass(*cmd, "Pass1");
    profiler.EndPass(*cmd, s1);

    // Next two scopes overflow capacity -> return kInvalidScope and emit a single warning.
    const uint32_t s2 = profiler.BeginPass(*cmd, "Pass2");
    const uint32_t s3 = profiler.BeginPass(*cmd, "Pass3");
    CHECK(s2 == GpuProfiler::kInvalidScope);
    CHECK(s3 == GpuProfiler::kInvalidScope);
    profiler.EndPass(*cmd, s2);
    profiler.EndPass(*cmd, s3);
    cmd->End();

    CHECK(warnCount == 1u);
}

TEST_CASE("RenderGraph auto-wraps passes with Debug Labels and GpuProfiler scopes") {
    RENDERER_PROFILE_FRAME();

    NullRhiDevice device;
    DeviceCapabilities caps = device.GetCapabilities();
    caps.supportsTimestampQueries = true;
    caps.timestampPeriodNs = 1000.0f;
    device.SetCapabilitiesForTesting(caps);

    auto cmdPool = device.CreateCommandPool(QueueType::Graphics);
    const TimelineSemaphoreHandle timeline = device.CreateTimelineSemaphore(0u);
    const TextureHandle swapchainImage = device.CreateTexture(TextureDesc{
        .width = 128u,
        .height = 128u,
        .format = Format::B8G8R8A8_SRGB,
        .usage = TextureUsageFlags::ColorAttachment,
        .debugName = "SwapchainImage",
    });

    {
        GpuProfiler profiler(device, GpuProfilerConfig{
            .framesInFlight = 2u,
            .maxTimestampsPerFrame = 256u,
            .enabled = true,
        });
        RenderGraph graph(device);
        FrameStats frameStats;

        for (uint64_t frame = 1u; frame <= 3u; ++frame) {
            const uint32_t slot = static_cast<uint32_t>((frame - 1u) % 2u);
            cmdPool->Reset();
            RhiCommandList* cmd = cmdPool->AllocateCommandList();

            graph.Reset();
            const RGTextureHandle hdr = graph.CreateTexture(TextureDesc{
                .width = 128u,
                .height = 128u,
                .format = Format::R16G16B16A16_SFLOAT,
                .usage = TextureUsageFlags::ColorAttachment | TextureUsageFlags::Sampled,
                .debugName = "SceneColorHDR",
            });
            const RGTextureHandle swap = graph.ImportTexture(
                swapchainImage,
                TextureDesc{
                    .width = 128u,
                    .height = 128u,
                    .format = Format::B8G8R8A8_SRGB,
                    .usage = TextureUsageFlags::ColorAttachment,
                },
                ResourceState::Undefined,
                ResourceState::Present);

            struct PassData {
                RGTextureHandle color;
            };
            (void)graph.AddPass<PassData>(
                "MainForwardPass",
                QueueType::Graphics,
                [&](PassBuilder& b, PassData& d) {
                    d.color = b.SetColorAttachment(hdr, RGColorAttachmentDesc{});
                },
                [](const PassData&, const RenderGraphContext&, RhiCommandList& c) {
                    RENDERER_PROFILE_ZONE("MainForwardPass_Inner");
                    c.DrawIndexed(36u, 1u);
                });

            (void)graph.AddPass<PassData>(
                "PostProcessPass",
                QueueType::Graphics,
                [&](PassBuilder& b, PassData& d) {
                    (void)b.Read(hdr, ResourceState::ShaderRead);
                    d.color = b.SetColorAttachment(swap, RGColorAttachmentDesc{});
                    b.SetSideEffect(true);
                },
                [](const PassData&, const RenderGraphContext&, RhiCommandList& c) {
                    c.Draw(3u, 1u);
                });

            REQUIRE(graph.Compile());
            CHECK(graph.FormatActivePassList() == "MainForwardPass, PostProcessPass");

            cmd->Begin();
            profiler.BeginFrame(slot, frame, device.GetTimelineValue(timeline), *cmd);
            graph.Execute(*cmd, &profiler);
            cmd->End();

            frameStats.BeginFrame(frame, 8.0);
            frameStats.AddCommandListStats(cmd->GetStats());
            frameStats.SetRenderGraphStats(graph.GetCompileStats());
            frameStats.SetGpuTimings(profiler.GetLastResults(), profiler.GetLastTotalGpuMs());

            SubmitInfo submit{};
            submit.commandLists = {cmd};
            submit.signalTimelines.push_back(TimelineSubmitOp{timeline, frame});
            device.Submit(submit);
        }

        // Verify recorded commands contain matching Debug Labels and Timestamp writes.
        REQUIRE(!device.GetSubmissions().empty());
        const auto& cmds = device.GetSubmissions().back().commands;
        uint32_t beginLabels = 0u;
        uint32_t endLabels = 0u;
        uint32_t timestamps = 0u;
        for (const auto& c : cmds) {
            if (c.type == NullCommandType::BeginDebugLabel) {
                ++beginLabels;
            } else if (c.type == NullCommandType::EndDebugLabel) {
                ++endLabels;
            } else if (c.type == NullCommandType::WriteTimestamp) {
                ++timestamps;
            }
        }
        CHECK(beginLabels == 2u);
        CHECK(endLabels == 2u);
        CHECK(timestamps == 4u);

        // Verify FrameProfileSnapshot aggregated stats + resolved GPU pass timings.
        const FrameProfileSnapshot snap = frameStats.BuildSnapshot();
        CHECK(snap.frameIndex == 3u);
        CHECK(snap.fps == doctest::Approx(125.0));
        CHECK(snap.drawCalls == 2u);
        CHECK(snap.renderPassScopes == 2u);
        CHECK(snap.renderGraphCompiledPasses == 2u);
        CHECK(snap.renderGraphCulledPasses == 0u);
        CHECK(snap.FindGpuPassMs("MainForwardPass") == doctest::Approx(0.1));
        CHECK(snap.FindGpuPassMs("PostProcessPass") == doctest::Approx(0.1));
        CHECK(snap.gpuTotalMs == doctest::Approx(0.2));

        const std::string summary = snap.FormatSummary();
        CHECK(summary.find("MainForwardPass") != std::string::npos);
        CHECK(summary.find("PostProcessPass") != std::string::npos);
        CHECK(summary.find("FrameProfileSnapshot") != std::string::npos);
    }

    device.DestroyTexture(swapchainImage);
    device.DestroyTimelineSemaphore(timeline);
    CHECK(device.GetLiveResourceCount() == 0u);
}

TEST_CASE("Parallel RenderGraph::Execute records deterministic GpuProfiler scopes and guards worker command lists") {
    NullRhiDevice device;
    DeviceCapabilities caps = device.GetCapabilities();
    caps.supportsTimestampQueries = true;
    caps.timestampPeriodNs = 1000.0f;
    device.SetCapabilitiesForTesting(caps);

    class MultiWorkerScheduler final : public TaskScheduler {
    public:
        explicit MultiWorkerScheduler(uint32_t workers) : workerCount_(workers) {}
        void ParallelFor(uint32_t count, const ParallelForFn& fn) override {
            for (uint32_t i = 0u; i < count; ++i) {
                fn(i, i % workerCount_);
            }
        }
        [[nodiscard]] uint32_t GetWorkerCount() const noexcept override { return workerCount_; }
    private:
        uint32_t workerCount_ = 2u;
    };

    MultiWorkerScheduler twoWorkers(2u);
    auto pool0 = device.CreateCommandPool(QueueType::Graphics);
    auto pool1 = device.CreateCommandPool(QueueType::Graphics);
    const TimelineSemaphoreHandle timeline = device.CreateTimelineSemaphore(0u);

    {
        GpuProfiler profiler(device, GpuProfilerConfig{
            .framesInFlight = 2u,
            .maxTimestampsPerFrame = 64u,
            .enabled = true,
        });
        RenderGraph graph(device, nullptr, &twoWorkers);

        struct EmptyData {};
        for (uint64_t frame = 1u; frame <= 3u; ++frame) {
            const uint32_t slot = static_cast<uint32_t>((frame - 1u) % 2u);
            pool0->Reset();
            pool1->Reset();
            RhiCommandList* cmd0 = pool0->AllocateCommandList();
            RhiCommandList* cmd1 = pool1->AllocateCommandList();

            graph.Reset();
            (void)graph.AddPass<EmptyData>(
                "ParallelPassA",
                QueueType::Graphics,
                [](PassBuilder& b, EmptyData&) { b.SetSideEffect(true); },
                [](const EmptyData&, const RenderGraphContext&, RhiCommandList& c) { c.Draw(3u, 1u); });
            (void)graph.AddPass<EmptyData>(
                "ParallelPassB",
                QueueType::Graphics,
                [](PassBuilder& b, EmptyData&) { b.SetSideEffect(true); },
                [](const EmptyData&, const RenderGraphContext&, RhiCommandList& c) { c.Draw(6u, 1u); });
            REQUIRE(graph.Compile());

            cmd0->Begin();
            cmd1->Begin();
            profiler.BeginFrame(slot, frame, device.GetTimelineValue(timeline), *cmd0);

            RhiCommandList* cmdLists[2] = {cmd0, cmd1};
            graph.Execute(std::span<RhiCommandList*>(cmdLists, 2u), &profiler);

            cmd0->End();
            cmd1->End();

            SubmitInfo submit{};
            submit.commandLists = {cmd0, cmd1};
            submit.signalTimelines.push_back(TimelineSubmitOp{timeline, frame});
            device.Submit(submit);
        }

        // Frame 3 resolved slot 0 (Frame 1) -> both parallel passes must have non-zero GPU timings!
        const auto& results = profiler.GetLastResults();
        REQUIRE(results.size() == 2u);
        CHECK(results[0].name == "ParallelPassA");
        CHECK(results[0].durationMs == doctest::Approx(0.1));
        CHECK(results[1].name == "ParallelPassB");
        CHECK(results[1].durationMs == doctest::Approx(0.1));

        // When workerCount > cmdCount (or cmdCount < passCount), Execute safely falls back to cmdLists[0].
        MultiWorkerScheduler fourWorkers(4u);
        graph.SetTaskScheduler(&fourWorkers);
        pool0->Reset();
        pool1->Reset();
        RhiCommandList* cmd0 = pool0->AllocateCommandList();
        RhiCommandList* cmd1 = pool1->AllocateCommandList();
        cmd0->Begin();
        cmd1->Begin();
        RhiCommandList* cmdLists[2] = {cmd0, cmd1};
        graph.Execute(std::span<RhiCommandList*>(cmdLists, 2u), &profiler);
        cmd0->End();
        cmd1->End();
        CHECK(cmd0->GetStats().drawCalls == 2u);
        CHECK(cmd1->GetStats().drawCalls == 0u);
    }

    device.DestroyTimelineSemaphore(timeline);
    CHECK(device.GetLiveResourceCount() == 0u);
}
