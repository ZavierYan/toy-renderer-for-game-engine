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

TEST_CASE("NullRhiDevice supports CPU buffer mapping and reports DeviceCapabilities") {
    std::vector<DiagnosticMessage> warnings;
    DiagnosticSink sink([&](const DiagnosticMessage& msg) {
        if (msg.severity >= DiagnosticSeverity::Warn) {
            warnings.push_back(msg);
        }
    });

    DeviceDesc desc{};
    desc.diagnostics = &sink;
    NullRhiDevice device(desc);

    const DeviceCapabilities caps = device.GetCapabilities();
    CHECK(caps.timestampPeriodNs > 0.0f);
    CHECK(caps.minUniformBufferOffsetAlignment >= 16u);
    CHECK(caps.minStorageBufferOffsetAlignment >= 16u);
    CHECK(caps.maxPushConstantsSize >= 128u);
    CHECK(caps.supportsTimestampQueries);
    CHECK(caps.supportsIndirectDraw);
    CHECK(caps.supportsDrawIndirectCount);

    BufferHandle uploadBuf = device.CreateBuffer(BufferDesc{
        .size = 64,
        .usage = BufferUsageFlags::Uniform | BufferUsageFlags::TransferSrc,
        .memoryUsage = MemoryUsage::CpuToGpu,
        .debugName = "UploadBuf",
    });
    REQUIRE(uploadBuf.IsValid());

    void* mapped = device.MapBuffer(uploadBuf);
    REQUIRE(mapped != nullptr);
    auto* bytes = static_cast<uint8_t*>(mapped);
    for (uint8_t i = 0; i < 16; ++i) {
        bytes[i] = static_cast<uint8_t>(i * 3u + 1u);
    }
    device.UnmapBuffer(uploadBuf);

    // Remapping preserves previously written bytes in CPU-visible storage.
    void* remapped = device.MapBuffer(uploadBuf);
    REQUIRE(remapped != nullptr);
    const auto* readBack = static_cast<const uint8_t*>(remapped);
    for (uint8_t i = 0; i < 16; ++i) {
        CHECK(readBack[i] == static_cast<uint8_t>(i * 3u + 1u));
    }
    device.UnmapBuffer(uploadBuf);

    // GPU-only buffers must not be mappable and should emit a warning.
    BufferHandle gpuBuf = device.CreateBuffer(BufferDesc{
        .size = 64,
        .usage = BufferUsageFlags::Vertex | BufferUsageFlags::TransferDst,
        .memoryUsage = MemoryUsage::GpuOnly,
        .debugName = "GpuOnlyBuf",
    });
    const size_t warnsBefore = warnings.size();
    CHECK(device.MapBuffer(gpuBuf) == nullptr);
    CHECK(warnings.size() == warnsBefore + 1u);

    device.DestroyBuffer(uploadBuf);
    device.DestroyBuffer(gpuBuf);
    CHECK(device.GetLiveResourceCount() == 0u);
}

