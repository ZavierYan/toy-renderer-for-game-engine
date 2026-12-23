#include <doctest/doctest.h>

#include <asset/gltf_loader.hpp>
#include <asset/procedural_sphere.hpp>

#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#if defined(__has_include)
#if __has_include(<fastgltf/core.hpp>)
#error "asset_loader_tests must not see fastgltf headers through mvp_host_assets public interface"
#endif
#if __has_include(<stb_image.h>)
#error "asset_loader_tests must not see stb_image headers through mvp_host_assets public interface"
#endif
#endif

using namespace renderer::asset;
using namespace renderer::rhi;
using namespace host::asset;

TEST_CASE("Procedural UV sphere generates valid vertices, indices, and non-empty AABB") {
    const MeshDesc sphere16 = GenerateProceduralUvSphere(UvSphereParams{
        .radius = 2.0f,
        .sectors = 24,
        .stacks = 12,
        .useUint32Indices = false,
    });

    REQUIRE_FALSE(sphere16.vertices.empty());
    CHECK(sphere16.indexType == IndexType::Uint16);
    CHECK_FALSE(sphere16.indices16.empty());
    CHECK(sphere16.indices32.empty());
    CHECK(sphere16.indices16.size() % 3u == 0u);
    REQUIRE(sphere16.submeshes.size() == 1u);
    CHECK(sphere16.submeshes[0].indexCount == sphere16.indices16.size());
    CHECK(sphere16.submeshes[0].topology == PrimitiveTopology::TriangleList);

    REQUIRE(sphere16.localBounds.IsValid());
    CHECK(sphere16.localBounds.min.x == doctest::Approx(-2.0f).epsilon(0.01f));
    CHECK(sphere16.localBounds.max.x == doctest::Approx(2.0f).epsilon(0.01f));
    CHECK(sphere16.localBounds.min.y == doctest::Approx(-2.0f).epsilon(0.01f));
    CHECK(sphere16.localBounds.max.y == doctest::Approx(2.0f).epsilon(0.01f));
    CHECK(sphere16.localBounds.min.z == doctest::Approx(-2.0f).epsilon(0.01f));
    CHECK(sphere16.localBounds.max.z == doctest::Approx(2.0f).epsilon(0.01f));

    for (const Vertex& v : sphere16.vertices) {
        CHECK(glm::length(v.position) == doctest::Approx(2.0f).epsilon(1e-4f));
        CHECK(glm::length(v.normal) == doctest::Approx(1.0f).epsilon(1e-4f));
        CHECK(glm::length(glm::vec3(v.tangent)) == doctest::Approx(1.0f).epsilon(1e-4f));
        CHECK(std::abs(glm::dot(v.normal, glm::vec3(v.tangent))) < 1e-4f);
        CHECK(v.tangent.w == doctest::Approx(1.0f));
        CHECK(v.texCoord0.x >= 0.0f);
        CHECK(v.texCoord0.x <= 1.0f);
        CHECK(v.texCoord0.y >= 0.0f);
        CHECK(v.texCoord0.y <= 1.0f);
    }

    for (uint16_t idx : sphere16.indices16) {
        CHECK(idx < sphere16.vertices.size());
    }

    // Also verify Uint32 index mode and CreateProceduralUvSphereModel fallback textures
    const MeshDesc sphere32 = GenerateProceduralUvSphere(UvSphereParams{
        .radius = 1.0f,
        .sectors = 12,
        .stacks = 8,
        .useUint32Indices = true,
    });
    CHECK(sphere32.indexType == IndexType::Uint32);
    CHECK(sphere32.indices16.empty());
    CHECK_FALSE(sphere32.indices32.empty());

    const ModelAssetDesc model = CreateProceduralUvSphereModel();
    REQUIRE(model.meshes.size() == 1u);
    REQUIRE(model.instances.size() == 1u);
    REQUIRE(model.materials.size() == 1u);
    REQUIRE(model.textures.size() >= 3u);
    CHECK(model.textures[model.defaultBaseColorTextureIndex].format == Format::R8G8B8A8_SRGB);
    CHECK(model.textures[model.defaultNormalTextureIndex].format == Format::R8G8B8A8_UNORM);
    CHECK(model.textures[model.defaultMetallicRoughnessTextureIndex].format == Format::R8G8B8A8_UNORM);
    CHECK(model.worldBounds.IsValid());
}

