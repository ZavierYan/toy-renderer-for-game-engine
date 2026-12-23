#include <doctest/doctest.h>

#include <renderer/rhi/diagnostics.hpp>
#include <renderer/rhi/null_backend.hpp>
#include <renderer/rhi/rhi.hpp>

#include <cstdint>
#include <string>
#include <vector>

using namespace renderer::rhi;

TEST_CASE("NullRhiDevice manages resource lifecycles, rejects stale handles, and reports leaks") {
    std::vector<DiagnosticMessage> warnings;
    std::vector<std::string> warningTexts;
    DiagnosticSink sink([&](const DiagnosticMessage& msg) {
        if (msg.severity >= DiagnosticSeverity::Warn) {
            warningTexts.emplace_back(msg.message);
            warnings.push_back(DiagnosticMessage{msg.subsystem, msg.severity, warningTexts.back()});
        }
    });

    {
        DeviceDesc desc{};
        desc.diagnostics = &sink;
        NullRhiDevice device(desc);

        CHECK(device.GetLiveResourceCount() == 0u);

        BufferHandle vertexBuf = device.CreateBuffer(BufferDesc{
            .size = 1024,
            .usage = BufferUsageFlags::Vertex | BufferUsageFlags::TransferDst,
            .memoryUsage = MemoryUsage::GpuOnly,
            .debugName = "VertexBuffer",
        });
        TextureHandle colorTex = device.CreateTexture(TextureDesc{
            .width = 1280,
            .height = 720,
            .format = Format::R16G16B16A16_SFLOAT,
            .usage = TextureUsageFlags::ColorAttachment | TextureUsageFlags::Sampled,
            .memoryUsage = MemoryUsage::GpuOnly,
            .debugName = "SceneColorHDR",
        });
        SamplerHandle linearSampler = device.CreateSampler(SamplerDesc{.debugName = "LinearClamp"});
        ShaderModuleHandle shaderMod = device.CreateShaderModule(ShaderModuleDesc{.debugName = "PbrVert"});
        PipelineLayoutHandle pipeLayout = device.CreatePipelineLayout(PipelineLayoutDesc{.debugName = "ForwardLayout"});
        PipelineHandle pipeline = device.CreatePipeline(PipelineDesc{
            .layout = pipeLayout,
            .debugName = "PbrPipeline",
        });
        QueryPoolHandle queryPool = device.CreateQueryPool(QueryPoolDesc{
            .queryCount = 16,
            .debugName = "FrameTimestamps",
        });
        TimelineSemaphoreHandle timeline = device.CreateTimelineSemaphore(0, "FrameTimeline");

        CHECK(vertexBuf.IsValid());
        CHECK(colorTex.IsValid());
        CHECK(linearSampler.IsValid());
        CHECK(shaderMod.IsValid());
        CHECK(pipeLayout.IsValid());
        CHECK(pipeline.IsValid());
        CHECK(queryPool.IsValid());
        CHECK(timeline.IsValid());
        CHECK(device.GetLiveResourceCount() == 8u);

        // Destroy vertexBuf once, then try destroying the stale handle again.
        device.DestroyBuffer(vertexBuf);
        CHECK(device.GetLiveResourceCount() == 7u);
        const size_t warnsBefore = warnings.size();
        device.DestroyBuffer(vertexBuf);
        CHECK(warnings.size() == warnsBefore + 1u);

        // Clean up everything except colorTex to verify leak detection on device destruction.
        device.DestroySampler(linearSampler);
        device.DestroyShaderModule(shaderMod);
        device.DestroyPipeline(pipeline);
        device.DestroyPipelineLayout(pipeLayout);
        device.DestroyQueryPool(queryPool);
        device.DestroyTimelineSemaphore(timeline);
        CHECK(device.GetLiveResourceCount() == 1u);
    }

    // Destroying NullRhiDevice with 1 leaked texture must emit a leak diagnostic.
    bool sawLeakDiagnostic = false;
    for (const auto& text : warningTexts) {
        if (text.find("leak") != std::string::npos || text.find("unreleased") != std::string::npos) {
            sawLeakDiagnostic = true;
            break;
        }
    }
    CHECK(sawLeakDiagnostic);
}

