#include <doctest/doctest.h>

#include <renderer/frame/linear_upload_buffer.hpp>
#include <renderer/frame/upload_manager.hpp>
#include <renderer/rhi/diagnostics.hpp>
#include <renderer/rhi/null_backend.hpp>

#include <atomic>
#include <cstring>
#include <thread>
#include <vector>

using namespace renderer;
using namespace renderer::frame;
using namespace renderer::rhi;

TEST_CASE("LinearUploadBuffer performs hardware-aligned bump allocations and resets for reuse") {
    DiagnosticSink sink;
    size_t errorCount = 0;
    sink.SetCallback([&](const DiagnosticMessage& msg) {
        if (msg.severity == DiagnosticSeverity::Error) {
            ++errorCount;
        }
    });

    {
        NullRhiDevice device(DeviceDesc{.diagnostics = &sink});
        const DeviceCapabilities caps = device.GetCapabilities();
        REQUIRE(caps.minUniformBufferOffsetAlignment >= 1u);
        REQUIRE(caps.minStorageBufferOffsetAlignment >= 1u);

        LinearUploadBuffer linear(device, 2048u, "TestLinear");
        CHECK(linear.GetPageCount() == 0u);
        CHECK(linear.GetUsedBytes() == 0u);

        // Zero-size allocation returns invalid
        CHECK_FALSE(linear.Allocate(0u, 16u).IsValid());

        // First uniform allocation at offset 0
        const LinearAllocation u0 = linear.AllocateUniform(37u);
        REQUIRE(u0.IsValid());
        CHECK(u0.offset == 0u);
        CHECK(u0.size == 37u);
        CHECK(linear.GetPageCount() == 1u);

        // Second uniform allocation must be aligned to minUniformBufferOffsetAlignment
        const LinearAllocation u1 = linear.AllocateUniform(24u);
        REQUIRE(u1.IsValid());
        CHECK(u1.buffer == u0.buffer);
        CHECK(u1.offset % caps.minUniformBufferOffsetAlignment == 0u);
        CHECK(u1.offset >= u0.offset + u0.size);

        // Storage allocation must be aligned to minStorageBufferOffsetAlignment
        const LinearAllocation s0 = linear.AllocateStorage(100u);
        REQUIRE(s0.IsValid());
        CHECK(s0.buffer == u0.buffer);
        CHECK(s0.offset % caps.minStorageBufferOffsetAlignment == 0u);
        CHECK(s0.offset >= u1.offset + u1.size);

        // Write into persistently mapped pointers and verify non-overlapping storage
        std::memset(u0.mappedPtr, 0xAA, static_cast<size_t>(u0.size));
        std::memset(u1.mappedPtr, 0xBB, static_cast<size_t>(u1.size));
        CHECK(static_cast<const uint8_t*>(u0.mappedPtr)[0] == 0xAA);
        CHECK(static_cast<const uint8_t*>(u1.mappedPtr)[0] == 0xBB);

        // Exceeding page capacity allocates a second page
        const LinearAllocation big = linear.Allocate(1900u, 16u);
        REQUIRE(big.IsValid());
        CHECK(big.buffer != u0.buffer);
        CHECK(big.offset == 0u);
        CHECK(linear.GetPageCount() == 2u);

        // Reset reuses existing pages starting from offset 0 without allocating new buffers
        linear.Reset();
        CHECK(linear.GetUsedBytes() == 0u);
        CHECK(linear.GetPageCount() == 2u);

        const LinearAllocation reused = linear.AllocateUniform(64u);
        REQUIRE(reused.IsValid());
        CHECK(reused.buffer == u0.buffer);
        CHECK(reused.offset == 0u);
        CHECK(linear.GetPageCount() == 2u);
    }

    CHECK(errorCount == 0u);
}

