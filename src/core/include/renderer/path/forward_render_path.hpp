#pragma once

#include <renderer/path/render_path.hpp>
#include <renderer/rhi/diagnostics.hpp>
#include <renderer/shader/material_instance.hpp>
#include <renderer/shader/shader_program.hpp>

#include <atomic>
#include <cstdint>
#include <memory>
#include <string_view>

namespace renderer {

struct ForwardBlackboardData {
    RGTextureHandle sceneColorHDR{};
    RGTextureHandle sceneDepth{};
    RGTextureHandle swapchainImage{};
};

struct ForwardRenderPathConfig {
    std::shared_ptr<ShaderProgram> toneMapProgram;
    ImmutableSamplerPool* samplerPool = nullptr;
    rhi::DiagnosticSink* diagnostics = nullptr;
    rhi::Format hdrFormat = rhi::Format::R16G16B16A16_SFLOAT;
    rhi::Format depthFormat = rhi::Format::D32_SFLOAT;
    uint32_t sampleCount = 1u;
};

struct ForwardRenderPathStats {
    uint32_t extractedDrawCount = 0u;
    uint32_t extractedObjectCount = 0u;
    uint32_t submittedDrawCount = 0u;
};

// MVP ForwardRenderPath orchestrating MainForwardPass (HDR + Reverse-Z) -> PostProcessPass (ACES -> Swapchain).
class ForwardRenderPath final : public RenderPath {
public:
    explicit ForwardRenderPath(ForwardRenderPathConfig config);
    ~ForwardRenderPath() override = default;

    ForwardRenderPath(const ForwardRenderPath&) = delete;
    ForwardRenderPath& operator=(const ForwardRenderPath&) = delete;

    [[nodiscard]] std::string_view GetName() const noexcept override { return "ForwardRenderPath"; }

    void SetToneMapProgram(std::shared_ptr<ShaderProgram> program) noexcept {
        config_.toneMapProgram = std::move(program);
    }

    void BuildGraph(
        RenderGraph& graph,
        const RenderScene& scene,
        const RenderView& view,
        const RenderPathContext& ctx) override;

    [[nodiscard]] ForwardRenderPathStats GetLastFrameStats() const noexcept {
        ForwardRenderPathStats stats = lastStats_;
        stats.submittedDrawCount = submittedDrawCount_.load(std::memory_order_relaxed);
        return stats;
    }

private:
    ForwardRenderPathConfig config_{};
    ForwardRenderPathStats lastStats_{};
    std::atomic<uint32_t> submittedDrawCount_{0u};
};

} // namespace renderer
