#include <doctest/doctest.h>

#include <renderer/frame/deferred_deletion_queue.hpp>
#include <renderer/frame/frame_timeline.hpp>
#include <renderer/rhi/diagnostics.hpp>
#include <renderer/rhi/null_backend.hpp>
#include <renderer/shader/material.hpp>
#include <renderer/shader/material_instance.hpp>
#include <renderer/shader/pipeline_cache.hpp>
#include <renderer/shader/shader_compiler.hpp>
#include <renderer/shader/shader_hot_reload.hpp>
#include <renderer/shader/shader_program.hpp>

#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

std::filesystem::path GetShaderRoot() {
#if defined(RENDERER_SHADER_SOURCE_DIR)
    return std::filesystem::path(RENDERER_SHADER_SOURCE_DIR);
#else
    return std::filesystem::path("shaders");
#endif
}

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

void WriteShaderFile(
    const std::filesystem::path& path,
    std::string_view content,
    std::chrono::seconds mtimeBump = std::chrono::seconds{0}) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    REQUIRE(out.is_open());
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
    out.flush();
    REQUIRE(out.good());
    out.close();

    if (mtimeBump.count() != 0) {
        std::error_code ec;
        const auto current = std::filesystem::last_write_time(path, ec);
        REQUIRE_FALSE(ec);
        std::filesystem::last_write_time(path, current + mtimeBump, ec);
        REQUIRE_FALSE(ec);
    }
}

} // namespace

TEST_CASE("StylizedToon.slang compiles via Slang and reflects FrameData, VertexInput, and ToonParams") {
    const std::filesystem::path shaderRoot = GetShaderRoot();
    renderer::rhi::DiagnosticSink diagnostics;

    renderer::ShaderCompiler compiler(renderer::ShaderCompilerConfig{
        .searchPaths = {shaderRoot / "common", shaderRoot},
        .enableDiskCache = false,
        .diagnostics = &diagnostics,
    });

    const renderer::ShaderCompileResult res = compiler.Compile(renderer::ShaderCompileRequest{
        .name = "StylizedToon",
        .sourcePath = shaderRoot / "forward" / "StylizedToon.slang",
        .stages = {
            {renderer::rhi::ShaderStage::Vertex, "vsMain"},
            {renderer::rhi::ShaderStage::Fragment, "fsMain"},
        },
    });

    INFO("Slang diagnostics: " << res.diagnostics);
    REQUIRE(res.success);
    REQUIRE(res.stages.size() == 2u);
    CHECK(res.reflection.ValidateGltfVertexInputs());

    // Set 0: FrameUniforms + ObjectData
    const auto* set0 = res.reflection.FindSet(0u);
    REQUIRE(set0 != nullptr);
    CHECK(set0->FindBinding(0u) != nullptr);
    CHECK(set0->FindBinding(1u) != nullptr);

    // Push constants: DrawPushConstants (16 bytes)
    REQUIRE_FALSE(res.reflection.pushConstantRanges.empty());
    CHECK(res.reflection.pushConstantRanges[0].size == 16u);

    // Set 2: ToonParams ParameterBlock
    CHECK(res.reflection.hasMaterialUniformBuffer);
    CHECK(res.reflection.materialUniformSet == 2u);
    CHECK(res.reflection.FindMaterialParam("baseColor") != nullptr);
    CHECK(res.reflection.FindMaterialParam("rimColor") != nullptr);
    CHECK(res.reflection.FindMaterialParam("shadowTint") != nullptr);
    CHECK(res.reflection.FindMaterialParam("rimPower") != nullptr);
    CHECK(res.reflection.FindMaterialParam("bandCount") != nullptr);

    // Shared common modules tracked as dependencies
    CHECK(res.dependencyFiles.size() >= 3u);

    renderer::rhi::NullRhiDevice device(renderer::rhi::DeviceDesc{.diagnostics = &diagnostics});
    {
        auto program = renderer::ShaderProgram::Create(device, res, &diagnostics);
        REQUIRE(program != nullptr);
        CHECK(program->IsValid());

        auto material = std::make_shared<renderer::Material>("StylizedToonMat");
        material->SetShaderProgram(renderer::PassTag::MainForward, program);

        renderer::MaterialInstance instance(device, material, 2u, &diagnostics);
        CHECK(instance.SetVec4("baseColor", glm::vec4(0.85f, 0.35f, 0.25f, 1.0f)));
        CHECK(instance.SetVec4("rimColor", glm::vec4(1.0f, 0.92f, 0.75f, 1.0f)));
        CHECK(instance.SetVec4("shadowTint", glm::vec4(0.18f, 0.20f, 0.32f, 1.0f)));
        CHECK(instance.SetFloat("rimPower", 3.0f));
        CHECK(instance.SetFloat("bandCount", 4.0f));
        instance.SyncFrameSlot(0u);
        CHECK_FALSE(instance.IsSlotDirty(0u));
    }
    CHECK(device.GetLiveResourceCount() == 0u);
}