namespace {

void AppendU16LE(std::vector<uint8_t>& out, uint16_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 8u) & 0xFFu));
}

void AppendU32LE(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 8u) & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 16u) & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 24u) & 0xFFu));
}

// Builds a minimal valid 1x1 24-bit uncompressed BMP image for stb_image decoding tests.
std::vector<uint8_t> Make1x1Bmp(uint8_t r, uint8_t g, uint8_t b) {
    std::vector<uint8_t> bmp;
    bmp.reserve(58u);
    // BITMAPFILEHEADER (14 bytes)
    bmp.push_back('B');
    bmp.push_back('M');
    AppendU32LE(bmp, 58u); // file size
    AppendU16LE(bmp, 0u);
    AppendU16LE(bmp, 0u);
    AppendU32LE(bmp, 54u); // pixel data offset
    // BITMAPINFOHEADER (40 bytes)
    AppendU32LE(bmp, 40u); // header size
    AppendU32LE(bmp, 1u);  // width
    AppendU32LE(bmp, 1u);  // height
    AppendU16LE(bmp, 1u);  // planes
    AppendU16LE(bmp, 24u); // bpp
    AppendU32LE(bmp, 0u);  // BI_RGB (uncompressed)
    AppendU32LE(bmp, 4u);  // image size (padded row)
    AppendU32LE(bmp, 2835u);
    AppendU32LE(bmp, 2835u);
    AppendU32LE(bmp, 0u);
    AppendU32LE(bmp, 0u);
    // Pixel data (BGR + 1 byte row padding)
    bmp.push_back(b);
    bmp.push_back(g);
    bmp.push_back(r);
    bmp.push_back(0u);
    return bmp;
}

std::vector<uint8_t> BuildGlb(const std::string& jsonStr, const std::vector<uint8_t>& binData) {
    std::vector<uint8_t> jsonChunk(jsonStr.begin(), jsonStr.end());
    while (jsonChunk.size() % 4u != 0u) {
        jsonChunk.push_back(static_cast<uint8_t>(' '));
    }

    std::vector<uint8_t> binChunk = binData;
    while (binChunk.size() % 4u != 0u) {
        binChunk.push_back(0u);
    }

    const uint32_t totalSize = 12u +
        8u + static_cast<uint32_t>(jsonChunk.size()) +
        (binChunk.empty() ? 0u : (8u + static_cast<uint32_t>(binChunk.size())));

    std::vector<uint8_t> glb;
    glb.reserve(totalSize);
    AppendU32LE(glb, 0x46546C67u); // "glTF"
    AppendU32LE(glb, 2u);          // version 2
    AppendU32LE(glb, totalSize);

    AppendU32LE(glb, static_cast<uint32_t>(jsonChunk.size()));
    AppendU32LE(glb, 0x4E4F534Au); // "JSON"
    glb.insert(glb.end(), jsonChunk.begin(), jsonChunk.end());

    if (!binChunk.empty()) {
        AppendU32LE(glb, static_cast<uint32_t>(binChunk.size()));
        AppendU32LE(glb, 0x004E4942u); // "BIN\0"
        glb.insert(glb.end(), binChunk.begin(), binChunk.end());
    }

    return glb;
}

size_t AppendAligned(std::vector<uint8_t>& bin, const void* data, size_t size) {
    while (bin.size() % 4u != 0u) {
        bin.push_back(0u);
    }
    const size_t offset = bin.size();
    const auto* bytes = static_cast<const uint8_t*>(data);
    bin.insert(bin.end(), bytes, bytes + size);
    return offset;
}

} // namespace

