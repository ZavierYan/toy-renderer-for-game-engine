#include <doctest/doctest.h>

#include <renderer/rhi/diagnostics.hpp>
#include <renderer/rhi/null_backend.hpp>
#include <renderer/shader/material.hpp>
#include <renderer/shader/material_instance.hpp>
#include <renderer/shader/pipeline_cache.hpp>
#include <renderer/shader/shader_compiler.hpp>
#include <renderer/shader/shader_program.hpp>
#include <renderer/shader/shader_reflection.hpp>

#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#if defined(__has_include)
#if __has_include(<slang.h>)
#error "Public renderer_core shader headers must not leak <slang.h> to consumers"
#endif
#if __has_include(<vulkan/vulkan.h>)
#error "Public renderer_core shader headers must not leak <vulkan/vulkan.h> to consumers"
#endif
#endif

namespace {

class TempDirGuard {
public:
    explicit TempDirGuard(std::string_view prefix) {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path_ = std::filesystem::temp_directory_path() /
                (std::string(prefix) + "_" + std::to_string(stamp));
        std::filesystem::create_directories(path_);
    }

    ~TempDirGuard() {
        std::error_code ec;
        std::filesystem::remove_all(path_, ec);
    }

    [[nodiscard]] const std::filesystem::path& Path() const noexcept { return path_; }

private:
    std::filesystem::path path_;
};

void WriteTextFile(const std::filesystem::path& path, std::string_view content) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    REQUIRE(out.is_open());
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
    out.flush();
    REQUIRE(out.good());
}

constexpr std::string_view kCommonModuleSource = R"SLANG(
module TestCommon;

public struct FrameUniforms {
    public float4x4 viewProj;
    public float4 cameraPos;
};

public struct ObjectData {
    public float4x4 worldMatrix;
    public float4x4 normalMatrix;
};

public struct GltfVertexInput {
    public float3 position : POSITION;
    public float3 normal   : NORMAL;
    public float4 tangent  : TANGENT;
    public float2 uv0      : TEXCOORD0;
};

public float3 ApplyCommonTint(float3 color) {
    return color * float3(1.0, 1.0, 1.0);
}
)SLANG";

constexpr std::string_view kForwardShaderSource = R"SLANG(
import TestCommon;

[[vk::binding(0, 0)]] ConstantBuffer<FrameUniforms> gFrame;
[[vk::binding(1, 0)]] StructuredBuffer<ObjectData> gObjects;

[[vk::binding(0, 1)]] Texture2D gPassShadowMap;
[[vk::binding(1, 1)]] SamplerState gPassSampler;

struct MaterialParams {
    float4 baseColorFactor;
    float metallicFactor;
    float roughnessFactor;
    Texture2D baseColorTex;
    SamplerState baseColorSampler;
};

ParameterBlock<MaterialParams> gMaterial : register(space2);

struct DrawPushConstants {
    uint objectIndex;
    uint _pad0;
    uint _pad1;
    uint _pad2;
};

[[vk::push_constant]] DrawPushConstants gDraw;

struct VsOut {
    float4 clipPos : SV_Position;
    float3 worldNormal : NORMAL;
    float2 uv : TEXCOORD0;
};

[shader("vertex")]
VsOut vsMain(GltfVertexInput input) {
    VsOut output;
    ObjectData obj = gObjects[gDraw.objectIndex];
    float4 worldPos = mul(obj.worldMatrix, float4(input.position, 1.0));
    output.clipPos = mul(gFrame.viewProj, worldPos);
    output.worldNormal = mul((float3x3)obj.normalMatrix, input.normal);
    output.uv = input.uv0;
    return output;
}

[shader("fragment")]
float4 fsMain(VsOut input) : SV_Target0 {
    float4 texColor = gMaterial.baseColorTex.Sample(gMaterial.baseColorSampler, input.uv);
    float shadow = gPassShadowMap.Sample(gPassSampler, input.uv).r;
    float3 lit = ApplyCommonTint(texColor.rgb * gMaterial.baseColorFactor.rgb) *
                 (0.5 + 0.5 * shadow) * (1.0 - 0.1 * gMaterial.metallicFactor + 0.1 * gMaterial.roughnessFactor);
    return float4(lit, texColor.a * gMaterial.baseColorFactor.a);
}
)SLANG";