TEST_CASE("DebugNormalUv.slang compiles via Slang and reflects FrameData, VertexInput, and DebugParams") {
    const std::filesystem::path shaderRoot = GetShaderRoot();
    renderer::rhi::DiagnosticSink diagnostics;

    renderer::ShaderCompiler compiler(renderer::ShaderCompilerConfig{
        .searchPaths = {shaderRoot / "common", shaderRoot},
        .enableDiskCache = false,
        .diagnostics = &diagnostics,
    });

    const renderer::ShaderCompileResult res = compiler.Compile(renderer::ShaderCompileRequest{
        .name = "DebugNormalUv",
        .sourcePath = shaderRoot / "forward" / "DebugNormalUv.slang",
        .stages = {
            {renderer::rhi::ShaderStage::Vertex, "vsMain"},
            {renderer::rhi::ShaderStage::Fragment, "fsMain"},
        },
    });

    INFO("Slang diagnostics: " << res.diagnostics);
    REQUIRE(res.success);
    REQUIRE(res.stages.size() == 2u);
    CHECK(res.reflection.ValidateGltfVertexInputs());

    const auto* set0 = res.reflection.FindSet(0u);
    REQUIRE(set0 != nullptr);
    CHECK(set0->FindBinding(0u) != nullptr);
    CHECK(set0->FindBinding(1u) != nullptr);
    REQUIRE_FALSE(res.reflection.pushConstantRanges.empty());
    CHECK(res.reflection.pushConstantRanges[0].size == 16u);

    CHECK(res.reflection.hasMaterialUniformBuffer);
    CHECK(res.reflection.materialUniformSet == 2u);
    CHECK(res.reflection.FindMaterialParam("mode") != nullptr);
    CHECK(res.reflection.FindMaterialParam("uvCheckerScale") != nullptr);
    CHECK(res.reflection.FindMaterialParam("normalStrength") != nullptr);
    CHECK(res.dependencyFiles.size() >= 3u);

    renderer::rhi::NullRhiDevice device(renderer::rhi::DeviceDesc{.diagnostics = &diagnostics});
    {
        auto program = renderer::ShaderProgram::Create(device, res, &diagnostics);
        REQUIRE(program != nullptr);
        CHECK(program->IsValid());

        auto material = std::make_shared<renderer::Material>("DebugNormalUvMat");
        material->SetShaderProgram(renderer::PassTag::MainForward, program);

        renderer::MaterialInstance instance(device, material, 2u, &diagnostics);
        CHECK(instance.SetUint("mode", 0u));
        CHECK(instance.SetFloat("uvCheckerScale", 8.0f));
        CHECK(instance.SetFloat("normalStrength", 1.0f));
        instance.SyncFrameSlot(0u);
        CHECK_FALSE(instance.IsSlotDirty(0u));
    }
    CHECK(device.GetLiveResourceCount() == 0u);
}

TEST_CASE("MaterialInstance::RebuildForProgram preserves compatible params by name, drops incompatible, and retires old GPU buffers") {
    std::vector<renderer::rhi::DiagnosticMessage> diagMessages;
    renderer::rhi::DiagnosticSink diagnostics([&](const renderer::rhi::DiagnosticMessage& msg) {
        diagMessages.push_back(msg);
    });

    constexpr std::string_view kShaderV1 = R"SLANG(
struct Params {
    float4 tint;
    float roughness;
    float extraScalar;
    Texture2D albedoTex;
    SamplerState linearSampler;
};
[[vk::binding(0, 2)]] ParameterBlock<Params> gMaterial;
struct VsIn { float3 pos : POSITION; };
struct VsOut { float4 clip : SV_Position; };
[shader("vertex")] VsOut vsMain(VsIn i) { VsOut o; o.clip = float4(i.pos, 1.0); return o; }
[shader("fragment")] float4 fsMain(VsOut i) : SV_Target0 {
    return gMaterial.albedoTex.Sample(gMaterial.linearSampler, float2(0.5, 0.5)) * gMaterial.tint * gMaterial.roughness + gMaterial.extraScalar;
}
)SLANG";

    // V2 reorders fields (shifting offsets!), changes extraScalar from float -> float4 (incompatible!),
    // adds a new field, and shifts texture/sampler bindings.
    constexpr std::string_view kShaderV2 = R"SLANG(
