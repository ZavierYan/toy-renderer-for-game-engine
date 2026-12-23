#include <doctest/doctest.h>

#include <renderer/frame/deferred_deletion_queue.hpp>
#include <renderer/frame/frame_context.hpp>
#include <renderer/frame/frame_timeline.hpp>
#include <renderer/frame/thread_affinity.hpp>
#include <renderer/rhi/null_backend.hpp>

#include <atomic>
#include <cstdint>
#include <string>
#include <thread>
#include <vector>

using namespace renderer::frame;
using namespace renderer::rhi;

TEST_CASE("FrameTimeline advances monotonically and tracks GPU completion") {
    NullRhiDevice device(DeviceDesc{});
    {
        FrameTimeline timeline(device, "TestTimeline");
        CHECK(timeline.GetCurrentValue() == 0u);
        CHECK(timeline.GetCompletedValue() == 0u);
        CHECK(timeline.IsComplete(0u));
        CHECK_FALSE(timeline.IsComplete(1u));

        const uint64_t t1 = timeline.Advance();
        const uint64_t t2 = timeline.Advance();
        CHECK(t1 == 1u);
        CHECK(t2 == 2u);
        CHECK(timeline.GetCurrentValue() == 2u);
        CHECK_FALSE(timeline.IsComplete(t1));

        SubmitInfo submit{};
        submit.queue = QueueType::Graphics;
        submit.signalTimelines.push_back(timeline.MakeSignalOp(t1));
        device.Submit(submit);

        CHECK(timeline.GetCompletedValue() == 1u);
        CHECK(timeline.IsComplete(t1));
        CHECK_FALSE(timeline.IsComplete(t2));

        timeline.WaitFor(t1);
        CHECK(timeline.GetCompletedValue() == 1u);
    }
    CHECK(device.GetLiveResourceCount() == 0u);
}

TEST_CASE("DeferredDeletionQueue strictly reclaims only when completedTimeline >= retireTimeline and flushes all on shutdown") {
    NullRhiDevice device(DeviceDesc{});
    DeferredDeletionQueue queue(device);

    BufferHandle buf1 = device.CreateBuffer(BufferDesc{
        .size = 64,
        .usage = BufferUsageFlags::Vertex,
        .memoryUsage = MemoryUsage::GpuOnly,
        .debugName = "Buf1",
    });
    TextureHandle tex2 = device.CreateTexture(TextureDesc{
        .width = 4,
        .height = 4,
        .format = Format::R8G8B8A8_UNORM,
        .usage = TextureUsageFlags::Sampled,
        .debugName = "Tex2",
    });
    SamplerHandle samp3 = device.CreateSampler(SamplerDesc{.debugName = "Samp3"});
    CHECK(device.GetLiveResourceCount() == 3u);

    bool callbackRan = false;
    queue.Enqueue(buf1, 2u);
    queue.Enqueue(tex2, 4u);
    queue.Enqueue(samp3, 6u);
    queue.EnqueueCallback([&]() { callbackRan = true; }, 4u);
    CHECK(queue.GetPendingCount() == 4u);

    // Before timeline 2: nothing may be destroyed.
    CHECK(queue.Flush(1u) == 0u);
    CHECK(device.GetLiveResourceCount() == 3u);
    CHECK(queue.GetPendingCount() == 4u);
    CHECK_FALSE(callbackRan);

    // At timeline 2: only buf1 (retireTimeline == 2) is destroyed.
    CHECK(queue.Flush(2u) == 1u);
    CHECK(device.GetLiveResourceCount() == 2u);
    CHECK(queue.GetPendingCount() == 3u);
    CHECK_FALSE(callbackRan);

    // At timeline 3: still waiting for timeline 4.
    CHECK(queue.Flush(3u) == 0u);
    CHECK(device.GetLiveResourceCount() == 2u);

    // At timeline 4: tex2 and callback are reclaimed; samp3 stays alive.
    CHECK(queue.Flush(4u) == 2u);
    CHECK(device.GetLiveResourceCount() == 1u);
    CHECK(queue.GetPendingCount() == 1u);
    CHECK(callbackRan);

    // Shutdown FlushAll destroys remaining entries regardless of timeline.
    CHECK(queue.FlushAll() == 1u);
    CHECK(queue.GetPendingCount() == 0u);
    CHECK(device.GetLiveResourceCount() == 0u);
}