constexpr std::string_view kFullscreenShaderSource = R"SLANG(
[[vk::binding(0, 1)]] Texture2D gSceneColorHDR;
[[vk::binding(1, 1)]] SamplerState gLinearSampler;

struct VsOut {
    float4 pos : SV_Position;
    float2 uv : TEXCOORD0;
};

[shader("vertex")]
VsOut vsMain(uint vertexId : SV_VertexID) {
    VsOut output;
    float2 uv = float2((vertexId << 1) & 2, vertexId & 2);
    output.uv = uv;
    output.pos = float4(uv * 2.0 - 1.0, 0.0, 1.0);
    return output;
}

[shader("fragment")]
float4 fsMain(VsOut input) : SV_Target0 {
    float3 hdr = gSceneColorHDR.Sample(gLinearSampler, input.uv).rgb;
    return float4(hdr / (hdr + 1.0), 1.0);
}
)SLANG";

} // namespace

TEST_CASE("ShaderCompiler compiles real Slang with imported module, reflects Set 0/1/2, push constants, and glTF vertex inputs") {
    TempDirGuard tempDir("slang_test_reflect");
    const auto shaderDir = tempDir.Path() / "shaders";
    const auto cacheDir = tempDir.Path() / "cache";

    const auto commonPath = shaderDir / "TestCommon.slang";
    const auto mainPath = shaderDir / "ForwardTest.slang";
    WriteTextFile(commonPath, kCommonModuleSource);
    WriteTextFile(mainPath, kForwardShaderSource);

    renderer::rhi::DiagnosticSink diagnostics;
    renderer::ShaderCompiler compiler(renderer::ShaderCompilerConfig{
        .searchPaths = {shaderDir},
        .cacheDirectory = cacheDir,
        .enableDiskCache = true,
        .diagnostics = &diagnostics,
    });

    renderer::ShaderCompileRequest request;
    request.name = "ForwardTest";
    request.sourcePath = mainPath;
    request.stages = {
        {renderer::rhi::ShaderStage::Vertex, "vsMain"},
        {renderer::rhi::ShaderStage::Fragment, "fsMain"},
    };

    const renderer::ShaderCompileResult result = compiler.Compile(request);
    INFO(result.diagnostics);
    REQUIRE(result.success);
    CHECK_FALSE(result.fromDiskCache);
    REQUIRE(result.stages.size() == 2u);

    for (const auto& stage : result.stages) {
        REQUIRE_FALSE(stage.spirv.empty());
        CHECK(stage.spirv[0] == 0x07230203u); // SPIR-V magic number
    }

    const auto& refl = result.reflection;

    // Set 0: FrameUniforms UBO + ObjectData StructuredBuffer
    const auto* set0 = refl.FindSet(0u);
    REQUIRE(set0 != nullptr);
    const auto* frameBinding = set0->FindBinding(0u);
    REQUIRE(frameBinding != nullptr);
    CHECK(frameBinding->descriptorType == renderer::rhi::DescriptorType::UniformBuffer);
    const auto* objBinding = set0->FindBinding(1u);
    REQUIRE(objBinding != nullptr);
    CHECK(objBinding->descriptorType == renderer::rhi::DescriptorType::StorageBuffer);

    // Set 1: Pass Texture2D + SamplerState
    const auto* set1 = refl.FindSet(1u);
    REQUIRE(set1 != nullptr);
    const auto* shadowBinding = set1->FindBinding(0u);
    REQUIRE(shadowBinding != nullptr);
    CHECK(shadowBinding->descriptorType == renderer::rhi::DescriptorType::SampledImage);
    const auto* passSamplerBinding = set1->FindBinding(1u);
    REQUIRE(passSamplerBinding != nullptr);
    CHECK(passSamplerBinding->descriptorType == renderer::rhi::DescriptorType::Sampler);

    // Set 2: Material ParameterBlock<MaterialParams>
    const auto* set2 = refl.FindSet(2u);
    REQUIRE(set2 != nullptr);
    CHECK(refl.hasMaterialUniformBuffer);
    CHECK(refl.materialUniformBufferSize >= 24u);

    const auto* baseColorParam = refl.FindMaterialParam("baseColorFactor");
    REQUIRE(baseColorParam != nullptr);
    CHECK(baseColorParam->type == renderer::ShaderValueType::Vec4);
    CHECK(baseColorParam->byteSize == 16u);

    const auto* metallicParam = refl.FindMaterialParam("metallicFactor");
    REQUIRE(metallicParam != nullptr);
    CHECK(metallicParam->type == renderer::ShaderValueType::Float);
    CHECK(metallicParam->byteSize == 4u);

    const auto* roughnessParam = refl.FindMaterialParam("roughnessFactor");
    REQUIRE(roughnessParam != nullptr);
    CHECK(roughnessParam->type == renderer::ShaderValueType::Float);
    CHECK(roughnessParam->byteSize == 4u);

    const auto* texParam = refl.FindMaterialParam("baseColorTex");
    REQUIRE(texParam != nullptr);
    CHECK(texParam->type == renderer::ShaderValueType::Texture2D);

    const auto* sampParam = refl.FindMaterialParam("baseColorSampler");
    REQUIRE(sampParam != nullptr);
    CHECK(sampParam->type == renderer::ShaderValueType::Sampler);

    // Push Constants: DrawPushConstants (16 bytes)
    REQUIRE_FALSE(refl.pushConstantRanges.empty());
    CHECK(refl.pushConstantRanges[0].size == 16u);

    // glTF vertex input slots: POSITION, NORMAL, TANGENT, TEXCOORD0
    CHECK_FALSE(refl.HasEmptyVertexInput());
    CHECK(refl.vertexInputs.size() == 4u);
    std::vector<std::string> vertexErrors;
    CHECK(refl.ValidateGltfVertexInputs(&vertexErrors));
    CHECK(vertexErrors.empty());

    // Dependency tracking includes both main shader and imported module
    CHECK(result.dependencyFiles.size() >= 2u);
}

