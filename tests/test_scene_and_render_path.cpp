#include <doctest/doctest.h>

#include <renderer/asset/mesh_desc.hpp>
#include <renderer/frame/linear_upload_buffer.hpp>
#include <renderer/frame/upload_manager.hpp>
#include <renderer/graph/render_graph.hpp>
#include <renderer/path/forward_render_path.hpp>
#include <renderer/renderer.hpp>
#include <renderer/rhi/diagnostics.hpp>
#include <renderer/rhi/null_backend.hpp>
#include <renderer/scene/mesh.hpp>
#include <renderer/scene/render_scene.hpp>
#include <renderer/scene/render_view.hpp>
#include <renderer/shader/material.hpp>
#include <renderer/shader/material_instance.hpp>
#include <renderer/shader/pipeline_cache.hpp>
#include <renderer/shader/shader_compiler.hpp>
#include <renderer/shader/shader_hot_reload.hpp>
#include <renderer/shader/shader_program.hpp>

#include <glm/gtc/matrix_transform.hpp>

#include <atomic>
#include <cmath>
#include <filesystem>
#include <memory>
#include <thread>
#include <vector>

namespace {

renderer::asset::MeshDesc MakeTwoSubmeshTriangleMesh() {
    renderer::asset::MeshDesc desc{};
    desc.name = "TwoSubmeshMesh";
    desc.vertices = {
        renderer::asset::Vertex{glm::vec3(-1.0f, 0.0f, 0.0f), glm::vec3(0.0f, 0.0f, 1.0f), glm::vec4(1.0f, 0.0f, 0.0f, 1.0f), glm::vec2(0.0f, 0.0f)},
        renderer::asset::Vertex{glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(0.0f, 0.0f, 1.0f), glm::vec4(1.0f, 0.0f, 0.0f, 1.0f), glm::vec2(1.0f, 0.0f)},
        renderer::asset::Vertex{glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.0f, 0.0f, 1.0f), glm::vec4(1.0f, 0.0f, 0.0f, 1.0f), glm::vec2(0.5f, 1.0f)},
        renderer::asset::Vertex{glm::vec3(0.0f, -1.0f, 0.0f), glm::vec3(0.0f, 0.0f, 1.0f), glm::vec4(1.0f, 0.0f, 0.0f, 1.0f), glm::vec2(0.5f, 0.0f)},
    };
    desc.indexType = renderer::rhi::IndexType::Uint32;
    desc.indices32 = {0u, 1u, 2u, 0u, 3u, 1u};
    desc.submeshes = {
        renderer::asset::SubmeshDesc{
            .firstIndex = 0u,
            .indexCount = 3u,
            .vertexOffset = 0,
            .materialSlot = 0u,
        },
        renderer::asset::SubmeshDesc{
            .firstIndex = 3u,
            .indexCount = 3u,
            .vertexOffset = 0,
            .materialSlot = 1u,
        },
    };
    for (const auto& v : desc.vertices) {
        desc.localBounds.Expand(v.position);
    }
    return desc;
}

std::filesystem::path GetShaderRoot() {
#if defined(RENDERER_SHADER_SOURCE_DIR)
    return std::filesystem::path(RENDERER_SHADER_SOURCE_DIR);
#else
    return std::filesystem::path("shaders");
#endif
}

} // namespace

