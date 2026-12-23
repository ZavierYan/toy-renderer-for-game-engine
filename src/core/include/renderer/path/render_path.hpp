#pragma once

#include <renderer/frame/linear_upload_buffer.hpp>
#include <renderer/graph/render_graph.hpp>
#include <renderer/rhi/rhi.hpp>
#include <renderer/rhi/types.hpp>
#include <renderer/scene/render_scene.hpp>
#include <renderer/scene/render_view.hpp>
#include <renderer/shader/pipeline_cache.hpp>

#include <cstdint>
#include <string_view>

namespace renderer {

struct RenderPathContext {
    rhi::RhiDevice* device = nullptr;
    PipelineCache* pipelineCache = nullptr;
    frame::LinearUploadBuffer* linearUpload = nullptr;
    rhi::RhiDescriptorPool* transientDescriptorPool = nullptr;

    rhi::TextureHandle swapchainTexture{};
    rhi::Format swapchainFormat = rhi::Format::B8G8R8A8_SRGB;
    uint32_t swapchainWidth = 0u;
    uint32_t swapchainHeight = 0u;
    uint32_t frameSlot = 0u;
};

// Pluggable high-level rendering strategy that registers GraphPasses into a RenderGraph (ADR-0006).
class RenderPath {
public:
    virtual ~RenderPath() = default;

    [[nodiscard]] virtual std::string_view GetName() const noexcept = 0;

    virtual void BuildGraph(
        RenderGraph& graph,
        const RenderScene& scene,
        const RenderView& view,
        const RenderPathContext& ctx) = 0;
};

} // namespace renderer
