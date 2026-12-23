#include "asset/gltf_loader.hpp"
#include "asset/procedural_sphere.hpp"
#include "orbit_camera.hpp"

#include <renderer/frame/deferred_deletion_queue.hpp>
#include <renderer/frame/frame_context.hpp>
#include <renderer/frame/frame_timeline.hpp>
#include <renderer/frame/linear_upload_buffer.hpp>
#include <renderer/frame/upload_manager.hpp>
#include <renderer/graph/render_graph.hpp>
#include <renderer/path/forward_render_path.hpp>
#include <renderer/profiling/frame_stats.hpp>
#include <renderer/profiling/gpu_profiler.hpp>
#include <renderer/profiling/profiler_hooks.hpp>
#include <renderer/renderer.hpp>
#include <renderer/rhi/vulkan_backend.hpp>
#include <renderer/scene/mesh.hpp>
#include <renderer/scene/render_scene.hpp>
#include <renderer/scene/render_view.hpp>
#include <renderer/shader/material.hpp>
#include <renderer/shader/material_instance.hpp>
#include <renderer/shader/pipeline_cache.hpp>
#include <renderer/shader/shader_compiler.hpp>
#include <renderer/shader/shader_hot_reload.hpp>
#include <renderer/shader/shader_program.hpp>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define GLFW_EXPOSE_NATIVE_WIN32
#endif
#include <GLFW/glfw3.h>
#include <GLFW/glfw3native.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#if defined(__has_include)
#if __has_include(<vulkan/vulkan.h>)
#error "mvp_host must not have access to Vulkan headers"
#endif
#if __has_include(<volk.h>)
#error "mvp_host must not have access to volk headers"
#endif
#if __has_include(<vk_mem_alloc.h>)
#error "mvp_host must not have access to VMA headers"
#endif
#if __has_include(<slang.h>)
#error "mvp_host must not have access to Slang headers"
#endif
#endif

namespace {

struct WindowState {
    uint32_t width = 1280u;
    uint32_t height = 720u;
    bool framebufferResized = false;

    host::OrbitCamera camera{};
    bool leftDragging = false;
    bool panDragging = false;
    double lastMouseX = 0.0;
    double lastMouseY = 0.0;

    int pendingShaderMode = -1; // 0=Original PBR, 1=PBR Override, 2=StylizedToon, 3=DebugNormalUv
    bool manualHotReloadRequested = false;
    bool printProfileSnapshotRequested = false;
    bool dumpRenderGraphRequested = false;
};

void FramebufferSizeCallback(GLFWwindow* window, int width, int height) {
    auto* state = static_cast<WindowState*>(glfwGetWindowUserPointer(window));
    if (state != nullptr) {
        state->width = (width > 0) ? static_cast<uint32_t>(width) : 0u;
        state->height = (height > 0) ? static_cast<uint32_t>(height) : 0u;
        state->framebufferResized = true;
    }
}

void KeyCallback(GLFWwindow* window, int key, int /*scancode*/, int action, int /*mods*/) {
    auto* state = static_cast<WindowState*>(glfwGetWindowUserPointer(window));
    if (action != GLFW_PRESS) {
        return;
    }
    if (key == GLFW_KEY_ESCAPE) {
        glfwSetWindowShouldClose(window, GLFW_TRUE);
    } else if (state != nullptr) {
        if (key == GLFW_KEY_R) {
            state->camera.Reset();
        } else if (key == GLFW_KEY_0) {
            state->pendingShaderMode = 0;
        } else if (key == GLFW_KEY_1) {
            state->pendingShaderMode = 1;
        } else if (key == GLFW_KEY_2) {
            state->pendingShaderMode = 2;
        } else if (key == GLFW_KEY_3) {
            state->pendingShaderMode = 3;
        } else if (key == GLFW_KEY_F5) {
            state->manualHotReloadRequested = true;
        } else if (key == GLFW_KEY_P) {
            state->printProfileSnapshotRequested = true;
        } else if (key == GLFW_KEY_G) {
            state->dumpRenderGraphRequested = true;
        }
    }
}

void MouseButtonCallback(GLFWwindow* window, int button, int action, int /*mods*/) {
    auto* state = static_cast<WindowState*>(glfwGetWindowUserPointer(window));
    if (state == nullptr) {
        return;
    }
    const bool pressed = (action == GLFW_PRESS);
    if (button == GLFW_MOUSE_BUTTON_LEFT) {
        state->leftDragging = pressed;
    } else if (button == GLFW_MOUSE_BUTTON_RIGHT || button == GLFW_MOUSE_BUTTON_MIDDLE) {
        state->panDragging = pressed;
    }
    if (pressed) {
        glfwGetCursorPos(window, &state->lastMouseX, &state->lastMouseY);
    }
}

void CursorPosCallback(GLFWwindow* window, double xPos, double yPos) {
    auto* state = static_cast<WindowState*>(glfwGetWindowUserPointer(window));
    if (state == nullptr) {
        return;
    }
    const float dx = static_cast<float>(xPos - state->lastMouseX);
    const float dy = static_cast<float>(yPos - state->lastMouseY);
    state->lastMouseX = xPos;
    state->lastMouseY = yPos;

    if (state->leftDragging) {
        state->camera.Orbit(dx, dy);
    } else if (state->panDragging) {
        state->camera.Pan(dx, dy);
    }
}

void ScrollCallback(GLFWwindow* window, double /*xOffset*/, double yOffset) {
    auto* state = static_cast<WindowState*>(glfwGetWindowUserPointer(window));
    if (state != nullptr) {
        state->camera.Zoom(static_cast<float>(yOffset));
    }
}

renderer::rhi::NativeWindowHandle ExtractNativeWindowHandle(GLFWwindow* window) {
    renderer::rhi::NativeWindowHandle handle{};
#if defined(_WIN32)
    handle.platform = renderer::rhi::NativeWindowPlatform::Win32;
    handle.windowHandle = static_cast<void*>(glfwGetWin32Window(window));
    handle.displayOrInstance = nullptr;
#else
    (void)window;
    handle.platform = renderer::rhi::NativeWindowPlatform::Headless;
#endif
    return handle;
}

std::filesystem::path ResolveShaderRoot(const char* argv0) {
#if defined(RENDERER_SHADER_SOURCE_DIR)
    const std::filesystem::path sourceDir(RENDERER_SHADER_SOURCE_DIR);
    if (std::filesystem::exists(sourceDir / "forward" / "PbrMetallicRoughness.slang")) {
        return sourceDir;
    }
#endif
    std::error_code ec;
    if (argv0 != nullptr && argv0[0] != '\0') {
        const auto exeDir = std::filesystem::weakly_canonical(argv0, ec).parent_path();
        if (!ec && std::filesystem::exists(exeDir / "shaders" / "forward" / "PbrMetallicRoughness.slang")) {
            return exeDir / "shaders";
        }
    }
    return std::filesystem::path("shaders");
}

struct CliOptions {
    uint64_t smokeFrames = 0u;
    std::filesystem::path modelPath;
    bool hotReloadPoll = false;
    int validationOverride = 0; // 0=tier default, 1=--validation, -1=--no-validation
};

CliOptions ParseCli(int argc, char** argv) {
    CliOptions opts{};
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        constexpr std::string_view kSmokePrefix = "--smoke-frames=";
        constexpr std::string_view kModelPrefix = "--model=";
        if (arg.starts_with(kSmokePrefix)) {
            opts.smokeFrames = std::strtoull(std::string(arg.substr(kSmokePrefix.size())).c_str(), nullptr, 10);
        } else if (arg == "--smoke-acceptance") {
            opts.smokeFrames = 50u;
        } else if (arg == "--hot-reload-poll") {
            opts.hotReloadPoll = true;
        } else if (arg == "--validation") {
            opts.validationOverride = 1;
        } else if (arg == "--no-validation") {
            opts.validationOverride = -1;
        } else if (arg.starts_with(kModelPrefix)) {
            opts.modelPath = std::filesystem::path(arg.substr(kModelPrefix.size()));
        } else if (arg == "--model" && i + 1 < argc) {
            opts.modelPath = std::filesystem::path(argv[++i]);
        } else if (!arg.starts_with("--") && opts.modelPath.empty()) {
            opts.modelPath = std::filesystem::path(arg);
        }
    }
    return opts;
}

} // namespace