struct Params {
    float newLeadFloat;
    float roughness;
    float2 _pad;
    float4 extraScalar;
    float4 tint;
    SamplerState linearSampler;
    Texture2D albedoTex;
};
[[vk::binding(0, 2)]] ParameterBlock<Params> gMaterial;
struct VsIn { float3 pos : POSITION; };
struct VsOut { float4 clip : SV_Position; };
[shader("vertex")] VsOut vsMain(VsIn i) { VsOut o; o.clip = float4(i.pos, 1.0); return o; }
[shader("fragment")] float4 fsMain(VsOut i) : SV_Target0 {
    return gMaterial.albedoTex.Sample(gMaterial.linearSampler, float2(0.5, 0.5)) * gMaterial.tint * gMaterial.roughness + gMaterial.extraScalar + gMaterial.newLeadFloat;
}
)SLANG";

    renderer::ShaderCompiler compiler(renderer::ShaderCompilerConfig{
        .enableDiskCache = false,
        .diagnostics = &diagnostics,
    });
    const auto resV1 = compiler.Compile(renderer::ShaderCompileRequest{
        .name = "ParamPreserveTest",
        .inlineSource = std::string(kShaderV1),
        .stages = {{renderer::rhi::ShaderStage::Vertex, "vsMain"}, {renderer::rhi::ShaderStage::Fragment, "fsMain"}},
    });
    const auto resV2 = compiler.Compile(renderer::ShaderCompileRequest{
        .name = "ParamPreserveTest",
        .inlineSource = std::string(kShaderV2),
        .stages = {{renderer::rhi::ShaderStage::Vertex, "vsMain"}, {renderer::rhi::ShaderStage::Fragment, "fsMain"}},
    });
    REQUIRE(resV1.success);
    REQUIRE(resV2.success);

    renderer::rhi::NullRhiDevice device(renderer::rhi::DeviceDesc{.diagnostics = &diagnostics});
    {
        auto progV1 = renderer::ShaderProgram::Create(device, resV1, &diagnostics);
        auto progV2 = renderer::ShaderProgram::Create(device, resV2, &diagnostics);
        REQUIRE(progV1 != nullptr);
        REQUIRE(progV2 != nullptr);

        auto mat = std::make_shared<renderer::Material>("ParamMat");
        mat->SetShaderProgram(renderer::PassTag::MainForward, progV1);

        const auto tex = device.CreateTexture(renderer::rhi::TextureDesc{
            .width = 4u, .height = 4u, .format = renderer::rhi::Format::R8G8B8A8_UNORM,
            .usage = renderer::rhi::TextureUsageFlags::Sampled, .debugName = "TestTex",
        });

        std::vector<renderer::rhi::BufferHandle> retiredBuffers;
        std::vector<std::unique_ptr<renderer::rhi::RhiDescriptorPool>> retiredPools;

        {
            renderer::MaterialInstance inst(device, mat, 2u, &diagnostics);
            inst.SetBufferRetireCallback([&](renderer::rhi::BufferHandle h) {
                retiredBuffers.push_back(h);
            });
            inst.SetDescriptorPoolRetireCallback([&](std::unique_ptr<renderer::rhi::RhiDescriptorPool> p) {
                retiredPools.push_back(std::move(p));
            });

            REQUIRE(inst.SetVec4("tint", glm::vec4(0.25f, 0.5f, 0.75f, 1.0f)));
            REQUIRE(inst.SetFloat("roughness", 0.42f));
            REQUIRE(inst.SetFloat("extraScalar", 9.5f));
            REQUIRE(inst.SetTexture("albedoTex", tex, renderer::SamplerPreset::LinearClamp));
            REQUIRE(inst.SetSampler("linearSampler", renderer::SamplerPreset::NearestRepeat));
            inst.SyncFrameSlot(0u);
            inst.SyncFrameSlot(1u);
            CHECK_FALSE(inst.IsSlotDirty(0u));

            const auto oldBuf0 = inst.GetUniformBuffer(0u);
            const auto oldBuf1 = inst.GetUniformBuffer(1u);

            // Rebuild for V2
            mat->SetShaderProgram(renderer::PassTag::MainForward, progV2);
            const auto stats = inst.RebuildForProgram(progV2);

            CHECK(stats.preservedUniformParams >= 2u);
            CHECK(stats.preservedResourceParams >= 2u);
            CHECK(stats.droppedIncompatibleParams == 1u);

            // Old buffers and descriptor pool were retired, not destroyed immediately
            CHECK(retiredBuffers.size() == 2u);
            CHECK(retiredPools.size() == 1u);
            CHECK(inst.GetUniformBuffer(0u) != oldBuf0);
            CHECK(inst.GetUniformBuffer(1u) != oldBuf1);

            // Frame slots are dirty again after reload
            CHECK(inst.IsSlotDirty(0u));
            CHECK(inst.IsSlotDirty(1u));

            // Verify preserved values at their NEW byte offsets in V2's shadow buffer
            const auto* tintParam = progV2->GetReflection().FindMaterialParam("tint");
            const auto* roughParam = progV2->GetReflection().FindMaterialParam("roughness");
            const auto* extraParam = progV2->GetReflection().FindMaterialParam("extraScalar");
            REQUIRE(tintParam != nullptr);
            REQUIRE(roughParam != nullptr);
            REQUIRE(extraParam != nullptr);

            const auto shadow = inst.GetShadowBuffer();
            glm::vec4 preservedTint{};
            float preservedRoughness = 0.0f;
            glm::vec4 droppedExtra{1.0f};
            std::memcpy(&preservedTint, shadow.data() + tintParam->byteOffset, sizeof(glm::vec4));
            std::memcpy(&preservedRoughness, shadow.data() + roughParam->byteOffset, sizeof(float));
            std::memcpy(&droppedExtra, shadow.data() + extraParam->byteOffset, sizeof(glm::vec4));

            CHECK(preservedTint.x == doctest::Approx(0.25f));
            CHECK(preservedTint.y == doctest::Approx(0.5f));
            CHECK(preservedTint.z == doctest::Approx(0.75f));
            CHECK(preservedTint.w == doctest::Approx(1.0f));
            CHECK(preservedRoughness == doctest::Approx(0.42f));
            // Incompatible type was safely zero-defaulted
            CHECK(droppedExtra.x == doctest::Approx(0.0f));
            CHECK(droppedExtra.y == doctest::Approx(0.0f));
            CHECK(droppedExtra.z == doctest::Approx(0.0f));
            CHECK(droppedExtra.w == doctest::Approx(0.0f));

            inst.SyncFrameSlot(0u);
            CHECK_FALSE(inst.IsSlotDirty(0u));
        }

        // Clean up retired resources and test texture
        for (const auto h : retiredBuffers) {
            device.DestroyBuffer(h);
        }
        retiredPools.clear();
        device.DestroyTexture(tex);
    }
    CHECK(device.GetLiveResourceCount() == 0u);
}

