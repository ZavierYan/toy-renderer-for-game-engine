#include <doctest/doctest.h>

#include <ostream>

#include <renderer/renderer.hpp>
#include <renderer/rhi/diagnostics.hpp>
#include <renderer/rhi/rhi.hpp>

#include <glm/glm.hpp>

#if defined(__has_include)
#if __has_include(<vulkan/vulkan.h>)
#error "renderer_tests/renderer_core must not see Vulkan headers"
#endif
#if __has_include(<volk.h>)
#error "renderer_tests/renderer_core must not see volk headers"
#endif
#if __has_include(<vk_mem_alloc.h>)
#error "renderer_tests/renderer_core must not see VMA headers"
#endif
#if __has_include(<slang.h>)
#error "renderer_tests/public renderer_core must not leak Slang headers"
#endif
#if __has_include(<GLFW/glfw3.h>)
#error "renderer_tests/renderer_core must not depend on GLFW"
#endif
#if __has_include(<fastgltf/core.hpp>)
#error "renderer_tests/renderer_core must not depend on fastgltf"
#endif
#if __has_include(<stb_image.h>)
#error "renderer_tests/renderer_core must not depend on stb_image"
#endif
#endif

TEST_CASE("Build tier macros are mutually exclusive and match BuildConfigInfo") {
    constexpr int tierSum = RENDERER_BUILD_DEBUG + RENDERER_BUILD_DEVELOPMENT + RENDERER_BUILD_RELEASE;
    static_assert(tierSum == 1, "Exactly one build tier macro must be enabled");

    const renderer::BuildConfigInfo info = renderer::GetBuildConfigInfo();
#if RENDERER_BUILD_DEBUG
    CHECK(info.tierName == "Debug");
    CHECK(info.validationEnabled);
    CHECK(info.debugUtilsEnabled);
    CHECK(info.profilingEnabled);
    CHECK(info.threadAssertionsEnabled);
#elif RENDERER_BUILD_DEVELOPMENT
    CHECK(info.tierName == "Development");
    CHECK_FALSE(info.validationEnabled);
    CHECK(info.debugUtilsEnabled);
    CHECK(info.profilingEnabled);
    CHECK_FALSE(info.threadAssertionsEnabled);
#elif RENDERER_BUILD_RELEASE
    CHECK(info.tierName == "Release");
    CHECK_FALSE(info.validationEnabled);
    CHECK_FALSE(info.debugUtilsEnabled);
    CHECK_FALSE(info.profilingEnabled);
    CHECK_FALSE(info.threadAssertionsEnabled);
#endif
}

TEST_CASE("Slang runtime DLL is copied and initializes cleanly through renderer_core") {
    renderer::rhi::DiagnosticSink sink;
    CHECK(renderer::VerifySlangRuntimeAvailable(&sink));

    auto device = renderer::CreateNullDevice(renderer::rhi::DeviceDesc{.diagnostics = &sink});
    REQUIRE(device != nullptr);
    CHECK(device->GetLiveResourceCount() == 0u);
}