int main(int argc, char** argv) {
    const CliOptions cli = ParseCli(argc, argv);

    std::atomic<uint32_t> validationErrorCount{0u};
    std::atomic<uint32_t> resourceErrorCount{0u};
    renderer::rhi::DiagnosticSink diagnostics([&](const renderer::rhi::DiagnosticMessage& msg) {
        renderer::rhi::DefaultStderrDiagnosticCallback(msg);
        if (msg.severity >= renderer::rhi::DiagnosticSeverity::Error) {
            if (msg.subsystem == renderer::rhi::DiagnosticSubsystem::Validation) {
                ++validationErrorCount;
            } else if (msg.subsystem == renderer::rhi::DiagnosticSubsystem::Resource) {
                ++resourceErrorCount;
            }
        }
    });

    const renderer::BuildConfigInfo buildInfo = renderer::GetBuildConfigInfo();
    diagnostics.Emit(
        renderer::rhi::DiagnosticSubsystem::Host,
        renderer::rhi::DiagnosticSeverity::Info,
        std::string("mvp_host starting (tier=") + std::string(buildInfo.tierName) + ")");

    if (!renderer::VerifySlangRuntimeAvailable(&diagnostics)) {
        return 1;
    }

    // Load model from CLI path or fall back to built-in procedural UV sphere.
    renderer::asset::ModelAssetDesc modelAsset{};
    std::string modelLabel = "Procedural UV Sphere";
    if (!cli.modelPath.empty()) {
        const host::asset::GltfLoadResult loaded = host::asset::LoadGltfFromFile(cli.modelPath);
        if (!loaded.success) {
            diagnostics.Emit(
                renderer::rhi::DiagnosticSubsystem::Host,
                renderer::rhi::DiagnosticSeverity::Error,
                "Failed to load model '" + cli.modelPath.string() + "': " + loaded.errorMessage);
            return 1;
        }
        modelAsset = loaded.model;
        modelLabel = cli.modelPath.filename().string();
        diagnostics.Emit(
            renderer::rhi::DiagnosticSubsystem::Host,
            renderer::rhi::DiagnosticSeverity::Info,
            "Loaded glTF model '" + modelLabel + "' (meshes=" +
                std::to_string(modelAsset.meshes.size()) +
                ", instances=" + std::to_string(modelAsset.instances.size()) +
                ", textures=" + std::to_string(modelAsset.textures.size()) + ")");
    } else {
        modelAsset = host::asset::CreateProceduralUvSphereModel();
        diagnostics.Emit(
            renderer::rhi::DiagnosticSubsystem::Host,
            renderer::rhi::DiagnosticSeverity::Info,
            "No model path supplied; using built-in Procedural UV Sphere");
    }

    if (!glfwInit()) {
        diagnostics.Emit(
            renderer::rhi::DiagnosticSubsystem::Host,
            renderer::rhi::DiagnosticSeverity::Error,
            "glfwInit() failed");
        return 1;
    }

    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    glfwWindowHint(GLFW_RESIZABLE, GLFW_TRUE);

    WindowState windowState{};
    const std::string windowTitle = "Renderer MVP - " + modelLabel;
    GLFWwindow* window = glfwCreateWindow(
        static_cast<int>(windowState.width),
        static_cast<int>(windowState.height),
        windowTitle.c_str(),
        nullptr,
        nullptr);
    if (window == nullptr) {
        diagnostics.Emit(
            renderer::rhi::DiagnosticSubsystem::Host,
            renderer::rhi::DiagnosticSeverity::Error,
            "glfwCreateWindow() failed");
        glfwTerminate();
        return 1;
    }

    glfwSetWindowUserPointer(window, &windowState);
    glfwSetFramebufferSizeCallback(window, FramebufferSizeCallback);
    glfwSetKeyCallback(window, KeyCallback);
    glfwSetMouseButtonCallback(window, MouseButtonCallback);
    glfwSetCursorPosCallback(window, CursorPosCallback);
    glfwSetScrollCallback(window, ScrollCallback);

    int fbWidth = 0;
    int fbHeight = 0;
    glfwGetFramebufferSize(window, &fbWidth, &fbHeight);
    windowState.width = (fbWidth > 0) ? static_cast<uint32_t>(fbWidth) : 0u;
    windowState.height = (fbHeight > 0) ? static_cast<uint32_t>(fbHeight) : 0u;

    const std::filesystem::path shaderRoot = ResolveShaderRoot(argc > 0 ? argv[0] : nullptr);
    std::filesystem::path cacheDir = shaderRoot.parent_path() / "shader_cache";
    if (argc > 0 && argv[0] != nullptr && argv[0][0] != '\0') {
        std::error_code ec;
        const auto exeDir = std::filesystem::weakly_canonical(argv[0], ec).parent_path();
        if (!ec && !exeDir.empty()) {
            cacheDir = exeDir / "shader_cache";
        }
    }

    int exitCode = 0;
    {
        renderer::rhi::DeviceDesc deviceDesc{};
        deviceDesc.diagnostics = &diagnostics;
        if (cli.validationOverride > 0) {
            deviceDesc.validationMode = renderer::rhi::ValidationMode::EnabledBestEffort;
        } else if (cli.validationOverride < 0) {
            deviceDesc.validationMode = renderer::rhi::ValidationMode::Disabled;
        }
        auto device = renderer::rhi::CreateVulkanDevice(deviceDesc);
        if (!device) {
            diagnostics.Emit(
                renderer::rhi::DiagnosticSubsystem::Host,
                renderer::rhi::DiagnosticSeverity::Error,
                "Failed to create Vulkan 1.3 RhiDevice");
            glfwDestroyWindow(window);
            glfwTerminate();
            return 1;
        }

        {
            renderer::rhi::SwapchainDesc swapchainDesc{};
            swapchainDesc.window = ExtractNativeWindowHandle(window);
            swapchainDesc.width = windowState.width;
            swapchainDesc.height = windowState.height;
            swapchainDesc.format = renderer::rhi::Format::B8G8R8A8_SRGB;
            swapchainDesc.imageCount = 3u;
            swapchainDesc.vsync = true;

            auto swapchain = device->CreateSwapchain(swapchainDesc);
            if (!swapchain) {
                diagnostics.Emit(
                    renderer::rhi::DiagnosticSubsystem::Host,
                    renderer::rhi::DiagnosticSeverity::Error,
                    "Failed to create Vulkan Swapchain");
                exitCode = 1;
            } else {
                renderer::frame::FrameTimeline timeline(*device, "MainFrameTimeline");
                renderer::frame::DeferredDeletionQueue deletionQueue(*device);
                renderer::frame::FrameContextRing frameRing(
                    *device,
                    timeline,
                    deletionQueue,
                    renderer::frame::FrameContextDesc{
                        .framesInFlight = renderer::frame::kDefaultFramesInFlight,
                        .workerCount = 1u,
                        .queueType = renderer::rhi::QueueType::Graphics,
                        .createPerFrameDescriptorPool = true,
                        .descriptorPoolMaxSets = 64u,
                    });

                std::vector<std::unique_ptr<renderer::frame::LinearUploadBuffer>> linearUploads;
                linearUploads.reserve(renderer::frame::kDefaultFramesInFlight);
                for (uint32_t slot = 0u; slot < renderer::frame::kDefaultFramesInFlight; ++slot) {
                    linearUploads.push_back(std::make_unique<renderer::frame::LinearUploadBuffer>(
                        *device,
                        renderer::frame::LinearUploadBuffer::kDefaultPageSize,
                        "FrameLinearUpload_" + std::to_string(slot)));
                }

                // Compile forward & post-process Slang shaders.
                renderer::ShaderCompiler shaderCompiler(renderer::ShaderCompilerConfig{
                    .searchPaths = {shaderRoot / "common", shaderRoot},
                    .cacheDirectory = cacheDir,
                    .enableDiskCache = true,
                    .diagnostics = &diagnostics,
                });

                const renderer::ShaderCompileRequest pbrRequest{
                    .name = "PbrMetallicRoughness",
                    .sourcePath = shaderRoot / "forward" / "PbrMetallicRoughness.slang",
                    .stages = {
                        {renderer::rhi::ShaderStage::Vertex, "vsMain"},
                        {renderer::rhi::ShaderStage::Fragment, "fsMain"},
                    },
                };
                const renderer::ShaderCompileRequest toonRequest{
                    .name = "StylizedToon",
                    .sourcePath = shaderRoot / "forward" / "StylizedToon.slang",
                    .stages = {
                        {renderer::rhi::ShaderStage::Vertex, "vsMain"},
                        {renderer::rhi::ShaderStage::Fragment, "fsMain"},
                    },
                };
                const renderer::ShaderCompileRequest debugRequest{
                    .name = "DebugNormalUv",
                    .sourcePath = shaderRoot / "forward" / "DebugNormalUv.slang",
                    .stages = {
                        {renderer::rhi::ShaderStage::Vertex, "vsMain"},
                        {renderer::rhi::ShaderStage::Fragment, "fsMain"},
                    },
                };
                const renderer::ShaderCompileRequest toneRequest{
                    .name = "ToneMapAces",
                    .sourcePath = shaderRoot / "postprocess" / "ToneMapAces.slang",
                    .stages = {
                        {renderer::rhi::ShaderStage::Vertex, "vsMain"},
                        {renderer::rhi::ShaderStage::Fragment, "fsMain"},
                    },
                };

                const renderer::ShaderCompileResult pbrCompiled = shaderCompiler.Compile(pbrRequest);
                const renderer::ShaderCompileResult toonCompiled = shaderCompiler.Compile(toonRequest);
                const renderer::ShaderCompileResult debugCompiled = shaderCompiler.Compile(debugRequest);
                const renderer::ShaderCompileResult toneCompiled = shaderCompiler.Compile(toneRequest);

                auto pbrProgram = renderer::ShaderProgram::Create(*device, pbrCompiled, &diagnostics);
                auto toonProgram = renderer::ShaderProgram::Create(*device, toonCompiled, &diagnostics);
                auto debugProgram = renderer::ShaderProgram::Create(*device, debugCompiled, &diagnostics);
                auto toneProgram = renderer::ShaderProgram::Create(*device, toneCompiled, &diagnostics);
                if (!toneProgram) {
                    diagnostics.Emit(
                        renderer::rhi::DiagnosticSubsystem::Shader,
                        renderer::rhi::DiagnosticSeverity::Error,
                        "Failed to compile or create ToneMapAces ShaderProgram");
                    exitCode = 1;
                } else {
                    renderer::ImmutableSamplerPool samplerPool(*device);
                    renderer::PipelineCache pipelineCache(*device, &shaderCompiler, &diagnostics);

                    // Graceful ErrorFallback if any forward shader fails initial compilation.
                    if (!pbrProgram) {
                        diagnostics.Emit(
                            renderer::rhi::DiagnosticSubsystem::Shader,
                            renderer::rhi::DiagnosticSeverity::Warn,
                            "PbrMetallicRoughness failed initial compile; falling back to ErrorFallback");
                        pbrProgram = pipelineCache.GetErrorFallbackProgram();
                    }
                    if (!toonProgram) {
                        diagnostics.Emit(
                            renderer::rhi::DiagnosticSubsystem::Shader,
                            renderer::rhi::DiagnosticSeverity::Warn,
                            "StylizedToon failed initial compile; falling back to ErrorFallback");
                        toonProgram = pipelineCache.GetErrorFallbackProgram();
                    }
                    if (!debugProgram) {
                        diagnostics.Emit(
                            renderer::rhi::DiagnosticSubsystem::Shader,
                            renderer::rhi::DiagnosticSeverity::Warn,
                            "DebugNormalUv failed initial compile; falling back to ErrorFallback");
                        debugProgram = pipelineCache.GetErrorFallbackProgram();
                    }

                    renderer::ShaderHotReloader hotReloader(renderer::ShaderHotReloaderConfig{
                        .device = device.get(),
                        .compiler = &shaderCompiler,
                        .pipelineCache = &pipelineCache,
                        .deletionQueue = &deletionQueue,
                        .timeline = &timeline,
                        .diagnostics = &diagnostics,
                        .autoPollEnabled = cli.hotReloadPoll,
                        .autoPollIntervalSeconds = 0.5,
                    });

                    // One RenderGraph per frame-in-flight slot so transient HDR/Depth images
                    // never overlap across concurrently executing GPU frames.
                    std::vector<std::unique_ptr<renderer::RenderGraph>> renderGraphs;
                    renderGraphs.reserve(renderer::frame::kDefaultFramesInFlight);
                    for (uint32_t slot = 0u; slot < renderer::frame::kDefaultFramesInFlight; ++slot) {
                        renderGraphs.push_back(std::make_unique<renderer::RenderGraph>(*device, &diagnostics));
                    }
                    auto releaseAllTransientPools = [&]() {
                        for (auto& g : renderGraphs) {
                            g->ReleaseTransientPool();
                        }
                    };
                    renderer::ForwardRenderPath forwardPath(renderer::ForwardRenderPathConfig{
                        .toneMapProgram = toneProgram,
                        .samplerPool = &samplerPool,
                        .diagnostics = &diagnostics,
                    });

                    hotReloader.RegisterProgram(pbrRequest, pbrProgram);
                    hotReloader.RegisterProgram(toonRequest, toonProgram);
                    hotReloader.RegisterProgram(debugRequest, debugProgram);
                    hotReloader.RegisterProgram(
                        toneRequest,
                        toneProgram,
                        [&forwardPath](std::shared_ptr<renderer::ShaderProgram> newTone) {
                            forwardPath.SetToneMapProgram(std::move(newTone));
                        });

                    // Upload textures and meshes via UploadManager.
                    std::vector<renderer::rhi::TextureHandle> uploadedTextures;
                    std::vector<std::shared_ptr<renderer::Mesh>> uploadedMeshes;
                    {
                        renderer::frame::UploadManager uploadManager(*device);

                        uploadedTextures.reserve(modelAsset.textures.size());
                        for (const auto& texDesc : modelAsset.textures) {
                            renderer::rhi::TextureDesc rhiTexDesc{};
                            rhiTexDesc.width = texDesc.width;
                            rhiTexDesc.height = texDesc.height;
                            rhiTexDesc.format = texDesc.format;
                            rhiTexDesc.usage = renderer::rhi::TextureUsageFlags::Sampled |
                                               renderer::rhi::TextureUsageFlags::TransferDst;
                            rhiTexDesc.memoryUsage = renderer::rhi::MemoryUsage::GpuOnly;
                            rhiTexDesc.debugName = texDesc.name;

                            const renderer::rhi::TextureHandle handle = device->CreateTexture(rhiTexDesc);
                            if (handle.IsValid() && !texDesc.pixels.empty()) {
                                (void)uploadManager.EnqueueTextureUpload(
                                    handle,
                                    texDesc.width,
                                    texDesc.height,
                                    texDesc.format,
                                    texDesc.pixels,
                                    0u,
                                    0u,
                                    renderer::rhi::ResourceState::ShaderRead);
                            }
                            uploadedTextures.push_back(handle);
                        }

                        uploadedMeshes.reserve(modelAsset.meshes.size());
                        for (const auto& meshDesc : modelAsset.meshes) {
                            uploadedMeshes.push_back(
                                renderer::Mesh::CreateFromDesc(*device, uploadManager, meshDesc));
                        }

                        uploadManager.FlushAndWait();
                    }

                    // Create Material templates & MaterialInstances.
                    auto pbrOpaqueMat = std::make_shared<renderer::Material>(
                        "PbrMetallicRoughness_Opaque",
                        renderer::RenderBucket::Opaque,
                        renderer::RenderState::OpaqueDefault());
                    pbrOpaqueMat->SetShaderProgram(renderer::PassTag::MainForward, pbrProgram);

                    renderer::RenderState doubleSidedState = renderer::RenderState::OpaqueDefault();
                    doubleSidedState.cullMode = renderer::rhi::CullMode::None;
                    auto pbrDoubleSidedMat = std::make_shared<renderer::Material>(
                        "PbrMetallicRoughness_DoubleSided",
                        renderer::RenderBucket::Opaque,
                        doubleSidedState);
                    pbrDoubleSidedMat->SetShaderProgram(renderer::PassTag::MainForward, pbrProgram);

                    auto toonMat = std::make_shared<renderer::Material>(
                        "StylizedToon",
                        renderer::RenderBucket::Opaque,
                        renderer::RenderState::OpaqueDefault());
                    toonMat->SetShaderProgram(renderer::PassTag::MainForward, toonProgram);

                    auto debugMat = std::make_shared<renderer::Material>(
                        "DebugNormalUv",
                        renderer::RenderBucket::Opaque,
                        renderer::RenderState::OpaqueDefault());
                    debugMat->SetShaderProgram(renderer::PassTag::MainForward, debugProgram);

                    hotReloader.TrackMaterial(pbrOpaqueMat, renderer::PassTag::MainForward);
                    hotReloader.TrackMaterial(pbrDoubleSidedMat, renderer::PassTag::MainForward);
                    hotReloader.TrackMaterial(toonMat, renderer::PassTag::MainForward);
                    hotReloader.TrackMaterial(debugMat, renderer::PassTag::MainForward);

                    // Release local strong refs so hot-reloaded old programs retire cleanly into DeferredDeletionQueue.
                    pbrProgram.reset();
                    toonProgram.reset();
                    debugProgram.reset();
                    toneProgram.reset();

                    auto getTextureOrFallback = [&](uint32_t idx, uint32_t fallbackIdx) -> renderer::rhi::TextureHandle {
                        if (idx < uploadedTextures.size() && uploadedTextures[idx].IsValid()) {
                            return uploadedTextures[idx];
                        }
                        if (fallbackIdx < uploadedTextures.size()) {
                            return uploadedTextures[fallbackIdx];
                        }
                        return {};
                    };

                    std::vector<std::unique_ptr<renderer::MaterialInstance>> materialInstances;
                    materialInstances.reserve(modelAsset.materials.size());
                    for (const auto& matDesc : modelAsset.materials) {
                        auto inst = std::make_unique<renderer::MaterialInstance>(
                            *device,
                            matDesc.doubleSided ? pbrDoubleSidedMat : pbrOpaqueMat,
                            renderer::frame::kDefaultFramesInFlight,
                            &diagnostics,
                            &samplerPool);
                        (void)inst->SetVec4("baseColorFactor", matDesc.baseColorFactor);
                        (void)inst->SetFloat("metallicFactor", matDesc.metallicFactor);
                        (void)inst->SetFloat("roughnessFactor", matDesc.roughnessFactor);
                        (void)inst->SetFloat("normalScale", 1.0f);
                        (void)inst->SetTexture(
                            "baseColorTex",
                            getTextureOrFallback(
                                matDesc.baseColorTextureIndex,
                                modelAsset.defaultBaseColorTextureIndex),
                            renderer::SamplerPreset::LinearRepeat);
                        (void)inst->SetTexture(
                            "normalTex",
                            getTextureOrFallback(
                                matDesc.normalTextureIndex,
                                modelAsset.defaultNormalTextureIndex),
                            renderer::SamplerPreset::LinearRepeat);
                        (void)inst->SetTexture(
                            "metallicRoughnessTex",
                            getTextureOrFallback(
                                matDesc.metallicRoughnessTextureIndex,
                                modelAsset.defaultMetallicRoughnessTextureIndex),
                            renderer::SamplerPreset::LinearRepeat);
                        (void)inst->SetSampler("materialSampler", renderer::SamplerPreset::LinearRepeat);
                        hotReloader.TrackMaterialInstance(inst.get());
                        materialInstances.push_back(std::move(inst));
                    }

                    // Whole-object override MaterialInstances for keys 1 / 2 / 3.
                    auto pbrOverrideInst = std::make_unique<renderer::MaterialInstance>(
                        *device,
                        pbrOpaqueMat,
                        renderer::frame::kDefaultFramesInFlight,
                        &diagnostics,
                        &samplerPool);
                    (void)pbrOverrideInst->SetVec4("baseColorFactor", glm::vec4(0.82f, 0.78f, 0.72f, 1.0f));
                    (void)pbrOverrideInst->SetFloat("metallicFactor", 0.35f);
                    (void)pbrOverrideInst->SetFloat("roughnessFactor", 0.32f);
                    (void)pbrOverrideInst->SetFloat("normalScale", 1.0f);
                    (void)pbrOverrideInst->SetTexture(
                        "baseColorTex",
                        getTextureOrFallback(modelAsset.defaultBaseColorTextureIndex, 0u),
                        renderer::SamplerPreset::LinearRepeat);
                    (void)pbrOverrideInst->SetTexture(
                        "normalTex",
                        getTextureOrFallback(modelAsset.defaultNormalTextureIndex, 0u),
                        renderer::SamplerPreset::LinearRepeat);
                    (void)pbrOverrideInst->SetTexture(
                        "metallicRoughnessTex",
                        getTextureOrFallback(modelAsset.defaultMetallicRoughnessTextureIndex, 0u),
                        renderer::SamplerPreset::LinearRepeat);
                    (void)pbrOverrideInst->SetSampler("materialSampler", renderer::SamplerPreset::LinearRepeat);
                    hotReloader.TrackMaterialInstance(pbrOverrideInst.get());

                    auto toonOverrideInst = std::make_unique<renderer::MaterialInstance>(
                        *device,
                        toonMat,
                        renderer::frame::kDefaultFramesInFlight,
                        &diagnostics,
                        &samplerPool);
                    (void)toonOverrideInst->SetVec4("baseColor", glm::vec4(0.88f, 0.36f, 0.28f, 1.0f));
                    (void)toonOverrideInst->SetVec4("rimColor", glm::vec4(1.0f, 0.92f, 0.76f, 0.85f));
                    (void)toonOverrideInst->SetVec4("shadowTint", glm::vec4(0.16f, 0.19f, 0.32f, 1.0f));
                    (void)toonOverrideInst->SetFloat("rimPower", 3.0f);
                    (void)toonOverrideInst->SetFloat("bandCount", 4.0f);
                    (void)toonOverrideInst->SetFloat("specularSize", 0.08f);
                    hotReloader.TrackMaterialInstance(toonOverrideInst.get());

                    auto debugOverrideInst = std::make_unique<renderer::MaterialInstance>(
                        *device,
                        debugMat,
                        renderer::frame::kDefaultFramesInFlight,
                        &diagnostics,
                        &samplerPool);
                    (void)debugOverrideInst->SetUint("mode", 0u);
                    (void)debugOverrideInst->SetFloat("uvCheckerScale", 8.0f);
                    (void)debugOverrideInst->SetFloat("normalStrength", 1.0f);
                    hotReloader.TrackMaterialInstance(debugOverrideInst.get());

                    std::vector<renderer::MaterialInstance*> materialSlotPtrs;
                    materialSlotPtrs.reserve(materialInstances.size());
                    for (const auto& inst : materialInstances) {
                        materialSlotPtrs.push_back(inst.get());
                    }

                    // Populate RenderScene.
                    renderer::RenderScene scene;
                    for (const auto& node : modelAsset.instances) {
                        if (node.meshIndex >= uploadedMeshes.size() || !uploadedMeshes[node.meshIndex]) {
                            continue;
                        }
                        (void)scene.AddObject(renderer::RenderObjectDesc{
                            .name = node.name,
                            .mesh = uploadedMeshes[node.meshIndex].get(),
                            .worldMatrix = node.worldMatrix,
                            .materialSlots = materialSlotPtrs,
                            .overrideMaterial = nullptr,
                            .visible = true,
                        });
                    }

                    windowState.camera.FrameAabb(scene.ComputeWorldBounds());

                    renderer::GpuProfiler gpuProfiler(
                        *device,
                        renderer::GpuProfilerConfig{
                            .framesInFlight = renderer::frame::kDefaultFramesInFlight,
                            .maxTimestampsPerFrame = 256u,
                            .enabled = buildInfo.profilingEnabled,
                            .diagnostics = &diagnostics,
                        });
                    renderer::FrameStats frameStats;
                    renderer::FrameProfileSnapshot lastSnapshot{};

                    int activeShaderMode = 0;
                    const char* activeShaderLabel = "Original PBR";
                    auto updateWindowTitle = [&](const renderer::FrameProfileSnapshot& snap) {
                        std::ostringstream oss;
                        oss << std::fixed;
                        oss << "Renderer MVP - " << modelLabel
                            << " | " << std::setprecision(1) << snap.fps << " FPS"
                            << " | CPU " << std::setprecision(2) << snap.cpuFrameTimeMs << "ms"
                            << " | Fwd " << std::setprecision(3) << snap.FindGpuPassMs("MainForwardPass") << "ms"
                            << " | Post " << std::setprecision(3) << snap.FindGpuPassMs("PostProcessPass") << "ms"
                            << " | [" << activeShaderMode << ": " << activeShaderLabel << "]";
                        glfwSetWindowTitle(window, oss.str().c_str());
                    };

                    auto applyShaderMode = [&](int mode) {
                        if (mode < 0 || mode > 3 || mode == activeShaderMode) {
                            return;
                        }
                        activeShaderMode = mode;
                        switch (mode) {
                        case 0:
                            scene.SetGlobalOverrideMaterial(nullptr);
                            activeShaderLabel = "Original PBR";
                            break;
                        case 1:
                            scene.SetGlobalOverrideMaterial(pbrOverrideInst.get());
                            activeShaderLabel = "PbrMetallicRoughness Override";
                            break;
                        case 2:
                            scene.SetGlobalOverrideMaterial(toonOverrideInst.get());
                            activeShaderLabel = "StylizedToon";
                            break;
                        case 3:
                            scene.SetGlobalOverrideMaterial(debugOverrideInst.get());
                            activeShaderLabel = "DebugNormalUv";
                            break;
                        default:
                            break;
                        }
                        updateWindowTitle(lastSnapshot);
                        diagnostics.Emit(
                            renderer::rhi::DiagnosticSubsystem::Host,
                            renderer::rhi::DiagnosticSeverity::Info,
                            std::string("Switched shader mode -> ") + activeShaderLabel);
                    };

                    // Optional temporary shader copy used exclusively during --smoke-frames>=40
                    // to verify invalid-syntax F5 hot-reload fallback & recovery without mutating repo files.
                    std::filesystem::path smokeTempShaderPath;
                    std::string smokeTempValidSource;
                    bool smokeInvalidReloadVerified = false;
                    bool smokeRecoveryReloadVerified = false;
                    double maxObservedMainForwardGpuMs = 0.0;
                    double maxObservedPostProcessGpuMs = 0.0;

                    if (cli.smokeFrames >= 40u) {
                        std::error_code ec;
                        std::filesystem::create_directories(cacheDir, ec);
                        smokeTempShaderPath = cacheDir / "SmokeHotReloadProbe.slang";
                        std::ifstream srcIn(shaderRoot / "forward" / "DebugNormalUv.slang");
                        if (srcIn.good()) {
                            std::ostringstream ss;
                            ss << srcIn.rdbuf();
                            smokeTempValidSource = ss.str();
                            std::ofstream dstOut(smokeTempShaderPath, std::ios::trunc);
                            dstOut << smokeTempValidSource;
                            dstOut.close();

                            const renderer::ShaderCompileRequest probeReq{
                                .name = "SmokeHotReloadProbe",
                                .sourcePath = smokeTempShaderPath,
                                .stages = {
                                    {renderer::rhi::ShaderStage::Vertex, "vsMain"},
                                    {renderer::rhi::ShaderStage::Fragment, "fsMain"},
                                },
                            };
                            const auto probeCompiled = shaderCompiler.Compile(probeReq);
                            auto probeProgram = renderer::ShaderProgram::Create(*device, probeCompiled, &diagnostics);
                            if (probeProgram) {
                                hotReloader.RegisterProgram(probeReq, probeProgram);
                            }
                        }
                    }

                    auto lastFrameTime = std::chrono::steady_clock::now();
                    auto lastTitleUpdateTime = lastFrameTime;
                    uint64_t renderedFrames = 0u;
                    while (!glfwWindowShouldClose(window)) {
                        RENDERER_PROFILE_FRAME();
                        glfwPollEvents();

                        const auto now = std::chrono::steady_clock::now();
                        const double deltaSeconds =
                            std::chrono::duration<double>(now - lastFrameTime).count();
                        lastFrameTime = now;

                        if (cli.smokeFrames > 0u && renderedFrames >= cli.smokeFrames) {
                            break;
                        }

                        // Exercise 0x0 minimization skip and resize recovery during smoke runs.
                        if (cli.smokeFrames >= 10u && renderedFrames == 5u) {
                            device->WaitIdle();
                            releaseAllTransientPools();
                            (void)swapchain->Resize(0u, 0u);
                            uint32_t dummyIdx = 0u;
                            renderer::rhi::TextureHandle dummyTex{};
                            (void)swapchain->AcquireNextImage(0u, dummyIdx, dummyTex);
                            (void)swapchain->Resize(windowState.width, windowState.height);
                        }

                        // Exercise live 0/1/2/3 shader switching, valid+invalid F5 hot-reload,
                        // P/G diagnostics, and continuous resize during smoke runs.
                        if (cli.smokeFrames >= 20u) {
                            if (renderedFrames == 10u) {
                                windowState.pendingShaderMode = 1;
                            } else if (renderedFrames == 14u) {
                                windowState.pendingShaderMode = 2;
                            } else if (renderedFrames == 18u) {
                                windowState.manualHotReloadRequested = true;
                            } else if (renderedFrames == 22u) {
                                windowState.pendingShaderMode = 3;
                            } else if (renderedFrames == 26u && !smokeTempShaderPath.empty()) {
                                // Inject syntax error into temp probe shader, verify safe fallback (no crash).
                                {
                                    std::ofstream badOut(smokeTempShaderPath, std::ios::trunc);
                                    badOut << "this is intentionally invalid slang syntax @@@ ;;;";
                                }
                                const auto badReport = hotReloader.ReloadAll();
                                smokeInvalidReloadVerified = (badReport.failedPrograms >= 1u);
                                diagnostics.Emit(
                                    renderer::rhi::DiagnosticSubsystem::Host,
                                    renderer::rhi::DiagnosticSeverity::Info,
                                    "Smoke invalid hot-reload check: reloaded=" +
                                        std::to_string(badReport.reloadedPrograms) +
                                        ", failed=" + std::to_string(badReport.failedPrograms));
                                // Restore valid source and verify recovery on next reload.
                                {
                                    std::ofstream goodOut(smokeTempShaderPath, std::ios::trunc);
                                    goodOut << smokeTempValidSource;
                                }
                                const auto recReport = hotReloader.ReloadAll();
                                smokeRecoveryReloadVerified = (recReport.failedPrograms == 0u);
                                diagnostics.Emit(
                                    renderer::rhi::DiagnosticSubsystem::Host,
                                    renderer::rhi::DiagnosticSeverity::Info,
                                    "Smoke recovery hot-reload check: reloaded=" +
                                        std::to_string(recReport.reloadedPrograms) +
                                        ", failed=" + std::to_string(recReport.failedPrograms));
                            } else if (renderedFrames == 26u) {
                                windowState.manualHotReloadRequested = true;
                            } else if (renderedFrames == 30u) {
                                windowState.pendingShaderMode = 0;
                            } else if (renderedFrames == 34u) {
                                windowState.printProfileSnapshotRequested = true;
                                windowState.dumpRenderGraphRequested = true;
                            } else if (renderedFrames == 38u) {
                                device->WaitIdle();
                                releaseAllTransientPools();
                                (void)swapchain->Resize(1024u, 600u);
                                device->WaitIdle();
                                releaseAllTransientPools();
                                (void)swapchain->Resize(windowState.width, windowState.height);
                            }
                        }

                        // Handle minimized (0x0) window by skipping submission without stalling.
                        if (windowState.width == 0u || windowState.height == 0u) {
                            if (swapchain->GetWidth() != 0u || swapchain->GetHeight() != 0u) {
                                device->WaitIdle();
                                releaseAllTransientPools();
                                (void)swapchain->Resize(0u, 0u);
                            }
                            glfwWaitEventsTimeout(0.016);
                            continue;
                        }

                        if (windowState.framebufferResized ||
                            swapchain->GetWidth() != windowState.width ||
                            swapchain->GetHeight() != windowState.height) {
                            windowState.framebufferResized = false;
                            device->WaitIdle();
                            releaseAllTransientPools();
                            (void)swapchain->Resize(windowState.width, windowState.height);
                            if (swapchain->GetWidth() == 0u || swapchain->GetHeight() == 0u) {
                                continue;
                            }
                        }

                        renderer::frame::FrameContext& frame = frameRing.BeginFrame();
                        linearUploads[frame.slotIndex]->Reset();

                        // Frame-boundary shader switching and hot-reload (never mid-command-buffer).
                        if (windowState.pendingShaderMode >= 0) {
                            applyShaderMode(windowState.pendingShaderMode);
                            windowState.pendingShaderMode = -1;
                        }
                        if (windowState.manualHotReloadRequested) {
                            windowState.manualHotReloadRequested = false;
                            const auto report = hotReloader.ReloadAll();
                            diagnostics.Emit(
                                renderer::rhi::DiagnosticSubsystem::Host,
                                renderer::rhi::DiagnosticSeverity::Info,
                                "Manual hot-reload (F5): reloaded=" + std::to_string(report.reloadedPrograms) +
                                    ", failed=" + std::to_string(report.failedPrograms) +
                                    ", updatedInstances=" + std::to_string(report.updatedInstances));
                        } else {
                            (void)hotReloader.PollAndReloadIfDue(deltaSeconds);
                        }

                        uint32_t imageIndex = 0u;
                        renderer::rhi::TextureHandle swapchainTexture{};
                        if (!swapchain->AcquireNextImage(frame.slotIndex, imageIndex, swapchainTexture)) {
                            if (device->IsDeviceLost()) {
                                exitCode = 1;
                                break;
                            }
                            windowState.framebufferResized = true;
                            device->SignalTimeline(timeline.GetSemaphore(), frame.frameTimelineValue);
                            continue;
                        }

                        const renderer::RenderView view = windowState.camera.BuildRenderView(
                            swapchain->GetWidth(),
                            swapchain->GetHeight(),
                            1.0f);

                        renderer::RenderPathContext pathCtx{};
                        pathCtx.device = device.get();
                        pathCtx.pipelineCache = &pipelineCache;
                        pathCtx.linearUpload = linearUploads[frame.slotIndex].get();
                        pathCtx.transientDescriptorPool = frame.GetThreadContext(0u).descriptorPool.get();
                        pathCtx.swapchainTexture = swapchainTexture;
                        pathCtx.swapchainFormat = swapchain->GetFormat();
                        pathCtx.swapchainWidth = swapchain->GetWidth();
                        pathCtx.swapchainHeight = swapchain->GetHeight();
                        pathCtx.frameSlot = frame.slotIndex;

                        renderer::RenderGraph& activeGraph = *renderGraphs[frame.slotIndex];
                        activeGraph.Reset();
                        forwardPath.BuildGraph(activeGraph, scene, view, pathCtx);
                        if (!activeGraph.Compile()) {
                            diagnostics.Emit(
                                renderer::rhi::DiagnosticSubsystem::RenderGraph,
                                renderer::rhi::DiagnosticSeverity::Error,
                                "RenderGraph::Compile() failed");
                            exitCode = 1;
                            device->SignalTimeline(timeline.GetSemaphore(), frame.frameTimelineValue);
                            break;
                        }

                        renderer::rhi::RhiCommandList* cmd = frame.GetThreadContext(0u).AllocateCommandList();
                        cmd->Begin();
                        gpuProfiler.BeginFrame(
                            frame.slotIndex,
                            frame.frameTimelineValue,
                            timeline.GetCompletedValue(),
                            *cmd);
                        activeGraph.Execute(*cmd, &gpuProfiler);
                        cmd->End();

                        frameStats.BeginFrame(renderedFrames + 1u, deltaSeconds * 1000.0);
                        frameStats.AddCommandListStats(cmd->GetStats());
                        frameStats.SetRenderGraphStats(activeGraph.GetCompileStats());
                        frameStats.SetGpuTimings(gpuProfiler.GetLastResults(), gpuProfiler.GetLastTotalGpuMs());
                        lastSnapshot = frameStats.BuildSnapshot();

                        maxObservedMainForwardGpuMs = std::max(
                            maxObservedMainForwardGpuMs,
                            lastSnapshot.FindGpuPassMs("MainForwardPass"));
                        maxObservedPostProcessGpuMs = std::max(
                            maxObservedPostProcessGpuMs,
                            lastSnapshot.FindGpuPassMs("PostProcessPass"));

                        if (windowState.printProfileSnapshotRequested) {
                            windowState.printProfileSnapshotRequested = false;
                            std::cout << "\n" << lastSnapshot.FormatSummary() << std::flush;
                        }
                        if (windowState.dumpRenderGraphRequested) {
                            windowState.dumpRenderGraphRequested = false;
                            std::cout << "\n" << activeGraph.DumpText() << std::flush;
                        }

                        if (std::chrono::duration<double>(now - lastTitleUpdateTime).count() >= 0.25) {
                            updateWindowTitle(lastSnapshot);
                            lastTitleUpdateTime = now;
                        }

                        device->SetDeviceLostContext(
                            frame.frameTimelineValue,
                            activeGraph.FormatActivePassList());

                        renderer::rhi::SubmitInfo submit{};
                        submit.queue = renderer::rhi::QueueType::Graphics;
                        submit.commandLists = {cmd};
                        submit.signalTimelines.push_back(timeline.MakeSignalOp(frame.frameTimelineValue));
                        submit.swapchainSync = renderer::rhi::SwapchainSyncToken{
                            .swapchain = swapchain.get(),
                            .frameSlot = frame.slotIndex,
                            .imageIndex = imageIndex,
                        };
                        device->Submit(submit);

                        if (device->IsDeviceLost()) {
                            exitCode = 1;
                            break;
                        }

                        if (!swapchain->Present(imageIndex)) {
                            if (device->IsDeviceLost()) {
                                exitCode = 1;
                                break;
                            }
                            windowState.framebufferResized = true;
                        }

                        ++renderedFrames;
                    }

                    if (!smokeTempShaderPath.empty()) {
                        std::error_code ec;
                        std::filesystem::remove(smokeTempShaderPath, ec);
                    }

                    if (cli.smokeFrames >= 40u) {
                        if (gpuProfiler.IsActive() &&
                            (maxObservedMainForwardGpuMs <= 0.0 || maxObservedPostProcessGpuMs <= 0.0)) {
                            diagnostics.Emit(
                                renderer::rhi::DiagnosticSubsystem::Profiler,
                                renderer::rhi::DiagnosticSeverity::Error,
                                "Smoke acceptance failed: expected non-zero GPU timings for MainForwardPass (" +
                                    std::to_string(maxObservedMainForwardGpuMs) + " ms) and PostProcessPass (" +
                                    std::to_string(maxObservedPostProcessGpuMs) + " ms)");
                            exitCode = 1;
                        }
                        if (!smokeInvalidReloadVerified || !smokeRecoveryReloadVerified) {
                            diagnostics.Emit(
                                renderer::rhi::DiagnosticSubsystem::Shader,
                                renderer::rhi::DiagnosticSeverity::Error,
                                "Smoke acceptance failed: invalid/recovery hot-reload verification did not pass");
                            exitCode = 1;
                        }
                        diagnostics.Emit(
                            renderer::rhi::DiagnosticSubsystem::Profiler,
                            renderer::rhi::DiagnosticSeverity::Info,
                            "Smoke acceptance GPU peak timings: MainForwardPass=" +
                                std::to_string(maxObservedMainForwardGpuMs) +
                                " ms, PostProcessPass=" + std::to_string(maxObservedPostProcessGpuMs) + " ms");
                    }

                    // Drain GPU before releasing scene/graph/material resources.
                    device->WaitIdle();
                    gpuProfiler.Shutdown();
                    releaseAllTransientPools();
                    scene.SetGlobalOverrideMaterial(nullptr);
                    hotReloader.Clear();
                    pipelineCache.Clear();
                    forwardPath.SetToneMapProgram(nullptr);
                    pbrOverrideInst.reset();
                    toonOverrideInst.reset();
                    debugOverrideInst.reset();
                    materialInstances.clear();
                    uploadedMeshes.clear();
                    for (const auto handle : uploadedTextures) {
                        if (handle.IsValid()) {
                            device->DestroyTexture(handle);
                        }
                    }
                    uploadedTextures.clear();

                    diagnostics.Emit(
                        renderer::rhi::DiagnosticSubsystem::Host,
                        renderer::rhi::DiagnosticSeverity::Info,
                        "mvp_host rendered " + std::to_string(renderedFrames) + " frame(s); shutting down");
                }

                frameRing.Shutdown();
                linearUploads.clear();
                swapchain.reset();
            }
        }

        if (device->GetLiveResourceCount() != 0u) {
            diagnostics.Emit(
                renderer::rhi::DiagnosticSubsystem::Resource,
                renderer::rhi::DiagnosticSeverity::Error,
                "mvp_host detected " + std::to_string(device->GetLiveResourceCount()) +
                    " live RHI resource(s) before device teardown");
            exitCode = 1;
        }
    }

    glfwDestroyWindow(window);
    glfwTerminate();

    if (validationErrorCount.load() > 0u || resourceErrorCount.load() > 0u) {
        diagnostics.Emit(
            renderer::rhi::DiagnosticSubsystem::Host,
            renderer::rhi::DiagnosticSeverity::Error,
            "mvp_host exiting with errors (validationErrors=" +
                std::to_string(validationErrorCount.load()) +
                ", resourceErrors=" + std::to_string(resourceErrorCount.load()) + ")");
        return 1;
    }

    return exitCode;
}
