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
#include <renderer/renderer.hpp>
#include <renderer/rhi/vulkan_backend.hpp>
#include <renderer/scene/mesh.hpp>
#include <renderer/scene/render_scene.hpp>
#include <renderer/scene/render_view.hpp>
#include <renderer/shader/material.hpp>
#include <renderer/shader/material_instance.hpp>
#include <renderer/shader/pipeline_cache.hpp>
#include <renderer/shader/shader_compiler.hpp>
#include <renderer/shader/shader_program.hpp>

#if defined(_WIN32)
#define GLFW_EXPOSE_NATIVE_WIN32
#endif
#include <GLFW/glfw3.h>
#include <GLFW/glfw3native.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <memory>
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
    if (key == GLFW_KEY_ESCAPE && action == GLFW_PRESS) {
        glfwSetWindowShouldClose(window, GLFW_TRUE);
    } else if (key == GLFW_KEY_R && action == GLFW_PRESS && state != nullptr) {
        state->camera.Reset();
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
    std::error_code ec;
    if (argv0 != nullptr && argv0[0] != '\0') {
        const auto exeDir = std::filesystem::weakly_canonical(argv0, ec).parent_path();
        if (!ec && std::filesystem::exists(exeDir / "shaders" / "forward" / "PbrMetallicRoughness.slang")) {
            return exeDir / "shaders";
        }
    }
#if defined(RENDERER_SHADER_SOURCE_DIR)
    const std::filesystem::path sourceDir(RENDERER_SHADER_SOURCE_DIR);
    if (std::filesystem::exists(sourceDir / "forward" / "PbrMetallicRoughness.slang")) {
        return sourceDir;
    }
#endif
    return std::filesystem::path("shaders");
}

struct CliOptions {
    uint64_t smokeFrames = 0u;
    std::filesystem::path modelPath;
};

CliOptions ParseCli(int argc, char** argv) {
    CliOptions opts{};
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        constexpr std::string_view kSmokePrefix = "--smoke-frames=";
        constexpr std::string_view kModelPrefix = "--model=";
        if (arg.starts_with(kSmokePrefix)) {
            opts.smokeFrames = std::strtoull(std::string(arg.substr(kSmokePrefix.size())).c_str(), nullptr, 10);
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
    const std::filesystem::path cacheDir = shaderRoot.parent_path() / "shader_cache";

    int exitCode = 0;
    {
        renderer::rhi::DeviceDesc deviceDesc{};
        deviceDesc.diagnostics = &diagnostics;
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

                // Compile PbrMetallicRoughness & ToneMapAces Slang shaders.
                renderer::ShaderCompiler shaderCompiler(renderer::ShaderCompilerConfig{
                    .searchPaths = {shaderRoot / "common", shaderRoot},
                    .cacheDirectory = cacheDir,
                    .enableDiskCache = true,
                    .diagnostics = &diagnostics,
                });

                const renderer::ShaderCompileResult pbrCompiled = shaderCompiler.Compile(
                    renderer::ShaderCompileRequest{
                        .name = "PbrMetallicRoughness",
                        .sourcePath = shaderRoot / "forward" / "PbrMetallicRoughness.slang",
                        .stages = {
                            {renderer::rhi::ShaderStage::Vertex, "vsMain"},
                            {renderer::rhi::ShaderStage::Fragment, "fsMain"},
                        },
                    });
                const renderer::ShaderCompileResult toneCompiled = shaderCompiler.Compile(
                    renderer::ShaderCompileRequest{
                        .name = "ToneMapAces",
                        .sourcePath = shaderRoot / "postprocess" / "ToneMapAces.slang",
                        .stages = {
                            {renderer::rhi::ShaderStage::Vertex, "vsMain"},
                            {renderer::rhi::ShaderStage::Fragment, "fsMain"},
                        },
                    });

                auto pbrProgram = renderer::ShaderProgram::Create(*device, pbrCompiled, &diagnostics);
                auto toneProgram = renderer::ShaderProgram::Create(*device, toneCompiled, &diagnostics);
                if (!pbrProgram || !toneProgram) {
                    diagnostics.Emit(
                        renderer::rhi::DiagnosticSubsystem::Shader,
                        renderer::rhi::DiagnosticSeverity::Error,
                        "Failed to compile or create core Slang ShaderPrograms");
                    exitCode = 1;
                } else {
                    renderer::ImmutableSamplerPool samplerPool(*device);
                    renderer::PipelineCache pipelineCache(*device, &shaderCompiler, &diagnostics);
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
                        materialInstances.push_back(std::move(inst));
                    }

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

                    uint64_t renderedFrames = 0u;
                    while (!glfwWindowShouldClose(window)) {
                        glfwPollEvents();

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

                        uint32_t imageIndex = 0u;
                        renderer::rhi::TextureHandle swapchainTexture{};
                        if (!swapchain->AcquireNextImage(frame.slotIndex, imageIndex, swapchainTexture)) {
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
                        activeGraph.Execute(*cmd);
                        cmd->End();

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

                        if (!swapchain->Present(imageIndex)) {
                            windowState.framebufferResized = true;
                        }

                        ++renderedFrames;
                    }

                    // Drain GPU before releasing scene/graph/material resources.
                    device->WaitIdle();
                    releaseAllTransientPools();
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
