#include <renderer/path/forward_render_path.hpp>

#include <algorithm>
#include <cstring>
#include <memory>
#include <unordered_set>

namespace renderer {

namespace {

struct ToneMapPushConstants {
    float exposure = 1.0f;
    uint32_t applySrgbEncode = 0u;
    uint32_t _pad0 = 0u;
    uint32_t _pad1 = 0u;
};
static_assert(sizeof(ToneMapPushConstants) == 16u);

[[nodiscard]] bool IsHardwareSrgbFormat(rhi::Format format) noexcept {
    return format == rhi::Format::B8G8R8A8_SRGB || format == rhi::Format::R8G8B8A8_SRGB;
}

} // namespace

ForwardRenderPath::ForwardRenderPath(ForwardRenderPathConfig config)
    : config_(std::move(config)) {}

void ForwardRenderPath::BuildGraph(
    RenderGraph& graph,
    const RenderScene& scene,
    const RenderView& view,
    const RenderPathContext& ctx) {
    lastStats_ = {};
    submittedDrawCount_.store(0u, std::memory_order_relaxed);

    if (ctx.swapchainWidth == 0u || ctx.swapchainHeight == 0u || !ctx.swapchainTexture.IsValid()) {
        return;
    }

    auto extracted = std::make_shared<ExtractedDrawList>(scene.ExtractDrawItems(view, PassTag::MainForward));
    lastStats_.extractedDrawCount = static_cast<uint32_t>(extracted->drawItems.size());
    lastStats_.extractedObjectCount = static_cast<uint32_t>(extracted->objectData.size());

    // Sync dirty MaterialInstance uniform buffers & Set 2 descriptors for the active frame slot
    // before command buffer recording begins.
    {
        std::unordered_set<MaterialInstance*> synced;
        synced.reserve(extracted->drawItems.size());
        for (const DrawItem& item : extracted->drawItems) {
            if (item.materialInstance != nullptr && synced.insert(item.materialInstance).second) {
                item.materialInstance->SyncFrameSlot(ctx.frameSlot);
            }
        }
    }

    const FrameUniforms frameUniforms = scene.BuildFrameUniforms(view);

    // Pre-allocate Set 0 dynamic buffers from the per-frame LinearUploadBuffer.
    frame::LinearAllocation frameUboAlloc{};
    frame::LinearAllocation objectBufferAlloc{};
    if (ctx.linearUpload != nullptr) {
        frameUboAlloc = ctx.linearUpload->AllocateUniform(sizeof(FrameUniforms));
        if (frameUboAlloc.IsValid()) {
            std::memcpy(frameUboAlloc.mappedPtr, &frameUniforms, sizeof(FrameUniforms));
        }

        const uint64_t objectBytes = extracted->objectData.empty()
            ? sizeof(ObjectData)
            : static_cast<uint64_t>(extracted->objectData.size()) * sizeof(ObjectData);
        objectBufferAlloc = ctx.linearUpload->AllocateStorage(objectBytes);
        if (objectBufferAlloc.IsValid()) {
            if (!extracted->objectData.empty()) {
                std::memcpy(objectBufferAlloc.mappedPtr, extracted->objectData.data(), objectBytes);
            } else {
                const ObjectData identityObj{};
                std::memcpy(objectBufferAlloc.mappedPtr, &identityObj, sizeof(ObjectData));
            }
        }
    }

    struct MainForwardPassData {
        RGTextureHandle sceneColorHDR{};
        RGTextureHandle sceneDepth{};
    };

    const rhi::Format hdrFormat = config_.hdrFormat;
    const rhi::Format depthFormat = config_.depthFormat;
    const uint32_t sampleCount = std::max(1u, config_.sampleCount);

    (void)graph.AddPass<MainForwardPassData>(
        "MainForwardPass",
        rhi::QueueType::Graphics,
        [&](PassBuilder& builder, MainForwardPassData& data) {
            rhi::TextureDesc hdrDesc{};
            hdrDesc.width = ctx.swapchainWidth;
            hdrDesc.height = ctx.swapchainHeight;
            hdrDesc.format = hdrFormat;
            hdrDesc.sampleCount = sampleCount;
            hdrDesc.usage = rhi::TextureUsageFlags::ColorAttachment | rhi::TextureUsageFlags::Sampled;
            hdrDesc.memoryUsage = rhi::MemoryUsage::GpuOnly;
            hdrDesc.debugName = "SceneColorHDR";
            data.sceneColorHDR = builder.CreateTexture(hdrDesc);

            rhi::TextureDesc depthDesc{};
            depthDesc.width = ctx.swapchainWidth;
            depthDesc.height = ctx.swapchainHeight;
            depthDesc.format = depthFormat;
            depthDesc.sampleCount = sampleCount;
            depthDesc.usage = rhi::TextureUsageFlags::DepthStencilAttachment;
            depthDesc.memoryUsage = rhi::MemoryUsage::GpuOnly;
            depthDesc.debugName = "SceneDepth";
            data.sceneDepth = builder.CreateTexture(depthDesc);

            RGColorAttachmentDesc colorAtt{};
            colorAtt.loadOp = rhi::LoadOp::Clear;
            colorAtt.storeOp = rhi::StoreOp::Store;
            colorAtt.clearColor = rhi::ClearColorValue{
                {view.clearColor.r, view.clearColor.g, view.clearColor.b, view.clearColor.a}};
            data.sceneColorHDR = builder.SetColorAttachment(data.sceneColorHDR, colorAtt);

            RGDepthAttachmentDesc depthAtt{};
            depthAtt.loadOp = rhi::LoadOp::Clear;
            depthAtt.storeOp = rhi::StoreOp::DontCare;
            depthAtt.clearDepthStencil = rhi::ClearDepthStencilValue{0.0f, 0u}; // Reverse-Z clear = 0.0f
            depthAtt.readOnly = false;
            data.sceneDepth = builder.SetDepthAttachment(data.sceneDepth, depthAtt);

            builder.SetRenderArea(ctx.swapchainWidth, ctx.swapchainHeight);

            ForwardBlackboardData& bb = graph.GetBlackboard().Add<ForwardBlackboardData>();
            bb.sceneColorHDR = data.sceneColorHDR;
            bb.sceneDepth = data.sceneDepth;
        },
        [this, ctx, extracted, frameUboAlloc, objectBufferAlloc, hdrFormat, depthFormat, sampleCount](
            const MainForwardPassData& /*data*/,
            const RenderGraphContext& /*rgCtx*/,
            rhi::RhiCommandList& cmd) {
            cmd.SetViewport(rhi::Viewport{
                .x = 0.0f,
                .y = 0.0f,
                .width = static_cast<float>(ctx.swapchainWidth),
                .height = static_cast<float>(ctx.swapchainHeight),
                .minDepth = 0.0f,
                .maxDepth = 1.0f,
            });
            cmd.SetScissor(rhi::ScissorRect{
                .x = 0,
                .y = 0,
                .width = ctx.swapchainWidth,
                .height = ctx.swapchainHeight,
            });

            if (extracted->drawItems.empty() || ctx.pipelineCache == nullptr) {
                return;
            }

            PipelineAttachmentFormats attachments{};
            attachments.colorFormats = {hdrFormat};
            attachments.depthFormat = depthFormat;
            attachments.sampleCount = sampleCount;

            rhi::PipelineHandle boundPipeline{};
            rhi::DescriptorSetLayoutHandle boundSet0Layout{};
            rhi::DescriptorSetHandle activeSet0{};
            rhi::DescriptorSetHandle boundSet2{};
            rhi::BufferHandle boundVB{};
            rhi::BufferHandle boundIB{};
            rhi::IndexType boundIndexType = rhi::IndexType::Uint32;
            uint32_t submittedDraws = 0u;

            for (const DrawItem& item : extracted->drawItems) {
                if (item.mesh == nullptr || item.materialInstance == nullptr) {
                    continue;
                }
                const auto& material = item.materialInstance->GetMaterial();
                if (material == nullptr) {
                    continue;
                }
                std::shared_ptr<ShaderProgram> program = material->GetShaderProgram(PassTag::MainForward);
                if (program == nullptr || !program->IsValid()) {
                    program = ctx.pipelineCache->GetErrorFallbackProgram();
                    if (program == nullptr || !program->IsValid()) {
                        continue;
                    }
                }

                const rhi::PipelineHandle pipeline =
                    ctx.pipelineCache->GetOrCreate(program, material->GetRenderState(), attachments);
                if (!pipeline.IsValid()) {
                    continue;
                }

                const rhi::PipelineLayoutHandle pipelineLayout = program->GetPipelineLayout();
                if (pipeline != boundPipeline) {
                    cmd.BindPipeline(pipeline);
                    boundPipeline = pipeline;
                    boundSet2 = {};
                }

                // Allocate & bind Set 0 (FrameUniforms + ObjectData[]) matching this program's Set 0 layout.
                const rhi::DescriptorSetLayoutHandle set0Layout = program->GetDescriptorSetLayout(0u);
                if (set0Layout.IsValid() && ctx.transientDescriptorPool != nullptr &&
                    frameUboAlloc.IsValid() && objectBufferAlloc.IsValid()) {
                    if (set0Layout != boundSet0Layout || !activeSet0.IsValid()) {
                        activeSet0 = ctx.transientDescriptorPool->AllocateDescriptorSet(set0Layout);
                        if (activeSet0.IsValid()) {
                            const rhi::DescriptorWrite writes[2] = {
                                rhi::DescriptorWrite{
                                    .binding = 0u,
                                    .arrayElement = 0u,
                                    .type = rhi::DescriptorType::UniformBuffer,
                                    .buffer = frameUboAlloc.buffer,
                                    .bufferOffset = frameUboAlloc.offset,
                                    .bufferRange = frameUboAlloc.size,
                                },
                                rhi::DescriptorWrite{
                                    .binding = 1u,
                                    .arrayElement = 0u,
                                    .type = rhi::DescriptorType::StorageBuffer,
                                    .buffer = objectBufferAlloc.buffer,
                                    .bufferOffset = objectBufferAlloc.offset,
                                    .bufferRange = objectBufferAlloc.size,
                                },
                            };
                            ctx.transientDescriptorPool->UpdateDescriptorSet(activeSet0, writes);
                            boundSet0Layout = set0Layout;
                        }
                    }
                    if (activeSet0.IsValid()) {
                        cmd.BindDescriptorSet(pipelineLayout, 0u, activeSet0);
                    }
                }

                // Bind Set 2 (MaterialInstance ParameterBlock) when the active program uses Set 2.
                if (program->GetDescriptorSetLayout(2u).IsValid()) {
                    const rhi::DescriptorSetHandle set2 =
                        item.materialInstance->GetDescriptorSet(ctx.frameSlot);
                    if (set2.IsValid() && set2 != boundSet2) {
                        cmd.BindDescriptorSet(pipelineLayout, 2u, set2);
                        boundSet2 = set2;
                    }
                }

                // Per-draw Push Constant (objectIndex).
                if (!program->GetReflection().pushConstantRanges.empty()) {
                    const DrawPushConstants pushData{
                        .objectIndex = item.objectIndex,
                        ._pad0 = 0u,
                        ._pad1 = 0u,
                        ._pad2 = 0u,
                    };
                    cmd.PushConstants(pipelineLayout, 0u, sizeof(DrawPushConstants), &pushData);
                }

                if (item.mesh->GetVertexBuffer() != boundVB) {
                    cmd.BindVertexBuffer(0u, item.mesh->GetVertexBuffer(), 0u);
                    boundVB = item.mesh->GetVertexBuffer();
                }
                if (item.mesh->GetIndexBuffer() != boundIB || item.mesh->GetIndexType() != boundIndexType) {
                    cmd.BindIndexBuffer(item.mesh->GetIndexBuffer(), item.mesh->GetIndexType(), 0u);
                    boundIB = item.mesh->GetIndexBuffer();
                    boundIndexType = item.mesh->GetIndexType();
                }

                const Submesh& sm = item.mesh->GetSubmeshes()[item.submeshIndex];
                cmd.DrawIndexed(sm.indexCount, 1u, sm.firstIndex, sm.vertexOffset, 0u);
                ++submittedDraws;
            }
            submittedDrawCount_.store(submittedDraws, std::memory_order_relaxed);
        });

    struct PostProcessPassData {
        RGTextureHandle sceneColorHDR{};
        RGTextureHandle swapchainImage{};
    };

    const float exposure = view.exposure;
    const uint32_t applySrgbEncode = IsHardwareSrgbFormat(ctx.swapchainFormat) ? 0u : 1u;

    (void)graph.AddPass<PostProcessPassData>(
        "PostProcessPass",
        rhi::QueueType::Graphics,
        [&](PassBuilder& builder, PostProcessPassData& data) {
            rhi::TextureDesc swapDesc{};
            swapDesc.width = ctx.swapchainWidth;
            swapDesc.height = ctx.swapchainHeight;
            swapDesc.format = ctx.swapchainFormat;
            swapDesc.sampleCount = 1u;
            swapDesc.usage = rhi::TextureUsageFlags::ColorAttachment;
            swapDesc.memoryUsage = rhi::MemoryUsage::GpuOnly;
            swapDesc.debugName = "SwapchainImage";

            data.swapchainImage = builder.ImportTexture(
                ctx.swapchainTexture,
                swapDesc,
                rhi::ResourceState::Undefined,
                rhi::ResourceState::Present);

            ForwardBlackboardData& bb = graph.GetBlackboard().Get<ForwardBlackboardData>();
            data.sceneColorHDR = builder.Read(bb.sceneColorHDR, rhi::ResourceState::ShaderRead);

            RGColorAttachmentDesc outAtt{};
            outAtt.loadOp = rhi::LoadOp::DontCare;
            outAtt.storeOp = rhi::StoreOp::Store;
            data.swapchainImage = builder.SetColorAttachment(data.swapchainImage, outAtt);
            builder.SetRenderArea(ctx.swapchainWidth, ctx.swapchainHeight);
            builder.SetSideEffect(true);

            bb.swapchainImage = data.swapchainImage;
        },
        [this, ctx, exposure, applySrgbEncode](
            const PostProcessPassData& data,
            const RenderGraphContext& rgCtx,
            rhi::RhiCommandList& cmd) {
            cmd.SetViewport(rhi::Viewport{
                .x = 0.0f,
                .y = 0.0f,
                .width = static_cast<float>(ctx.swapchainWidth),
                .height = static_cast<float>(ctx.swapchainHeight),
                .minDepth = 0.0f,
                .maxDepth = 1.0f,
            });
            cmd.SetScissor(rhi::ScissorRect{
                .x = 0,
                .y = 0,
                .width = ctx.swapchainWidth,
                .height = ctx.swapchainHeight,
            });

            if (config_.toneMapProgram == nullptr || !config_.toneMapProgram->IsValid() ||
                ctx.pipelineCache == nullptr || ctx.transientDescriptorPool == nullptr) {
                return;
            }

            PipelineAttachmentFormats postAttachments{};
            postAttachments.colorFormats = {ctx.swapchainFormat};
            postAttachments.depthFormat = rhi::Format::Unknown;
            postAttachments.sampleCount = 1u;

            const rhi::PipelineHandle pipeline = ctx.pipelineCache->GetOrCreate(
                config_.toneMapProgram,
                RenderState::FullscreenPostProcess(),
                postAttachments);
            if (!pipeline.IsValid()) {
                return;
            }

            const rhi::PipelineLayoutHandle layout = config_.toneMapProgram->GetPipelineLayout();
            cmd.BindPipeline(pipeline);

            const rhi::DescriptorSetLayoutHandle set1Layout =
                config_.toneMapProgram->GetDescriptorSetLayout(1u);
            if (set1Layout.IsValid()) {
                const rhi::DescriptorSetHandle set1 =
                    ctx.transientDescriptorPool->AllocateDescriptorSet(set1Layout);
                if (set1.IsValid()) {
                    const rhi::TextureHandle hdrTexture = rgCtx.GetTexture(data.sceneColorHDR);
                    const rhi::SamplerHandle linearSampler = (config_.samplerPool != nullptr)
                        ? config_.samplerPool->Get(SamplerPreset::LinearClamp)
                        : rhi::SamplerHandle{};
                    const rhi::DescriptorWrite writes[2] = {
                        rhi::DescriptorWrite{
                            .binding = 0u,
                            .arrayElement = 0u,
                            .type = rhi::DescriptorType::SampledImage,
                            .texture = hdrTexture,
                        },
                        rhi::DescriptorWrite{
                            .binding = 1u,
                            .arrayElement = 0u,
                            .type = rhi::DescriptorType::Sampler,
                            .sampler = linearSampler,
                        },
                    };
                    ctx.transientDescriptorPool->UpdateDescriptorSet(set1, writes);
                    cmd.BindDescriptorSet(layout, 1u, set1);
                }
            }

            const ToneMapPushConstants push{
                .exposure = exposure,
                .applySrgbEncode = applySrgbEncode,
                ._pad0 = 0u,
                ._pad1 = 0u,
            };
            cmd.PushConstants(layout, 0u, sizeof(ToneMapPushConstants), &push);
            cmd.Draw(3u, 1u, 0u, 0u);
        });
}

} // namespace renderer
