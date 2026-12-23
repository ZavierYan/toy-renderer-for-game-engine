#pragma once

#include <renderer/rhi/types.hpp>

#include <cstdint>
#include <limits>

namespace renderer {

class RenderGraph;

struct RGTextureHandle {
    static constexpr uint32_t kInvalidIndex = std::numeric_limits<uint32_t>::max();

    uint32_t index = kInvalidIndex;
    uint32_t version = 0u;

    [[nodiscard]] constexpr bool IsValid() const noexcept { return index != kInvalidIndex; }
    [[nodiscard]] constexpr bool operator==(const RGTextureHandle& other) const noexcept = default;
};

struct RGBufferHandle {
    static constexpr uint32_t kInvalidIndex = std::numeric_limits<uint32_t>::max();

    uint32_t index = kInvalidIndex;
    uint32_t version = 0u;

    [[nodiscard]] constexpr bool IsValid() const noexcept { return index != kInvalidIndex; }
    [[nodiscard]] constexpr bool operator==(const RGBufferHandle& other) const noexcept = default;
};

// Forward-compatible subresource range for per-mip / per-layer barrier tracking (ADR-0002).
struct RGSubresourceRange {
    static constexpr uint32_t kRemaining = std::numeric_limits<uint32_t>::max();

    uint32_t baseMipLevel = 0u;
    uint32_t mipLevelCount = kRemaining;
    uint32_t baseArrayLayer = 0u;
    uint32_t arrayLayerCount = kRemaining;

    [[nodiscard]] static constexpr RGSubresourceRange All() noexcept {
        return RGSubresourceRange{0u, kRemaining, 0u, kRemaining};
    }

    [[nodiscard]] constexpr bool operator==(const RGSubresourceRange& other) const noexcept = default;
};

enum class PassFlags : uint32_t {
    None = 0u,
    SideEffect = 1u << 0u,  // Prevents dead-pass culling even without consumed outputs.
    RawGraphics = 1u << 1u, // Opts a Graphics pass out of automatic BeginRendering/EndRendering.
};

[[nodiscard]] constexpr PassFlags operator|(PassFlags a, PassFlags b) noexcept {
    return static_cast<PassFlags>(static_cast<uint32_t>(a) | static_cast<uint32_t>(b));
}

[[nodiscard]] constexpr PassFlags operator&(PassFlags a, PassFlags b) noexcept {
    return static_cast<PassFlags>(static_cast<uint32_t>(a) & static_cast<uint32_t>(b));
}

[[nodiscard]] constexpr bool HasFlag(PassFlags value, PassFlags flag) noexcept {
    return static_cast<uint32_t>(value & flag) != 0u;
}

struct RGColorAttachmentDesc {
    rhi::LoadOp loadOp = rhi::LoadOp::Clear;
    rhi::StoreOp storeOp = rhi::StoreOp::Store;
    rhi::ClearColorValue clearColor{};
};

struct RGDepthAttachmentDesc {
    rhi::LoadOp loadOp = rhi::LoadOp::Clear;
    rhi::StoreOp storeOp = rhi::StoreOp::Store;
    rhi::ClearDepthStencilValue clearDepthStencil{}; // Reverse-Z default depth = 0.0f
    bool readOnly = false;
};

// Setup-phase declaration interface handed to each GraphPass (ADR-0002, GLOSSARY.md).
class PassBuilder {
public:
    PassBuilder(RenderGraph& graph, uint32_t passIndex) noexcept;

    [[nodiscard]] RGTextureHandle CreateTexture(const rhi::TextureDesc& desc);
    [[nodiscard]] RGBufferHandle CreateBuffer(const rhi::BufferDesc& desc);

    [[nodiscard]] RGTextureHandle ImportTexture(
        rhi::TextureHandle handle,
        const rhi::TextureDesc& desc,
        rhi::ResourceState initialState,
        rhi::ResourceState finalState);

    [[nodiscard]] RGBufferHandle ImportBuffer(
        rhi::BufferHandle handle,
        const rhi::BufferDesc& desc,
        rhi::ResourceState initialState,
        rhi::ResourceState finalState);

    RGTextureHandle Read(
        RGTextureHandle texture,
        rhi::ResourceState state = rhi::ResourceState::ShaderRead,
        RGSubresourceRange subresource = RGSubresourceRange::All());

    RGTextureHandle Write(
        RGTextureHandle texture,
        rhi::ResourceState state = rhi::ResourceState::ShaderWrite,
        RGSubresourceRange subresource = RGSubresourceRange::All());

    RGBufferHandle Read(
        RGBufferHandle buffer,
        rhi::ResourceState state = rhi::ResourceState::ShaderRead,
        uint64_t offset = 0u,
        uint64_t size = std::numeric_limits<uint64_t>::max());

    RGBufferHandle Write(
        RGBufferHandle buffer,
        rhi::ResourceState state = rhi::ResourceState::ShaderWrite,
        uint64_t offset = 0u,
        uint64_t size = std::numeric_limits<uint64_t>::max());

    RGTextureHandle SetColorAttachment(
        RGTextureHandle texture,
        const RGColorAttachmentDesc& desc = {});

    RGTextureHandle SetDepthAttachment(
        RGTextureHandle texture,
        const RGDepthAttachmentDesc& desc = {});

    void SetRenderArea(uint32_t width, uint32_t height);
    void SetSideEffect(bool enable = true);
    void AddFlags(PassFlags flags);

    void ExtractTexture(
        RGTextureHandle texture,
        rhi::ResourceState finalState = rhi::ResourceState::ShaderRead);

    void ExtractBuffer(
        RGBufferHandle buffer,
        rhi::ResourceState finalState = rhi::ResourceState::Common);

private:
    RenderGraph& graph_;
    uint32_t passIndex_ = 0u;
};

} // namespace renderer