TEST_CASE("NullRhiDevice records CopyBufferToTexture, IndirectArgument barriers, and indirect draw/dispatch") {
    NullRhiDevice device(DeviceDesc{});

    BufferHandle stagingBuf = device.CreateBuffer(BufferDesc{
        .size = 4096,
        .usage = BufferUsageFlags::TransferSrc,
        .memoryUsage = MemoryUsage::CpuToGpu,
        .debugName = "TexStaging",
    });
    TextureHandle tex = device.CreateTexture(TextureDesc{
        .width = 64,
        .height = 64,
        .format = Format::R8G8B8A8_SRGB,
        .usage = TextureUsageFlags::Sampled | TextureUsageFlags::TransferDst,
        .memoryUsage = MemoryUsage::GpuOnly,
        .debugName = "AlbedoTex",
    });
    BufferHandle indirectArgs = device.CreateBuffer(BufferDesc{
        .size = 256,
        .usage = BufferUsageFlags::Indirect | BufferUsageFlags::Storage,
        .memoryUsage = MemoryUsage::GpuOnly,
        .debugName = "IndirectArgs",
    });
    BufferHandle countBuf = device.CreateBuffer(BufferDesc{
        .size = 16,
        .usage = BufferUsageFlags::Indirect | BufferUsageFlags::Storage,
        .memoryUsage = MemoryUsage::GpuOnly,
        .debugName = "IndirectCount",
    });

    auto pool = device.CreateCommandPool(QueueType::Graphics);
    RhiCommandList* cmd = pool->AllocateCommandList();
    cmd->Begin();

    cmd->CopyBufferToTexture(
        stagingBuf,
        tex,
        BufferToTextureCopyRegion{
            .bufferOffset = 128,
            .mipLevel = 0,
            .extentWidth = 64,
            .extentHeight = 64,
            .extentDepth = 1,
        });

    BarrierBatch barriers;
    barriers.bufferBarriers.push_back(BufferBarrier{
        .buffer = indirectArgs,
        .beforeState = ResourceState::ShaderWrite,
        .afterState = ResourceState::IndirectArgument,
    });
    cmd->PipelineBarrier(barriers);

    cmd->DrawIndexedIndirect(indirectArgs, 0, 4, 20);
    cmd->DrawIndexedIndirectCount(indirectArgs, 0, countBuf, 0, 16, 20);
    cmd->DispatchIndirect(indirectArgs, 64);
    cmd->End();

    SubmitInfo submit{};
    submit.queue = QueueType::Graphics;
    submit.commandLists = {cmd};
    device.Submit(submit);

    REQUIRE(device.GetSubmissions().size() == 1u);
    const auto& cmds = device.GetSubmissions()[0].commands;
    REQUIRE(cmds.size() == 5u);

    CHECK(cmds[0].type == NullCommandType::CopyBufferToTexture);
    CHECK(cmds[0].srcBuffer == stagingBuf);
    CHECK(cmds[0].dstTexture == tex);
    CHECK(cmds[0].extentWidth == 64u);
    CHECK(cmds[0].extentHeight == 64u);

    CHECK(cmds[1].type == NullCommandType::PipelineBarrier);
    CHECK(cmds[1].bufferBarrierCount == 1u);

    CHECK(cmds[2].type == NullCommandType::DrawIndexedIndirect);
    CHECK(cmds[2].buffer == indirectArgs);
    CHECK(cmds[2].drawCount == 4u);
    CHECK(cmds[2].stride == 20u);

    CHECK(cmds[3].type == NullCommandType::DrawIndexedIndirectCount);
    CHECK(cmds[3].buffer == indirectArgs);
    CHECK(cmds[3].countBuffer == countBuf);
    CHECK(cmds[3].drawCount == 16u);
    CHECK(cmds[3].stride == 20u);

    CHECK(cmds[4].type == NullCommandType::DispatchIndirect);
    CHECK(cmds[4].buffer == indirectArgs);
    CHECK(cmds[4].indirectOffset == 64u);

    device.DestroyBuffer(stagingBuf);
    device.DestroyTexture(tex);
    device.DestroyBuffer(indirectArgs);
    device.DestroyBuffer(countBuf);
    CHECK(device.GetLiveResourceCount() == 0u);
}

