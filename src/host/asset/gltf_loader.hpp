#pragma once

#include <renderer/asset/mesh_desc.hpp>

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>

namespace host::asset {

struct GltfLoadResult {
    bool success = false;
    renderer::asset::ModelAssetDesc model;
    std::string errorMessage;
};

[[nodiscard]] GltfLoadResult LoadGltfFromFile(const std::filesystem::path& path);

[[nodiscard]] GltfLoadResult LoadGltfFromMemory(
    std::span<const uint8_t> bytes,
    const std::filesystem::path& baseDirectory = {});

} // namespace host::asset