TEST_CASE("ShaderCompiler reflects empty vertex input for fullscreen post-process pass") {
    TempDirGuard tempDir("slang_test_fullscreen");
    const auto shaderDir = tempDir.Path() / "shaders";
    const auto mainPath = shaderDir / "ToneMap.slang";
    WriteTextFile(mainPath, kFullscreenShaderSource);

    renderer::ShaderCompiler compiler(renderer::ShaderCompilerConfig{
        .searchPaths = {shaderDir},
        .enableDiskCache = false,
    });

    renderer::ShaderCompileRequest request;
    request.name = "ToneMap";
    request.sourcePath = mainPath;
    request.stages = {
        {renderer::rhi::ShaderStage::Vertex, "vsMain"},
        {renderer::rhi::ShaderStage::Fragment, "fsMain"},
    };

    const renderer::ShaderCompileResult result = compiler.Compile(request);
    INFO(result.diagnostics);
    REQUIRE(result.success);
    CHECK(result.reflection.HasEmptyVertexInput());
    CHECK(result.reflection.ValidateGltfVertexInputs());

    std::vector<renderer::rhi::VertexBindingDesc> bindings;
    std::vector<renderer::rhi::VertexAttributeDesc> attrs;
    result.reflection.BuildGltfVertexInputLayout(bindings, attrs);
    CHECK(bindings.empty());
    CHECK(attrs.empty());

    const auto* set1 = result.reflection.FindSet(1u);
    REQUIRE(set1 != nullptr);
    CHECK(set1->bindings.size() == 2u);
}