TEST_CASE("RenderView produces right-handed Y-up Vulkan [0, 1] Reverse-Z projection") {
    const float fovY = glm::radians(60.0f);
    const float nearPlane = 0.1f;
    const float farPlane = 100.0f;
    const renderer::RenderView view = renderer::RenderView::Create(
        glm::vec3(0.0f, 0.0f, 5.0f),
        glm::vec3(0.0f, 0.0f, 0.0f),
        glm::vec3(0.0f, 1.0f, 0.0f),
        fovY,
        1280u,
        720u,
        nearPlane,
        farPlane,
        1.25f);

    // Point on near plane in view space: z_view = -nearPlane -> z_ndc = 1.0
    const glm::vec4 nearClip = view.projectionMatrix * glm::vec4(0.0f, 0.0f, -nearPlane, 1.0f);
    CHECK(nearClip.w == doctest::Approx(nearPlane).epsilon(1e-4f));
    CHECK((nearClip.z / nearClip.w) == doctest::Approx(1.0f).epsilon(1e-4f));

    // Point on far plane in view space: z_view = -farPlane -> z_ndc = 0.0
    const glm::vec4 farClip = view.projectionMatrix * glm::vec4(0.0f, 0.0f, -farPlane, 1.0f);
    CHECK(farClip.w == doctest::Approx(farPlane).epsilon(1e-3f));
    CHECK((farClip.z / farClip.w) == doctest::Approx(0.0f).epsilon(1e-4f));

    // Midpoint depth strictly between 0 and 1 and monotonically decreasing with distance
    const glm::vec4 midNearClip = view.projectionMatrix * glm::vec4(0.0f, 0.0f, -1.0f, 1.0f);
    const glm::vec4 midFarClip = view.projectionMatrix * glm::vec4(0.0f, 0.0f, -10.0f, 1.0f);
    const float zNearMid = midNearClip.z / midNearClip.w;
    const float zFarMid = midFarClip.z / midFarClip.w;
    CHECK(zNearMid > zFarMid);
    CHECK(zNearMid < 1.0f);
    CHECK(zFarMid > 0.0f);

    // Vulkan Y-flip: +Y in view space maps to negative NDC Y (top of screen)
    const glm::vec4 upClip = view.projectionMatrix * glm::vec4(0.0f, 1.0f, -2.0f, 1.0f);
    CHECK((upClip.y / upClip.w) < 0.0f);

    // viewProj * invViewProj == Identity
    const glm::mat4 identity = view.viewProjectionMatrix * view.invViewProjectionMatrix;
    CHECK(identity[0][0] == doctest::Approx(1.0f).epsilon(1e-4f));
    CHECK(identity[1][1] == doctest::Approx(1.0f).epsilon(1e-4f));
    CHECK(identity[2][2] == doctest::Approx(1.0f).epsilon(1e-4f));
    CHECK(identity[3][3] == doctest::Approx(1.0f).epsilon(1e-4f));
}

