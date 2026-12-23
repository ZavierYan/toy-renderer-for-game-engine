#pragma once

#include <renderer/rhi/types.hpp>
#include <renderer/shader/shader_program.hpp>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>

namespace renderer {

enum class PassTag : uint32_t {
    MainForward = 0,
    PostProcess,
    Shadow,
    DepthPrepass,
    Custom0,
    Custom1,
};

enum class RenderBucket : uint8_t {
    Opaque = 0,
    AlphaMask,
    Transparent,
};

struct RenderState {
    rhi::PrimitiveTopology topology = rhi::PrimitiveTopology::TriangleList;
    rhi::CullMode cullMode = rhi::CullMode::Back;
    rhi::FrontFace frontFace = rhi::FrontFace::CounterClockwise;
    bool depthTestEnable = true;
    bool depthWriteEnable = true;
    rhi::CompareOp depthCompareOp = rhi::CompareOp::GreaterOrEqual; // Reverse-Z default (ADR-0005)
    rhi::BlendMode blendMode = rhi::BlendMode::Opaque;

    [[nodiscard]] bool operator==(const RenderState&) const noexcept = default;

    [[nodiscard]] static constexpr RenderState OpaqueDefault() noexcept {
        return RenderState{};
    }

    [[nodiscard]] static constexpr RenderState AlphaMaskDefault() noexcept {
        RenderState state{};
        state.cullMode = rhi::CullMode::None;
        return state;
    }

    [[nodiscard]] static constexpr RenderState TransparentDefault() noexcept {
        RenderState state{};
        state.depthTestEnable = true;
        state.depthWriteEnable = false;
        state.blendMode = rhi::BlendMode::AlphaBlend;
        return state;
    }

    [[nodiscard]] static constexpr RenderState FullscreenPostProcess() noexcept {
        RenderState state{};
        state.cullMode = rhi::CullMode::None;
        state.depthTestEnable = false;
        state.depthWriteEnable = false;
        state.depthCompareOp = rhi::CompareOp::Always;
        state.blendMode = rhi::BlendMode::Opaque;
        return state;
    }
};

class Material {
public:
    explicit Material(
        std::string name,
        RenderBucket bucket = RenderBucket::Opaque,
        RenderState renderState = RenderState::OpaqueDefault());

    [[nodiscard]] std::string_view GetName() const noexcept { return name_; }

    void SetRenderBucket(RenderBucket bucket) noexcept { bucket_ = bucket; }
    [[nodiscard]] RenderBucket GetRenderBucket() const noexcept { return bucket_; }

    void SetRenderState(const RenderState& state) noexcept { renderState_ = state; }
    [[nodiscard]] const RenderState& GetRenderState() const noexcept { return renderState_; }

    void SetShaderProgram(PassTag pass, std::shared_ptr<ShaderProgram> program);
    [[nodiscard]] std::shared_ptr<ShaderProgram> GetShaderProgram(PassTag pass = PassTag::MainForward) const;
    [[nodiscard]] bool HasPass(PassTag pass) const noexcept;

private:
    std::string name_;
    RenderBucket bucket_ = RenderBucket::Opaque;
    RenderState renderState_{};
    std::unordered_map<PassTag, std::shared_ptr<ShaderProgram>> passPrograms_;
};

} // namespace renderer
