#include <renderer/frame/deferred_deletion_queue.hpp>
#include <renderer/frame/frame_context.hpp>
#include <renderer/frame/frame_timeline.hpp>
#include <renderer/renderer.hpp>
#include <renderer/rhi/vulkan_backend.hpp>

#if defined(_WIN32)
#define GLFW_EXPOSE_NATIVE_WIN32
#endif
#include <GLFW/glfw3.h>
#include <GLFW/glfw3native.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>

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
    if (key == GLFW_KEY_ESCAPE && action == GLFW_PRESS) {
        glfwSetWindowShouldClose(window, GLFW_TRUE);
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

} // namespace

int main(int argc, char** argv) {
    uint64_t smokeFrames = 0u;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        constexpr std::string_view kSmokePrefix = "--smoke-frames=";
        if (arg.starts_with(kSmokePrefix)) {
            smokeFrames = std::strtoull(std::string(arg.substr(kSmokePrefix.size())).c_str(), nullptr, 10);
        }
    }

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
    GLFWwindow* window = glfwCreateWindow(
        static_cast<int>(windowState.width),
        static_cast<int>(windowState.height),
        "Renderer MVP - Vulkan 1.3",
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

    int fbWidth = 0;
    int fbHeight = 0;
    glfwGetFramebufferSize(window, &fbWidth, &fbHeight);
    windowState.width = (fbWidth > 0) ? static_cast<uint32_t>(fbWidth) : 0u;
    windowState.height = (fbHeight > 0) ? static_cast<uint32_t>(fbHeight) : 0u;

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
                    });

                const auto startTime = std::chrono::steady_clock::now();
                uint64_t renderedFrames = 0u;

                while (!glfwWindowShouldClose(window)) {
                    glfwPollEvents();

                    if (smokeFrames > 0u && renderedFrames >= smokeFrames) {
                        break;
                    }

                    // Exercise 0x0 minimization skip and resize recovery during smoke runs.
                    if (smokeFrames >= 10u && renderedFrames == 5u) {
                        (void)swapchain->Resize(0u, 0u);
                        uint32_t dummyIdx = 0u;
                        renderer::rhi::TextureHandle dummyTex{};
                        (void)swapchain->AcquireNextImage(0u, dummyIdx, dummyTex);
                        (void)swapchain->Resize(windowState.width, windowState.height);
                    }

                    // Handle minimized (0x0) window by skipping submission without stalling.
                    if (windowState.width == 0u || windowState.height == 0u) {
                        if (swapchain->GetWidth() != 0u || swapchain->GetHeight() != 0u) {
                            (void)swapchain->Resize(0u, 0u);
                        }
                        glfwWaitEventsTimeout(0.016);
                        continue;
                    }

                    if (windowState.framebufferResized ||
                        swapchain->GetWidth() != windowState.width ||
                        swapchain->GetHeight() != windowState.height) {
                        windowState.framebufferResized = false;
                        (void)swapchain->Resize(windowState.width, windowState.height);
                        if (swapchain->GetWidth() == 0u || swapchain->GetHeight() == 0u) {
                            continue;
                        }
                    }

                    renderer::frame::FrameContext& frame = frameRing.BeginFrame();

                    uint32_t imageIndex = 0u;
                    renderer::rhi::TextureHandle swapchainTexture{};
                    if (!swapchain->AcquireNextImage(frame.slotIndex, imageIndex, swapchainTexture)) {
                        windowState.framebufferResized = true;
                        // Signal this frame's timeline value on CPU so future waits on this slot never hang.
                        device->SignalTimeline(timeline.GetSemaphore(), frame.frameTimelineValue);
                        continue;
                    }

                    const float elapsedSec = std::chrono::duration<float>(
                        std::chrono::steady_clock::now() - startTime).count();
                    const float r = 0.12f + 0.10f * std::sin(elapsedSec * 1.1f);
                    const float g = 0.16f + 0.10f * std::sin(elapsedSec * 1.3f + 2.0f);
                    const float b = 0.24f + 0.12f * std::sin(elapsedSec * 1.7f + 4.0f);

                    renderer::rhi::RhiCommandList* cmd = frame.GetThreadContext(0u).AllocateCommandList();
                    cmd->Begin();
                    cmd->BeginDebugLabel("ClearSwapchainPass");

                    renderer::rhi::BarrierBatch toColor{};
                    toColor.textureBarriers.push_back(renderer::rhi::TextureBarrier{
                        .texture = swapchainTexture,
                        .beforeState = renderer::rhi::ResourceState::Undefined,
                        .afterState = renderer::rhi::ResourceState::ColorAttachment,
                    });
                    cmd->PipelineBarrier(toColor);

                    renderer::rhi::RenderingScopeDesc scope{};
                    scope.renderAreaWidth = swapchain->GetWidth();
                    scope.renderAreaHeight = swapchain->GetHeight();
                    scope.colorAttachments.push_back(renderer::rhi::RenderingAttachmentInfo{
                        .texture = swapchainTexture,
                        .loadOp = renderer::rhi::LoadOp::Clear,
                        .storeOp = renderer::rhi::StoreOp::Store,
                        .clearColor = renderer::rhi::ClearColorValue{{r, g, b, 1.0f}},
                    });
                    cmd->BeginRendering(scope);
                    cmd->EndRendering();

                    renderer::rhi::BarrierBatch toPresent{};
                    toPresent.textureBarriers.push_back(renderer::rhi::TextureBarrier{
                        .texture = swapchainTexture,
                        .beforeState = renderer::rhi::ResourceState::ColorAttachment,
                        .afterState = renderer::rhi::ResourceState::Present,
                    });
                    cmd->PipelineBarrier(toPresent);

                    cmd->EndDebugLabel();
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

                // Graceful shutdown with full GPU drain and deferred deletion flush.
                frameRing.Shutdown();
                swapchain.reset();

                diagnostics.Emit(
                    renderer::rhi::DiagnosticSubsystem::Host,
                    renderer::rhi::DiagnosticSeverity::Info,
                    "mvp_host rendered " + std::to_string(renderedFrames) + " frame(s); shutting down");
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