TEST_CASE("ShaderHotReloader cascades reload on imported module change and retires old resources via DeferredDeletionQueue") {
    TempDirGuard tempDir("hot_reload_cascade");
    const auto commonPath = tempDir.Path() / "SharedLib.slang";
    const auto shaderAPath = tempDir.Path() / "ShaderA.slang";
    const auto shaderBPath = tempDir.Path() / "ShaderB.slang";

    WriteShaderFile(commonPath, R"SLANG(
module SharedLib;
public float3 GetBoost() { return float3(1.0, 1.0, 1.0); }
)SLANG");

    WriteShaderFile(shaderAPath, R"SLANG(
import SharedLib;
struct ParamsA { float4 color; float scale; float3 _pad; };
[[vk::binding(0, 2)]] ParameterBlock<ParamsA> gMaterial;
struct VsIn { float3 pos : POSITION; };
struct VsOut { float4 clip : SV_Position; };
[shader("vertex")] VsOut vsMain(VsIn i) { VsOut o; o.clip = float4(i.pos, 1.0); return o; }
[shader("fragment")] float4 fsMain(VsOut i) : SV_Target0 { return float4(gMaterial.color.rgb * GetBoost() * gMaterial.scale, 1.0); }
)SLANG");

    WriteShaderFile(shaderBPath, R"SLANG(
import SharedLib;
struct ParamsB { float4 tint; };
[[vk::binding(0, 2)]] ParameterBlock<ParamsB> gMaterial;
struct VsIn { float3 pos : POSITION; };
struct VsOut { float4 clip : SV_Position; };
[shader("vertex")] VsOut vsMain(VsIn i) { VsOut o; o.clip = float4(i.pos, 1.0); return o; }
[shader("fragment")] float4 fsMain(VsOut i) : SV_Target0 { return float4(gMaterial.tint.rgb * GetBoost(), 1.0); }
)SLANG");

    renderer::rhi::DiagnosticSink diagnostics;
    renderer::rhi::NullRhiDevice device(renderer::rhi::DeviceDesc{.diagnostics = &diagnostics});
    {
        renderer::frame::FrameTimeline timeline(device, "HotReloadTimeline");
        renderer::frame::DeferredDeletionQueue deletionQueue(device);

        renderer::ShaderCompiler compiler(renderer::ShaderCompilerConfig{
            .searchPaths = {tempDir.Path()},
            .enableDiskCache = false,
            .diagnostics = &diagnostics,
        });
        renderer::PipelineCache pipelineCache(device, &compiler, &diagnostics);

        renderer::ShaderCompileRequest reqA{
            .name = "ShaderA",
            .sourcePath = shaderAPath,
            .stages = {{renderer::rhi::ShaderStage::Vertex, "vsMain"}, {renderer::rhi::ShaderStage::Fragment, "fsMain"}},
        };
        renderer::ShaderCompileRequest reqB{
            .name = "ShaderB",
            .sourcePath = shaderBPath,
            .stages = {{renderer::rhi::ShaderStage::Vertex, "vsMain"}, {renderer::rhi::ShaderStage::Fragment, "fsMain"}},
        };

        auto progA = renderer::ShaderProgram::Create(device, compiler.Compile(reqA), &diagnostics);
        auto progB = renderer::ShaderProgram::Create(device, compiler.Compile(reqB), &diagnostics);
        REQUIRE(progA != nullptr);
        REQUIRE(progB != nullptr);
        const uint64_t oldIdA = progA->GetId();
        const uint64_t oldIdB = progB->GetId();

        auto matA = std::make_shared<renderer::Material>("MatA");
        matA->SetShaderProgram(renderer::PassTag::MainForward, progA);
        auto matB = std::make_shared<renderer::Material>("MatB");
        matB->SetShaderProgram(renderer::PassTag::MainForward, progB);

        renderer::MaterialInstance instA(device, matA, 2u, &diagnostics);
        REQUIRE(instA.SetVec4("color", glm::vec4(0.2f, 0.4f, 0.6f, 1.0f)));
        REQUIRE(instA.SetFloat("scale", 2.5f));
        instA.SyncFrameSlot(0u);

        renderer::PipelineAttachmentFormats fmts{};
        fmts.colorFormats = {renderer::rhi::Format::R16G16B16A16_SFLOAT};
        fmts.depthFormat = renderer::rhi::Format::D32_SFLOAT;
        const auto pipeA = pipelineCache.GetOrCreate(*matA, renderer::PassTag::MainForward, fmts);
        const auto pipeB = pipelineCache.GetOrCreate(*matB, renderer::PassTag::MainForward, fmts);
        REQUIRE(pipeA.IsValid());
        REQUIRE(pipeB.IsValid());

        renderer::ShaderHotReloader reloader(renderer::ShaderHotReloaderConfig{
            .device = &device,
            .compiler = &compiler,
            .pipelineCache = &pipelineCache,
            .deletionQueue = &deletionQueue,
            .timeline = &timeline,
            .diagnostics = &diagnostics,
        });
        reloader.RegisterProgram(reqA, progA);
        reloader.RegisterProgram(reqB, progB);
        reloader.TrackMaterial(matA, renderer::PassTag::MainForward);
        reloader.TrackMaterial(matB, renderer::PassTag::MainForward);
        reloader.TrackMaterialInstance(&instA);

        // Release local strong refs so hot reload drops the old ShaderPrograms into DeferredDeletionQueue
        progA.reset();
        progB.reset();

        // Advance timeline to 5 (simulating in-flight GPU work up to timeline 5)
        for (int i = 0; i < 5; ++i) {
            (void)timeline.Advance();
        }
        REQUIRE(timeline.GetCurrentValue() == 5u);

        // No files changed yet -> PollAndReload does nothing
        const auto idleReport = reloader.PollAndReload();
        CHECK(idleReport.reloadedPrograms == 0u);
        CHECK(idleReport.failedPrograms == 0u);
        CHECK(deletionQueue.GetPendingCount() == 0u);

        // Modify the shared imported module -> BOTH ShaderA and ShaderB must cascade-reload!
        WriteShaderFile(commonPath, R"SLANG(
module SharedLib;
public float3 GetBoost() { return float3(2.0, 1.5, 0.5); }
)SLANG", std::chrono::seconds{2});

        const auto cascadeReport = reloader.PollAndReload();
        CHECK(cascadeReport.reloadedPrograms == 2u);
        CHECK(cascadeReport.failedPrograms == 0u);
        CHECK(cascadeReport.updatedMaterials == 2u);
        CHECK(cascadeReport.updatedInstances == 1u);

        CHECK(matA->GetShaderProgram(renderer::PassTag::MainForward)->GetId() != oldIdA);
        CHECK(matB->GetShaderProgram(renderer::PassTag::MainForward)->GetId() != oldIdB);

        // Old pipelines, shader modules, descriptor set layouts, pipeline layouts, UBOs & descriptor pool
        // must be queued in DeferredDeletionQueue at retireTimeline == 5 (NOT destroyed while in-flight!)
        const size_t pendingBeforeFlush = deletionQueue.GetPendingCount();
        CHECK(pendingBeforeFlush > 0u);
        CHECK(deletionQueue.Flush(4u) == 0u);
        CHECK(deletionQueue.GetPendingCount() == pendingBeforeFlush);

        // Once GPU completes timeline 5, all retired resources are freed!
        const size_t flushed = deletionQueue.Flush(5u);
        CHECK(flushed == pendingBeforeFlush);
        CHECK(deletionQueue.GetPendingCount() == 0u);

        // Verify instA preserved its parameters across the cascading reload
        const auto& newReflA = matA->GetShaderProgram(renderer::PassTag::MainForward)->GetReflection();
        const auto* colorParam = newReflA.FindMaterialParam("color");
        const auto* scaleParam = newReflA.FindMaterialParam("scale");
        REQUIRE(colorParam != nullptr);
        REQUIRE(scaleParam != nullptr);
        glm::vec4 preservedColor{};
        float preservedScale = 0.0f;
        std::memcpy(&preservedColor, instA.GetShadowBuffer().data() + colorParam->byteOffset, sizeof(glm::vec4));
        std::memcpy(&preservedScale, instA.GetShadowBuffer().data() + scaleParam->byteOffset, sizeof(float));
        CHECK(preservedColor.x == doctest::Approx(0.2f));
        CHECK(preservedColor.y == doctest::Approx(0.4f));
        CHECK(preservedColor.z == doctest::Approx(0.6f));
        CHECK(preservedScale == doctest::Approx(2.5f));

        // Clean teardown: flush deferred deletions before device dies
        pipelineCache.Clear();
        matA.reset();
        matB.reset();
        reloader.Clear();
        deletionQueue.FlushAll();
    }
    CHECK(device.GetLiveResourceCount() == 0u);
}

