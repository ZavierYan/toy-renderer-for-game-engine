#include <renderer/graph/pass_builder.hpp>
#include <renderer/graph/render_graph.hpp>

namespace renderer {

PassBuilder::PassBuilder(RenderGraph& graph, uint32_t passIndex) noexcept
    : graph_(graph), passIndex_(passIndex) {}

RGTextureHandle PassBuilder::CreateTexture(const rhi::TextureDesc& desc) {
    return graph_.CreateTexture(desc);
}

RGBufferHandle PassBuilder::CreateBuffer(const rhi::BufferDesc& desc) {
    return graph_.CreateBuffer(desc);
}

RGTextureHandle PassBuilder::ImportTexture(
    rhi::TextureHandle handle,
    const rhi::TextureDesc& desc,
    rhi::ResourceState initialState,
    rhi::ResourceState finalState) {
    return graph_.ImportTexture(handle, desc, initialState, finalState);
}

RGBufferHandle PassBuilder::ImportBuffer(
    rhi::BufferHandle handle,
    const rhi::BufferDesc& desc,
    rhi::ResourceState initialState,
    rhi::ResourceState finalState) {
    return graph_.ImportBuffer(handle, desc, initialState, finalState);
}

RGTextureHandle PassBuilder::Read(
    RGTextureHandle texture,
    rhi::ResourceState state,
    RGSubresourceRange subresource) {
    return graph_.AddTextureUsage(passIndex_, texture, state, subresource, false);
}

RGTextureHandle PassBuilder::Write(
    RGTextureHandle texture,
    rhi::ResourceState state,
    RGSubresourceRange subresource) {
    return graph_.AddTextureUsage(passIndex_, texture, state, subresource, true);
}

RGBufferHandle PassBuilder::Read(
    RGBufferHandle buffer,
    rhi::ResourceState state,
    uint64_t offset,
    uint64_t size) {
    return graph_.AddBufferUsage(passIndex_, buffer, state, offset, size, false);
}

RGBufferHandle PassBuilder::Write(
    RGBufferHandle buffer,
    rhi::ResourceState state,
    uint64_t offset,
    uint64_t size) {
    return graph_.AddBufferUsage(passIndex_, buffer, state, offset, size, true);
}

RGTextureHandle PassBuilder::SetColorAttachment(
    RGTextureHandle texture,
    const RGColorAttachmentDesc& desc) {
    return graph_.AddColorAttachment(passIndex_, texture, desc);
}

RGTextureHandle PassBuilder::SetDepthAttachment(
    RGTextureHandle texture,
    const RGDepthAttachmentDesc& desc) {
    return graph_.AddDepthAttachment(passIndex_, texture, desc);
}

void PassBuilder::SetRenderArea(uint32_t width, uint32_t height) {
    graph_.SetPassRenderArea(passIndex_, width, height);
}

void PassBuilder::SetSideEffect(bool enable) {
    graph_.SetPassSideEffect(passIndex_, enable);
}

void PassBuilder::AddFlags(PassFlags flags) {
    graph_.AddPassFlags(passIndex_, flags);
}

void PassBuilder::ExtractTexture(RGTextureHandle texture, rhi::ResourceState finalState) {
    graph_.ExtractTexture(texture, finalState);
}

void PassBuilder::ExtractBuffer(RGBufferHandle buffer, rhi::ResourceState finalState) {
    graph_.ExtractBuffer(buffer, finalState);
}

} // namespace renderer
