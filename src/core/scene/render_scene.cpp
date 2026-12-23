#include <renderer/scene/render_scene.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace renderer {

namespace {

glm::mat4 ComputeNormalMatrix(const glm::mat4& worldMatrix) noexcept {
    const glm::mat3 upper3(worldMatrix);
    const float det = glm::determinant(upper3);
    if (std::abs(det) < 1e-8f) {
        return glm::mat4(1.0f);
    }
    const glm::mat3 invTranspose = glm::transpose(glm::inverse(upper3));
    return glm::mat4(invTranspose);
}

uint64_t BuildDrawSortKey(
    RenderBucket bucket,
    const MaterialInstance* materialInstance,
    PassTag pass) noexcept {
    uint64_t programId = 0u;
    if (materialInstance != nullptr && materialInstance->GetMaterial() != nullptr) {
        const auto prog = materialInstance->GetMaterial()->GetShaderProgram(pass);
        if (prog != nullptr) {
            programId = prog->GetId();
        }
    }
    const uint64_t bucketBits = (static_cast<uint64_t>(bucket) & 0x3ull) << 62u;
    const uint64_t programBits = (programId & 0x3FFFFFFFull) << 32u;
    const uint64_t matBits =
        static_cast<uint64_t>(reinterpret_cast<uintptr_t>(materialInstance) >> 4u) & 0xFFFFFFFFull;
    return bucketBits | programBits | matBits;
}

} // namespace

RenderObjectHandle RenderScene::AddObject(const RenderObjectDesc& desc) {
    threadAffinity_.AssertOwnerThread("RenderScene::AddObject");
    RenderObjectEntry entry{};
    entry.name = desc.name;
    entry.mesh = desc.mesh;
    entry.worldMatrix = desc.worldMatrix;
    entry.materialSlots = desc.materialSlots;
    entry.overrideMaterial = desc.overrideMaterial;
    entry.visible = desc.visible;
    return objects_.Allocate(std::move(entry));
}

bool RenderScene::RemoveObject(RenderObjectHandle handle) {
    threadAffinity_.AssertOwnerThread("RenderScene::RemoveObject");
    return objects_.Release(handle);
}

bool RenderScene::IsAlive(RenderObjectHandle handle) const noexcept {
    return objects_.IsAlive(handle);
}

bool RenderScene::SetWorldMatrix(RenderObjectHandle handle, const glm::mat4& worldMatrix) {
    threadAffinity_.AssertOwnerThread("RenderScene::SetWorldMatrix");
    RenderObjectEntry* entry = objects_.Get(handle);
    if (entry == nullptr) {
        return false;
    }
    entry->worldMatrix = worldMatrix;
    return true;
}

bool RenderScene::SetMaterialSlot(
    RenderObjectHandle handle,
    uint32_t slotIndex,
    MaterialInstance* materialInstance) {
    threadAffinity_.AssertOwnerThread("RenderScene::SetMaterialSlot");
    RenderObjectEntry* entry = objects_.Get(handle);
    if (entry == nullptr) {
        return false;
    }
    if (slotIndex >= entry->materialSlots.size()) {
        entry->materialSlots.resize(static_cast<size_t>(slotIndex) + 1u, nullptr);
    }
    entry->materialSlots[slotIndex] = materialInstance;
    return true;
}

bool RenderScene::SetOverrideMaterial(RenderObjectHandle handle, MaterialInstance* overrideMaterial) {
    threadAffinity_.AssertOwnerThread("RenderScene::SetOverrideMaterial");
    RenderObjectEntry* entry = objects_.Get(handle);
    if (entry == nullptr) {
        return false;
    }
    entry->overrideMaterial = overrideMaterial;
    return true;
}

bool RenderScene::SetVisible(RenderObjectHandle handle, bool visible) {
    threadAffinity_.AssertOwnerThread("RenderScene::SetVisible");
    RenderObjectEntry* entry = objects_.Get(handle);
    if (entry == nullptr) {
        return false;
    }
    entry->visible = visible;
    return true;
}

void RenderScene::SetGlobalOverrideMaterial(MaterialInstance* overrideMaterial) noexcept {
    threadAffinity_.AssertOwnerThread("RenderScene::SetGlobalOverrideMaterial");
    globalOverrideMaterial_ = overrideMaterial;
}

void RenderScene::SetEnvironment(const SceneEnvironment& env) noexcept {
    threadAffinity_.AssertOwnerThread("RenderScene::SetEnvironment");
    environment_ = env;
}

SceneEnvironment& RenderScene::GetEnvironment() noexcept {
    threadAffinity_.AssertOwnerThread("RenderScene::GetEnvironment");
    return environment_;
}

