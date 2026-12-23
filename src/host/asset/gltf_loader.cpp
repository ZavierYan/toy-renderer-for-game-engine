#include <asset/gltf_loader.hpp>

#include <fastgltf/core.hpp>
#include <fastgltf/glm_element_traits.hpp>
#include <fastgltf/tools.hpp>
#include <fastgltf/types.hpp>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4100 4244 4456 4505)
#endif
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <functional>
#include <limits>
#include <map>
#include <utility>
#include <vector>

namespace host::asset {

namespace {

[[nodiscard]] glm::mat4 ComputeNodeLocalMatrix(const fastgltf::Node& node) {
    if (const auto* mat = std::get_if<fastgltf::math::fmat4x4>(&node.transform)) {
        glm::mat4 result(1.0f);
        std::memcpy(&result, mat->data(), sizeof(float) * 16u);
        return result;
    }

    if (const auto* trs = std::get_if<fastgltf::TRS>(&node.transform)) {
        const glm::vec3 t(trs->translation.x(), trs->translation.y(), trs->translation.z());
        const glm::quat r(trs->rotation.w(), trs->rotation.x(), trs->rotation.y(), trs->rotation.z());
        const glm::vec3 s(trs->scale.x(), trs->scale.y(), trs->scale.z());
        return glm::translate(glm::mat4(1.0f), t) * glm::mat4_cast(r) * glm::scale(glm::mat4(1.0f), s);
    }

    return glm::mat4(1.0f);
}

[[nodiscard]] renderer::rhi::PrimitiveTopology MapTopology(fastgltf::PrimitiveType type) noexcept {
    switch (type) {
    case fastgltf::PrimitiveType::Triangles:
        return renderer::rhi::PrimitiveTopology::TriangleList;
    case fastgltf::PrimitiveType::TriangleStrip:
        return renderer::rhi::PrimitiveTopology::TriangleStrip;
    case fastgltf::PrimitiveType::Lines:
        return renderer::rhi::PrimitiveTopology::LineList;
    case fastgltf::PrimitiveType::Points:
        return renderer::rhi::PrimitiveTopology::PointList;
    default:
        return renderer::rhi::PrimitiveTopology::TriangleList;
    }
}

[[nodiscard]] glm::vec4 BuildOrthonormalTangent(const glm::vec3& normal) noexcept {
    const float lenSq = glm::dot(normal, normal);
    const glm::vec3 n = lenSq > 1e-12f ? glm::normalize(normal) : glm::vec3(0.0f, 1.0f, 0.0f);
    const glm::vec3 reference = std::abs(n.y) < 0.999f
        ? glm::vec3(0.0f, 1.0f, 0.0f)
        : glm::vec3(1.0f, 0.0f, 0.0f);
    const glm::vec3 t = glm::normalize(glm::cross(reference, n));
    return glm::vec4(t, 1.0f);
}

void ComputeFlatNormals(
    std::vector<renderer::asset::Vertex>& vertices,
    const std::vector<uint32_t>& indices,
    size_t baseVertex) {
    std::vector<glm::vec3> accumulated(vertices.size() - baseVertex, glm::vec3(0.0f));

    for (size_t i = 0; i + 2u < indices.size(); i += 3u) {
        const uint32_t i0 = indices[i];
        const uint32_t i1 = indices[i + 1u];
        const uint32_t i2 = indices[i + 2u];
        if (i0 < baseVertex || i1 < baseVertex || i2 < baseVertex ||
            i0 >= vertices.size() || i1 >= vertices.size() || i2 >= vertices.size()) {
            continue;
        }
        const glm::vec3& p0 = vertices[i0].position;
        const glm::vec3& p1 = vertices[i1].position;
        const glm::vec3& p2 = vertices[i2].position;
        const glm::vec3 faceCross = glm::cross(p1 - p0, p2 - p0);
        if (glm::dot(faceCross, faceCross) > 1e-12f) {
            const glm::vec3 faceNormal = glm::normalize(faceCross);
            accumulated[i0 - baseVertex] += faceNormal;
            accumulated[i1 - baseVertex] += faceNormal;
            accumulated[i2 - baseVertex] += faceNormal;
        }
    }

    for (size_t i = baseVertex; i < vertices.size(); ++i) {
        const glm::vec3& acc = accumulated[i - baseVertex];
        if (glm::dot(acc, acc) > 1e-12f) {
            vertices[i].normal = glm::normalize(acc);
        } else {
            vertices[i].normal = glm::vec3(0.0f, 1.0f, 0.0f);
        }
    }
}

[[nodiscard]] bool DecodeImageBytes(
    const uint8_t* data,
    size_t byteLength,
    renderer::asset::TextureDesc& outTex) {
    if (data == nullptr || byteLength == 0u || byteLength > static_cast<size_t>(std::numeric_limits<int>::max())) {
        return false;
    }

    int width = 0;
    int height = 0;
    int channels = 0;
    stbi_uc* decoded = stbi_load_from_memory(
        data,
        static_cast<int>(byteLength),
        &width,
        &height,
        &channels,
        STBI_rgb_alpha);
    if (decoded == nullptr || width <= 0 || height <= 0) {
        if (decoded != nullptr) {
            stbi_image_free(decoded);
        }
        return false;
    }

    const size_t pixelBytes = static_cast<size_t>(width) * static_cast<size_t>(height) * 4u;
    outTex.width = static_cast<uint32_t>(width);
    outTex.height = static_cast<uint32_t>(height);
    outTex.pixels.assign(decoded, decoded + pixelBytes);
    stbi_image_free(decoded);
    return true;
}

[[nodiscard]] bool ExtractBufferBytes(
    const fastgltf::Buffer& buffer,
    const uint8_t*& outPtr,
    size_t& outSize) {
    outPtr = nullptr;
    outSize = 0u;
    if (const auto* vec = std::get_if<fastgltf::sources::Vector>(&buffer.data)) {
        outPtr = reinterpret_cast<const uint8_t*>(vec->bytes.data());
        outSize = vec->bytes.size();
        return true;
    }
    if (const auto* arr = std::get_if<fastgltf::sources::Array>(&buffer.data)) {
        outPtr = reinterpret_cast<const uint8_t*>(arr->bytes.data());
        outSize = arr->bytes.size();
        return true;
    }
    if (const auto* view = std::get_if<fastgltf::sources::ByteView>(&buffer.data)) {
        outPtr = reinterpret_cast<const uint8_t*>(view->bytes.data());
        outSize = view->bytes.size();
        return true;
    }
    return false;
}

[[nodiscard]] bool DecodeGltfImage(
    const fastgltf::Asset& asset,
    const fastgltf::Image& image,
    const std::filesystem::path& baseDirectory,
    renderer::asset::TextureDesc& outTex) {
    if (const auto* vec = std::get_if<fastgltf::sources::Vector>(&image.data)) {
        return DecodeImageBytes(
            reinterpret_cast<const uint8_t*>(vec->bytes.data()),
            vec->bytes.size(),
            outTex);
    }
    if (const auto* arr = std::get_if<fastgltf::sources::Array>(&image.data)) {
        return DecodeImageBytes(
            reinterpret_cast<const uint8_t*>(arr->bytes.data()),
            arr->bytes.size(),
            outTex);
    }
    if (const auto* view = std::get_if<fastgltf::sources::ByteView>(&image.data)) {
        return DecodeImageBytes(
            reinterpret_cast<const uint8_t*>(view->bytes.data()),
            view->bytes.size(),
            outTex);
    }
    if (const auto* bv = std::get_if<fastgltf::sources::BufferView>(&image.data)) {
        if (bv->bufferViewIndex >= asset.bufferViews.size()) {
            return false;
        }
        const fastgltf::BufferView& bufferView = asset.bufferViews[bv->bufferViewIndex];
        if (bufferView.bufferIndex >= asset.buffers.size()) {
            return false;
        }
        const uint8_t* basePtr = nullptr;
        size_t baseSize = 0u;
        if (!ExtractBufferBytes(asset.buffers[bufferView.bufferIndex], basePtr, baseSize)) {
            return false;
        }
        if (bufferView.byteOffset + bufferView.byteLength > baseSize) {
            return false;
        }
        return DecodeImageBytes(basePtr + bufferView.byteOffset, bufferView.byteLength, outTex);
    }
    if (const auto* uri = std::get_if<fastgltf::sources::URI>(&image.data)) {
        if (uri->uri.isLocalPath() && !baseDirectory.empty()) {
            const std::filesystem::path imgPath = baseDirectory / uri->uri.fspath();
            int width = 0;
            int height = 0;
            int channels = 0;
            const std::string pathStr = imgPath.string();
            stbi_uc* decoded = stbi_load(pathStr.c_str(), &width, &height, &channels, STBI_rgb_alpha);
            if (decoded != nullptr && width > 0 && height > 0) {
                const size_t pixelBytes = static_cast<size_t>(width) * static_cast<size_t>(height) * 4u;
                outTex.width = static_cast<uint32_t>(width);
                outTex.height = static_cast<uint32_t>(height);
                outTex.pixels.assign(decoded, decoded + pixelBytes);
                stbi_image_free(decoded);
                return true;
            }
            if (decoded != nullptr) {
                stbi_image_free(decoded);
            }
        }
    }
    return false;
}

GltfLoadResult ConvertAsset(
    const fastgltf::Asset& asset,
    const std::filesystem::path& baseDirectory) {
    GltfLoadResult result{};
    renderer::asset::ModelAssetDesc& model = result.model;
    renderer::asset::PopulateDefaultFallbackTextures(model);

    // Cache decoded images keyed by (imageIndex, isSrgb)
    std::map<std::pair<size_t, bool>, uint32_t> textureCache;

    auto resolveTexture = [&](size_t gltfTextureIndex, bool isSrgb, uint32_t fallbackIndex) -> uint32_t {
        if (gltfTextureIndex >= asset.textures.size()) {
            return fallbackIndex;
        }
        const fastgltf::Texture& gltfTex = asset.textures[gltfTextureIndex];
        if (!gltfTex.imageIndex.has_value() || *gltfTex.imageIndex >= asset.images.size()) {
            return fallbackIndex;
        }

        const size_t imageIndex = *gltfTex.imageIndex;
        const auto cacheKey = std::make_pair(imageIndex, isSrgb);
        if (const auto it = textureCache.find(cacheKey); it != textureCache.end()) {
            return it->second;
        }

        const fastgltf::Image& gltfImg = asset.images[imageIndex];
        renderer::asset::TextureDesc texDesc{};
        texDesc.name = !gltfImg.name.empty()
            ? std::string(gltfImg.name)
            : ("GltfImage_" + std::to_string(imageIndex));
        texDesc.format = isSrgb
            ? renderer::rhi::Format::R8G8B8A8_SRGB
            : renderer::rhi::Format::R8G8B8A8_UNORM;

        if (!DecodeGltfImage(asset, gltfImg, baseDirectory, texDesc)) {
            return fallbackIndex;
        }

        const uint32_t assignedIndex = static_cast<uint32_t>(model.textures.size());
        model.textures.push_back(std::move(texDesc));
        textureCache.emplace(cacheKey, assignedIndex);
        return assignedIndex;
    };

    // Convert materials
    model.materials.reserve(asset.materials.size() + 1u);
    for (size_t i = 0; i < asset.materials.size(); ++i) {
        const fastgltf::Material& srcMat = asset.materials[i];
        renderer::asset::MaterialDesc mat{};
        mat.name = !srcMat.name.empty() ? std::string(srcMat.name) : ("Material_" + std::to_string(i));
        mat.baseColorFactor = glm::vec4(
            static_cast<float>(srcMat.pbrData.baseColorFactor[0]),
            static_cast<float>(srcMat.pbrData.baseColorFactor[1]),
            static_cast<float>(srcMat.pbrData.baseColorFactor[2]),
            static_cast<float>(srcMat.pbrData.baseColorFactor[3]));
        mat.metallicFactor = static_cast<float>(srcMat.pbrData.metallicFactor);
        mat.roughnessFactor = static_cast<float>(srcMat.pbrData.roughnessFactor);
        mat.doubleSided = srcMat.doubleSided;

        mat.baseColorTextureIndex = srcMat.pbrData.baseColorTexture.has_value()
            ? resolveTexture(srcMat.pbrData.baseColorTexture->textureIndex, true, model.defaultBaseColorTextureIndex)
            : model.defaultBaseColorTextureIndex;

        mat.normalTextureIndex = srcMat.normalTexture.has_value()
            ? resolveTexture(srcMat.normalTexture->textureIndex, false, model.defaultNormalTextureIndex)
            : model.defaultNormalTextureIndex;

        mat.metallicRoughnessTextureIndex = srcMat.pbrData.metallicRoughnessTexture.has_value()
            ? resolveTexture(
                  srcMat.pbrData.metallicRoughnessTexture->textureIndex,
                  false,
                  model.defaultMetallicRoughnessTextureIndex)
            : model.defaultMetallicRoughnessTextureIndex;

        model.materials.push_back(std::move(mat));
    }

    uint32_t defaultMaterialIndex = std::numeric_limits<uint32_t>::max();
    auto getOrCreateDefaultMaterial = [&]() -> uint32_t {
        if (defaultMaterialIndex == std::numeric_limits<uint32_t>::max()) {
            defaultMaterialIndex = static_cast<uint32_t>(model.materials.size());
            renderer::asset::MaterialDesc fallbackMat{};
            fallbackMat.name = "DefaultGltfMaterial";
            fallbackMat.baseColorTextureIndex = model.defaultBaseColorTextureIndex;
            fallbackMat.normalTextureIndex = model.defaultNormalTextureIndex;
            fallbackMat.metallicRoughnessTextureIndex = model.defaultMetallicRoughnessTextureIndex;
            model.materials.push_back(std::move(fallbackMat));
        }
        return defaultMaterialIndex;
    };

    // Convert meshes (1:1 glTF Primitive -> SubmeshDesc)
    model.meshes.reserve(asset.meshes.size());
    for (size_t meshIdx = 0; meshIdx < asset.meshes.size(); ++meshIdx) {
        const fastgltf::Mesh& srcMesh = asset.meshes[meshIdx];
        renderer::asset::MeshDesc mesh{};
        mesh.name = !srcMesh.name.empty() ? std::string(srcMesh.name) : ("Mesh_" + std::to_string(meshIdx));

        std::vector<uint32_t> combinedIndices;

        for (const fastgltf::Primitive& prim : srcMesh.primitives) {
            const auto posIt = prim.findAttribute("POSITION");
            if (posIt == prim.attributes.end() || posIt->accessorIndex >= asset.accessors.size()) {
                continue;
            }

            const fastgltf::Accessor& posAccessor = asset.accessors[posIt->accessorIndex];
            const size_t primVertexCount = posAccessor.count;
            if (primVertexCount == 0u) {
                continue;
            }

            const size_t baseVertex = mesh.vertices.size();
            mesh.vertices.resize(baseVertex + primVertexCount);

            renderer::asset::Aabb submeshBounds{};
            fastgltf::iterateAccessorWithIndex<glm::vec3>(
                asset,
                posAccessor,
                [&](const glm::vec3& pos, size_t idx) {
                    mesh.vertices[baseVertex + idx].position = pos;
                    submeshBounds.Expand(pos);
                });

            // Indices
            const uint32_t firstIndex = static_cast<uint32_t>(combinedIndices.size());
            std::vector<uint32_t> primIndices;
            if (prim.indicesAccessor.has_value() && *prim.indicesAccessor < asset.accessors.size()) {
                const fastgltf::Accessor& idxAccessor = asset.accessors[*prim.indicesAccessor];
                primIndices.reserve(idxAccessor.count);
                fastgltf::iterateAccessor<uint32_t>(asset, idxAccessor, [&](uint32_t idx) {
                    primIndices.push_back(static_cast<uint32_t>(baseVertex) + idx);
                });
            } else {
                primIndices.reserve(primVertexCount);
                for (size_t i = 0; i < primVertexCount; ++i) {
                    primIndices.push_back(static_cast<uint32_t>(baseVertex + i));
                }
            }

            // Normals (or flat-face fallback)
            const auto normIt = prim.findAttribute("NORMAL");
            if (normIt != prim.attributes.end() && normIt->accessorIndex < asset.accessors.size()) {
                const fastgltf::Accessor& normAccessor = asset.accessors[normIt->accessorIndex];
                fastgltf::iterateAccessorWithIndex<glm::vec3>(
                    asset,
                    normAccessor,
                    [&](const glm::vec3& n, size_t idx) {
                        if (idx < primVertexCount) {
                            const float lenSq = glm::dot(n, n);
                            mesh.vertices[baseVertex + idx].normal =
                                lenSq > 1e-12f ? glm::normalize(n) : glm::vec3(0.0f, 1.0f, 0.0f);
                        }
                    });
            } else {
                ComputeFlatNormals(mesh.vertices, primIndices, baseVertex);
            }

            // Tangents (or orthonormal fallback with w = +1.0)
            const auto tanIt = prim.findAttribute("TANGENT");
            if (tanIt != prim.attributes.end() && tanIt->accessorIndex < asset.accessors.size()) {
                const fastgltf::Accessor& tanAccessor = asset.accessors[tanIt->accessorIndex];
                fastgltf::iterateAccessorWithIndex<glm::vec4>(
                    asset,
                    tanAccessor,
                    [&](const glm::vec4& t, size_t idx) {
                        if (idx < primVertexCount) {
                            const glm::vec3 xyz(t.x, t.y, t.z);
                            if (glm::dot(xyz, xyz) > 1e-12f) {
                                const float w = t.w < 0.0f ? -1.0f : 1.0f;
                                mesh.vertices[baseVertex + idx].tangent = glm::vec4(glm::normalize(xyz), w);
                            } else {
                                mesh.vertices[baseVertex + idx].tangent =
                                    BuildOrthonormalTangent(mesh.vertices[baseVertex + idx].normal);
                            }
                        }
                    });
            } else {
                for (size_t i = baseVertex; i < mesh.vertices.size(); ++i) {
                    mesh.vertices[i].tangent = BuildOrthonormalTangent(mesh.vertices[i].normal);
                }
            }

            // TexCoord0 (or (0, 0) fallback)
            const auto uvIt = prim.findAttribute("TEXCOORD_0");
            if (uvIt != prim.attributes.end() && uvIt->accessorIndex < asset.accessors.size()) {
                const fastgltf::Accessor& uvAccessor = asset.accessors[uvIt->accessorIndex];
                fastgltf::iterateAccessorWithIndex<glm::vec2>(
                    asset,
                    uvAccessor,
                    [&](const glm::vec2& uv, size_t idx) {
                        if (idx < primVertexCount) {
                            mesh.vertices[baseVertex + idx].texCoord0 = uv;
                        }
                    });
            } else {
                for (size_t i = baseVertex; i < mesh.vertices.size(); ++i) {
                    mesh.vertices[i].texCoord0 = glm::vec2(0.0f, 0.0f);
                }
            }

            combinedIndices.insert(combinedIndices.end(), primIndices.begin(), primIndices.end());

            renderer::asset::SubmeshDesc submesh{};
            submesh.firstIndex = firstIndex;
            submesh.indexCount = static_cast<uint32_t>(primIndices.size());
            submesh.vertexOffset = 0;
            submesh.materialSlot = prim.materialIndex.has_value()
                ? static_cast<uint32_t>(*prim.materialIndex)
                : getOrCreateDefaultMaterial();
            submesh.topology = MapTopology(prim.type);
            submesh.localBounds = submeshBounds;

            mesh.localBounds.Expand(submeshBounds);
            mesh.submeshes.push_back(submesh);
        }

        if (mesh.vertices.size() <= static_cast<size_t>(std::numeric_limits<uint16_t>::max())) {
            mesh.indexType = renderer::rhi::IndexType::Uint16;
            mesh.indices16.reserve(combinedIndices.size());
            for (uint32_t idx : combinedIndices) {
                mesh.indices16.push_back(static_cast<uint16_t>(idx));
            }
        } else {
            mesh.indexType = renderer::rhi::IndexType::Uint32;
            mesh.indices32 = std::move(combinedIndices);
        }

        model.meshes.push_back(std::move(mesh));
    }

    // Flatten static multi-node hierarchy into world-space ModelNodeInstances and aggregate world AABB
    std::function<void(size_t, const glm::mat4&)> visitNode =
        [&](size_t nodeIndex, const glm::mat4& parentWorld) {
            if (nodeIndex >= asset.nodes.size()) {
                return;
            }
            const fastgltf::Node& node = asset.nodes[nodeIndex];
            const glm::mat4 worldMatrix = parentWorld * ComputeNodeLocalMatrix(node);

            if (node.meshIndex.has_value() && *node.meshIndex < model.meshes.size()) {
                const uint32_t meshIndex = static_cast<uint32_t>(*node.meshIndex);
                const renderer::asset::Aabb worldBounds = model.meshes[meshIndex].localBounds.Transform(worldMatrix);
                model.instances.push_back(renderer::asset::ModelNodeInstance{
                    .name = !node.name.empty() ? std::string(node.name) : ("Node_" + std::to_string(nodeIndex)),
                    .meshIndex = meshIndex,
                    .worldMatrix = worldMatrix,
                    .worldBounds = worldBounds,
                });
                model.worldBounds.Expand(worldBounds);
            }

            for (size_t childIndex : node.children) {
                visitNode(childIndex, worldMatrix);
            }
        };

    if (!asset.scenes.empty()) {
        const size_t sceneIdx = asset.defaultScene.value_or(0u);
        const fastgltf::Scene& scene = asset.scenes[std::min(sceneIdx, asset.scenes.size() - 1u)];
        for (size_t rootNodeIndex : scene.nodeIndices) {
            visitNode(rootNodeIndex, glm::mat4(1.0f));
        }
    } else if (!asset.nodes.empty()) {
        std::vector<bool> hasParent(asset.nodes.size(), false);
        for (const fastgltf::Node& node : asset.nodes) {
            for (size_t child : node.children) {
                if (child < hasParent.size()) {
                    hasParent[child] = true;
                }
            }
        }
        for (size_t i = 0; i < asset.nodes.size(); ++i) {
            if (!hasParent[i]) {
                visitNode(i, glm::mat4(1.0f));
            }
        }
    }

    result.success = true;
    return result;
}

GltfLoadResult LoadFromDataGetter(
    fastgltf::GltfDataGetter& dataGetter,
    const std::filesystem::path& baseDirectory) {
    GltfLoadResult result{};
    fastgltf::Parser parser{};

    constexpr fastgltf::Options kOptions =
        fastgltf::Options::LoadExternalBuffers |
        fastgltf::Options::LoadExternalImages |
        fastgltf::Options::GenerateMeshIndices;

    const std::filesystem::path effectiveDir =
        baseDirectory.empty() ? std::filesystem::current_path() : baseDirectory;

    auto assetExpected = parser.loadGltf(dataGetter, effectiveDir, kOptions);
    if (assetExpected.error() != fastgltf::Error::None) {
        result.success = false;
        result.errorMessage = std::string(fastgltf::getErrorMessage(assetExpected.error()));
        return result;
    }

    return ConvertAsset(assetExpected.get(), effectiveDir);
}

} // namespace

GltfLoadResult LoadGltfFromFile(const std::filesystem::path& path) {
    auto dataExpected = fastgltf::GltfDataBuffer::FromPath(path);
    if (dataExpected.error() != fastgltf::Error::None) {
        GltfLoadResult result{};
        result.success = false;
        result.errorMessage = std::string(fastgltf::getErrorMessage(dataExpected.error()));
        return result;
    }

    return LoadFromDataGetter(dataExpected.get(), path.parent_path());
}

GltfLoadResult LoadGltfFromMemory(
    std::span<const uint8_t> bytes,
    const std::filesystem::path& baseDirectory) {
    if (bytes.empty()) {
        GltfLoadResult result{};
        result.success = false;
        result.errorMessage = "Input glTF/GLB memory buffer is empty";
        return result;
    }

    auto dataExpected = fastgltf::GltfDataBuffer::FromBytes(
        reinterpret_cast<const std::byte*>(bytes.data()),
        bytes.size());
    if (dataExpected.error() != fastgltf::Error::None) {
        GltfLoadResult result{};
        result.success = false;
        result.errorMessage = std::string(fastgltf::getErrorMessage(dataExpected.error()));
        return result;
    }

    return LoadFromDataGetter(dataExpected.get(), baseDirectory);
}

} // namespace host::asset
