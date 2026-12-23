#include <renderer/renderer.hpp>

#include <GLFW/glfw3.h>
#include <fastgltf/core.hpp>
#include <stb_image.h>

#include <string>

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

int main() {
    renderer::rhi::DiagnosticSink diagnostics;
    const renderer::BuildConfigInfo buildInfo = renderer::GetBuildConfigInfo();
    diagnostics.Emit(
        renderer::rhi::DiagnosticSubsystem::Host,
        renderer::rhi::DiagnosticSeverity::Info,
        std::string("mvp_host skeleton initialized (tier=") + std::string(buildInfo.tierName) + ")");

    if (!renderer::VerifySlangRuntimeAvailable(&diagnostics)) {
        return 1;
    }

    auto device = renderer::CreateNullDevice(renderer::rhi::DeviceDesc{.diagnostics = &diagnostics});
    device->WaitIdle();
    return 0;
}