TEST_CASE("ShaderCompiler hits disk cache on repeat load and invalidates when source or imported module changes") {
    TempDirGuard tempDir("slang_test_cache");
    const auto shaderDir = tempDir.Path() / "shaders";
    const auto cacheDir = tempDir.Path() / "cache";

    const auto commonPath = shaderDir / "TestCommon.slang";
    const auto mainPath = shaderDir / "ForwardTest.slang";
    WriteTextFile(commonPath, kCommonModuleSource);
    WriteTextFile(mainPath, kForwardShaderSource);

    renderer::ShaderCompilerConfig cfg;
    cfg.searchPaths = {shaderDir};
    cfg.cacheDirectory = cacheDir;
    cfg.enableDiskCache = true;

    renderer::ShaderCompileRequest request;
    request.name = "ForwardTest";
    request.sourcePath = mainPath;
    request.stages = {
        {renderer::rhi::ShaderStage::Vertex, "vsMain"},
        {renderer::rhi::ShaderStage::Fragment, "fsMain"},
    };

    // 1. Cold compile -> cache miss
    renderer::ShaderCompiler compiler1(cfg);
    const auto first = compiler1.Compile(request);
    REQUIRE(first.success);
    CHECK_FALSE(first.fromDiskCache);
    CHECK(compiler1.GetCacheMissCount() == 1u);
    CHECK(compiler1.GetCacheHitCount() == 0u);

    // 2. Second load (fresh compiler instance) -> disk cache hit, identical reflection & SPIR-V
    renderer::ShaderCompiler compiler2(cfg);
    const auto second = compiler2.Compile(request);
    REQUIRE(second.success);
    CHECK(second.fromDiskCache);
    CHECK(compiler2.GetCacheHitCount() == 1u);
    CHECK(second.reflection == first.reflection);
    REQUIRE(second.stages.size() == first.stages.size());
    CHECK(second.stages[0].spirv == first.stages[0].spirv);
    CHECK(second.stages[1].spirv == first.stages[1].spirv);

    // 3. Edit imported module -> automatic cache invalidation & recompile
    std::string modifiedCommon(kCommonModuleSource);
    const auto pos = modifiedCommon.find("float3(1.0, 1.0, 1.0)");
    REQUIRE(pos != std::string::npos);
    modifiedCommon.replace(pos, 21u, "float3(0.5, 0.8, 1.0)");
    WriteTextFile(commonPath, modifiedCommon);

    renderer::ShaderCompiler compiler3(cfg);
    const auto third = compiler3.Compile(request);
    REQUIRE(third.success);
    CHECK_FALSE(third.fromDiskCache);
    CHECK(third.sourceHash != first.sourceHash);

    // 4. Repeat load after imported module edit -> cache hit again
    const auto fourth = compiler3.Compile(request);
    REQUIRE(fourth.success);
    CHECK(fourth.fromDiskCache);

    // 5. Edit main shader source -> automatic cache invalidation & recompile
    std::string modifiedMain(kForwardShaderSource);
    modifiedMain += "\n// cache-invalidation-edit\n";
    WriteTextFile(mainPath, modifiedMain);

    renderer::ShaderCompiler compiler4(cfg);
    const auto fifth = compiler4.Compile(request);
    REQUIRE(fifth.success);
    CHECK_FALSE(fifth.fromDiskCache);
    CHECK(fifth.sourceHash != third.sourceHash);
}

