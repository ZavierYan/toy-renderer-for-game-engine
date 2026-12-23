#pragma once

#include <renderer/rhi/types.hpp>

#include <glm/glm.hpp>

#include <algorithm>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

namespace renderer::asset {

struct Aabb {
    glm::vec3 min{std::numeric_limits<float>::max()};
    glm::vec3 max{std::numeric_limits<float>::lowest()};

    [[nodiscard]] bool IsValid() const noexcept {
        return min.x <= max.x && min.y <= max.y && min.z <= max.z;
    }

    void Expand(const glm::vec3& point) noexcept {
        min = glm::min(min, point);
        max = glm::max(max, point);
    }

    void Expand(const Aabb& other) noexcept {
        if (!other.IsValid()) {
            return;
        }
        min = glm::min(min, other.min);
        max = glm::max(max, other.max);
    }

    [[nodiscard]] Aabb Transform(const glm::mat4& matrix) const noexcept {
        if (!IsValid()) {
            return {};
        }
        Aabb result{};
        for (int ix = 0; ix < 2; ++ix) {
            for (int iy = 0; iy < 2; ++iy) {
                for (int iz = 0; iz < 2; ++iz) {
                    const glm::vec3 corner{
                        ix == 0 ? min.x : max.x,
                        iy == 0 ? min.y : max.y,
                        iz == 0 ? min.z : max.z,
                    };
                    const glm::vec4 transformed = matrix * glm::vec4(corner, 1.0f);
                    result.Expand(glm::vec3(transformed));
                }
            }
        }
        return result;
    }

    [[nodiscard]] glm::vec3 Center() const noexcept {
        return IsValid() ? (min + max) * 0.5f : glm::vec3(0.0f);
    }

    [[nodiscard]] glm::vec3 Extents() const noexcept {
        return IsValid() ? (max - min) * 0.5f : glm::vec3(0.0f);
    }

    [[nodiscard]] float Radius() const noexcept {
        return IsValid() ? glm::length(Extents()) : 0.0f;
    }
};

struct Vertex {
    glm::vec3 position{0.0f, 0.0f, 0.0f};
    glm::vec3 normal{0.0f, 1.0f, 0.0f};
    glm::vec4 tangent{1.0f, 0.0f, 0.0f, 1.0f};
    glm::vec2 texCoord0{0.0f, 0.0f};
};

static_assert(sizeof(Vertex) == 48u, "Vertex must remain tightly packed (Position+Normal+Tangent+TexCoord0)");

struct SubmeshDesc {
    uint32_t firstIndex = 0;
    uint32_t indexCount = 0;
    int32_t vertexOffset = 0;
    uint32_t materialSlot = 0;
    rhi::PrimitiveTopology topology = rhi::PrimitiveTopology::TriangleList;
    Aabb localBounds{};
};

struct MeshDesc {
    std::string name;
    std::vector<Vertex> vertices;
    rhi::IndexType indexType = rhi::IndexType::Uint32;
    std::vector<uint16_t> indices16;
    std::vector<uint32_t> indices32;
    std::vector<SubmeshDesc> submeshes;
    Aabb localBounds{};

    [[nodiscard]] size_t GetIndexCount() const noexcept {
        return indexType == rhi::IndexType::Uint16 ? indices16.size() : indices32.size();
    }
};

struct TextureDesc {
    std::string name;
    uint32_t width = 1;
    uint32_t height = 1;
    rhi::Format format = rhi::Format::R8G8B8A8_UNORM;
    std::vector<uint8_t> pixels;
};

struct MaterialDesc {
    std::string name;
    glm::vec4 baseColorFactor{1.0f, 1.0f, 1.0f, 1.0f};
    float metallicFactor = 1.0f;
    float roughnessFactor = 1.0f;
    uint32_t baseColorTextureIndex = 0;
    uint32_t normalTextureIndex = 1;
    uint32_t metallicRoughnessTextureIndex = 2;
    bool doubleSided = false;
};

struct ModelNodeInstance {
    std::string name;
    uint32_t meshIndex = 0;
    glm::mat4 worldMatrix{1.0f};
    Aabb worldBounds{};
};

struct ModelAssetDesc {
    std::vector<MeshDesc> meshes;
    std::vector<TextureDesc> textures;
    std::vector<MaterialDesc> materials;
    std::vector<ModelNodeInstance> instances;
    Aabb worldBounds{};

    uint32_t defaultBaseColorTextureIndex = 0;
    uint32_t defaultNormalTextureIndex = 1;
    uint32_t defaultMetallicRoughnessTextureIndex = 2;
};

inline void PopulateDefaultFallbackTextures(ModelAssetDesc& model) {
    model.defaultBaseColorTextureIndex = static_cast<uint32_t>(model.textures.size());
    model.textures.push_back(TextureDesc{
        .name = "DefaultBaseColor_1x1",
        .width = 1u,
        .height = 1u,
        .format = rhi::Format::R8G8B8A8_SRGB,
        .pixels = {255u, 255u, 255u, 255u},
    });

    model.defaultNormalTextureIndex = static_cast<uint32_t>(model.textures.size());
    model.textures.push_back(TextureDesc{
        .name = "DefaultNormal_1x1",
        .width = 1u,
        .height = 1u,
        .format = rhi::Format::R8G8B8A8_UNORM,
        .pixels = {128u, 128u, 255u, 255u},
    });

    model.defaultMetallicRoughnessTextureIndex = static_cast<uint32_t>(model.textures.size());
    model.textures.push_back(TextureDesc{
        .name = "DefaultMetallicRoughness_1x1",
        .width = 1u,
        .height = 1u,
        .format = rhi::Format::R8G8B8A8_UNORM,
        .pixels = {255u, 255u, 255u, 255u},
    });
}

} // namespace renderer::asset
