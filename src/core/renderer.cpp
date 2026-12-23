#include <renderer/renderer.hpp>
#include <renderer/rhi/null_backend.hpp>

#include <slang-com-ptr.h>
#include <slang.h>

#if defined(__has_include)
#if __has_include(<vulkan/vulkan.h>)
#error "renderer_core must not have access to Vulkan headers"
#endif
#if __has_include(<volk.h>)
#error "renderer_core must not have access to volk headers"
#endif
#if __has_include(<vk_mem_alloc.h>)
#error "renderer_core must not have access to VMA headers"
#endif
#if __has_include(<GLFW/glfw3.h>)
#error "renderer_core must not depend on GLFW"
#endif
#if __has_include(<fastgltf/core.hpp>)
#error "renderer_core must not depend on fastgltf"
#endif
#if __has_include(<stb_image.h>)
#error "renderer_core must not depend on stb_image"
#endif
#endif

namespace renderer {

BuildConfigInfo GetBuildConfigInfo() noexcept {
    BuildConfigInfo info{};
#if defined(RENDERER_BUILD_DEBUG) && RENDERER_BUILD_DEBUG
    info.tierName = "Debug";
#elif defined(RENDERER_BUILD_DEVELOPMENT) && RENDERER_BUILD_DEVELOPMENT
    info.tierName = "Development";
#elif defined(RENDERER_BUILD_RELEASE) && RENDERER_BUILD_RELEASE
    info.tierName = "Release";
#else
    info.tierName = "Unknown";
#endif

#if defined(RENDERER_ENABLE_VALIDATION) && RENDERER_ENABLE_VALIDATION
    info.validationEnabled = true;
#endif
#if defined(RENDERER_ENABLE_DEBUG_UTILS) && RENDERER_ENABLE_DEBUG_UTILS
    info.debugUtilsEnabled = true;
#endif
#if defined(RENDERER_ENABLE_PROFILING) && RENDERER_ENABLE_PROFILING
    info.profilingEnabled = true;
#endif
#if defined(RENDERER_ENABLE_THREAD_ASSERTIONS) && RENDERER_ENABLE_THREAD_ASSERTIONS
    info.threadAssertionsEnabled = true;
#endif
    return info;
}

std::unique_ptr<rhi::RhiDevice> CreateNullDevice(const rhi::DeviceDesc& desc) {
    return std::make_unique<rhi::NullRhiDevice>(desc);
}

bool VerifySlangRuntimeAvailable(rhi::DiagnosticSink* diagnostics) {
    Slang::ComPtr<slang::IGlobalSession> globalSession;
    const SlangResult result = slang::createGlobalSession(globalSession.writeRef());
    if (SLANG_FAILED(result) || !globalSession) {
        if (diagnostics != nullptr) {
            diagnostics->Emit(
                rhi::DiagnosticSubsystem::Shader,
                rhi::DiagnosticSeverity::Error,
                "Failed to initialize Slang global session");
        }
        return false;
    }
    return true;
}

} // namespace renderer