TEST_CASE("MaterialInstance updates CPU shadow buffer, syncs per-frame-slot dirty data, and reports diagnostics on bad parameters") {
    TempDirGuard tempDir("slang_test_material_instance");
    const auto shaderDir = tempDir.Path() / "shaders";
    const auto commonPath = shaderDir / "TestCommon.slang";
    const auto mainPath = shaderDir / "ForwardTest.slang";
    WriteTextFile(commonPath, kCommonModuleSource);
    WriteTextFile(mainPath, kForwardShaderSource);

    std::vector<std::string> errorMessages;
    renderer::rhi::DiagnosticSink diagnostics([&](const renderer::rhi::DiagnosticMessage& msg) {
        if (msg.severity == renderer::rhi::DiagnosticSeverity::Error) {
            errorMessages.emplace_back(msg.message);
        }
    });

    renderer::rhi::NullRhiDevice device(renderer::rhi::DeviceDesc{.diagnostics = &diagnostics});
    {
        renderer::ShaderCompiler compiler(renderer::ShaderCompilerConfig{
            .searchPaths = {shaderDir},
            .enableDiskCache = false,
            .diagnostics = &diagnostics,
        });

        renderer::ShaderCompileRequest req;
        req.name = "ForwardTest";
        req.sourcePath = mainPath;
        const auto compiled = compiler.Compile(req);
        REQUIRE(compiled.success);

        auto program = renderer::ShaderProgram::Create(device, compiled, &diagnostics);
        REQUIRE(program != nullptr);
        CHECK(program->IsValid());
        CHECK(program->GetPipelineLayout().IsValid());
        CHECK(program->GetDescriptorSetLayout(0u).IsValid());
        CHECK(program->GetDescriptorSetLayout(1u).IsValid());
        CHECK(program->GetDescriptorSetLayout(2u).IsValid());

        auto material = std::make_shared<renderer::Material>(
            "PbrMat",
            renderer::RenderBucket::Opaque,
            renderer::RenderState::OpaqueDefault());
        material->SetShaderProgram(renderer::PassTag::MainForward, program);
        CHECK(material->HasPass(renderer::PassTag::MainForward));
        CHECK_FALSE(material->HasPass(renderer::PassTag::Shadow));
        CHECK(material->GetRenderBucket() == renderer::RenderBucket::Opaque);

        renderer::ImmutableSamplerPool samplerPool(device);
        renderer::MaterialInstance instance(device, material, 2u, &diagnostics, &samplerPool);

        // Both frame slots start dirty
        CHECK(instance.IsSlotDirty(0u));
        CHECK(instance.IsSlotDirty(1u));
        CHECK(instance.GetDescriptorSet(0u).IsValid());
        CHECK(instance.GetDescriptorSet(1u).IsValid());

        const glm::vec4 expectedColor(0.25f, 0.5f, 0.75f, 1.0f);
        CHECK(instance.SetVec4("baseColorFactor", expectedColor));
        CHECK(instance.SetFloat("metallicFactor", 0.8f));
        CHECK(instance.SetFloat("roughnessFactor", 0.3f));

        // Verify texture & sampler binding via preset sampler pool
        const auto dummyTex = device.CreateTexture(renderer::rhi::TextureDesc{
            .width = 4u,
            .height = 4u,
            .format = renderer::rhi::Format::R8G8B8A8_SRGB,
            .usage = renderer::rhi::TextureUsageFlags::Sampled,
            .debugName = "DummyBaseColor",
        });
        REQUIRE(dummyTex.IsValid());
        CHECK(instance.SetTexture("baseColorTex", dummyTex, renderer::SamplerPreset::LinearRepeat));
        CHECK(instance.SetSampler("baseColorSampler", renderer::SamplerPreset::AnisoRepeat));

        // Sync only frame slot 0 -> slot 0 becomes clean, slot 1 stays dirty!
        instance.SyncFrameSlot(0u);
        CHECK_FALSE(instance.IsSlotDirty(0u));
        CHECK(instance.IsSlotDirty(1u));

        // Inspect mapped CPU-visible buffer in NullRhiDevice to verify exact shadow buffer bytes were synced
        const auto* baseColorParam = program->GetReflection().FindMaterialParam("baseColorFactor");
        const auto* metallicParam = program->GetReflection().FindMaterialParam("metallicFactor");
        const auto* roughnessParam = program->GetReflection().FindMaterialParam("roughnessFactor");
        REQUIRE(baseColorParam != nullptr);
        REQUIRE(metallicParam != nullptr);
        REQUIRE(roughnessParam != nullptr);

        void* mappedSlot0 = device.MapBuffer(instance.GetUniformBuffer(0u));
        REQUIRE(mappedSlot0 != nullptr);
        glm::vec4 syncedColor(0.0f);
        float syncedMetallic = 0.0f;
        float syncedRoughness = 0.0f;
        std::memcpy(&syncedColor, static_cast<const uint8_t*>(mappedSlot0) + baseColorParam->byteOffset, sizeof(glm::vec4));
        std::memcpy(&syncedMetallic, static_cast<const uint8_t*>(mappedSlot0) + metallicParam->byteOffset, sizeof(float));
        std::memcpy(&syncedRoughness, static_cast<const uint8_t*>(mappedSlot0) + roughnessParam->byteOffset, sizeof(float));
        device.UnmapBuffer(instance.GetUniformBuffer(0u));

        CHECK(syncedColor == expectedColor);
        CHECK(syncedMetallic == doctest::Approx(0.8f));
        CHECK(syncedRoughness == doctest::Approx(0.3f));

        // Sync frame slot 1 -> now slot 1 is also clean
        instance.SyncFrameSlot(1u);
        CHECK_FALSE(instance.IsSlotDirty(1u));

        // Updating a parameter dirties BOTH frame slots again
        CHECK(instance.SetFloat("roughnessFactor", 0.9f));
        CHECK(instance.IsSlotDirty(0u));
        CHECK(instance.IsSlotDirty(1u));

        // Unknown parameter & type mismatch emit clear diagnostics via DiagnosticCallback
        errorMessages.clear();
        CHECK_FALSE(instance.SetFloat("nonExistentParam", 1.0f));
        CHECK_FALSE(instance.SetFloat("baseColorFactor", 1.0f)); // Vec4 vs Float
        CHECK_FALSE(instance.SetVec4("metallicFactor", glm::vec4(1.0f))); // Float vs Vec4
        CHECK_FALSE(instance.SetTexture("baseColorFactor", dummyTex)); // Vec4 vs Texture2D
        CHECK(errorMessages.size() == 4u);
        CHECK(errorMessages[0].find("nonExistentParam") != std::string::npos);
        CHECK(errorMessages[1].find("Type mismatch") != std::string::npos);

        device.DestroyTexture(dummyTex);
    }

    // All GPU resources created by ShaderProgram, ImmutableSamplerPool, and MaterialInstance are released cleanly
    CHECK(device.GetLiveResourceCount() == 0u);
}