TEST_CASE("UploadManager supports concurrent enqueue, frame-start recording, and timeline reclamation") {
    DiagnosticSink sink;
    size_t errorCount = 0;
    sink.SetCallback([&](const DiagnosticMessage& msg) {
        if (msg.severity == DiagnosticSeverity::Error) {
            ++errorCount;
        }
    });

    {
        NullRhiDevice device(DeviceDesc{.diagnostics = &sink});

        // Create GPU-only destination buffers and a texture
        constexpr size_t kThreadCount = 4;
        constexpr size_t kUploadsPerThread = 8;
        std::vector<BufferHandle> dstBuffers;
        dstBuffers.reserve(kThreadCount);
        for (size_t i = 0; i < kThreadCount; ++i) {
            dstBuffers.push_back(device.CreateBuffer(BufferDesc{
                .size = 4096u,
                .usage = BufferUsageFlags::Vertex | BufferUsageFlags::TransferDst,
                .memoryUsage = MemoryUsage::GpuOnly,
                .debugName = "DstVertexBuffer",
            }));
        }

        TextureHandle dstTexture = device.CreateTexture(TextureDesc{
            .width = 16,
            .height = 16,
            .format = Format::R8G8B8A8_SRGB,
            .usage = TextureUsageFlags::Sampled | TextureUsageFlags::TransferDst,
            .memoryUsage = MemoryUsage::GpuOnly,
            .debugName = "DstAlbedoTexture",
        });

        // Small chunk size (1024 B) so multiple chunks are exercised
        UploadManager uploader(device, 1024u, "TestUploader");

        // Invalid uploads return 0
        CHECK(uploader.EnqueueBufferUpload(BufferHandle{}, 0u, nullptr, 0u) == 0u);
        CHECK(uploader.EnqueueTextureUpload(TextureHandle{}, 0u, 0u, Format::R8G8B8A8_UNORM, nullptr, 0u) == 0u);

        // Concurrent enqueue from background threads
        std::atomic<size_t> successfulTickets{0};
        std::vector<std::thread> workers;
        workers.reserve(kThreadCount);
        for (size_t t = 0; t < kThreadCount; ++t) {
            workers.emplace_back([&, t]() {
                std::vector<uint8_t> payload(128u, static_cast<uint8_t>(t + 1u));
                for (size_t k = 0; k < kUploadsPerThread; ++k) {
                    const uint64_t ticket = uploader.EnqueueBufferUpload(
                        dstBuffers[t],
                        k * 128u,
                        payload.data(),
                        payload.size(),
                        ResourceState::VertexBuffer);
                    if (ticket != 0u) {
                        successfulTickets.fetch_add(1u, std::memory_order_relaxed);
                    }
                }
            });
        }
        for (std::thread& worker : workers) {
            worker.join();
        }

        REQUIRE(successfulTickets.load() == kThreadCount * kUploadsPerThread);

        // Also enqueue a 16x16 RGBA8 texture upload (1024 bytes)
        std::vector<uint8_t> texels(16u * 16u * 4u, 0xFFu);
        const uint64_t texTicket = uploader.EnqueueTextureUpload(
            dstTexture,
            16u,
            16u,
            Format::R8G8B8A8_SRGB,
            texels.data(),
            texels.size(),
            0u,
            0u,
            ResourceState::ShaderRead);
        CHECK(texTicket != 0u);
        CHECK(uploader.GetPendingUploadCount() == kThreadCount * kUploadsPerThread + 1u);
        CHECK(uploader.GetActiveChunkCount() >= 2u);

        // Frame 1: record all pending uploads at submitTimeline = 10
        auto cmdPool = device.CreateCommandPool(QueueType::Graphics);
        RhiCommandList* cmd = cmdPool->AllocateCommandList();
        cmd->Begin();
        const size_t recordedCount = uploader.RecordPendingUploads(*cmd, 10u);
        cmd->End();

        CHECK(recordedCount == kThreadCount * kUploadsPerThread + 1u);
        CHECK(uploader.GetPendingUploadCount() == 0u);
        CHECK(uploader.GetActiveChunkCount() == 0u);
        const size_t inFlightAfterFrame1 = uploader.GetInFlightChunkCount();
        CHECK(inFlightAfterFrame1 >= 2u);

        device.Submit(SubmitInfo{
            .queue = QueueType::Graphics,
            .commandLists = {cmd},
        });

        REQUIRE(device.GetSubmissions().size() == 1u);
        const auto& cmds = device.GetSubmissions()[0].commands;
        size_t copyBufferCount = 0;
        size_t copyTextureCount = 0;
        size_t barrierCount = 0;
        for (const NullRecordedCommand& recorded : cmds) {
            if (recorded.type == NullCommandType::CopyBuffer) {
                ++copyBufferCount;
            } else if (recorded.type == NullCommandType::CopyBufferToTexture) {
                ++copyTextureCount;
                CHECK(recorded.dstTexture == dstTexture);
                CHECK(recorded.extentWidth == 16u);
                CHECK(recorded.extentHeight == 16u);
            } else if (recorded.type == NullCommandType::PipelineBarrier) {
                ++barrierCount;
            }
        }
        CHECK(copyBufferCount == kThreadCount * kUploadsPerThread);
        CHECK(copyTextureCount == 1u);
        CHECK(barrierCount == 2u); // pre-copy texture barrier + post-copy buffer/texture barrier

        // Timeline < 10 must NOT reclaim chunks
        CHECK(uploader.Reclaim(9u) == 0u);
        CHECK(uploader.GetInFlightChunkCount() == inFlightAfterFrame1);
        CHECK(uploader.GetFreeChunkCount() == 0u);

        // Timeline == 10 reclaims all chunks back to free ring
        CHECK(uploader.Reclaim(10u) == inFlightAfterFrame1);
        CHECK(uploader.GetInFlightChunkCount() == 0u);
        CHECK(uploader.GetFreeChunkCount() == inFlightAfterFrame1);

        // Next upload reuses freed staging chunk without creating new GPU buffers
        const size_t totalChunksBeforeReuse = uploader.GetTotalChunkCount();
        std::vector<uint8_t> smallPayload(64u, 0x42u);
        CHECK(uploader.EnqueueBufferUpload(dstBuffers[0], 0u, smallPayload) != 0u);
        CHECK(uploader.GetTotalChunkCount() == totalChunksBeforeReuse);
        CHECK(uploader.GetFreeChunkCount() == inFlightAfterFrame1 - 1u);

        // FlushAndWait with a TimelineSemaphore submits, signals, waits, and reclaims
        TimelineSemaphoreHandle sem = device.CreateTimelineSemaphore(10u, "UploadTimeline");
        uploader.FlushAndWait(sem);
        CHECK(device.GetTimelineValue(sem) == 11u);
        CHECK(uploader.GetPendingUploadCount() == 0u);
        CHECK(uploader.GetInFlightChunkCount() == 0u);
        CHECK(uploader.GetFreeChunkCount() == totalChunksBeforeReuse);

        // FlushAndWait without a TimelineSemaphore falls back to WaitIdle
        CHECK(uploader.EnqueueBufferUpload(dstBuffers[0], 64u, smallPayload) != 0u);
        const uint64_t waitIdleBefore = device.GetWaitIdleCount();
        uploader.FlushAndWait();
        CHECK(device.GetWaitIdleCount() == waitIdleBefore + 1u);
        CHECK(uploader.GetPendingUploadCount() == 0u);
        CHECK(uploader.GetInFlightChunkCount() == 0u);

        // FlushAndWait(FrameTimeline&) advances FrameTimeline in sync with GPU signal
        FrameTimeline frameTimeline(device, "UploadFrameTimeline");
        CHECK(frameTimeline.GetCurrentValue() == 0u);
        CHECK(uploader.EnqueueBufferUpload(dstBuffers[0], 128u, smallPayload) != 0u);
        uploader.FlushAndWait(frameTimeline);
        CHECK(frameTimeline.GetCurrentValue() == 1u);
        CHECK(frameTimeline.GetCompletedValue() == 1u);
        CHECK(uploader.GetPendingUploadCount() == 0u);
        CHECK(uploader.GetInFlightChunkCount() == 0u);

        device.DestroyTimelineSemaphore(sem);
        device.DestroyTexture(dstTexture);
        for (BufferHandle buf : dstBuffers) {
            device.DestroyBuffer(buf);
        }
    }

    CHECK(errorCount == 0u);
}
