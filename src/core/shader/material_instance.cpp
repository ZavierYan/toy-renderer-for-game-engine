#include <renderer/shader/material_instance.hpp>

#include <cstring>
#include <string>

namespace renderer {

namespace {

rhi::SamplerDesc BuildPresetSamplerDesc(SamplerPreset preset) noexcept {
    rhi::SamplerDesc desc{};
    switch (preset) {
    case SamplerPreset::LinearClamp:
        desc.minFilter = rhi::FilterMode::Linear;
        desc.magFilter = rhi::FilterMode::Linear;
        desc.mipmapMode = rhi::MipmapMode::Linear;
        desc.addressModeU = rhi::AddressMode::ClampToEdge;
        desc.addressModeV = rhi::AddressMode::ClampToEdge;
        desc.addressModeW = rhi::AddressMode::ClampToEdge;
        desc.debugName = "Preset_LinearClamp";
        break;
    case SamplerPreset::LinearRepeat:
        desc.minFilter = rhi::FilterMode::Linear;
        desc.magFilter = rhi::FilterMode::Linear;
        desc.mipmapMode = rhi::MipmapMode::Linear;
        desc.addressModeU = rhi::AddressMode::Repeat;
        desc.addressModeV = rhi::AddressMode::Repeat;
        desc.addressModeW = rhi::AddressMode::Repeat;
        desc.debugName = "Preset_LinearRepeat";
        break;
    case SamplerPreset::NearestClamp:
        desc.minFilter = rhi::FilterMode::Nearest;
        desc.magFilter = rhi::FilterMode::Nearest;
        desc.mipmapMode = rhi::MipmapMode::Nearest;
        desc.addressModeU = rhi::AddressMode::ClampToEdge;
        desc.addressModeV = rhi::AddressMode::ClampToEdge;
        desc.addressModeW = rhi::AddressMode::ClampToEdge;
        desc.debugName = "Preset_NearestClamp";
        break;
    case SamplerPreset::NearestRepeat:
        desc.minFilter = rhi::FilterMode::Nearest;
        desc.magFilter = rhi::FilterMode::Nearest;
        desc.mipmapMode = rhi::MipmapMode::Nearest;
        desc.addressModeU = rhi::AddressMode::Repeat;
        desc.addressModeV = rhi::AddressMode::Repeat;
        desc.addressModeW = rhi::AddressMode::Repeat;
        desc.debugName = "Preset_NearestRepeat";
        break;
    case SamplerPreset::AnisoRepeat:
        desc.minFilter = rhi::FilterMode::Linear;
        desc.magFilter = rhi::FilterMode::Linear;
        desc.mipmapMode = rhi::MipmapMode::Linear;
        desc.addressModeU = rhi::AddressMode::Repeat;
        desc.addressModeV = rhi::AddressMode::Repeat;
        desc.addressModeW = rhi::AddressMode::Repeat;
        desc.anisotropyEnable = true;
        desc.maxAnisotropy = 8.0f;
        desc.debugName = "Preset_AnisoRepeat";
        break;
    case SamplerPreset::Count:
        break;
    }
    return desc;
}

} // namespace

ImmutableSamplerPool::ImmutableSamplerPool(rhi::RhiDevice& device) : device_(device) {
    for (size_t i = 0; i < samplers_.size(); ++i) {
        samplers_[i] = device_.CreateSampler(BuildPresetSamplerDesc(static_cast<SamplerPreset>(i)));
    }
}

ImmutableSamplerPool::~ImmutableSamplerPool() {
    for (auto& s : samplers_) {
        if (s.IsValid()) {
            device_.DestroySampler(s);
            s = {};
        }
    }
}

rhi::SamplerHandle ImmutableSamplerPool::Get(SamplerPreset preset) const noexcept {
    const auto idx = static_cast<size_t>(preset);
    if (idx >= samplers_.size()) {
        return {};
    }
    return samplers_[idx];
}

MaterialInstance::MaterialInstance(
    rhi::RhiDevice& device,
    std::shared_ptr<Material> material,
    uint32_t framesInFlight,
    rhi::DiagnosticSink* diagnostics,
    ImmutableSamplerPool* samplerPool,
    PassTag primaryPass)
    : device_(device),
      material_(std::move(material)),
      primaryPass_(primaryPass),
      framesInFlight_(framesInFlight > 0u ? framesInFlight : 1u),
      diagnostics_(diagnostics),
      samplerPool_(samplerPool) {
    if (samplerPool_ == nullptr) {
        ownedSamplerPool_ = std::make_unique<ImmutableSamplerPool>(device_);
        samplerPool_ = ownedSamplerPool_.get();
    }

    frameSlots_.resize(framesInFlight_);

    if (material_ == nullptr) {
        return;
    }
    primaryProgram_ = material_->GetShaderProgram(primaryPass_);
    InitializeResourcesForProgram();
}

void MaterialInstance::InitializeResourcesForProgram() {
    shadowBuffer_.clear();
    frameSlots_.assign(framesInFlight_, FrameSlotState{});

    if (primaryProgram_ == nullptr || !primaryProgram_->IsValid()) {
        return;
    }

    const ShaderReflection& refl = primaryProgram_->GetReflection();
    const std::string matName = (material_ != nullptr) ? std::string(material_->GetName()) : std::string("Material");

    // 1. Allocate CPU shadow buffer + per-frame-slot GPU UniformBuffers
    if (refl.hasMaterialUniformBuffer && refl.materialUniformBufferSize > 0u) {
        shadowBuffer_.assign(refl.materialUniformBufferSize, 0u);
        for (uint32_t slot = 0u; slot < framesInFlight_; ++slot) {
            const std::string bufName = matName + "_MatUBO_Slot" + std::to_string(slot);
            rhi::BufferDesc bufDesc{};
            bufDesc.size = refl.materialUniformBufferSize;
            bufDesc.usage = rhi::BufferUsageFlags::Uniform;
            bufDesc.memoryUsage = rhi::MemoryUsage::CpuToGpu;
            bufDesc.debugName = bufName;
            frameSlots_[slot].uniformBuffer = device_.CreateBuffer(bufDesc);
            frameSlots_[slot].uniformDirty = true;
        }
    }

    // 2. Allocate per-frame-slot Set 2 DescriptorSets if Set 2 exists
    const uint32_t matSetIdx = refl.materialUniformSet;
    const rhi::DescriptorSetLayoutHandle matSetLayout = primaryProgram_->GetDescriptorSetLayout(matSetIdx);
    const ReflectedDescriptorSet* matSetRefl = refl.FindSet(matSetIdx);
    if (matSetLayout.IsValid() && matSetRefl != nullptr) {
        rhi::DescriptorPoolDesc poolDesc{};
        poolDesc.maxSets = framesInFlight_;
        poolDesc.allowUpdateAfterBind = matSetRefl->hasUpdateAfterBind;
        poolDesc.debugName = matName;

        for (const auto& b : matSetRefl->bindings) {
            const uint32_t needed = (b.count > 0u ? b.count : 1u) * framesInFlight_;
            bool merged = false;
            for (auto& ps : poolDesc.poolSizes) {
                if (ps.type == b.descriptorType) {
                    ps.count += needed;
                    merged = true;
                    break;
                }
            }
            if (!merged) {
                poolDesc.poolSizes.push_back(rhi::DescriptorPoolSize{b.descriptorType, needed});
            }
        }

        descriptorPool_ = device_.CreateDescriptorPool(poolDesc);
        if (descriptorPool_ != nullptr) {
            for (uint32_t slot = 0u; slot < framesInFlight_; ++slot) {
                frameSlots_[slot].descriptorSet = descriptorPool_->AllocateDescriptorSet(matSetLayout);
                frameSlots_[slot].descriptorDirty = true;
            }
        }
    }
}

void MaterialInstance::RetireActiveResources() {
    for (auto& slot : frameSlots_) {
        if (slot.uniformBuffer.IsValid()) {
            if (retireBufferCallback_) {
                retireBufferCallback_(slot.uniformBuffer);
            } else {
                device_.DestroyBuffer(slot.uniformBuffer);
            }
            slot.uniformBuffer = {};
        }
        slot.descriptorSet = {};
        slot.uniformDirty = false;
        slot.descriptorDirty = false;
    }
    if (descriptorPool_ != nullptr) {
        if (retireDescriptorPoolCallback_) {
            retireDescriptorPoolCallback_(std::move(descriptorPool_));
        } else {
            descriptorPool_.reset();
        }
    }
}

MaterialInstance::~MaterialInstance() {
    RetireActiveResources();
    ownedSamplerPool_.reset();
}

void MaterialInstance::SetBufferRetireCallback(std::function<void(rhi::BufferHandle)> callback) {
    retireBufferCallback_ = std::move(callback);
}

void MaterialInstance::SetDescriptorPoolRetireCallback(
    std::function<void(std::unique_ptr<rhi::RhiDescriptorPool>)> callback) {
    retireDescriptorPoolCallback_ = std::move(callback);
}

MaterialRebuildStats MaterialInstance::RebuildForProgram(std::shared_ptr<ShaderProgram> newProgram) {
    MaterialRebuildStats stats{};
    if (newProgram == nullptr || !newProgram->IsValid()) {
        EmitDiagnostic(
            rhi::DiagnosticSeverity::Error,
            "Cannot rebuild MaterialInstance for null or invalid ShaderProgram");
        return stats;
    }

    const std::shared_ptr<ShaderProgram> oldProgram = primaryProgram_;
    const std::vector<uint8_t> oldShadowBuffer = shadowBuffer_;
    const std::unordered_map<uint32_t, rhi::TextureHandle> oldTextures = boundTextures_;
    const std::unordered_map<uint32_t, rhi::SamplerHandle> oldSamplers = boundSamplers_;

    RetireActiveResources();
    boundTextures_.clear();
    boundSamplers_.clear();

    primaryProgram_ = std::move(newProgram);
    InitializeResourcesForProgram();

    if (oldProgram != nullptr && oldProgram->IsValid()) {
        const ShaderReflection& oldRefl = oldProgram->GetReflection();
        const ShaderReflection& newRefl = primaryProgram_->GetReflection();

        for (const auto& oldParam : oldRefl.materialParams) {
            const ReflectedMaterialParam* newParam = newRefl.FindMaterialParam(oldParam.name);
            if (newParam == nullptr) {
                continue;
            }
            if (newParam->type != oldParam.type) {
                ++stats.droppedIncompatibleParams;
                EmitDiagnostic(
                    rhi::DiagnosticSeverity::Warn,
                    "Dropped incompatible material parameter '" + oldParam.name + "' on hot-reload (" +
                        std::string(ToString(oldParam.type)) + " -> " +
                        std::string(ToString(newParam->type)) + ")");
                continue;
            }

            if (oldParam.IsUniformData()) {
                if (oldParam.byteSize == newParam->byteSize &&
                    oldParam.byteOffset + oldParam.byteSize <= oldShadowBuffer.size() &&
                    newParam->byteOffset + newParam->byteSize <= shadowBuffer_.size()) {
                    std::memcpy(
                        shadowBuffer_.data() + newParam->byteOffset,
                        oldShadowBuffer.data() + oldParam.byteOffset,
                        oldParam.byteSize);
                    ++stats.preservedUniformParams;
                }
            } else if (oldParam.type == ShaderValueType::Texture2D) {
                if (const auto texIt = oldTextures.find(oldParam.binding);
                    texIt != oldTextures.end() && texIt->second.IsValid()) {
                    boundTextures_[newParam->binding] = texIt->second;
                    if (const auto sampIt = oldSamplers.find(oldParam.binding);
                        sampIt != oldSamplers.end() && sampIt->second.IsValid()) {
                        boundSamplers_[newParam->binding] = sampIt->second;
                    }
                    ++stats.preservedResourceParams;
                }
            } else if (oldParam.type == ShaderValueType::Sampler) {
                if (const auto sampIt = oldSamplers.find(oldParam.binding);
                    sampIt != oldSamplers.end() && sampIt->second.IsValid()) {
                    boundSamplers_[newParam->binding] = sampIt->second;
                    ++stats.preservedResourceParams;
                }
            }
        }
    }

    for (auto& slot : frameSlots_) {
        slot.uniformDirty = !shadowBuffer_.empty() && slot.uniformBuffer.IsValid();
        slot.descriptorDirty = (descriptorPool_ != nullptr && slot.descriptorSet.IsValid());
    }

    return stats;
}

void MaterialInstance::EmitDiagnostic(rhi::DiagnosticSeverity severity, std::string_view message) const {
    if (diagnostics_ != nullptr) {
        diagnostics_->Emit(rhi::DiagnosticSubsystem::Shader, severity, message);
    }
}

const ShaderReflection* MaterialInstance::GetPrimaryReflection() const noexcept {
    if (primaryProgram_ == nullptr || !primaryProgram_->IsValid()) {
        return nullptr;
    }
    return &primaryProgram_->GetReflection();
}

bool MaterialInstance::SetUniformRaw(
    std::string_view name,
    ShaderValueType expectedType,
    const void* data,
    size_t dataSize) {
    const ShaderReflection* refl = GetPrimaryReflection();
    if (refl == nullptr) {
        EmitDiagnostic(
            rhi::DiagnosticSeverity::Error,
            "MaterialInstance has no valid ShaderProgram while setting parameter '" + std::string(name) + "'");
        return false;
    }

    const ReflectedMaterialParam* param = refl->FindMaterialParam(name);
    if (param == nullptr) {
        EmitDiagnostic(
            rhi::DiagnosticSeverity::Error,
            "Unknown material parameter '" + std::string(name) + "' on material '" +
                std::string(material_->GetName()) + "'");
        return false;
    }

    if (param->type != expectedType) {
        EmitDiagnostic(
            rhi::DiagnosticSeverity::Error,
            "Type mismatch for material parameter '" + std::string(name) + "' on material '" +
                std::string(material_->GetName()) + "': expected " + std::string(ToString(param->type)) +
                ", got " + std::string(ToString(expectedType)));
        return false;
    }

    if (param->byteOffset + dataSize > shadowBuffer_.size()) {
        EmitDiagnostic(
            rhi::DiagnosticSeverity::Error,
            "Parameter '" + std::string(name) + "' write exceeds shadow buffer bounds");
        return false;
    }

    std::memcpy(shadowBuffer_.data() + param->byteOffset, data, dataSize);
    for (auto& slot : frameSlots_) {
        slot.uniformDirty = true;
    }
    return true;
}

bool MaterialInstance::SetBool(std::string_view name, bool value) {
    const uint32_t gpuBool = value ? 1u : 0u;
    return SetUniformRaw(name, ShaderValueType::Bool, &gpuBool, sizeof(gpuBool));
}

bool MaterialInstance::SetInt(std::string_view name, int32_t value) {
    return SetUniformRaw(name, ShaderValueType::Int, &value, sizeof(value));
}

bool MaterialInstance::SetUint(std::string_view name, uint32_t value) {
    return SetUniformRaw(name, ShaderValueType::Uint, &value, sizeof(value));
}

bool MaterialInstance::SetFloat(std::string_view name, float value) {
    return SetUniformRaw(name, ShaderValueType::Float, &value, sizeof(value));
}

bool MaterialInstance::SetVec2(std::string_view name, const glm::vec2& value) {
    return SetUniformRaw(name, ShaderValueType::Vec2, &value, sizeof(value));
}

bool MaterialInstance::SetVec3(std::string_view name, const glm::vec3& value) {
    return SetUniformRaw(name, ShaderValueType::Vec3, &value, sizeof(value));
}

bool MaterialInstance::SetVec4(std::string_view name, const glm::vec4& value) {
    return SetUniformRaw(name, ShaderValueType::Vec4, &value, sizeof(value));
}

bool MaterialInstance::SetMat3(std::string_view name, const glm::mat3& value) {
    const ShaderReflection* refl = GetPrimaryReflection();
    if (refl != nullptr) {
        if (const ReflectedMaterialParam* param = refl->FindMaterialParam(name);
            param != nullptr && param->type == ShaderValueType::Mat3 && param->byteSize >= 44u) {
            // std140/HLSL-cbuffer matrix layout: 3 columns padded to 16-byte vec4 stride (44 or 48 bytes).
            const glm::vec4 packed[3] = {
                glm::vec4(value[0], 0.0f),
                glm::vec4(value[1], 0.0f),
                glm::vec4(value[2], 0.0f),
            };
            const size_t writeBytes = std::min<size_t>(sizeof(packed), param->byteSize);
            return SetUniformRaw(name, ShaderValueType::Mat3, packed, writeBytes);
        }
    }
    return SetUniformRaw(name, ShaderValueType::Mat3, &value, sizeof(value));
}

bool MaterialInstance::SetMat4(std::string_view name, const glm::mat4& value) {
    return SetUniformRaw(name, ShaderValueType::Mat4, &value, sizeof(value));
}

bool MaterialInstance::SetTexture(
    std::string_view name,
    rhi::TextureHandle texture,
    SamplerPreset samplerPreset) {
    const rhi::SamplerHandle sampler = samplerPool_ != nullptr ? samplerPool_->Get(samplerPreset) : rhi::SamplerHandle{};
    return SetTexture(name, texture, sampler);
}

bool MaterialInstance::SetTexture(
    std::string_view name,
    rhi::TextureHandle texture,
    rhi::SamplerHandle customSampler) {
    const ShaderReflection* refl = GetPrimaryReflection();
    if (refl == nullptr) {
        EmitDiagnostic(
            rhi::DiagnosticSeverity::Error,
            "MaterialInstance has no valid ShaderProgram while setting texture '" + std::string(name) + "'");
        return false;
    }

    const ReflectedMaterialParam* param = refl->FindMaterialParam(name);
    if (param == nullptr) {
        EmitDiagnostic(
            rhi::DiagnosticSeverity::Error,
            "Unknown material texture parameter '" + std::string(name) + "' on material '" +
                std::string(material_->GetName()) + "'");
        return false;
    }

    if (param->type != ShaderValueType::Texture2D) {
        EmitDiagnostic(
            rhi::DiagnosticSeverity::Error,
            "Type mismatch for material parameter '" + std::string(name) + "' on material '" +
                std::string(material_->GetName()) + "': expected " + std::string(ToString(param->type)) +
                ", got Texture2D");
        return false;
    }

    boundTextures_[param->binding] = texture;
    if (customSampler.IsValid()) {
        // Also remember sampler in case the binding is CombinedImageSampler
        boundSamplers_[param->binding] = customSampler;
    }
    for (auto& slot : frameSlots_) {
        slot.descriptorDirty = true;
    }
    return true;
}

bool MaterialInstance::SetSampler(std::string_view name, SamplerPreset preset) {
    const rhi::SamplerHandle sampler = samplerPool_ != nullptr ? samplerPool_->Get(preset) : rhi::SamplerHandle{};
    return SetSampler(name, sampler);
}

bool MaterialInstance::SetSampler(std::string_view name, rhi::SamplerHandle sampler) {
    const ShaderReflection* refl = GetPrimaryReflection();
    if (refl == nullptr) {
        EmitDiagnostic(
            rhi::DiagnosticSeverity::Error,
            "MaterialInstance has no valid ShaderProgram while setting sampler '" + std::string(name) + "'");
        return false;
    }

    const ReflectedMaterialParam* param = refl->FindMaterialParam(name);
    if (param == nullptr) {
        EmitDiagnostic(
            rhi::DiagnosticSeverity::Error,
            "Unknown material sampler parameter '" + std::string(name) + "' on material '" +
                std::string(material_->GetName()) + "'");
        return false;
    }

    if (param->type != ShaderValueType::Sampler) {
        EmitDiagnostic(
            rhi::DiagnosticSeverity::Error,
            "Type mismatch for material parameter '" + std::string(name) + "' on material '" +
                std::string(material_->GetName()) + "': expected " + std::string(ToString(param->type)) +
                ", got Sampler");
        return false;
    }

    boundSamplers_[param->binding] = sampler;
    for (auto& slot : frameSlots_) {
        slot.descriptorDirty = true;
    }
    return true;
}

void MaterialInstance::SyncFrameSlot(uint32_t frameSlot) {
    if (frameSlots_.empty()) {
        return;
    }
    const uint32_t slotIdx = frameSlot % framesInFlight_;
    FrameSlotState& slot = frameSlots_[slotIdx];

    if (slot.uniformDirty && slot.uniformBuffer.IsValid() && !shadowBuffer_.empty()) {
        if (void* mapped = device_.MapBuffer(slot.uniformBuffer); mapped != nullptr) {
            std::memcpy(mapped, shadowBuffer_.data(), shadowBuffer_.size());
            device_.UnmapBuffer(slot.uniformBuffer);
            slot.uniformDirty = false;
        }
    }

    if (slot.descriptorDirty && descriptorPool_ != nullptr && slot.descriptorSet.IsValid()) {
        const ShaderReflection* refl = GetPrimaryReflection();
        if (refl != nullptr) {
            const ReflectedDescriptorSet* matSet = refl->FindSet(refl->materialUniformSet);
            if (matSet != nullptr) {
                std::vector<rhi::DescriptorWrite> writes;
                writes.reserve(matSet->bindings.size());
                for (const auto& b : matSet->bindings) {
                    if (b.descriptorType == rhi::DescriptorType::UniformBuffer &&
                        b.binding == refl->materialUniformBinding &&
                        slot.uniformBuffer.IsValid()) {
                        writes.push_back(rhi::DescriptorWrite{
                            .binding = b.binding,
                            .arrayElement = 0u,
                            .type = rhi::DescriptorType::UniformBuffer,
                            .buffer = slot.uniformBuffer,
                            .bufferOffset = 0u,
                            .bufferRange = shadowBuffer_.size(),
                        });
                    } else if (b.descriptorType == rhi::DescriptorType::SampledImage ||
                               b.descriptorType == rhi::DescriptorType::CombinedImageSampler) {
                        const auto texIt = boundTextures_.find(b.binding);
                        if (texIt != boundTextures_.end() && texIt->second.IsValid()) {
                            rhi::SamplerHandle samp{};
                            if (const auto sIt = boundSamplers_.find(b.binding); sIt != boundSamplers_.end()) {
                                samp = sIt->second;
                            }
                            writes.push_back(rhi::DescriptorWrite{
                                .binding = b.binding,
                                .arrayElement = 0u,
                                .type = b.descriptorType,
                                .texture = texIt->second,
                                .sampler = samp,
                            });
                        }
                    } else if (b.descriptorType == rhi::DescriptorType::Sampler) {
                        rhi::SamplerHandle samp{};
                        if (const auto sIt = boundSamplers_.find(b.binding); sIt != boundSamplers_.end()) {
                            samp = sIt->second;
                        } else if (samplerPool_ != nullptr) {
                            samp = samplerPool_->Get(SamplerPreset::LinearRepeat);
                        }
                        if (samp.IsValid()) {
                            writes.push_back(rhi::DescriptorWrite{
                                .binding = b.binding,
                                .arrayElement = 0u,
                                .type = rhi::DescriptorType::Sampler,
                                .sampler = samp,
                            });
                        }
                    }
                }
                if (!writes.empty()) {
                    descriptorPool_->UpdateDescriptorSet(slot.descriptorSet, writes);
                }
            }
        }
        slot.descriptorDirty = false;
    }
}

bool MaterialInstance::IsSlotDirty(uint32_t frameSlot) const noexcept {
    if (frameSlots_.empty()) {
        return false;
    }
    const FrameSlotState& slot = frameSlots_[frameSlot % framesInFlight_];
    return slot.uniformDirty || slot.descriptorDirty;
}

rhi::DescriptorSetHandle MaterialInstance::GetDescriptorSet(uint32_t frameSlot) const noexcept {
    if (frameSlots_.empty()) {
        return {};
    }
    return frameSlots_[frameSlot % framesInFlight_].descriptorSet;
}

rhi::BufferHandle MaterialInstance::GetUniformBuffer(uint32_t frameSlot) const noexcept {
    if (frameSlots_.empty()) {
        return {};
    }
    return frameSlots_[frameSlot % framesInFlight_].uniformBuffer;
}

} // namespace renderer