TEST_CASE("RenderScene extracts DrawItems, packs std430 ObjectData, and honors material overrides") {
    renderer::rhi::DiagnosticSink diagnostics;
    renderer::rhi::NullRhiDevice device(renderer::rhi::DeviceDesc{.diagnostics = &diagnostics});

    {
        renderer::frame::UploadManager uploadManager(device);
        const auto meshDesc = MakeTwoSubmeshTriangleMesh();
        auto mesh = renderer::Mesh::CreateFromDesc(device, uploadManager, meshDesc);
        REQUIRE(mesh != nullptr);
        REQUIRE(mesh->IsValid());
        CHECK(mesh->GetSubmeshes().size() == 2u);
        uploadManager.FlushAndWait();

        auto matA = std::make_shared<renderer::Material>("MatA", renderer::RenderBucket::Opaque);
        auto matB = std::make_shared<renderer::Material>("MatB", renderer::RenderBucket::Opaque);
        auto matOverride = std::make_shared<renderer::Material>("MatOverride", renderer::RenderBucket::Opaque);

        renderer::MaterialInstance instA(device, matA, 2u, &diagnostics);
        renderer::MaterialInstance instB(device, matB, 2u, &diagnostics);
        renderer::MaterialInstance instOverride(device, matOverride, 2u, &diagnostics);

        renderer::RenderScene scene;
        const glm::mat4 worldTransform =
            glm::translate(glm::mat4(1.0f), glm::vec3(1.0f, 2.0f, 3.0f)) *
            glm::scale(glm::mat4(1.0f), glm::vec3(2.0f, 1.0f, 0.5f));

        const renderer::RenderObjectHandle objHandle = scene.AddObject(renderer::RenderObjectDesc{
            .name = "TestObj",
            .mesh = mesh.get(),
            .worldMatrix = worldTransform,
            .materialSlots = {&instA, &instB},
            .overrideMaterial = nullptr,
            .visible = true,
        });
        REQUIRE(objHandle.IsValid());
        CHECK(scene.GetObjectCount() == 1u);

        const renderer::RenderView view = renderer::RenderView::Create(
            glm::vec3(0.0f, 0.0f, 5.0f),
            glm::vec3(0.0f, 0.0f, 0.0f),
            glm::vec3(0.0f, 1.0f, 0.0f),
            glm::radians(60.0f),
            800u,
            600u);

        // 1. Per-slot materials & shared ObjectData index across submeshes
        const renderer::ExtractedDrawList extracted = scene.ExtractDrawItems(view);
        REQUIRE(extracted.objectData.size() == 1u);
        REQUIRE(extracted.drawItems.size() == 2u);
        CHECK(extracted.drawItems[0].objectIndex == 0u);
        CHECK(extracted.drawItems[1].objectIndex == 0u);

        bool sawInstA = false;
        bool sawInstB = false;
        for (const auto& item : extracted.drawItems) {
            if (item.submeshIndex == 0u && item.materialInstance == &instA) {
                sawInstA = true;
            }
            if (item.submeshIndex == 1u && item.materialInstance == &instB) {
                sawInstB = true;
            }
        }
        CHECK(sawInstA);
        CHECK(sawInstB);

        // Verify ObjectData normalMatrix = transpose(inverse(mat3(worldMatrix))) for non-uniform scale (2, 1, 0.5)
        CHECK(extracted.objectData[0].worldMatrix[3][0] == doctest::Approx(1.0f));
        CHECK(extracted.objectData[0].worldMatrix[3][1] == doctest::Approx(2.0f));
        CHECK(extracted.objectData[0].worldMatrix[3][2] == doctest::Approx(3.0f));
        CHECK(extracted.objectData[0].normalMatrix[0][0] == doctest::Approx(0.5f).epsilon(1e-4f));
        CHECK(extracted.objectData[0].normalMatrix[1][1] == doctest::Approx(1.0f).epsilon(1e-4f));
        CHECK(extracted.objectData[0].normalMatrix[2][2] == doctest::Approx(2.0f).epsilon(1e-4f));

        // 2. Whole-object overrideMaterial replaces all submesh slots
        REQUIRE(scene.SetOverrideMaterial(objHandle, &instOverride));
        const renderer::ExtractedDrawList overridden = scene.ExtractDrawItems(view);
        REQUIRE(overridden.drawItems.size() == 2u);
        CHECK(overridden.drawItems[0].materialInstance == &instOverride);
        CHECK(overridden.drawItems[1].materialInstance == &instOverride);

        // 3. Visibility toggle hides object
        REQUIRE(scene.SetVisible(objHandle, false));
        const renderer::ExtractedDrawList hidden = scene.ExtractDrawItems(view);
        CHECK(hidden.drawItems.empty());
        CHECK(hidden.objectData.empty());

        // 4. Removal invalidates generational handle
        REQUIRE(scene.RemoveObject(objHandle));
        CHECK_FALSE(scene.IsAlive(objHandle));
        CHECK(scene.GetObjectCount() == 0u);
    }

    CHECK(device.GetLiveResourceCount() == 0u);
}