TEST_CASE("PipelineCache lazily creates and reuses pipelines by key and falls back to ErrorFallback on compile error") {
    TempDirGuard tempDir("slang_test_pipeline_cache");
    const auto shaderDir = tempDir.Path() / "shaders";
    const auto commonPath = shaderDir / "TestCommon.slang";
    const auto mainPath = shaderDir / "ForwardTest.slang";
    const auto brokenPath = shaderDir / "Broken.slang";
    WriteTextFile(commonPath, kCommonModuleSource);
    WriteTextFile(mainPath, kForwardShaderSource);
    WriteTextFile(brokenPath, "this is not valid slang syntax @@@ ;;;");

    std::vector<std::string> warnings;
    std::vector<std::string> errors;
    renderer::rhi::DiagnosticSink diagnostics([&](const renderer::rhi::DiagnosticMessage& msg) {
        if (msg.severity == renderer::rhi::DiagnosticSeverity::Warn) {
            warnings.emplace_back(msg.message);
        } else if (msg.severity == renderer::rhi::DiagnosticSeverity::Error) {
            errors.emplace_back(msg.message);
        }
    });

    renderer::rhi::NullRhiDevice device(renderer::rhi::DeviceDesc{.diagnostics = &diagnostics});
    {
        renderer::ShaderCompiler compiler(renderer::ShaderCompilerConfig{
            .searchPaths = {shaderDir},
            .enableDiskCache = false,
            .diagnostics = &diagnostics,
        });

        renderer::ShaderCompileRequest req;
        req.name = "ForwardTest";
        req.sourcePath = mainPath;
        const auto compiled = compiler.Compile(req);
        REQUIRE(compiled.success);

        auto program = renderer::ShaderProgram::Create(device, compiled, &diagnostics);
        REQUIRE(program != nullptr);

        renderer::PipelineCache cache(device, &compiler, &diagnostics);

        const renderer::PipelineAttachmentFormats hdrAttachments{
            .colorFormats = {renderer::rhi::Format::R16G16B16A16_SFLOAT},
            .depthFormat = renderer::rhi::Format::D32_SFLOAT,
            .sampleCount = 1u,
        };

        const auto pOpaque1 = cache.GetOrCreate(program, renderer::RenderState::OpaqueDefault(), hdrAttachments);
        REQUIRE(pOpaque1.IsValid());
        CHECK(cache.GetMissCount() == 1u);
        CHECK(cache.GetHitCount() == 0u);

        // Exact same key -> cache hit returning the exact same PipelineHandle
        const auto pOpaque2 = cache.GetOrCreate(program, renderer::RenderState::OpaqueDefault(), hdrAttachments);
        CHECK(pOpaque2 == pOpaque1);
        CHECK(cache.GetHitCount() == 1u);
        CHECK(cache.GetCachedPipelineCount() == 1u);

        // Different RenderState (Transparent) -> new pipeline
        const auto pTrans = cache.GetOrCreate(program, renderer::RenderState::TransparentDefault(), hdrAttachments);
        REQUIRE(pTrans.IsValid());
        CHECK(pTrans != pOpaque1);
        CHECK(cache.GetCachedPipelineCount() == 2u);

        // Different AttachmentFormats (Swapchain sRGB) -> new pipeline
        const renderer::PipelineAttachmentFormats swapchainAttachments{
            .colorFormats = {renderer::rhi::Format::B8G8R8A8_SRGB},
            .depthFormat = renderer::rhi::Format::Unknown,
            .sampleCount = 1u,
        };
        const auto pSwap = cache.GetOrCreate(program, renderer::RenderState::OpaqueDefault(), swapchainAttachments);
        REQUIRE(pSwap.IsValid());
        CHECK(pSwap != pOpaque1);
        CHECK(cache.GetCachedPipelineCount() == 3u);

        // Different SampleCount -> new pipeline
        renderer::PipelineAttachmentFormats msaaAttachments = hdrAttachments;
        msaaAttachments.sampleCount = 4u;
        const auto pMsaa = cache.GetOrCreate(program, renderer::RenderState::OpaqueDefault(), msaaAttachments);
        REQUIRE(pMsaa.IsValid());
        CHECK(pMsaa != pOpaque1);
        CHECK(cache.GetCachedPipelineCount() == 4u);

        // Concurrent read lookups under std::shared_mutex
        std::vector<std::thread> readers;
        for (int t = 0; t < 4; ++t) {
            readers.emplace_back([&]() {
                for (int i = 0; i < 32; ++i) {
                    const auto h = cache.GetOrCreate(program, renderer::RenderState::OpaqueDefault(), hdrAttachments);
                    CHECK(h == pOpaque1);
                }
            });
        }
        for (auto& th : readers) {
            th.join();
        }

        // Compile failure -> ShaderProgram::Create returns nullptr -> PipelineCache falls back to ErrorFallback
        renderer::ShaderCompileRequest brokenReq;
        brokenReq.name = "BrokenShader";
        brokenReq.sourcePath = brokenPath;
        const auto brokenCompiled = compiler.Compile(brokenReq);
        CHECK_FALSE(brokenCompiled.success);
        CHECK_FALSE(errors.empty());

        auto brokenProgram = renderer::ShaderProgram::Create(device, brokenCompiled, &diagnostics);
        CHECK(brokenProgram == nullptr);

        const auto pFallback1 = cache.GetOrCreate(brokenProgram, renderer::RenderState::OpaqueDefault(), hdrAttachments);
        REQUIRE(pFallback1.IsValid());
        CHECK(pFallback1 != pOpaque1);
        CHECK_FALSE(warnings.empty());

        const auto fallbackProg = cache.GetErrorFallbackProgram();
        REQUIRE(fallbackProg != nullptr);
        CHECK(fallbackProg->IsErrorFallback());

        // Second lookup with failed program reuses cached ErrorFallback pipeline
        const auto pFallback2 = cache.GetOrCreate(brokenProgram, renderer::RenderState::OpaqueDefault(), hdrAttachments);
        CHECK(pFallback2 == pFallback1);

        // InvalidateProgram removes pipelines for that program
        cache.InvalidateProgram(program->GetId());
        CHECK(cache.GetCachedPipelineCount() == 1u); // Only ErrorFallback remains
    }

    CHECK(device.GetLiveResourceCount() == 0u);
}