TEST_CASE("ShaderHotReloader keeps previous valid pipeline on syntax error and recovers on fix") {
    TempDirGuard tempDir("hot_reload_error");
    const auto shaderPath = tempDir.Path() / "Recoverable.slang";

    constexpr std::string_view kValidV1 = R"SLANG(
struct Params { float4 baseColor; };
[[vk::binding(0, 2)]] ParameterBlock<Params> gMaterial;
struct VsIn { float3 pos : POSITION; };
struct VsOut { float4 clip : SV_Position; };
[shader("vertex")] VsOut vsMain(VsIn i) { VsOut o; o.clip = float4(i.pos, 1.0); return o; }
[shader("fragment")] float4 fsMain(VsOut i) : SV_Target0 { return gMaterial.baseColor; }
)SLANG";

    constexpr std::string_view kBrokenSyntax = R"SLANG(
struct Params { float4 baseColor; };
[[vk::binding(0, 2)]] ParameterBlock<Params> gMaterial;
[shader("vertex")] INVALID_SYNTAX_HERE (((
)SLANG";

    constexpr std::string_view kValidV2 = R"SLANG(
struct Params { float4 baseColor; float brightness; float3 _pad; };
[[vk::binding(0, 2)]] ParameterBlock<Params> gMaterial;
struct VsIn { float3 pos : POSITION; };
struct VsOut { float4 clip : SV_Position; };
[shader("vertex")] VsOut vsMain(VsIn i) { VsOut o; o.clip = float4(i.pos, 1.0); return o; }
[shader("fragment")] float4 fsMain(VsOut i) : SV_Target0 { return gMaterial.baseColor * (1.0 + gMaterial.brightness); }
)SLANG";

    WriteShaderFile(shaderPath, kValidV1);

    std::vector<renderer::rhi::DiagnosticMessage> diagMessages;
    renderer::rhi::DiagnosticSink diagnostics([&](const renderer::rhi::DiagnosticMessage& msg) {
        diagMessages.push_back(msg);
    });

    renderer::rhi::NullRhiDevice device(renderer::rhi::DeviceDesc{.diagnostics = &diagnostics});
    {
        renderer::frame::FrameTimeline timeline(device, "ErrorFallbackTimeline");
        renderer::frame::DeferredDeletionQueue deletionQueue(device);

        renderer::ShaderCompiler compiler(renderer::ShaderCompilerConfig{
            .searchPaths = {tempDir.Path()},
            .enableDiskCache = false,
            .diagnostics = &diagnostics,
        });
        renderer::PipelineCache pipelineCache(device, &compiler, &diagnostics);

        renderer::ShaderCompileRequest req{
            .name = "Recoverable",
            .sourcePath = shaderPath,
            .stages = {{renderer::rhi::ShaderStage::Vertex, "vsMain"}, {renderer::rhi::ShaderStage::Fragment, "fsMain"}},
        };
        auto progV1 = renderer::ShaderProgram::Create(device, compiler.Compile(req), &diagnostics);
        REQUIRE(progV1 != nullptr);
        const uint64_t idV1 = progV1->GetId();

        auto mat = std::make_shared<renderer::Material>("RecoverableMat");
        mat->SetShaderProgram(renderer::PassTag::MainForward, progV1);

        renderer::MaterialInstance inst(device, mat, 2u, &diagnostics);
        REQUIRE(inst.SetVec4("baseColor", glm::vec4(0.9f, 0.2f, 0.1f, 1.0f)));
        inst.SyncFrameSlot(0u);

        renderer::PipelineAttachmentFormats fmts{};
        fmts.colorFormats = {renderer::rhi::Format::R16G16B16A16_SFLOAT};
        const auto pipeV1 = pipelineCache.GetOrCreate(*mat, renderer::PassTag::MainForward, fmts);
        REQUIRE(pipeV1.IsValid());

        renderer::ShaderHotReloader reloader(renderer::ShaderHotReloaderConfig{
            .device = &device,
            .compiler = &compiler,
            .pipelineCache = &pipelineCache,
            .deletionQueue = &deletionQueue,
            .timeline = &timeline,
            .diagnostics = &diagnostics,
        });
        reloader.RegisterProgram(req, progV1);
        reloader.TrackMaterial(mat, renderer::PassTag::MainForward);
        reloader.TrackMaterialInstance(&inst);
        progV1.reset();

        // 1. Introduce syntax error and trigger reload -> must fail gracefully & keep previous valid pipeline
        diagMessages.clear();
        WriteShaderFile(shaderPath, kBrokenSyntax, std::chrono::seconds{2});
        const auto failReport = reloader.PollAndReload();
        CHECK(failReport.reloadedPrograms == 0u);
        CHECK(failReport.failedPrograms == 1u);
        CHECK(mat->GetShaderProgram(renderer::PassTag::MainForward)->GetId() == idV1);
        CHECK(pipelineCache.GetOrCreate(*mat, renderer::PassTag::MainForward, fmts) == pipeV1);
        CHECK(deletionQueue.GetPendingCount() == 0u);

        bool sawErrorDiag = false;
        for (const auto& m : diagMessages) {
            if (m.severity >= renderer::rhi::DiagnosticSeverity::Error) {
                sawErrorDiag = true;
                break;
            }
        }
        CHECK(sawErrorDiag);

        // 2. Fix syntax error and trigger reload -> must recover immediately & preserve baseColor
        WriteShaderFile(shaderPath, kValidV2, std::chrono::seconds{4});
        const auto recoverReport = reloader.PollAndReload();
        CHECK(recoverReport.reloadedPrograms == 1u);
        CHECK(recoverReport.failedPrograms == 0u);
        CHECK(mat->GetShaderProgram(renderer::PassTag::MainForward)->GetId() != idV1);

        const auto& newRefl = mat->GetShaderProgram(renderer::PassTag::MainForward)->GetReflection();
        const auto* colorParam = newRefl.FindMaterialParam("baseColor");
        REQUIRE(colorParam != nullptr);
        glm::vec4 preserved{};
        std::memcpy(&preserved, inst.GetShadowBuffer().data() + colorParam->byteOffset, sizeof(glm::vec4));
        CHECK(preserved.x == doctest::Approx(0.9f));
        CHECK(preserved.y == doctest::Approx(0.2f));
        CHECK(preserved.z == doctest::Approx(0.1f));

        pipelineCache.Clear();
        mat.reset();
        reloader.Clear();
        deletionQueue.FlushAll();
    }
    CHECK(device.GetLiveResourceCount() == 0u);
}