TEST_CASE("Real Slang compilation of PbrMetallicRoughness and ToneMapAces + ForwardRenderPath dual GraphPass") {
    const std::filesystem::path shaderRoot = GetShaderRoot();
    const std::filesystem::path commonDir = shaderRoot / "common";
    const std::filesystem::path pbrPath = shaderRoot / "forward" / "PbrMetallicRoughness.slang";
    const std::filesystem::path toneMapPath = shaderRoot / "postprocess" / "ToneMapAces.slang";

    REQUIRE(std::filesystem::exists(pbrPath));
    REQUIRE(std::filesystem::exists(toneMapPath));

    renderer::rhi::DiagnosticSink diagnostics;
    renderer::rhi::NullRhiDevice device(renderer::rhi::DeviceDesc{.diagnostics = &diagnostics});

    {
        renderer::ShaderCompiler compiler(renderer::ShaderCompilerConfig{
            .searchPaths = {commonDir, shaderRoot},
            .enableDiskCache = false,
            .diagnostics = &diagnostics,
        });

        // 1. Compile PbrMetallicRoughness.slang
        renderer::ShaderCompileRequest pbrReq{};
        pbrReq.name = "PbrMetallicRoughness";
        pbrReq.sourcePath = pbrPath;
        pbrReq.stages = {
            {renderer::rhi::ShaderStage::Vertex, "vsMain"},
            {renderer::rhi::ShaderStage::Fragment, "fsMain"},
        };
        const renderer::ShaderCompileResult pbrCompiled = compiler.Compile(pbrReq);
        INFO(pbrCompiled.diagnostics);
        REQUIRE(pbrCompiled.success);
        CHECK(pbrCompiled.reflection.ValidateGltfVertexInputs());
        CHECK(pbrCompiled.reflection.FindSet(0u) != nullptr);
        CHECK(pbrCompiled.reflection.FindSet(2u) != nullptr);
        CHECK(pbrCompiled.reflection.FindMaterialParam("baseColorFactor") != nullptr);
        CHECK(pbrCompiled.reflection.FindMaterialParam("metallicFactor") != nullptr);
        CHECK(pbrCompiled.reflection.FindMaterialParam("roughnessFactor") != nullptr);
        CHECK(pbrCompiled.reflection.FindMaterialParam("baseColorTex") != nullptr);
        CHECK(pbrCompiled.reflection.FindMaterialParam("normalTex") != nullptr);
        CHECK(pbrCompiled.reflection.FindMaterialParam("metallicRoughnessTex") != nullptr);
        CHECK(pbrCompiled.reflection.FindMaterialParam("materialSampler") != nullptr);
        if (const auto* p = pbrCompiled.reflection.FindMaterialParam("baseColorTex")) {
            CHECK(p->binding == 1u);
        }
        if (const auto* p = pbrCompiled.reflection.FindMaterialParam("normalTex")) {
            CHECK(p->binding == 2u);
        }
        if (const auto* p = pbrCompiled.reflection.FindMaterialParam("metallicRoughnessTex")) {
            CHECK(p->binding == 3u);
        }
        if (const auto* p = pbrCompiled.reflection.FindMaterialParam("materialSampler")) {
            CHECK(p->binding == 4u);
        }
        REQUIRE_FALSE(pbrCompiled.reflection.pushConstantRanges.empty());
        CHECK(pbrCompiled.reflection.pushConstantRanges[0].size == 16u);

        // 2. Compile ToneMapAces.slang
        renderer::ShaderCompileRequest toneReq{};
        toneReq.name = "ToneMapAces";
        toneReq.sourcePath = toneMapPath;
        toneReq.stages = {
            {renderer::rhi::ShaderStage::Vertex, "vsMain"},
            {renderer::rhi::ShaderStage::Fragment, "fsMain"},
        };
        const renderer::ShaderCompileResult toneCompiled = compiler.Compile(toneReq);
        INFO(toneCompiled.diagnostics);
        REQUIRE(toneCompiled.success);
        CHECK(toneCompiled.reflection.HasEmptyVertexInput());
        CHECK(toneCompiled.reflection.FindSet(1u) != nullptr);
        REQUIRE_FALSE(toneCompiled.reflection.pushConstantRanges.empty());
        CHECK(toneCompiled.reflection.pushConstantRanges[0].size == 16u);

        // 3. Create ShaderPrograms, Material, MaterialInstance, Mesh, and RenderScene
        auto pbrProgram = renderer::ShaderProgram::Create(device, pbrCompiled, &diagnostics);
        auto toneProgram = renderer::ShaderProgram::Create(device, toneCompiled, &diagnostics);
        REQUIRE(pbrProgram != nullptr);
        REQUIRE(toneProgram != nullptr);

        renderer::ImmutableSamplerPool samplerPool(device);
        renderer::PipelineCache pipelineCache(device, &compiler, &diagnostics);

        auto pbrMat = std::make_shared<renderer::Material>(
            "PbrDefault",
            renderer::RenderBucket::Opaque,
            renderer::RenderState::OpaqueDefault());
        pbrMat->SetShaderProgram(renderer::PassTag::MainForward, pbrProgram);

        renderer::MaterialInstance pbrInst(device, pbrMat, 2u, &diagnostics, &samplerPool);
        CHECK(pbrInst.SetVec4("baseColorFactor", glm::vec4(0.9f, 0.8f, 0.7f, 1.0f)));
        CHECK(pbrInst.SetFloat("metallicFactor", 0.2f));
        CHECK(pbrInst.SetFloat("roughnessFactor", 0.5f));
        CHECK(pbrInst.SetFloat("normalScale", 1.0f));

        const renderer::rhi::TextureHandle dummyTex = device.CreateTexture(renderer::rhi::TextureDesc{
            .width = 1u,
            .height = 1u,
            .format = renderer::rhi::Format::R8G8B8A8_SRGB,
            .usage = renderer::rhi::TextureUsageFlags::Sampled,
            .debugName = "DummyTex",
        });
        CHECK(pbrInst.SetTexture("baseColorTex", dummyTex, renderer::SamplerPreset::LinearRepeat));
        CHECK(pbrInst.SetTexture("normalTex", dummyTex, renderer::SamplerPreset::LinearRepeat));
        CHECK(pbrInst.SetTexture("metallicRoughnessTex", dummyTex, renderer::SamplerPreset::LinearRepeat));
        CHECK(pbrInst.SetSampler("materialSampler", renderer::SamplerPreset::LinearRepeat));

        renderer::frame::UploadManager uploadManager(device);
        auto mesh = renderer::Mesh::CreateFromDesc(device, uploadManager, MakeTwoSubmeshTriangleMesh());
        REQUIRE(mesh != nullptr);
        uploadManager.FlushAndWait();

        renderer::RenderScene scene;
        const auto objHandle = scene.AddObject(renderer::RenderObjectDesc{
            .name = "Hero",
            .mesh = mesh.get(),
            .worldMatrix = glm::mat4(1.0f),
            .materialSlots = {&pbrInst, &pbrInst},
        });
        REQUIRE(objHandle.IsValid());

        // 4. Drive ForwardRenderPath through RenderGraph
        renderer::RenderGraph graph(device, &diagnostics);
        renderer::frame::LinearUploadBuffer linearUpload(device);
        auto descPool = device.CreateDescriptorPool(renderer::rhi::DescriptorPoolDesc{
            .maxSets = 32u,
            .poolSizes = {
                {renderer::rhi::DescriptorType::UniformBuffer, 32u},
                {renderer::rhi::DescriptorType::StorageBuffer, 32u},
                {renderer::rhi::DescriptorType::SampledImage, 32u},
                {renderer::rhi::DescriptorType::Sampler, 32u},
            },
            .debugName = "TestTransientPool",
        });
        auto cmdPool = device.CreateCommandPool(renderer::rhi::QueueType::Graphics);

        const renderer::rhi::TextureHandle fakeSwapchain = device.CreateTexture(renderer::rhi::TextureDesc{
            .width = 640u,
            .height = 360u,
            .format = renderer::rhi::Format::B8G8R8A8_SRGB,
            .usage = renderer::rhi::TextureUsageFlags::ColorAttachment,
            .debugName = "FakeSwapchain",
        });

        renderer::ForwardRenderPath forwardPath(renderer::ForwardRenderPathConfig{
            .toneMapProgram = toneProgram,
            .samplerPool = &samplerPool,
            .diagnostics = &diagnostics,
        });

        const renderer::RenderView view = renderer::RenderView::Create(
            glm::vec3(0.0f, 0.0f, 3.0f),
            glm::vec3(0.0f, 0.0f, 0.0f),
            glm::vec3(0.0f, 1.0f, 0.0f),
            glm::radians(60.0f),
            640u,
            360u);

        renderer::RenderPathContext pathCtx{};
        pathCtx.device = &device;
        pathCtx.pipelineCache = &pipelineCache;
        pathCtx.linearUpload = &linearUpload;
        pathCtx.transientDescriptorPool = descPool.get();
        pathCtx.swapchainTexture = fakeSwapchain;
        pathCtx.swapchainFormat = renderer::rhi::Format::B8G8R8A8_SRGB;
        pathCtx.swapchainWidth = 640u;
        pathCtx.swapchainHeight = 360u;
        pathCtx.frameSlot = 0u;

        graph.Reset();
        forwardPath.BuildGraph(graph, scene, view, pathCtx);
        REQUIRE(graph.Compile());

        const auto& compiledPasses = graph.GetCompiledPasses();
        REQUIRE(compiledPasses.size() == 2u);
        CHECK(compiledPasses[0].name == "MainForwardPass");
        CHECK(compiledPasses[1].name == "PostProcessPass");
        CHECK(compiledPasses[0].autoRenderingScope);
        CHECK(compiledPasses[1].autoRenderingScope);

        // Verify blackboard populated with HDR, Depth, and Swapchain handles
        const auto* bb = graph.GetBlackboard().TryGet<renderer::ForwardBlackboardData>();
        REQUIRE(bb != nullptr);
        CHECK(bb->sceneColorHDR.IsValid());
        CHECK(bb->sceneDepth.IsValid());
        CHECK(bb->swapchainImage.IsValid());
        CHECK(graph.GetTextureDesc(bb->sceneColorHDR).format == renderer::rhi::Format::R16G16B16A16_SFLOAT);
        CHECK(graph.GetTextureDesc(bb->sceneDepth).format == renderer::rhi::Format::D32_SFLOAT);

        // Verify automatic ColorAttachment -> ShaderRead barrier on SceneColorHDR before PostProcessPass
        bool foundHdrBarrier = false;
        for (const auto& tb : compiledPasses[1].preBarriers.textureBarriers) {
            if (tb.beforeState == renderer::rhi::ResourceState::ColorAttachment &&
                tb.afterState == renderer::rhi::ResourceState::ShaderRead) {
                foundHdrBarrier = true;
            }
        }
        CHECK(foundHdrBarrier);

        // Verify epilogue barrier transitions Swapchain to Present
        bool foundPresentBarrier = false;
        for (const auto& tb : graph.GetEpilogueBarriers().textureBarriers) {
            if (tb.texture == fakeSwapchain && tb.afterState == renderer::rhi::ResourceState::Present) {
                foundPresentBarrier = true;
            }
        }
        CHECK(foundPresentBarrier);

        // Execute graph on NullRhiCommandList
        auto* cmd = cmdPool->AllocateCommandList();
        REQUIRE(cmd != nullptr);
        cmd->Begin();
        graph.Execute(*cmd);
        cmd->End();

        CHECK(forwardPath.GetLastFrameStats().extractedDrawCount == 2u);
        CHECK(forwardPath.GetLastFrameStats().submittedDrawCount == 2u);
        CHECK(pipelineCache.GetCachedPipelineCount() == 2u);

        device.DestroyTexture(fakeSwapchain);
        device.DestroyTexture(dummyTex);
    }

    CHECK(device.GetLiveResourceCount() == 0u);
}

