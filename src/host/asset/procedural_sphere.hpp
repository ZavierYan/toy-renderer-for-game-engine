#pragma once

#include <renderer/asset/mesh_desc.hpp>

#include <cstdint>

namespace host::asset {

struct UvSphereParams {
    float radius = 1.0f;
    uint32_t sectors = 32;
    uint32_t stacks = 16;
    bool useUint32Indices = false;
};

[[nodiscard]] renderer::asset::MeshDesc GenerateProceduralUvSphere(const UvSphereParams& params = {});
[[nodiscard]] renderer::asset::ModelAssetDesc CreateProceduralUvSphereModel(const UvSphereParams& params = {});

} // namespace host::asset
