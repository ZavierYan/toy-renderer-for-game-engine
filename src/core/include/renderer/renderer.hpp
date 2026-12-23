#pragma once

#include <renderer/rhi/diagnostics.hpp>
#include <renderer/rhi/rhi.hpp>

#include <glm/glm.hpp>

#include <memory>
#include <string_view>

namespace renderer {

struct BuildConfigInfo {
    std::string_view tierName;
    bool validationEnabled = false;
    bool debugUtilsEnabled = false;
    bool profilingEnabled = false;
    bool threadAssertionsEnabled = false;
};

[[nodiscard]] BuildConfigInfo GetBuildConfigInfo() noexcept;
[[nodiscard]] std::unique_ptr<rhi::RhiDevice> CreateNullDevice(const rhi::DeviceDesc& desc = {});
[[nodiscard]] bool VerifySlangRuntimeAvailable(rhi::DiagnosticSink* diagnostics = nullptr);

} // namespace renderer