TEST_CASE("ErrorFallback.slang compiles and ForwardRenderPath renders with ErrorFallback when material ShaderProgram is null") {
    const std::filesystem::path shaderRoot = GetShaderRoot();
    const std::filesystem::path errorPath = shaderRoot / "forward" / "ErrorFallback.slang";
    REQUIRE(std::filesystem::exists(errorPath));

    renderer::rhi::DiagnosticSink diagnostics;
    renderer::rhi::NullRhiDevice device(renderer::rhi::DeviceDesc{.diagnostics = &diagnostics});

    {
        renderer::ShaderCompiler compiler(renderer::ShaderCompilerConfig{
            .searchPaths = {shaderRoot / "common", shaderRoot},
            .enableDiskCache = false,
            .diagnostics = &diagnostics,
        });

        const auto errorCompiled = compiler.Compile(renderer::ShaderCompileRequest{
            .name = "ErrorFallbackFile",
            .sourcePath = errorPath,
            .stages = {
                {renderer::rhi::ShaderStage::Vertex, "vsMain"},
                {renderer::rhi::ShaderStage::Fragment, "fsMain"},
            },
        });
        INFO(errorCompiled.diagnostics);
        REQUIRE(errorCompiled.success);
        CHECK(errorCompiled.reflection.ValidateGltfVertexInputs());
        CHECK(errorCompiled.reflection.FindSet(0u) != nullptr);
        CHECK(errorCompiled.reflection.FindSet(2u) == nullptr);
        REQUIRE_FALSE(errorCompiled.reflection.pushConstantRanges.empty());
        CHECK(errorCompiled.reflection.pushConstantRanges[0].size == 16u);

        renderer::PipelineCache pipelineCache(device, &compiler, &diagnostics);
        renderer::frame::UploadManager uploadManager(device);
        auto mesh = renderer::Mesh::CreateFromDesc(device, uploadManager, MakeTwoSubmeshTriangleMesh());
        REQUIRE(mesh != nullptr);
        uploadManager.FlushAndWait();

        // Material with intentionally null ShaderProgram
        auto brokenMat = std::make_shared<renderer::Material>(
            "BrokenMaterial",
            renderer::RenderBucket::Opaque,
            renderer::RenderState::OpaqueDefault());
        renderer::MaterialInstance brokenInst(device, brokenMat, 2u, &diagnostics);

        renderer::RenderScene scene;
        REQUIRE(scene.AddObject(renderer::RenderObjectDesc{
            .name = "BrokenObj",
            .mesh = mesh.get(),
            .worldMatrix = glm::mat4(1.0f),
            .materialSlots = {&brokenInst, &brokenInst},
        }).IsValid());

        renderer::RenderGraph graph(device, &diagnostics);
        renderer::frame::LinearUploadBuffer linearUpload(device);
        auto descPool = device.CreateDescriptorPool(renderer::rhi::DescriptorPoolDesc{
            .maxSets = 16u,
            .poolSizes = {
                {renderer::rhi::DescriptorType::UniformBuffer, 16u},
                {renderer::rhi::DescriptorType::StorageBuffer, 16u},
            },
            .debugName = "FallbackTestPool",
        });
        auto cmdPool = device.CreateCommandPool(renderer::rhi::QueueType::Graphics);
        const renderer::rhi::TextureHandle fakeSwap = device.CreateTexture(renderer::rhi::TextureDesc{
            .width = 320u,
            .height = 180u,
            .format = renderer::rhi::Format::B8G8R8A8_SRGB,
            .usage = renderer::rhi::TextureUsageFlags::ColorAttachment,
            .debugName = "SwapchainImage",
        });

        renderer::ForwardRenderPath forwardPath(renderer::ForwardRenderPathConfig{
            .toneMapProgram = nullptr,
            .samplerPool = nullptr,
            .diagnostics = &diagnostics,
        });

        const renderer::RenderView view = renderer::RenderView::Create(
            glm::vec3(0.0f, 0.0f, 3.0f),
            glm::vec3(0.0f, 0.0f, 0.0f),
            glm::vec3(0.0f, 1.0f, 0.0f),
            glm::radians(60.0f),
            320u,
            180u);

        renderer::RenderPathContext pathCtx{};
        pathCtx.device = &device;
        pathCtx.pipelineCache = &pipelineCache;
        pathCtx.linearUpload = &linearUpload;
        pathCtx.transientDescriptorPool = descPool.get();
        pathCtx.swapchainTexture = fakeSwap;
        pathCtx.swapchainFormat = renderer::rhi::Format::B8G8R8A8_SRGB;
        pathCtx.swapchainWidth = 320u;
        pathCtx.swapchainHeight = 180u;
        pathCtx.frameSlot = 0u;

        graph.Reset();
        forwardPath.BuildGraph(graph, scene, view, pathCtx);
        REQUIRE(graph.Compile());

        auto* cmd = cmdPool->AllocateCommandList();
        cmd->Begin();
        graph.Execute(*cmd);
        cmd->End();

        // Both submeshes MUST be drawn using ErrorFallback instead of skipped!
        CHECK(forwardPath.GetLastFrameStats().extractedDrawCount == 2u);
        CHECK(forwardPath.GetLastFrameStats().submittedDrawCount == 2u);
        CHECK(pipelineCache.GetErrorFallbackProgram() != nullptr);
        CHECK(pipelineCache.GetCachedPipelineCount() == 1u);

        device.DestroyTexture(fakeSwap);
    }
    CHECK(device.GetLiveResourceCount() == 0u);
}