TEST_CASE("DeferredDeletionQueue supports thread-safe enqueue and UniqueResource RAII wrapper") {
    NullRhiDevice device(DeviceDesc{});
    {
        FrameTimeline timeline(device);
        DeferredDeletionQueue queue(device);

        const uint64_t t1 = timeline.Advance();
        CHECK(t1 == 1u);

        {
            UniqueBuffer scopedBuf(
                device.CreateBuffer(BufferDesc{
                    .size = 128,
                    .usage = BufferUsageFlags::Uniform,
                    .memoryUsage = MemoryUsage::CpuToGpu,
                    .debugName = "ScopedUBO",
                }),
                &queue,
                &timeline);
            CHECK(scopedBuf.IsValid());
            UniqueBuffer movedBuf = std::move(scopedBuf);
            CHECK_FALSE(scopedBuf.IsValid());
            CHECK(movedBuf.IsValid());
            CHECK(device.GetLiveResourceCount() == 2u); // timeline + buffer
        }

        // Buffer is now retired at timeline 1, not yet destroyed.
        CHECK(queue.GetPendingCount() == 1u);
        CHECK(device.GetLiveResourceCount() == 2u);

        // Concurrent worker enqueueing.
        constexpr int kWorkerBuffers = 16;
        std::vector<BufferHandle> workerBuffers;
        workerBuffers.reserve(kWorkerBuffers);
        for (int i = 0; i < kWorkerBuffers; ++i) {
            workerBuffers.push_back(device.CreateBuffer(BufferDesc{
                .size = 32,
                .usage = BufferUsageFlags::Storage,
                .memoryUsage = MemoryUsage::GpuOnly,
            }));
        }

        std::thread worker([&]() {
            for (const BufferHandle h : workerBuffers) {
                queue.Enqueue(h, 2u);
            }
        });
        worker.join();

        CHECK(queue.GetPendingCount() == static_cast<size_t>(1 + kWorkerBuffers));
        CHECK(queue.Flush(1u) == 1u);
        CHECK(queue.GetPendingCount() == static_cast<size_t>(kWorkerBuffers));

        CHECK(queue.Flush(2u) == static_cast<size_t>(kWorkerBuffers));
        CHECK(queue.GetPendingCount() == 0u);
    }
    CHECK(device.GetLiveResourceCount() == 0u);
}

TEST_CASE("FrameContextRing rotates FramesInFlight=2 slots, reclaims deletions, and shuts down cleanly") {
    NullRhiDevice device(DeviceDesc{});
    {
        FrameTimeline timeline(device);
        DeferredDeletionQueue queue(device);
        FrameContextRing ring(device, timeline, queue, FrameContextDesc{.framesInFlight = 2u, .workerCount = 2u});

        CHECK(ring.GetFramesInFlight() == 2u);
        CHECK(ring.GetWorkerCount() == 2u);

        // Frame 1 -> slot 0, timeline 1
        FrameContext& f1 = ring.BeginFrame();
        CHECK(f1.slotIndex == 0u);
        CHECK(f1.frameTimelineValue == 1u);
        RhiCommandList* cmd1 = f1.GetThreadContext(0u).AllocateCommandList();
        REQUIRE(cmd1 != nullptr);
        cmd1->Begin();
        cmd1->End();

        BufferHandle retiredInFrame1 = device.CreateBuffer(BufferDesc{
            .size = 64,
            .usage = BufferUsageFlags::Vertex,
            .memoryUsage = MemoryUsage::GpuOnly,
        });
        queue.Enqueue(retiredInFrame1, f1.frameTimelineValue);

        SubmitInfo s1{};
        s1.queue = QueueType::Graphics;
        s1.commandLists = {cmd1};
        s1.signalTimelines.push_back(timeline.MakeSignalOp(f1.frameTimelineValue));
        device.Submit(s1);

        // Frame 2 -> slot 1, timeline 2 (flushes completed timeline 1)
        FrameContext& f2 = ring.BeginFrame();
        CHECK(f2.slotIndex == 1u);
        CHECK(f2.frameTimelineValue == 2u);
        CHECK(queue.GetPendingCount() == 0u);

        RhiCommandList* cmd2 = f2.GetThreadContext(1u).AllocateCommandList();
        REQUIRE(cmd2 != nullptr);
        cmd2->Begin();
        cmd2->End();

        SubmitInfo s2{};
        s2.queue = QueueType::Graphics;
        s2.commandLists = {cmd2};
        s2.signalTimelines.push_back(timeline.MakeSignalOp(f2.frameTimelineValue));
        device.Submit(s2);

        // Frame 3 -> wraps back to slot 0, timeline 3
        FrameContext& f3 = ring.BeginFrame();
        CHECK(f3.slotIndex == 0u);
        CHECK(f3.frameTimelineValue == 3u);

        ring.Shutdown();
        CHECK(device.GetWaitIdleCount() >= 1u);
    }
    CHECK(device.GetLiveResourceCount() == 0u);
}

TEST_CASE("Debug thread-affinity contract detects off-owner-thread calls") {
    NullRhiDevice device(DeviceDesc{});
    FrameTimeline timeline(device);
    DeferredDeletionQueue queue(device);
    FrameContextRing ring(device, timeline, queue);

    std::atomic<int> violationCount{0};
    std::string lastViolationContext;
    ScopedThreadAffinityViolationHandler handler([&](std::string_view ctx) {
        ++violationCount;
        lastViolationContext = std::string(ctx);
    });

    // Owner thread call succeeds without violation.
    (void)timeline.Advance();
    CHECK(violationCount.load() == 0);

    // Off-owner thread calls trigger violation when RENDERER_ENABLE_THREAD_ASSERTIONS == 1.
    std::thread wrongThread([&]() {
        (void)timeline.Advance();
        (void)ring.BeginFrame();
    });
    wrongThread.join();

#if defined(RENDERER_ENABLE_THREAD_ASSERTIONS) && RENDERER_ENABLE_THREAD_ASSERTIONS
    CHECK(violationCount.load() >= 2);
    CHECK_FALSE(lastViolationContext.empty());
#else
    CHECK(violationCount.load() == 0);
#endif

    ring.Shutdown();
}