TEST_CASE("GltfLoader flattens multi-node hierarchy, maps Primitives 1:1 to Submeshes, tags sRGB/Linear textures, and fills missing attributes") {
    // Build a single binary buffer containing:
    // - Primitive 0 positions (3 vertices in XY plane at z=0, NO normal/tangent/uv -> tests fallbacks!)
    // - Primitive 0 indices (uint16: 0, 1, 2)
    // - Primitive 1 positions (3 vertices in XY plane at z=1)
    // - Primitive 1 indices (uint16: 0, 1, 2)
    // - 3 embedded 1x1 BMP images: BaseColor (sRGB), Normal (Linear), MetallicRoughness (Linear)
    std::vector<uint8_t> bin;

    const float prim0Pos[9] = {
        0.0f, 0.0f, 0.0f,
        1.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f,
    };
    const uint16_t prim0Idx[3] = {0u, 1u, 2u};

    const float prim1Pos[9] = {
        0.0f, 0.0f, 1.0f,
        2.0f, 0.0f, 1.0f,
        0.0f, 2.0f, 1.0f,
    };
    const uint16_t prim1Idx[3] = {0u, 1u, 2u};

    const std::vector<uint8_t> baseColorBmp = Make1x1Bmp(200u, 100u, 50u);
    const std::vector<uint8_t> normalBmp = Make1x1Bmp(128u, 128u, 255u);
    const std::vector<uint8_t> mrBmp = Make1x1Bmp(0u, 180u, 60u);

    const size_t p0PosOff = AppendAligned(bin, prim0Pos, sizeof(prim0Pos));
    const size_t p0IdxOff = AppendAligned(bin, prim0Idx, sizeof(prim0Idx));
    const size_t p1PosOff = AppendAligned(bin, prim1Pos, sizeof(prim1Pos));
    const size_t p1IdxOff = AppendAligned(bin, prim1Idx, sizeof(prim1Idx));
    const size_t imgBaseOff = AppendAligned(bin, baseColorBmp.data(), baseColorBmp.size());
    const size_t imgNormOff = AppendAligned(bin, normalBmp.data(), normalBmp.size());
    const size_t imgMrOff = AppendAligned(bin, mrBmp.data(), mrBmp.size());

    // Node hierarchy:
    //   Node 0 (Root): translation [10, 0, 0], scale [2, 2, 2], child = Node 1
    //   Node 1 (Child): translation [0, 5, 0], mesh = 0
    // Expected Child worldMatrix translation = [10, 0, 0] + [2*0, 2*5, 2*0] = [10, 10, 0], scale [2, 2, 2]
    // Mesh 0 has 2 Primitives:
    //   Primitive 0 -> Material 0 (has BaseColor, Normal, MetallicRoughness textures)
    //   Primitive 1 -> Material 1 (no textures -> must use 1x1 fallback textures!)
    std::ostringstream json;
    json << R"({
      "asset": { "version": "2.0" },
      "scene": 0,
      "scenes": [{ "nodes": [0] }],
      "nodes": [
        { "name": "RootNode", "translation": [10.0, 0.0, 0.0], "scale": [2.0, 2.0, 2.0], "children": [1] },
        { "name": "ChildMeshNode", "translation": [0.0, 5.0, 0.0], "mesh": 0 }
      ],
      "buffers": [{ "byteLength": )" << bin.size() << R"( }],
      "bufferViews": [
        { "buffer": 0, "byteOffset": )" << p0PosOff << R"(, "byteLength": )" << sizeof(prim0Pos) << R"( },
        { "buffer": 0, "byteOffset": )" << p0IdxOff << R"(, "byteLength": )" << sizeof(prim0Idx) << R"( },
        { "buffer": 0, "byteOffset": )" << p1PosOff << R"(, "byteLength": )" << sizeof(prim1Pos) << R"( },
        { "buffer": 0, "byteOffset": )" << p1IdxOff << R"(, "byteLength": )" << sizeof(prim1Idx) << R"( },
        { "buffer": 0, "byteOffset": )" << imgBaseOff << R"(, "byteLength": )" << baseColorBmp.size() << R"( },
        { "buffer": 0, "byteOffset": )" << imgNormOff << R"(, "byteLength": )" << normalBmp.size() << R"( },
        { "buffer": 0, "byteOffset": )" << imgMrOff << R"(, "byteLength": )" << mrBmp.size() << R"( }
      ],
      "accessors": [
        { "bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0,0,0], "max": [1,1,0] },
        { "bufferView": 1, "componentType": 5123, "count": 3, "type": "SCALAR" },
        { "bufferView": 2, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0,0,1], "max": [2,2,1] },
        { "bufferView": 3, "componentType": 5123, "count": 3, "type": "SCALAR" }
      ],
      "images": [
        { "name": "BaseColorImg", "bufferView": 4, "mimeType": "image/bmp" },
        { "name": "NormalImg", "bufferView": 5, "mimeType": "image/bmp" },
        { "name": "MrImg", "bufferView": 6, "mimeType": "image/bmp" }
      ],
      "textures": [
        { "source": 0 },
        { "source": 1 },
        { "source": 2 }
      ],
      "materials": [
        {
          "name": "TexturedPbr",
          "pbrMetallicRoughness": {
            "baseColorFactor": [0.8, 0.7, 0.6, 1.0],
            "metallicFactor": 0.25,
            "roughnessFactor": 0.75,
            "baseColorTexture": { "index": 0 },
            "metallicRoughnessTexture": { "index": 2 }
          },
          "normalTexture": { "index": 1 }
        },
        {
          "name": "UntexturedFallback",
          "pbrMetallicRoughness": {
            "baseColorFactor": [1.0, 1.0, 1.0, 1.0],
            "metallicFactor": 0.0,
            "roughnessFactor": 0.5
          }
        }
      ],
      "meshes": [
        {
          "name": "TwoPrimMesh",
          "primitives": [
            { "attributes": { "POSITION": 0 }, "indices": 1, "material": 0 },
            { "attributes": { "POSITION": 2 }, "indices": 3, "material": 1 }
          ]
        }
      ]
    })";

    const std::vector<uint8_t> glb = BuildGlb(json.str(), bin);
    const GltfLoadResult loaded = LoadGltfFromMemory(glb);
    REQUIRE_MESSAGE(loaded.success, loaded.errorMessage);

    const ModelAssetDesc& model = loaded.model;

    // 1. Multi-node hierarchy flattening
    REQUIRE(model.instances.size() == 1u);
    CHECK(model.instances[0].name == "ChildMeshNode");
    CHECK(model.instances[0].meshIndex == 0u);

    const glm::vec4 transformedOrigin = model.instances[0].worldMatrix * glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
    CHECK(transformedOrigin.x == doctest::Approx(10.0f));
    CHECK(transformedOrigin.y == doctest::Approx(10.0f));
    CHECK(transformedOrigin.z == doctest::Approx(0.0f));

    // 2. 1:1 Primitive -> Submesh mapping
    REQUIRE(model.meshes.size() == 1u);
    const MeshDesc& mesh = model.meshes[0];
    REQUIRE(mesh.submeshes.size() == 2u);
    CHECK(mesh.submeshes[0].firstIndex == 0u);
    CHECK(mesh.submeshes[0].indexCount == 3u);
    CHECK(mesh.submeshes[0].materialSlot == 0u);
    CHECK(mesh.submeshes[1].firstIndex == 3u);
    CHECK(mesh.submeshes[1].indexCount == 3u);
    CHECK(mesh.submeshes[1].materialSlot == 1u);

    // 3. Missing Normal / Tangent / TexCoord0 safe defaults
    REQUIRE(mesh.vertices.size() == 6u);
    for (const Vertex& v : mesh.vertices) {
        // Triangles in XY plane with CCW winding (0,0)->(1,0)->(0,1) have flat normal (0, 0, +1)
        CHECK(v.normal.x == doctest::Approx(0.0f).epsilon(1e-4f));
        CHECK(v.normal.y == doctest::Approx(0.0f).epsilon(1e-4f));
        CHECK(v.normal.z == doctest::Approx(1.0f).epsilon(1e-4f));
        // Orthonormal tangent perpendicular to normal, w == +1
        CHECK(glm::length(glm::vec3(v.tangent)) == doctest::Approx(1.0f).epsilon(1e-4f));
        CHECK(std::abs(glm::dot(v.normal, glm::vec3(v.tangent))) < 1e-4f);
        CHECK(v.tangent.w == doctest::Approx(1.0f));
        // Missing TexCoord0 defaults to (0, 0)
        CHECK(v.texCoord0.x == doctest::Approx(0.0f));
        CHECK(v.texCoord0.y == doctest::Approx(0.0f));
    }

    // 4. Material texture format tagging (BaseColor = sRGB, Normal/MR = Linear) & decoded pixels
    REQUIRE(model.materials.size() == 2u);
    const MaterialDesc& mat0 = model.materials[0];
    CHECK(mat0.baseColorFactor.r == doctest::Approx(0.8f));
    CHECK(mat0.metallicFactor == doctest::Approx(0.25f));
    CHECK(mat0.roughnessFactor == doctest::Approx(0.75f));

    REQUIRE(mat0.baseColorTextureIndex < model.textures.size());
    REQUIRE(mat0.normalTextureIndex < model.textures.size());
    REQUIRE(mat0.metallicRoughnessTextureIndex < model.textures.size());

    const renderer::asset::TextureDesc& baseTex = model.textures[mat0.baseColorTextureIndex];
    CHECK(baseTex.format == Format::R8G8B8A8_SRGB);
    CHECK(baseTex.width == 1u);
    CHECK(baseTex.height == 1u);
    REQUIRE(baseTex.pixels.size() == 4u);
    CHECK(baseTex.pixels[0] == 200u);
    CHECK(baseTex.pixels[1] == 100u);
    CHECK(baseTex.pixels[2] == 50u);
    CHECK(baseTex.pixels[3] == 255u);

    const renderer::asset::TextureDesc& normTex = model.textures[mat0.normalTextureIndex];
    CHECK(normTex.format == Format::R8G8B8A8_UNORM);
    REQUIRE(normTex.pixels.size() == 4u);
    CHECK(normTex.pixels[0] == 128u);
    CHECK(normTex.pixels[1] == 128u);
    CHECK(normTex.pixels[2] == 255u);

    const renderer::asset::TextureDesc& mrTex = model.textures[mat0.metallicRoughnessTextureIndex];
    CHECK(mrTex.format == Format::R8G8B8A8_UNORM);
    REQUIRE(mrTex.pixels.size() == 4u);
    CHECK(mrTex.pixels[1] == 180u);
    CHECK(mrTex.pixels[2] == 60u);

    // 5. Untextured material falls back to built-in 1x1 default textures
    const MaterialDesc& mat1 = model.materials[1];
    CHECK(mat1.baseColorTextureIndex == model.defaultBaseColorTextureIndex);
    CHECK(mat1.normalTextureIndex == model.defaultNormalTextureIndex);
    CHECK(mat1.metallicRoughnessTextureIndex == model.defaultMetallicRoughnessTextureIndex);

    // 6. World AABB aggregation
    // Local bounds: min=(0,0,0), max=(2,2,1).
    // Transformed by scale 2 + translate (10, 10, 0): min=(10,10,0), max=(14,14,2).
    REQUIRE(model.worldBounds.IsValid());
    CHECK(model.worldBounds.min.x == doctest::Approx(10.0f));
    CHECK(model.worldBounds.min.y == doctest::Approx(10.0f));
    CHECK(model.worldBounds.min.z == doctest::Approx(0.0f));
    CHECK(model.worldBounds.max.x == doctest::Approx(14.0f));
    CHECK(model.worldBounds.max.y == doctest::Approx(14.0f));
    CHECK(model.worldBounds.max.z == doctest::Approx(2.0f));

    // 7. Also verify LoadGltfFromFile using a temporary file
    const std::filesystem::path tempPath = std::filesystem::temp_directory_path() / "renderer_test_synth.glb";
    {
        std::ofstream ofs(tempPath, std::ios::binary);
        ofs.write(reinterpret_cast<const char*>(glb.data()), static_cast<std::streamsize>(glb.size()));
    }
    const GltfLoadResult fromFile = LoadGltfFromFile(tempPath);
    std::error_code ec;
    std::filesystem::remove(tempPath, ec);

    REQUIRE_MESSAGE(fromFile.success, fromFile.errorMessage);
    CHECK(fromFile.model.instances.size() == 1u);
    CHECK(fromFile.model.meshes.size() == 1u);
    CHECK(fromFile.model.meshes[0].submeshes.size() == 2u);
}