TEST_CASE("NullRhiDevice manages descriptor layouts, pools, sets, full pipeline descs, and WSI sync") {
    std::vector<DiagnosticMessage> warnings;
    DiagnosticSink sink([&](const DiagnosticMessage& msg) {
        if (msg.severity >= DiagnosticSeverity::Warn) {
            warnings.push_back(msg);
        }
    });

    DeviceDesc deviceDesc{};
    deviceDesc.diagnostics = &sink;
    NullRhiDevice device(deviceDesc);

    // 1. SamplerDesc with full filter/address/anisotropy/mipLodBias fields
    SamplerHandle sampler = device.CreateSampler(SamplerDesc{
        .minFilter = FilterMode::Linear,
        .magFilter = FilterMode::Linear,
        .mipmapMode = MipmapMode::Linear,
        .addressModeU = AddressMode::Repeat,
        .addressModeV = AddressMode::Repeat,
        .addressModeW = AddressMode::ClampToEdge,
        .mipLodBias = -0.5f,
        .anisotropyEnable = true,
        .maxAnisotropy = 8.0f,
        .debugName = "AnisoRepeat",
    });
    REQUIRE(sampler.IsValid());

    // 2. ShaderModuleDesc with stage + std::span<const uint32_t> SPIR-V
    const std::array<uint32_t, 4> dummySpirv{0x07230203u, 0x00010300u, 0u, 1u};
    ShaderModuleHandle vertShader = device.CreateShaderModule(ShaderModuleDesc{
        .stage = ShaderStage::Vertex,
        .spirv = dummySpirv,
        .entryPoint = "vertexMain",
        .debugName = "ForwardVert",
    });
    ShaderModuleHandle fragShader = device.CreateShaderModule(ShaderModuleDesc{
        .stage = ShaderStage::Fragment,
        .spirv = dummySpirv,
        .entryPoint = "fragmentMain",
        .debugName = "ForwardFrag",
    });
    REQUIRE(vertShader.IsValid());
    REQUIRE(fragShader.IsValid());

    // 3. DescriptorSetLayout + DescriptorPool + Allocate/Update/Reset + BindDescriptorSet
    DescriptorSetLayoutDesc setLayoutDesc{};
    setLayoutDesc.bindings = {
        DescriptorBindingDesc{
            .binding = 0,
            .type = DescriptorType::UniformBuffer,
            .count = 1,
            .stageFlags = ShaderStageFlags::Vertex | ShaderStageFlags::Fragment,
            .flags = DescriptorBindingFlags::None,
        },
        DescriptorBindingDesc{
            .binding = 1,
            .type = DescriptorType::CombinedImageSampler,
            .count = 1,
            .stageFlags = ShaderStageFlags::Fragment,
            .flags = DescriptorBindingFlags::UpdateAfterBind | DescriptorBindingFlags::PartiallyBound,
            .immutableSampler = sampler,
        },
    };
    setLayoutDesc.updateAfterBindPool = true;
    setLayoutDesc.debugName = "MaterialSetLayout";
    DescriptorSetLayoutHandle setLayout = device.CreateDescriptorSetLayout(setLayoutDesc);
    REQUIRE(setLayout.IsValid());

    DescriptorPoolDesc poolDesc{};
    poolDesc.maxSets = 2;
    poolDesc.poolSizes = {
        DescriptorPoolSize{DescriptorType::UniformBuffer, 2},
        DescriptorPoolSize{DescriptorType::CombinedImageSampler, 2},
    };
    poolDesc.allowUpdateAfterBind = true;
    poolDesc.debugName = "FrameDescriptorPool";
    auto descPool = device.CreateDescriptorPool(poolDesc);
    REQUIRE(descPool != nullptr);

    DescriptorSetHandle set0 = descPool->AllocateDescriptorSet(setLayout);
    DescriptorSetHandle set1 = descPool->AllocateDescriptorSet(setLayout);
    CHECK(set0.IsValid());
    CHECK(set1.IsValid());
    CHECK(set0 != set1);

    // Exhausting maxSets returns an invalid handle and emits a warning.
    const size_t warnsBeforeExhaust = warnings.size();
    DescriptorSetHandle overflowSet = descPool->AllocateDescriptorSet(setLayout);
    CHECK_FALSE(overflowSet.IsValid());
    CHECK(warnings.size() == warnsBeforeExhaust + 1u);

    BufferHandle ubo = device.CreateBuffer(BufferDesc{
        .size = 256,
        .usage = BufferUsageFlags::Uniform,
        .memoryUsage = MemoryUsage::CpuToGpu,
        .debugName = "MaterialUBO",
    });
    TextureHandle tex = device.CreateTexture(TextureDesc{
        .width = 4,
        .height = 4,
        .format = Format::R8G8B8A8_SRGB,
        .usage = TextureUsageFlags::Sampled,
        .debugName = "MaterialTex",
    });

    const std::array<DescriptorWrite, 2> writes{{
        DescriptorWrite{
            .binding = 0,
            .type = DescriptorType::UniformBuffer,
            .buffer = ubo,
            .bufferOffset = 0,
            .bufferRange = 256,
        },
        DescriptorWrite{
            .binding = 1,
            .type = DescriptorType::CombinedImageSampler,
            .texture = tex,
            .sampler = sampler,
        },
    }};
    descPool->UpdateDescriptorSet(set0, writes);

    // 4. Full PipelineLayoutDesc & PipelineDesc
    PipelineLayoutDesc pipeLayoutDesc{};
    pipeLayoutDesc.setLayouts = {setLayout};
    pipeLayoutDesc.pushConstantRanges = {
        PushConstantRange{
            .stageFlags = ShaderStageFlags::AllGraphics,
            .offset = 0,
            .size = 16,
        },
    };
    pipeLayoutDesc.debugName = "ForwardPipeLayout";
    PipelineLayoutHandle pipeLayout = device.CreatePipelineLayout(pipeLayoutDesc);
    REQUIRE(pipeLayout.IsValid());

    PipelineDesc pipeDesc{};
    pipeDesc.layout = pipeLayout;
    pipeDesc.vertexShader = vertShader;
    pipeDesc.fragmentShader = fragShader;
    pipeDesc.vertexBindings = {
        VertexBindingDesc{.binding = 0, .stride = 48, .inputRate = VertexInputRate::PerVertex},
    };
    pipeDesc.vertexAttributes = {
        VertexAttributeDesc{.location = 0, .binding = 0, .format = Format::R32G32B32_SFLOAT, .offset = 0},
        VertexAttributeDesc{.location = 1, .binding = 0, .format = Format::R32G32B32_SFLOAT, .offset = 12},
    };
    pipeDesc.topology = PrimitiveTopology::TriangleList;
    pipeDesc.cullMode = CullMode::Back;
    pipeDesc.frontFace = FrontFace::CounterClockwise;
    pipeDesc.depthTestEnable = true;
    pipeDesc.depthWriteEnable = true;
    pipeDesc.depthCompareOp = CompareOp::GreaterOrEqual;
    pipeDesc.blendMode = BlendMode::Opaque;
    pipeDesc.colorAttachmentFormats = {Format::R16G16B16A16_SFLOAT};
    pipeDesc.depthAttachmentFormat = Format::D32_SFLOAT;
    pipeDesc.sampleCount = 1;
    pipeDesc.debugName = "ForwardPBRPipeline";
    PipelineHandle pipeline = device.CreatePipeline(pipeDesc);
    REQUIRE(pipeline.IsValid());

    // 5. Swapchain AcquireNextImage(frameSlot, ...) + BindDescriptorSet + SubmitInfo::swapchainSync
    SwapchainDesc scDesc{};
    scDesc.width = 640;
    scDesc.height = 480;
    scDesc.imageCount = 3;
    auto swapchain = device.CreateSwapchain(scDesc);
    REQUIRE(swapchain != nullptr);

    uint32_t imageIndex = 99u;
    TextureHandle swapTex{};
    CHECK(swapchain->AcquireNextImage(1u, imageIndex, swapTex));
    CHECK(imageIndex == 0u);
    CHECK(swapTex.IsValid());

    auto cmdPool = device.CreateCommandPool(QueueType::Graphics);
    RhiCommandList* cmd = cmdPool->AllocateCommandList();
    cmd->Begin();
    cmd->BindPipeline(pipeline);
    cmd->BindDescriptorSet(pipeLayout, 2u, set0);
    cmd->End();

    SubmitInfo submit{};
    submit.queue = QueueType::Graphics;
    submit.commandLists = {cmd};
    submit.swapchainSync = SwapchainSyncToken{
        .swapchain = swapchain.get(),
        .frameSlot = 1u,
        .imageIndex = imageIndex,
    };
    device.Submit(submit);

    REQUIRE(device.GetSubmissions().size() == 1u);
    const NullSubmissionRecord& rec = device.GetSubmissions()[0];
    CHECK(rec.hasSwapchainSync);
    CHECK(rec.swapchainFrameSlot == 1u);
    CHECK(rec.swapchainImageIndex == imageIndex);
    REQUIRE(rec.commands.size() == 2u);
    CHECK(rec.commands[1].type == NullCommandType::BindDescriptorSet);
    CHECK(rec.commands[1].pipelineLayout == pipeLayout);
    CHECK(rec.commands[1].setIndex == 2u);
    CHECK(rec.commands[1].descriptorSet == set0);

    CHECK(swapchain->Present(imageIndex));

    // Resetting the descriptor pool allows reallocating up to maxSets again.
    descPool->Reset();
    DescriptorSetHandle reused = descPool->AllocateDescriptorSet(setLayout);
    CHECK(reused.IsValid());

    descPool.reset();
    swapchain.reset();
    device.DestroyPipeline(pipeline);
    device.DestroyPipelineLayout(pipeLayout);
    device.DestroyDescriptorSetLayout(setLayout);
    device.DestroyTexture(tex);
    device.DestroyBuffer(ubo);
    device.DestroyShaderModule(fragShader);
    device.DestroyShaderModule(vertShader);
    device.DestroySampler(sampler);
    CHECK(device.GetLiveResourceCount() == 0u);
}