TEST_CASE("MaterialInstance::SetMat3 packs glm::mat3 with std140 16-byte column stride") {
    constexpr std::string_view kMat3Shader = R"SLANG(
struct Mat3Params {
    float3x3 normalXform;
    float4 color;
};
[[vk::binding(0, 2)]] ParameterBlock<Mat3Params> gMaterial;
struct VsIn { float3 pos : POSITION; };
struct VsOut { float4 clip : SV_Position; };
[shader("vertex")] VsOut vsMain(VsIn i) { VsOut o; o.clip = float4(i.pos, 1.0); return o; }
[shader("fragment")] float4 fsMain(VsOut i) : SV_Target0 {
    float3 v = mul(gMaterial.normalXform, float3(1.0, 2.0, 3.0));
    return float4(v, 1.0) * gMaterial.color;
}
)SLANG";

    renderer::rhi::DiagnosticSink diagnostics;
    renderer::ShaderCompiler compiler(renderer::ShaderCompilerConfig{
        .enableDiskCache = false,
        .diagnostics = &diagnostics,
    });
    const auto compiled = compiler.Compile(renderer::ShaderCompileRequest{
        .name = "Mat3Std140Test",
        .inlineSource = std::string(kMat3Shader),
        .stages = {
            {renderer::rhi::ShaderStage::Vertex, "vsMain"},
            {renderer::rhi::ShaderStage::Fragment, "fsMain"},
        },
    });
    INFO(compiled.diagnostics);
    REQUIRE(compiled.success);

    const auto* mat3Param = compiled.reflection.FindMaterialParam("normalXform");
    REQUIRE(mat3Param != nullptr);
    CHECK(mat3Param->type == renderer::ShaderValueType::Mat3);
    CHECK(mat3Param->byteSize >= 44u);

    renderer::rhi::NullRhiDevice device(renderer::rhi::DeviceDesc{.diagnostics = &diagnostics});
    {
        auto program = renderer::ShaderProgram::Create(device, compiled, &diagnostics);
        REQUIRE(program != nullptr);
        auto mat = std::make_shared<renderer::Material>("Mat3TestMat");
        mat->SetShaderProgram(renderer::PassTag::MainForward, program);

        renderer::MaterialInstance inst(device, mat, 1u, &diagnostics);
        const glm::mat3 m(
            glm::vec3(1.0f, 2.0f, 3.0f),
            glm::vec3(4.0f, 5.0f, 6.0f),
            glm::vec3(7.0f, 8.0f, 9.0f));
        REQUIRE(inst.SetMat3("normalXform", m));
        REQUIRE(inst.SetVec4("color", glm::vec4(0.25f, 0.5f, 0.75f, 1.0f)));
        inst.SyncFrameSlot(0u);

        const auto& shadow = inst.GetShadowBuffer();
        REQUIRE(mat3Param->byteOffset + 48u <= shadow.size());

        glm::vec4 cols[3]{};
        std::memcpy(cols, shadow.data() + mat3Param->byteOffset, sizeof(cols));
        CHECK(cols[0].x == doctest::Approx(1.0f));
        CHECK(cols[0].y == doctest::Approx(2.0f));
        CHECK(cols[0].z == doctest::Approx(3.0f));
        CHECK(cols[0].w == doctest::Approx(0.0f));

        CHECK(cols[1].x == doctest::Approx(4.0f));
        CHECK(cols[1].y == doctest::Approx(5.0f));
        CHECK(cols[1].z == doctest::Approx(6.0f));
        CHECK(cols[1].w == doctest::Approx(0.0f));

        CHECK(cols[2].x == doctest::Approx(7.0f));
        CHECK(cols[2].y == doctest::Approx(8.0f));
        CHECK(cols[2].z == doctest::Approx(9.0f));
        CHECK(cols[2].w == doctest::Approx(0.0f));
    }
    CHECK(device.GetLiveResourceCount() == 0u);
}