TEST_CASE("NullRhiDevice records command lists, submissions, barriers, queries, and timeline signals") {
    DeviceDesc desc{};
    NullRhiDevice device(desc);

    BufferHandle srcBuf = device.CreateBuffer(BufferDesc{
        .size = 256,
        .usage = BufferUsageFlags::TransferSrc,
        .memoryUsage = MemoryUsage::CpuToGpu,
        .debugName = "Staging",
    });
    BufferHandle dstBuf = device.CreateBuffer(BufferDesc{
        .size = 256,
        .usage = BufferUsageFlags::Vertex | BufferUsageFlags::TransferDst,
        .memoryUsage = MemoryUsage::GpuOnly,
        .debugName = "MeshVB",
    });
    TextureHandle colorTarget = device.CreateTexture(TextureDesc{
        .width = 800,
        .height = 600,
        .format = Format::R16G16B16A16_SFLOAT,
        .usage = TextureUsageFlags::ColorAttachment | TextureUsageFlags::Sampled,
        .memoryUsage = MemoryUsage::GpuOnly,
        .debugName = "SceneColorHDR",
    });
    PipelineLayoutHandle layout = device.CreatePipelineLayout(PipelineLayoutDesc{.debugName = "Layout"});
    PipelineHandle pipeline = device.CreatePipeline(PipelineDesc{.layout = layout, .debugName = "MainPSO"});
    QueryPoolHandle timestamps = device.CreateQueryPool(QueryPoolDesc{.queryCount = 8, .debugName = "Timestamps"});
    TimelineSemaphoreHandle timeline = device.CreateTimelineSemaphore(0, "FrameTimeline");

    auto pool = device.CreateCommandPool(QueueType::Graphics);
    REQUIRE(pool != nullptr);
    CHECK(pool->GetQueueType() == QueueType::Graphics);

    RhiCommandList* cmd = pool->AllocateCommandList();
    REQUIRE(cmd != nullptr);

    cmd->Begin();
    cmd->BeginDebugLabel("MainForwardPass");
    cmd->ResetQueryPool(timestamps, 0, 2);
    cmd->WriteTimestamp(timestamps, 0);
    cmd->CopyBuffer(srcBuf, dstBuf, BufferCopyRegion{.srcOffset = 0, .dstOffset = 0, .size = 256});

    BarrierBatch barriers;
    barriers.textureBarriers.push_back(TextureBarrier{
        .texture = colorTarget,
        .beforeState = ResourceState::Undefined,
        .afterState = ResourceState::ColorAttachment,
    });
    cmd->PipelineBarrier(barriers);

    RenderingScopeDesc scope{};
    scope.renderAreaWidth = 800;
    scope.renderAreaHeight = 600;
    scope.colorAttachments.push_back(RenderingAttachmentInfo{
        .texture = colorTarget,
        .loadOp = LoadOp::Clear,
        .storeOp = StoreOp::Store,
    });
    cmd->BeginRendering(scope);
    cmd->SetViewport(Viewport{0.0f, 0.0f, 800.0f, 600.0f, 0.0f, 1.0f});
    cmd->SetScissor(ScissorRect{0, 0, 800, 600});
    cmd->BindPipeline(pipeline);
    cmd->BindVertexBuffer(0, dstBuf, 0);
    cmd->BindIndexBuffer(dstBuf, IndexType::Uint32, 64);
    const uint32_t objectIndex = 7;
    cmd->PushConstants(layout, 0, sizeof(objectIndex), &objectIndex);
    cmd->DrawIndexed(36, 1, 0, 0, 0);
    cmd->EndRendering();

    cmd->WriteTimestamp(timestamps, 1);
    cmd->InsertDebugMarker("PassEndMarker");
    cmd->EndDebugLabel();
    cmd->End();

    SubmitInfo submit{};
    submit.queue = QueueType::Graphics;
    submit.commandLists = {cmd};
    submit.signalTimelines.push_back(TimelineSubmitOp{.semaphore = timeline, .value = 1});
    device.Submit(submit);

    CHECK(device.GetTimelineValue(timeline) == 1u);
    // Waiting on an unsignaled value must not falsely advance the timeline counter.
    device.WaitTimeline(timeline, 5u);
    CHECK(device.GetTimelineValue(timeline) == 1u);
    REQUIRE(device.GetSubmissions().size() == 1u);

    const NullSubmissionRecord& rec = device.GetSubmissions()[0];
    CHECK(rec.queue == QueueType::Graphics);
    CHECK(rec.commandListCount == 1u);
    REQUIRE(rec.commands.size() == 17u);
    CHECK(rec.commands[0].type == NullCommandType::BeginDebugLabel);
    CHECK(rec.commands[0].label == "MainForwardPass");
    CHECK(rec.commands[3].type == NullCommandType::CopyBuffer);
    CHECK(rec.commands[4].type == NullCommandType::PipelineBarrier);
    CHECK(rec.commands[5].type == NullCommandType::BeginRendering);
    CHECK(rec.commands[12].type == NullCommandType::DrawIndexed);
    CHECK(rec.commands[12].indexCount == 36u);
    CHECK(rec.commands[13].type == NullCommandType::EndRendering);
    CHECK(rec.commands[16].type == NullCommandType::EndDebugLabel);

    std::vector<uint64_t> queryResults;
    CHECK(device.GetQueryPoolResults(timestamps, 0, 2, queryResults));
    REQUIRE(queryResults.size() == 2u);
    CHECK(queryResults[1] > queryResults[0]);

    pool->Reset();
    device.WaitIdle();

    device.DestroyBuffer(srcBuf);
    device.DestroyBuffer(dstBuf);
    device.DestroyTexture(colorTarget);
    device.DestroyPipeline(pipeline);
    device.DestroyPipelineLayout(layout);
    device.DestroyQueryPool(timestamps);
    device.DestroyTimelineSemaphore(timeline);
    CHECK(device.GetLiveResourceCount() == 0u);
}