asset::Aabb RenderScene::ComputeWorldBounds() const noexcept {
    asset::Aabb bounds{};
    objects_.ForEachLive([&](RenderObjectHandle /*handle*/, const RenderObjectEntry& entry) {
        if (!entry.visible || entry.mesh == nullptr || !entry.mesh->GetLocalBounds().IsValid()) {
            return;
        }
        bounds.Expand(entry.mesh->GetLocalBounds().Transform(entry.worldMatrix));
    });
    return bounds;
}

FrameUniforms RenderScene::BuildFrameUniforms(const RenderView& view) const noexcept {
    FrameUniforms ubo{};
    ubo.viewProj = view.viewProjectionMatrix;
    ubo.invViewProj = view.invViewProjectionMatrix;
    ubo.cameraPosExposure = glm::vec4(view.cameraPosition, view.exposure);

    const float dirLen = glm::length(environment_.mainLight.direction);
    const glm::vec3 toLight = (dirLen > 1e-5f)
        ? (-environment_.mainLight.direction / dirLen)
        : glm::vec3(0.0f, 1.0f, 0.0f);
    ubo.lightDirIntensity = glm::vec4(toLight, environment_.mainLight.intensity);
    ubo.lightColorAmbient = glm::vec4(environment_.mainLight.color, environment_.ambientIntensity);
    ubo.ambientColorPad = glm::vec4(environment_.ambientColor, 0.0f);
    return ubo;
}

ExtractedDrawList RenderScene::ExtractDrawItems(const RenderView& /*view*/, PassTag pass) const {
    ExtractedDrawList result{};
    result.objectData.reserve(objects_.LiveCount());
    result.drawItems.reserve(objects_.LiveCount());

    objects_.ForEachLive([&](RenderObjectHandle handle, const RenderObjectEntry& entry) {
        if (!entry.visible || entry.mesh == nullptr || !entry.mesh->IsValid()) {
            return;
        }

        const auto& submeshes = entry.mesh->GetSubmeshes();
        bool addedObjectData = false;
        uint32_t objectIndex = 0u;

        for (uint32_t smIdx = 0u; smIdx < static_cast<uint32_t>(submeshes.size()); ++smIdx) {
            const Submesh& sm = submeshes[smIdx];
            if (sm.indexCount == 0u) {
                continue;
            }

            MaterialInstance* effectiveMaterial = globalOverrideMaterial_;
            if (effectiveMaterial == nullptr) {
                effectiveMaterial = entry.overrideMaterial;
            }
            if (effectiveMaterial == nullptr) {
                if (sm.materialSlot < entry.materialSlots.size()) {
                    effectiveMaterial = entry.materialSlots[sm.materialSlot];
                } else if (!entry.materialSlots.empty()) {
                    effectiveMaterial = entry.materialSlots[0];
                }
            }
            if (effectiveMaterial == nullptr) {
                continue;
            }

            if (!addedObjectData) {
                objectIndex = static_cast<uint32_t>(result.objectData.size());
                result.objectData.push_back(ObjectData{
                    .worldMatrix = entry.worldMatrix,
                    .normalMatrix = ComputeNormalMatrix(entry.worldMatrix),
                });
                addedObjectData = true;
            }

            const RenderBucket bucket = (effectiveMaterial->GetMaterial() != nullptr)
                ? effectiveMaterial->GetMaterial()->GetRenderBucket()
                : RenderBucket::Opaque;

            result.drawItems.push_back(DrawItem{
                .objectHandle = handle,
                .objectIndex = objectIndex,
                .mesh = entry.mesh,
                .submeshIndex = smIdx,
                .materialInstance = effectiveMaterial,
                .bucket = bucket,
                .sortKey = BuildDrawSortKey(bucket, effectiveMaterial, pass),
            });
        }
    });

    std::sort(
        result.drawItems.begin(),
        result.drawItems.end(),
        [](const DrawItem& a, const DrawItem& b) {
            if (a.sortKey != b.sortKey) {
                return a.sortKey < b.sortKey;
            }
            if (a.objectIndex != b.objectIndex) {
                return a.objectIndex < b.objectIndex;
            }
            return a.submeshIndex < b.submeshIndex;
        });

    return result;
}

void RenderScene::Clear() {
    threadAffinity_.AssertOwnerThread("RenderScene::Clear");
    std::vector<RenderObjectHandle> handles;
    handles.reserve(objects_.LiveCount());
    objects_.ForEachLive([&](RenderObjectHandle h, const RenderObjectEntry&) {
        handles.push_back(h);
    });
    for (const RenderObjectHandle h : handles) {
        objects_.Release(h);
    }
    globalOverrideMaterial_ = nullptr;
}

} // namespace renderer
