#include <doctest/doctest.h>

#include <renderer/asset/mesh_desc.hpp>
#include <renderer/frame/linear_upload_buffer.hpp>
#include <renderer/frame/upload_manager.hpp>
#include <renderer/graph/render_graph.hpp>
#include <renderer/path/forward_render_path.hpp>
#include <renderer/rhi/diagnostics.hpp>
#include <renderer/rhi/null_backend.hpp>
#include <renderer/scene/mesh.hpp>
#include <renderer/scene/render_scene.hpp>
#include <renderer/scene/render_view.hpp>
#include <renderer/shader/material.hpp>
#include <renderer/shader/material_instance.hpp>
#include <renderer/shader/pipeline_cache.hpp>
#include <renderer/shader/shader_compiler.hpp>
#include <renderer/shader/shader_program.hpp>

#include <glm/gtc/matrix_transform.hpp>

#include <cmath>
#include <filesystem>
#include <memory>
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
        CHECK(bb->swapchainBackbuffer.IsValid());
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