TEST_CASE("NullRhiSwapchain supports acquire, present, resize, and minimized 0x0 handling") {
    DeviceDesc deviceDesc{};
    NullRhiDevice device(deviceDesc);

    SwapchainDesc scDesc{};
    scDesc.window = NativeWindowHandle{NativeWindowPlatform::Headless, nullptr, nullptr};
    scDesc.width = 1280;
    scDesc.height = 720;
    scDesc.format = Format::B8G8R8A8_SRGB;
    scDesc.imageCount = 3;

    auto swapchain = device.CreateSwapchain(scDesc);
    REQUIRE(swapchain != nullptr);
    CHECK(swapchain->GetWidth() == 1280u);
    CHECK(swapchain->GetHeight() == 720u);
    CHECK(swapchain->GetImageCount() == 3u);

    uint32_t imageIndex = 99;
    TextureHandle swapchainImage{};
    CHECK(swapchain->AcquireNextImage(imageIndex, swapchainImage));
    CHECK(imageIndex == 0u);
    CHECK(swapchainImage.IsValid());
    CHECK(swapchain->Present(imageIndex));

    CHECK(swapchain->AcquireNextImage(imageIndex, swapchainImage));
    CHECK(imageIndex == 1u);
    CHECK(swapchain->Present(imageIndex));

    CHECK(swapchain->Resize(1920, 1080));
    CHECK(swapchain->GetWidth() == 1920u);
    CHECK(swapchain->GetHeight() == 1080u);

    // Minimized window (0x0) safely reports false on AcquireNextImage without crashing.
    CHECK(swapchain->Resize(0, 0));
    CHECK_FALSE(swapchain->AcquireNextImage(imageIndex, swapchainImage));

    swapchain.reset();
    CHECK(device.GetLiveResourceCount() == 0u);
}
