#include <asset/procedural_sphere.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace host::asset {

renderer::asset::MeshDesc GenerateProceduralUvSphere(const UvSphereParams& params) {
    const float radius = params.radius > 0.0f ? params.radius : 1.0f;
    const uint32_t sectors = std::max(params.sectors, 3u);
    const uint32_t stacks = std::max(params.stacks, 2u);

    renderer::asset::MeshDesc mesh{};
    mesh.name = "ProceduralUvSphere";

    const uint32_t ringVertexCount = sectors + 1u;
    const uint32_t vertexCount = (stacks + 1u) * ringVertexCount;
    mesh.vertices.reserve(vertexCount);

    constexpr float kPi = std::numbers::pi_v<float>;
    constexpr float kTwoPi = 2.0f * kPi;

    for (uint32_t i = 0; i <= stacks; ++i) {
        const float v = static_cast<float>(i) / static_cast<float>(stacks);
        const float phi = v * kPi;
        const float sinPhi = std::sin(phi);
        const float cosPhi = std::cos(phi);

        for (uint32_t j = 0; j <= sectors; ++j) {
            const float u = static_cast<float>(j) / static_cast<float>(sectors);
            const float theta = u * kTwoPi;
            const float sinTheta = std::sin(theta);
            const float cosTheta = std::cos(theta);

            const glm::vec3 normal{
                sinPhi * cosTheta,
                cosPhi,
                sinPhi * sinTheta,
            };
            const glm::vec3 position = normal * radius;
            const glm::vec4 tangent{-sinTheta, 0.0f, cosTheta, 1.0f};
            const glm::vec2 texCoord0{u, v};

            mesh.vertices.push_back(renderer::asset::Vertex{
                position,
                normal,
                tangent,
                texCoord0,
            });
            mesh.localBounds.Expand(position);
        }
    }

    const bool useUint32 = params.useUint32Indices ||
        (vertexCount > static_cast<uint32_t>(std::numeric_limits<uint16_t>::max()));
    mesh.indexType = useUint32 ? renderer::rhi::IndexType::Uint32 : renderer::rhi::IndexType::Uint16;

    auto pushIndex = [&](uint32_t idx) {
        if (useUint32) {
            mesh.indices32.push_back(idx);
        } else {
            mesh.indices16.push_back(static_cast<uint16_t>(idx));
        }
    };

    const uint32_t estimatedIndices = stacks * sectors * 6u;
    if (useUint32) {
        mesh.indices32.reserve(estimatedIndices);
    } else {
        mesh.indices16.reserve(estimatedIndices);
    }

    for (uint32_t i = 0; i < stacks; ++i) {
        const uint32_t row0 = i * ringVertexCount;
        const uint32_t row1 = (i + 1u) * ringVertexCount;

        for (uint32_t j = 0; j < sectors; ++j) {
            const uint32_t k00 = row0 + j;
            const uint32_t k01 = row0 + j + 1u;
            const uint32_t k10 = row1 + j;
            const uint32_t k11 = row1 + j + 1u;

            // Outward-facing CCW winding in right-handed Y-up space
            if (i != 0u) {
                pushIndex(k00);
                pushIndex(k01);
                pushIndex(k10);
            }
            if (i != stacks - 1u) {
                pushIndex(k01);
                pushIndex(k11);
                pushIndex(k10);
            }
        }
    }

    renderer::asset::SubmeshDesc submesh{};
    submesh.firstIndex = 0u;
    submesh.indexCount = static_cast<uint32_t>(mesh.GetIndexCount());
    submesh.vertexOffset = 0;
    submesh.materialSlot = 0u;
    submesh.topology = renderer::rhi::PrimitiveTopology::TriangleList;
    submesh.localBounds = mesh.localBounds;
    mesh.submeshes.push_back(submesh);

    return mesh;
}

renderer::asset::ModelAssetDesc CreateProceduralUvSphereModel(const UvSphereParams& params) {
    renderer::asset::ModelAssetDesc model{};
    renderer::asset::PopulateDefaultFallbackTextures(model);

    renderer::asset::MaterialDesc defaultMaterial{};
    defaultMaterial.name = "DefaultSphereMaterial";
    defaultMaterial.baseColorFactor = glm::vec4(0.85f, 0.85f, 0.85f, 1.0f);
    defaultMaterial.metallicFactor = 0.0f;
    defaultMaterial.roughnessFactor = 0.5f;
    defaultMaterial.baseColorTextureIndex = model.defaultBaseColorTextureIndex;
    defaultMaterial.normalTextureIndex = model.defaultNormalTextureIndex;
    defaultMaterial.metallicRoughnessTextureIndex = model.defaultMetallicRoughnessTextureIndex;
    model.materials.push_back(defaultMaterial);

    renderer::asset::MeshDesc mesh = GenerateProceduralUvSphere(params);
    const renderer::asset::Aabb bounds = mesh.localBounds;
    model.meshes.push_back(std::move(mesh));

    model.instances.push_back(renderer::asset::ModelNodeInstance{
        .name = "ProceduralUvSphereInstance",
        .meshIndex = 0u,
        .worldMatrix = glm::mat4(1.0f),
        .worldBounds = bounds,
    });
    model.worldBounds = bounds;

    return model;
}

} // namespace host::asset