TEST_CASE("ShaderHotReloader destructor detaches retire callbacks cleanly on non-standard teardown order") {
    renderer::rhi::DiagnosticSink diagnostics;
    renderer::rhi::NullRhiDevice device(renderer::rhi::DeviceDesc{.diagnostics = &diagnostics});

    {
        renderer::ShaderCompiler compiler(renderer::ShaderCompilerConfig{
            .enableDiskCache = false,
            .diagnostics = &diagnostics,
        });

        constexpr std::string_view kSrc = R"SLANG(
struct Params {
    float4 tint;
};
[[vk::binding(0, 2)]] ParameterBlock<Params> gMaterial;
struct VsIn { float3 pos : POSITION; };
struct VsOut { float4 clip : SV_Position; };
[shader("vertex")] VsOut vsMain(VsIn i) { VsOut o; o.clip = float4(i.pos, 1.0); return o; }
[shader("fragment")] float4 fsMain(VsOut i) : SV_Target0 { return gMaterial.tint; }
)SLANG";

        const renderer::ShaderCompileRequest req{
            .name = "TeardownSafetyTest",
            .inlineSource = std::string(kSrc),
            .stages = {
                {renderer::rhi::ShaderStage::Vertex, "vsMain"},
                {renderer::rhi::ShaderStage::Fragment, "fsMain"},
            },
        };
        const auto compiled = compiler.Compile(req);
        REQUIRE(compiled.success);

        renderer::PipelineCache pipelineCache(device, &compiler, &diagnostics);
        auto prog = renderer::ShaderProgram::Create(device, compiled, &diagnostics);
        REQUIRE(prog != nullptr);

        auto mat = std::make_shared<renderer::Material>("TeardownMat");
        mat->SetShaderProgram(renderer::PassTag::MainForward, prog);
        auto inst = std::make_unique<renderer::MaterialInstance>(device, mat, 2u, &diagnostics);
        REQUIRE(inst->SetVec4("tint", glm::vec4(1.0f, 0.5f, 0.25f, 1.0f)));
        inst->SyncFrameSlot(0u);

        renderer::PipelineAttachmentFormats fmts{};
        fmts.colorFormats = {renderer::rhi::Format::R16G16B16A16_SFLOAT};
        REQUIRE(pipelineCache.GetOrCreate(*mat, renderer::PassTag::MainForward, fmts).IsValid());

        // Destroy FrameTimeline, DeferredDeletionQueue, and ShaderHotReloader BEFORE PipelineCache/MaterialInstance/ShaderProgram.
        {
            renderer::frame::FrameTimeline timeline(device, "TeardownTimeline");
            renderer::frame::DeferredDeletionQueue deletionQueue(device);
            renderer::ShaderHotReloader reloader(renderer::ShaderHotReloaderConfig{
                .device = &device,
                .compiler = &compiler,
                .pipelineCache = &pipelineCache,
                .deletionQueue = &deletionQueue,
                .timeline = &timeline,
                .diagnostics = &diagnostics,
            });
            reloader.RegisterProgram(req, prog);
            reloader.TrackMaterial(mat, renderer::PassTag::MainForward);
            reloader.TrackMaterialInstance(inst.get());
        }

        // Now tear down remaining objects: must NOT dereference destroyed timeline/deletionQueue and must NOT leak RHI resources!
        pipelineCache.Clear();
        inst.reset();
        mat.reset();
        prog.reset();
    }

    CHECK(device.GetLiveResourceCount() == 0u);
}