TEST_CASE("Renderer facade runs BeginFrame/Render/EndFrame end-to-end under NullRhiDevice") {
    const std::filesystem::path shaderRoot = GetShaderRoot();
    renderer::rhi::DiagnosticSink diagnostics;
    renderer::rhi::NullRhiDevice device(renderer::rhi::DeviceDesc{.diagnostics = &diagnostics});

    renderer::rhi::DeviceCapabilities caps = device.GetCapabilities();
    caps.supportsTimestampQueries = true;
    caps.timestampPeriodNs = 1000.0f;
    device.SetCapabilitiesForTesting(caps);

    {
        renderer::ShaderCompiler compiler(renderer::ShaderCompilerConfig{
            .searchPaths = {shaderRoot / "common", shaderRoot},
            .enableDiskCache = false,
            .diagnostics = &diagnostics,
        });

        const auto toneCompiled = compiler.Compile(renderer::ShaderCompileRequest{
            .name = "ToneMapAces",
            .sourcePath = shaderRoot / "postprocess" / "ToneMapAces.slang",
            .stages = {
                {renderer::rhi::ShaderStage::Vertex, "vsMain"},
                {renderer::rhi::ShaderStage::Fragment, "fsMain"},
            },
        });
        REQUIRE(toneCompiled.success);
        auto toneProgram = renderer::ShaderProgram::Create(device, toneCompiled, &diagnostics);
        REQUIRE(toneProgram != nullptr);

        renderer::RendererConfig cfg{};
        cfg.swapchainDesc = renderer::rhi::SwapchainDesc{
            .window = renderer::rhi::NativeWindowHandle{.platform = renderer::rhi::NativeWindowPlatform::Headless},
            .width = 640u,
            .height = 360u,
            .format = renderer::rhi::Format::B8G8R8A8_SRGB,
            .imageCount = 3u,
            .vsync = true,
        };
        cfg.framesInFlight = 2u;
        cfg.enableProfiling = true;
        cfg.shaderCompiler = &compiler;
        cfg.diagnostics = &diagnostics;

        renderer::Renderer renderer(device, cfg);
        REQUIRE(renderer.IsValid());

        auto mesh = renderer::Mesh::CreateFromDesc(device, renderer.GetUploadManager(), MakeTwoSubmeshTriangleMesh());
        REQUIRE(mesh != nullptr);

        // Material using null ShaderProgram -> exercises ErrorFallback seamlessly inside Renderer::Render
        auto mat = std::make_shared<renderer::Material>("FacadeMat");
        renderer::MaterialInstance inst(device, mat, 2u, &diagnostics);

        renderer::RenderScene scene;
        REQUIRE(scene.AddObject(renderer::RenderObjectDesc{
            .name = "FacadeHero",
            .mesh = mesh.get(),
            .worldMatrix = glm::mat4(1.0f),
            .materialSlots = {&inst, &inst},
        }).IsValid());

        renderer::ImmutableSamplerPool samplerPool(device);
        renderer::ForwardRenderPath forwardPath(renderer::ForwardRenderPathConfig{
            .toneMapProgram = toneProgram,
            .samplerPool = &samplerPool,
            .diagnostics = &diagnostics,
        });

        const renderer::RenderView view = renderer::RenderView::Create(
            glm::vec3(0.0f, 0.0f, 3.0f),
            glm::vec3(0.0f, 0.0f, 0.0f),
            glm::vec3(0.0f, 1.0f, 0.0f),
            glm::radians(60.0f),
            640u,
            360u);

        for (int frame = 0; frame < 3; ++frame) {
            REQUIRE(renderer.BeginFrame(16.0));
            REQUIRE(renderer.Render(scene, view, forwardPath));
            REQUIRE(renderer.EndFrame());
        }

        const auto& snap = renderer.GetLastProfileSnapshot();
        CHECK(snap.frameIndex == 3u);
        CHECK(snap.renderGraphCompiledPasses == 2u);
        CHECK(snap.FindGpuPassMs("MainForwardPass") > 0.0);
        CHECK(snap.FindGpuPassMs("PostProcessPass") > 0.0);

        const std::string rgDump = renderer.DumpLastRenderGraphText();
        CHECK(rgDump.find("MainForwardPass") != std::string::npos);
        CHECK(rgDump.find("PostProcessPass") != std::string::npos);

        // Minimized 0x0 skips BeginFrame cleanly, then Resize recovers.
        REQUIRE(renderer.Resize(0u, 0u));
        CHECK_FALSE(renderer.BeginFrame(16.0));
        REQUIRE(renderer.Resize(800u, 600u));
        REQUIRE(renderer.BeginFrame(16.0));
        REQUIRE(renderer.Render(scene, view, forwardPath));
        REQUIRE(renderer.EndFrame());

        renderer.WaitIdle();
        forwardPath.SetToneMapProgram(nullptr);
        toneProgram.reset();
        mesh.reset();
        renderer.Shutdown();
    }

    CHECK(device.GetLiveResourceCount() == 0u);
}

#if defined(RENDERER_ENABLE_THREAD_ASSERTIONS) && RENDERER_ENABLE_THREAD_ASSERTIONS
TEST_CASE("Debug thread-affinity guards catch cross-thread mutations on RenderGraph, RenderScene, and ShaderHotReloader") {
    renderer::rhi::NullRhiDevice device;
    renderer::RenderGraph graph(device);
    renderer::RenderScene scene;
    renderer::ShaderHotReloader reloader(renderer::ShaderHotReloaderConfig{.device = &device});

    std::atomic<uint32_t> violations{0u};
    renderer::frame::ScopedThreadAffinityViolationHandler guard([&](std::string_view) {
        ++violations;
    });

    std::thread worker([&]() {
        graph.Reset();
        scene.Clear();
        (void)reloader.PollAndReload();
    });
    worker.join();

    CHECK(violations.load() >= 3u);
}
#endif
