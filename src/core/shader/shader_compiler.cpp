#include <renderer/shader/shader_compiler.hpp>

#include <slang-com-ptr.h>
#include <slang.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <sstream>

namespace renderer {

namespace {

constexpr uint32_t kCacheFileMagic = 0x53434831u; // 'SCH1'
constexpr uint32_t kCacheFileVersion = 3u;

constexpr std::string_view kErrorFallbackSlangSource = R"SLANG(
struct FrameUniforms {
    float4x4 viewProj;
    float4x4 invViewProj;
    float4 cameraPosExposure;
    float4 lightDirIntensity;
    float4 lightColorAmbient;
    float4 ambientColorPad;
};

struct ObjectData {
    float4x4 worldMatrix;
    float4x4 normalMatrix;
};

struct DrawPushConstants {
    uint objectIndex;
    uint _pad0;
    uint _pad1;
    uint _pad2;
};

struct GltfVertexInput {
    float3 position : POSITION;
    float3 normal   : NORMAL;
    float4 tangent  : TANGENT;
    float2 uv0      : TEXCOORD0;
};

[[vk::binding(0, 0)]] ConstantBuffer<FrameUniforms> gFrame;
[[vk::binding(1, 0)]] StructuredBuffer<ObjectData> gObjects;

[[vk::push_constant]] DrawPushConstants gDraw;

struct ErrorVsOut {
    float4 clipPos : SV_Position;
};

[shader("vertex")]
ErrorVsOut vsMain(GltfVertexInput input) {
    ErrorVsOut output;
    ObjectData obj = gObjects[gDraw.objectIndex];
    float4 worldPos = mul(obj.worldMatrix, float4(input.position, 1.0));
    output.clipPos = mul(gFrame.viewProj, worldPos);
    return output;
}

[shader("fragment")]
float4 fsMain(ErrorVsOut input) : SV_Target0 {
    return float4(1.0, 0.0, 1.0, 1.0);
}
)SLANG";

uint64_t Fnv1aInit() noexcept {
    return 14695981039346656037ull;
}

void Fnv1aUpdate(uint64_t& hash, const void* data, size_t size) noexcept {
    const auto* bytes = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < size; ++i) {
        hash ^= static_cast<uint64_t>(bytes[i]);
        hash *= 1099511628211ull;
    }
}

void Fnv1aUpdateString(uint64_t& hash, std::string_view str) noexcept {
    const uint64_t len = str.size();
    Fnv1aUpdate(hash, &len, sizeof(len));
    if (!str.empty()) {
        Fnv1aUpdate(hash, str.data(), str.size());
    }
}

bool ReadFileBytes(const std::filesystem::path& path, std::vector<uint8_t>& outBytes) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file.is_open()) {
        return false;
    }
    const std::streamsize size = file.tellg();
    if (size < 0) {
        return false;
    }
    outBytes.resize(static_cast<size_t>(size));
    file.seekg(0, std::ios::beg);
    if (size > 0 && !file.read(reinterpret_cast<char*>(outBytes.data()), size)) {
        return false;
    }
    return true;
}

std::string NormalizePathString(const std::filesystem::path& p) {
    std::error_code ec;
    auto canonical = std::filesystem::weakly_canonical(p, ec);
    if (!ec) {
        return canonical.generic_string();
    }
    return p.lexically_normal().generic_string();
}

std::string SanitizeFilename(std::string_view name) {
    std::string out;
    out.reserve(name.size());
    for (char c : name) {
        if (std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-') {
            out.push_back(c);
        } else {
            out.push_back('_');
        }
    }
    if (out.empty()) {
        out = "shader";
    }
    return out;
}

std::string ToHexString(uint64_t value) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out(16u, '0');
    for (int i = 15; i >= 0; --i) {
        out[static_cast<size_t>(i)] = kHex[value & 0xFu];
        value >>= 4u;
    }
    return out;
}

std::vector<ShaderStageDesc> ResolveStages(const ShaderCompileRequest& request) {
    if (!request.stages.empty()) {
        return request.stages;
    }
    return {
        {rhi::ShaderStage::Vertex, "vsMain"},
        {rhi::ShaderStage::Fragment, "fsMain"},
    };
}

uint64_t ComputeRequestKeyHash(const ShaderCompileRequest& request, const std::vector<ShaderStageDesc>& stages) {
    uint64_t h = Fnv1aInit();
    Fnv1aUpdateString(h, request.name);
    if (!request.sourcePath.empty()) {
        Fnv1aUpdateString(h, NormalizePathString(request.sourcePath));
    }
    Fnv1aUpdateString(h, request.inlineSource);
    for (const auto& s : stages) {
        const auto stageVal = static_cast<uint8_t>(s.stage);
        Fnv1aUpdate(h, &stageVal, sizeof(stageVal));
        Fnv1aUpdateString(h, s.entryPoint);
    }
    for (const auto& [k, v] : request.defines) {
        Fnv1aUpdateString(h, k);
        Fnv1aUpdateString(h, v);
    }
    return h;
}

bool ComputeContentHash(
    const ShaderCompileRequest& request,
    const std::vector<ShaderStageDesc>& stages,
    const std::vector<std::filesystem::path>& deps,
    uint64_t& outHash) {
    uint64_t h = ComputeRequestKeyHash(request, stages);
    std::vector<uint8_t> bytes;
    for (const auto& dep : deps) {
        Fnv1aUpdateString(h, NormalizePathString(dep));
        if (!ReadFileBytes(dep, bytes)) {
            return false;
        }
        const uint64_t sz = bytes.size();
        Fnv1aUpdate(h, &sz, sizeof(sz));
        if (!bytes.empty()) {
            Fnv1aUpdate(h, bytes.data(), bytes.size());
        }
    }
    outHash = h;
    return true;
}

SlangStage ToSlangStage(rhi::ShaderStage stage) noexcept {
    switch (stage) {
    case rhi::ShaderStage::Vertex: return SLANG_STAGE_VERTEX;
    case rhi::ShaderStage::Fragment: return SLANG_STAGE_FRAGMENT;
    case rhi::ShaderStage::Compute: return SLANG_STAGE_COMPUTE;
    }
    return SLANG_STAGE_NONE;
}

rhi::ShaderStageFlags ToStageFlags(rhi::ShaderStage stage) noexcept {
    switch (stage) {
    case rhi::ShaderStage::Vertex: return rhi::ShaderStageFlags::Vertex;
    case rhi::ShaderStage::Fragment: return rhi::ShaderStageFlags::Fragment;
    case rhi::ShaderStage::Compute: return rhi::ShaderStageFlags::Compute;
    }
    return rhi::ShaderStageFlags::All;
}

rhi::DescriptorType MapSlangResourceToDescriptorType(slang::TypeReflection* type) noexcept {
    if (type == nullptr) {
        return rhi::DescriptorType::UniformBuffer;
    }

    switch (type->getKind()) {
    case slang::TypeReflection::Kind::ConstantBuffer:
    case slang::TypeReflection::Kind::ParameterBlock:
        return rhi::DescriptorType::UniformBuffer;
    case slang::TypeReflection::Kind::SamplerState:
        return rhi::DescriptorType::Sampler;
    case slang::TypeReflection::Kind::Resource: {
        const SlangResourceShape shape = type->getResourceShape();
        const SlangResourceShape baseShape =
            static_cast<SlangResourceShape>(shape & SLANG_RESOURCE_BASE_SHAPE_MASK);
        const SlangResourceAccess access = type->getResourceAccess();

        if ((shape & SLANG_TEXTURE_COMBINED_FLAG) != 0) {
            return rhi::DescriptorType::CombinedImageSampler;
        }
        if (baseShape == SLANG_STRUCTURED_BUFFER || baseShape == SLANG_BYTE_ADDRESS_BUFFER) {
            return rhi::DescriptorType::StorageBuffer;
        }
        if (access == SLANG_RESOURCE_ACCESS_READ_WRITE || access == SLANG_RESOURCE_ACCESS_WRITE) {
            return rhi::DescriptorType::StorageImage;
        }
        return rhi::DescriptorType::SampledImage;
    }
    case slang::TypeReflection::Kind::ShaderStorageBuffer:
        return rhi::DescriptorType::StorageBuffer;
    default:
        return rhi::DescriptorType::UniformBuffer;
    }
}

ShaderValueType MapSlangTypeToValueType(slang::TypeReflection* type) noexcept {
    if (type == nullptr) {
        return ShaderValueType::Unknown;
    }

    switch (type->getKind()) {
    case slang::TypeReflection::Kind::Scalar: {
        switch (type->getScalarType()) {
        case slang::TypeReflection::ScalarType::Bool: return ShaderValueType::Bool;
        case slang::TypeReflection::ScalarType::Int32: return ShaderValueType::Int;
        case slang::TypeReflection::ScalarType::UInt32: return ShaderValueType::Uint;
        case slang::TypeReflection::ScalarType::Float32: return ShaderValueType::Float;
        default: return ShaderValueType::Unknown;
        }
    }
    case slang::TypeReflection::Kind::Vector: {
        if (type->getScalarType() == slang::TypeReflection::ScalarType::Float32) {
            switch (type->getColumnCount()) {
            case 2u: return ShaderValueType::Vec2;
            case 3u: return ShaderValueType::Vec3;
            case 4u: return ShaderValueType::Vec4;
            default: break;
            }
        }
        return ShaderValueType::Unknown;
    }
    case slang::TypeReflection::Kind::Matrix: {
        if (type->getScalarType() == slang::TypeReflection::ScalarType::Float32) {
            if (type->getRowCount() == 3u && type->getColumnCount() == 3u) {
                return ShaderValueType::Mat3;
            }
            if (type->getRowCount() == 4u && type->getColumnCount() == 4u) {
                return ShaderValueType::Mat4;
            }
        }
        return ShaderValueType::Unknown;
    }
    case slang::TypeReflection::Kind::Resource:
        return ShaderValueType::Texture2D;
    case slang::TypeReflection::Kind::SamplerState:
        return ShaderValueType::Sampler;
    default:
        return ShaderValueType::Unknown;
    }
}

rhi::Format MapSlangTypeToVertexFormat(slang::TypeReflection* type) noexcept {
    if (type == nullptr) {
        return rhi::Format::Unknown;
    }
    const auto kind = type->getKind();
    if (kind == slang::TypeReflection::Kind::Vector &&
        type->getScalarType() == slang::TypeReflection::ScalarType::Float32) {
        switch (type->getColumnCount()) {
        case 2u: return rhi::Format::R32G32_SFLOAT;
        case 3u: return rhi::Format::R32G32B32_SFLOAT;
        case 4u: return rhi::Format::R32G32B32A32_SFLOAT;
        default: break;
        }
    }
    return rhi::Format::Unknown;
}

bool IsSystemValueSemantic(const char* semanticName) noexcept {
    if (semanticName == nullptr) {
        return false;
    }
    return (semanticName[0] == 'S' || semanticName[0] == 's') &&
           (semanticName[1] == 'V' || semanticName[1] == 'v') &&
           semanticName[2] == '_';
}

void UpsertBinding(
    std::map<uint32_t, ReflectedDescriptorSet>& sets,
    uint32_t setIndex,
    const ReflectedBinding& binding) {
    auto& set = sets[setIndex];
    set.setIndex = setIndex;
    for (auto& existing : set.bindings) {
        if (existing.binding == binding.binding) {
            existing.stageFlags = existing.stageFlags | binding.stageFlags;
            return;
        }
    }
    set.bindings.push_back(binding);
}

void ReflectParameterBlockFields(
    slang::TypeLayoutReflection* structLayout,
    uint32_t setIndex,
    uint32_t baseUniformOffset,
    uint32_t baseDescriptorBinding,
    const std::string& prefix,
    rhi::ShaderStageFlags allStageFlags,
    std::map<uint32_t, ReflectedDescriptorSet>& sets,
    std::vector<ReflectedMaterialParam>& materialParams) {
    if (structLayout == nullptr) {
        return;
    }

    const unsigned int fieldCount = structLayout->getFieldCount();
    for (unsigned int i = 0; i < fieldCount; ++i) {
        slang::VariableLayoutReflection* field = structLayout->getFieldByIndex(i);
        if (field == nullptr) {
            continue;
        }
        slang::TypeLayoutReflection* fieldTypeLayout = field->getTypeLayout();
        if (fieldTypeLayout == nullptr) {
            continue;
        }

        const char* rawName = field->getName();
        const std::string fieldName = prefix.empty()
            ? (rawName != nullptr ? std::string(rawName) : std::string("field_") + std::to_string(i))
            : (prefix + "." + (rawName != nullptr ? std::string(rawName) : std::string("field_") + std::to_string(i)));

        const auto kind = fieldTypeLayout->getKind();
        if (kind == slang::TypeReflection::Kind::Struct) {
            const uint32_t subUniformOffset =
                baseUniformOffset + static_cast<uint32_t>(field->getOffset(slang::ParameterCategory::Uniform));
            const uint32_t subBindingOffset =
                baseDescriptorBinding +
                static_cast<uint32_t>(field->getOffset(slang::ParameterCategory::DescriptorTableSlot));
            ReflectParameterBlockFields(
                fieldTypeLayout,
                setIndex,
                subUniformOffset,
                subBindingOffset,
                fieldName,
                allStageFlags,
                sets,
                materialParams);
            continue;
        }

        const size_t uniformSize = fieldTypeLayout->getSize(slang::ParameterCategory::Uniform);
        if (kind == slang::TypeReflection::Kind::Resource ||
            kind == slang::TypeReflection::Kind::SamplerState ||
            kind == slang::TypeReflection::Kind::ShaderStorageBuffer) {
            const uint32_t bindingIdx =
                baseDescriptorBinding +
                static_cast<uint32_t>(field->getOffset(slang::ParameterCategory::DescriptorTableSlot));
            const rhi::DescriptorType descType = MapSlangResourceToDescriptorType(fieldTypeLayout->getType());
            uint32_t count = 1u;
            if (fieldTypeLayout->isArray()) {
                const size_t elemCount = fieldTypeLayout->getTotalArrayElementCount();
                if (elemCount > 0u && elemCount != SLANG_UNBOUNDED_SIZE && elemCount != SLANG_UNKNOWN_SIZE) {
                    count = static_cast<uint32_t>(elemCount);
                }
            }

            UpsertBinding(
                sets,
                setIndex,
                ReflectedBinding{
                    .set = setIndex,
                    .binding = bindingIdx,
                    .name = fieldName,
                    .descriptorType = descType,
                    .count = count,
                    .stageFlags = allStageFlags,
                    .bindingFlags = rhi::DescriptorBindingFlags::None,
                });

            ReflectedMaterialParam mp{};
            mp.name = fieldName;
            mp.type = (descType == rhi::DescriptorType::Sampler)
                ? ShaderValueType::Sampler
                : ShaderValueType::Texture2D;
            mp.set = setIndex;
            mp.binding = bindingIdx;
            materialParams.push_back(std::move(mp));
        } else if (uniformSize > 0u && uniformSize != SLANG_UNKNOWN_SIZE && uniformSize != SLANG_UNBOUNDED_SIZE) {
            const uint32_t byteOffset =
                baseUniformOffset + static_cast<uint32_t>(field->getOffset(slang::ParameterCategory::Uniform));
            ReflectedMaterialParam mp{};
            mp.name = fieldName;
            mp.type = MapSlangTypeToValueType(fieldTypeLayout->getType());
            mp.set = setIndex;
            mp.binding = 0u;
            mp.byteOffset = byteOffset;
            mp.byteSize = static_cast<uint32_t>(uniformSize);
            materialParams.push_back(std::move(mp));
        }
    }
}

void CollectVertexInputsRecursive(
    slang::VariableLayoutReflection* varLayout,
    uint32_t baseLocation,
    std::vector<ReflectedVertexInput>& outInputs) {
    if (varLayout == nullptr) {
        return;
    }
    slang::TypeLayoutReflection* typeLayout = varLayout->getTypeLayout();
    if (typeLayout == nullptr) {
        return;
    }

    if (typeLayout->getKind() == slang::TypeReflection::Kind::Struct) {
        const uint32_t structLocOffset =
            baseLocation + static_cast<uint32_t>(varLayout->getOffset(slang::ParameterCategory::VaryingInput));
        const unsigned int fieldCount = typeLayout->getFieldCount();
        for (unsigned int i = 0; i < fieldCount; ++i) {
            CollectVertexInputsRecursive(typeLayout->getFieldByIndex(i), structLocOffset, outInputs);
        }
        return;
    }

    const char* semantic = varLayout->getSemanticName();
    if (IsSystemValueSemantic(semantic)) {
        return;
    }

    const rhi::Format format = MapSlangTypeToVertexFormat(typeLayout->getType());
    if (format == rhi::Format::Unknown) {
        return;
    }

    const uint32_t location =
        baseLocation + static_cast<uint32_t>(varLayout->getOffset(slang::ParameterCategory::VaryingInput));

    ReflectedVertexInput vi{};
    vi.location = location;
    vi.name = varLayout->getName() != nullptr ? varLayout->getName() : "";
    vi.semanticName = semantic != nullptr ? semantic : "";
    vi.semanticIndex = static_cast<uint32_t>(varLayout->getSemanticIndex());
    vi.format = format;
    outInputs.push_back(std::move(vi));
}

ShaderReflection ExtractReflection(
    slang::ProgramLayout* programLayout,
    const std::vector<ShaderStageDesc>& stages) {
    ShaderReflection reflection{};
    if (programLayout == nullptr) {
        return reflection;
    }

    rhi::ShaderStageFlags allStageFlags = rhi::ShaderStageFlags::None;
    for (const auto& s : stages) {
        allStageFlags = allStageFlags | ToStageFlags(s.stage);
    }
    if (allStageFlags == rhi::ShaderStageFlags::None) {
        allStageFlags = rhi::ShaderStageFlags::All;
    }

    std::map<uint32_t, ReflectedDescriptorSet> sets;

    const unsigned paramCount = programLayout->getParameterCount();
    for (unsigned i = 0; i < paramCount; ++i) {
        slang::VariableLayoutReflection* param = programLayout->getParameterByIndex(i);
        if (param == nullptr) {
            continue;
        }
        slang::TypeLayoutReflection* typeLayout = param->getTypeLayout();
        if (typeLayout == nullptr) {
            continue;
        }

        const std::string paramName = param->getName() != nullptr ? param->getName() : "";
        const auto kind = typeLayout->getKind();
        const auto category = param->getCategory();

        // Push constants
        if (category == slang::ParameterCategory::PushConstantBuffer) {
            slang::TypeLayoutReflection* elemLayout = typeLayout->getElementTypeLayout();
            const size_t pcSize = elemLayout != nullptr
                ? elemLayout->getSize(slang::ParameterCategory::Uniform)
                : typeLayout->getSize(slang::ParameterCategory::Uniform);
            if (pcSize > 0u && pcSize != SLANG_UNKNOWN_SIZE && pcSize != SLANG_UNBOUNDED_SIZE) {
                reflection.pushConstantRanges.push_back(ReflectedPushConstantRange{
                    .name = paramName,
                    .offset = static_cast<uint32_t>(param->getOffset(slang::ParameterCategory::PushConstantBuffer)),
                    .size = static_cast<uint32_t>(pcSize),
                    .stageFlags = allStageFlags,
                });
            }
            continue;
        }

        // ParameterBlock<T> (e.g., Set 2 Per-Material)
        if (kind == slang::TypeReflection::Kind::ParameterBlock) {
            uint32_t space = static_cast<uint32_t>(
                param->getBindingSpace(slang::ParameterCategory::SubElementRegisterSpace) +
                param->getOffset(slang::ParameterCategory::SubElementRegisterSpace));
            if (space == 0u) {
                const uint32_t fallbackSpace = param->getBindingSpace();
                if (fallbackSpace != 0u) {
                    space = fallbackSpace;
                }
            }

            slang::TypeLayoutReflection* elemTypeLayout = typeLayout->getElementTypeLayout();
            // Slang's ParameterBlock element field DescriptorTableSlot offsets already account for
            // any implicit container uniform buffer at binding 0 within the ParameterBlock's space.
            uint32_t baseBinding = 0u;
            if (auto* containerVar = typeLayout->getContainerVarLayout()) {
                baseBinding = static_cast<uint32_t>(
                    containerVar->getOffset(slang::ParameterCategory::DescriptorTableSlot));
            }

            if (elemTypeLayout != nullptr) {
                const size_t uniformSize = elemTypeLayout->getSize(slang::ParameterCategory::Uniform);
                if (uniformSize > 0u && uniformSize != SLANG_UNKNOWN_SIZE && uniformSize != SLANG_UNBOUNDED_SIZE) {
                    uint32_t uboBinding = 0u;
                    if (auto* containerVar = typeLayout->getContainerVarLayout()) {
                        uboBinding = static_cast<uint32_t>(
                            containerVar->getOffset(slang::ParameterCategory::DescriptorTableSlot));
                    }
                    UpsertBinding(
                        sets,
                        space,
                        ReflectedBinding{
                            .set = space,
                            .binding = uboBinding,
                            .name = paramName + "_Uniforms",
                            .descriptorType = rhi::DescriptorType::UniformBuffer,
                            .count = 1u,
                            .stageFlags = allStageFlags,
                            .bindingFlags = rhi::DescriptorBindingFlags::None,
                        });
                    if (space == 2u || !reflection.hasMaterialUniformBuffer) {
                        reflection.hasMaterialUniformBuffer = true;
                        reflection.materialUniformSet = space;
                        reflection.materialUniformBinding = uboBinding;
                        reflection.materialUniformBufferSize = static_cast<uint32_t>(uniformSize);
                    }
                }

                ReflectParameterBlockFields(
                    elemTypeLayout,
                    space,
                    0u,
                    baseBinding,
                    "",
                    allStageFlags,
                    sets,
                    reflection.materialParams);
            }
            continue;
        }

        // Regular descriptor bindings (Set 0 / Set 1 / etc.)
        const uint32_t setIndex = param->getBindingSpace();
        const uint32_t bindingIndex = param->getBindingIndex();
        const rhi::DescriptorType descType = MapSlangResourceToDescriptorType(typeLayout->getType());
        uint32_t count = 1u;
        rhi::DescriptorBindingFlags bindingFlags = rhi::DescriptorBindingFlags::None;
        if (typeLayout->isArray()) {
            const size_t elemCount = typeLayout->getTotalArrayElementCount();
            if (elemCount == SLANG_UNBOUNDED_SIZE) {
                count = 0u;
                bindingFlags = rhi::DescriptorBindingFlags::PartiallyBound |
                               rhi::DescriptorBindingFlags::UpdateAfterBind |
                               rhi::DescriptorBindingFlags::VariableDescriptorCount;
                sets[setIndex].hasUpdateAfterBind = true;
            } else if (elemCount > 0u && elemCount != SLANG_UNKNOWN_SIZE) {
                count = static_cast<uint32_t>(elemCount);
            }
        }

        UpsertBinding(
            sets,
            setIndex,
            ReflectedBinding{
                .set = setIndex,
                .binding = bindingIndex,
                .name = paramName,
                .descriptorType = descType,
                .count = count,
                .stageFlags = allStageFlags,
                .bindingFlags = bindingFlags,
            });
    }

    // Sort sets and bindings deterministically
    for (auto& [setIdx, set] : sets) {
        std::sort(set.bindings.begin(), set.bindings.end(), [](const ReflectedBinding& a, const ReflectedBinding& b) {
            return a.binding < b.binding;
        });
        reflection.descriptorSets.push_back(std::move(set));
    }

    // Extract Vertex Entry Point inputs
    const SlangUInt epCount = programLayout->getEntryPointCount();
    for (SlangUInt i = 0; i < epCount; ++i) {
        slang::EntryPointReflection* ep = programLayout->getEntryPointByIndex(i);
        if (ep == nullptr || ep->getStage() != SLANG_STAGE_VERTEX) {
            continue;
        }
        const unsigned epParamCount = ep->getParameterCount();
        for (unsigned p = 0; p < epParamCount; ++p) {
            CollectVertexInputsRecursive(ep->getParameterByIndex(p), 0u, reflection.vertexInputs);
        }
        break;
    }

    std::sort(
        reflection.vertexInputs.begin(),
        reflection.vertexInputs.end(),
        [](const ReflectedVertexInput& a, const ReflectedVertexInput& b) {
            return a.location < b.location;
        });

    return reflection;
}

// Binary cache helpers
void WriteU32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 8u) & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 16u) & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 24u) & 0xFFu));
}

void WriteU64(std::vector<uint8_t>& out, uint64_t v) {
    WriteU32(out, static_cast<uint32_t>(v & 0xFFFFFFFFull));
    WriteU32(out, static_cast<uint32_t>((v >> 32u) & 0xFFFFFFFFull));
}

void WriteStr(std::vector<uint8_t>& out, std::string_view s) {
    WriteU32(out, static_cast<uint32_t>(s.size()));
    out.insert(out.end(), s.begin(), s.end());
}

struct CacheReader {
    std::span<const uint8_t> data;
    size_t pos = 0;

    bool ReadU32(uint32_t& out) noexcept {
        if (pos + 4u > data.size()) {
            return false;
        }
        out = static_cast<uint32_t>(data[pos]) |
              (static_cast<uint32_t>(data[pos + 1u]) << 8u) |
              (static_cast<uint32_t>(data[pos + 2u]) << 16u) |
              (static_cast<uint32_t>(data[pos + 3u]) << 24u);
        pos += 4u;
        return true;
    }

    bool ReadU64(uint64_t& out) noexcept {
        uint32_t lo = 0;
        uint32_t hi = 0;
        if (!ReadU32(lo) || !ReadU32(hi)) {
            return false;
        }
        out = static_cast<uint64_t>(lo) | (static_cast<uint64_t>(hi) << 32u);
        return true;
    }

    bool ReadStr(std::string& out) {
        uint32_t len = 0;
        if (!ReadU32(len) || pos + len > data.size()) {
            return false;
        }
        out.assign(reinterpret_cast<const char*>(data.data() + pos), len);
        pos += len;
        return true;
    }
};

bool WriteDiskCache(const std::filesystem::path& cachePath, const ShaderCompileResult& result) {
    std::vector<uint8_t> buf;
    WriteU32(buf, kCacheFileMagic);
    WriteU32(buf, kCacheFileVersion);
    WriteU64(buf, result.sourceHash);

    WriteU32(buf, static_cast<uint32_t>(result.dependencyFiles.size()));
    for (const auto& dep : result.dependencyFiles) {
        WriteStr(buf, NormalizePathString(dep));
    }

    WriteU32(buf, static_cast<uint32_t>(result.stages.size()));
    for (const auto& stage : result.stages) {
        WriteU32(buf, static_cast<uint32_t>(stage.stage));
        WriteStr(buf, stage.entryPoint);
        WriteU32(buf, static_cast<uint32_t>(stage.spirv.size()));
        const size_t byteSize = stage.spirv.size() * sizeof(uint32_t);
        const size_t oldSize = buf.size();
        buf.resize(oldSize + byteSize);
        if (byteSize > 0u) {
            std::memcpy(buf.data() + oldSize, stage.spirv.data(), byteSize);
        }
    }

    std::vector<uint8_t> reflBytes;
    result.reflection.Serialize(reflBytes);
    WriteU32(buf, static_cast<uint32_t>(reflBytes.size()));
    buf.insert(buf.end(), reflBytes.begin(), reflBytes.end());

    std::error_code ec;
    std::filesystem::create_directories(cachePath.parent_path(), ec);
    std::ofstream out(cachePath, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
        return false;
    }
    out.write(reinterpret_cast<const char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
    return out.good();
}

bool TryReadDiskCache(
    const std::filesystem::path& cachePath,
    const ShaderCompileRequest& request,
    const std::vector<ShaderStageDesc>& stages,
    ShaderCompileResult& outResult) {
    std::vector<uint8_t> raw;
    if (!ReadFileBytes(cachePath, raw)) {
        return false;
    }

    CacheReader reader{raw, 0u};
    uint32_t magic = 0;
    uint32_t version = 0;
    uint64_t storedHash = 0;
    if (!reader.ReadU32(magic) || !reader.ReadU32(version) ||
        magic != kCacheFileMagic || version != kCacheFileVersion ||
        !reader.ReadU64(storedHash)) {
        return false;
    }

    uint32_t depCount = 0;
    if (!reader.ReadU32(depCount)) {
        return false;
    }
    std::vector<std::filesystem::path> deps;
    deps.reserve(depCount);
    for (uint32_t i = 0; i < depCount; ++i) {
        std::string depStr;
        if (!reader.ReadStr(depStr)) {
            return false;
        }
        deps.emplace_back(depStr);
    }

    uint64_t currentHash = 0;
    if (!ComputeContentHash(request, stages, deps, currentHash) || currentHash != storedHash) {
        return false; // Dependency missing or modified -> invalidate cache!
    }

    uint32_t stageCount = 0;
    if (!reader.ReadU32(stageCount)) {
        return false;
    }
    std::vector<CompiledShaderStage> compiledStages;
    compiledStages.resize(stageCount);
    for (auto& st : compiledStages) {
        uint32_t stageEnum = 0;
        uint32_t wordCount = 0;
        if (!reader.ReadU32(stageEnum) || !reader.ReadStr(st.entryPoint) || !reader.ReadU32(wordCount)) {
            return false;
        }
        const size_t byteSize = static_cast<size_t>(wordCount) * sizeof(uint32_t);
        if (reader.pos + byteSize > reader.data.size()) {
            return false;
        }
        st.stage = static_cast<rhi::ShaderStage>(stageEnum);
        st.spirv.resize(wordCount);
        if (byteSize > 0u) {
            std::memcpy(st.spirv.data(), reader.data.data() + reader.pos, byteSize);
            reader.pos += byteSize;
        }
    }

    uint32_t reflByteSize = 0;
    if (!reader.ReadU32(reflByteSize) || reader.pos + reflByteSize > reader.data.size()) {
        return false;
    }
    ShaderReflection refl{};
    if (!ShaderReflection::Deserialize(
            std::span<const uint8_t>(reader.data.data() + reader.pos, reflByteSize),
            refl)) {
        return false;
    }

    outResult.success = true;
    outResult.fromDiskCache = true;
    outResult.name = request.name;
    outResult.stages = std::move(compiledStages);
    outResult.reflection = std::move(refl);
    outResult.dependencyFiles = std::move(deps);
    outResult.sourceHash = storedHash;
    return true;
}

} // namespace

struct ShaderCompiler::Impl {
    ShaderCompilerConfig config;
    Slang::ComPtr<slang::IGlobalSession> globalSession;
    std::mutex mutex;
    uint64_t cacheHits = 0;
    uint64_t cacheMisses = 0;

    void EmitDiagnostic(rhi::DiagnosticSeverity severity, std::string_view message) const {
        if (config.diagnostics != nullptr) {
            config.diagnostics->Emit(rhi::DiagnosticSubsystem::Shader, severity, message);
        }
    }

    bool EnsureGlobalSession() {
        if (globalSession) {
            return true;
        }
        const SlangResult res = slang::createGlobalSession(globalSession.writeRef());
        if (SLANG_FAILED(res) || !globalSession) {
            EmitDiagnostic(rhi::DiagnosticSeverity::Error, "Failed to create Slang global session");
            return false;
        }
        return true;
    }
};

ShaderCompiler::ShaderCompiler(const ShaderCompilerConfig& config)
    : impl_(std::make_unique<Impl>()) {
    impl_->config = config;
}

ShaderCompiler::~ShaderCompiler() = default;
ShaderCompiler::ShaderCompiler(ShaderCompiler&&) noexcept = default;
ShaderCompiler& ShaderCompiler::operator=(ShaderCompiler&&) noexcept = default;

void ShaderCompiler::AddSearchPath(const std::filesystem::path& path) {
    std::scoped_lock lock(impl_->mutex);
    impl_->config.searchPaths.push_back(path);
}

void ShaderCompiler::SetCacheDirectory(const std::filesystem::path& path) {
    std::scoped_lock lock(impl_->mutex);
    impl_->config.cacheDirectory = path;
}

uint64_t ShaderCompiler::GetCacheHitCount() const noexcept {
    return impl_->cacheHits;
}

uint64_t ShaderCompiler::GetCacheMissCount() const noexcept {
    return impl_->cacheMisses;
}

ShaderCompileResult ShaderCompiler::CompileErrorFallback() {
    ShaderCompileRequest req{};
    req.name = "ErrorFallback";
    req.inlineSource = std::string(kErrorFallbackSlangSource);
    req.stages = {
        {rhi::ShaderStage::Vertex, "vsMain"},
        {rhi::ShaderStage::Fragment, "fsMain"},
    };
    ShaderCompileResult res = Compile(req);
    res.isErrorFallback = true;
    return res;
}

ShaderCompileResult ShaderCompiler::Compile(const ShaderCompileRequest& request) {
    std::scoped_lock lock(impl_->mutex);

    ShaderCompileResult result{};
    result.name = request.name.empty() ? request.sourcePath.stem().string() : request.name;

    const std::vector<ShaderStageDesc> stages = ResolveStages(request);

    // 1. Check disk cache if enabled and backed by a source path (or inline)
    std::filesystem::path cachePath;
    const bool useCache = impl_->config.enableDiskCache && !impl_->config.cacheDirectory.empty();
    if (useCache) {
        const uint64_t keyHash = ComputeRequestKeyHash(request, stages);
        cachePath = impl_->config.cacheDirectory /
                    (SanitizeFilename(result.name) + "_" + ToHexString(keyHash) + ".scache");
        if (TryReadDiskCache(cachePath, request, stages, result)) {
            ++impl_->cacheHits;
            return result;
        }
    }

    ++impl_->cacheMisses;

    if (!impl_->EnsureGlobalSession()) {
        result.diagnostics = "Failed to initialize Slang global session";
        return result;
    }

    // 2. Build Slang session for SPIR-V 1.5
    slang::TargetDesc targetDesc{};
    targetDesc.format = SLANG_SPIRV;
    targetDesc.profile = impl_->globalSession->findProfile("spirv_1_5");

    std::vector<slang::CompilerOptionEntry> compilerOptions;
    slang::CompilerOptionEntry emitSpirvDirectly{};
    emitSpirvDirectly.name = slang::CompilerOptionName::EmitSpirvDirectly;
    emitSpirvDirectly.value.kind = slang::CompilerOptionValueKind::Int;
    emitSpirvDirectly.value.intValue0 = 1;
    compilerOptions.push_back(emitSpirvDirectly);

    slang::CompilerOptionEntry useEntryPointName{};
    useEntryPointName.name = slang::CompilerOptionName::VulkanUseEntryPointName;
    useEntryPointName.value.kind = slang::CompilerOptionValueKind::Int;
    useEntryPointName.value.intValue0 = 1;
    compilerOptions.push_back(useEntryPointName);

    targetDesc.compilerOptionEntries = compilerOptions.data();
    targetDesc.compilerOptionEntryCount = static_cast<uint32_t>(compilerOptions.size());

    std::vector<std::string> searchPathStrings;
    searchPathStrings.reserve(impl_->config.searchPaths.size() + request.searchPaths.size() + 1u);
    if (!request.sourcePath.empty() && request.sourcePath.has_parent_path()) {
        searchPathStrings.push_back(request.sourcePath.parent_path().string());
    }
    for (const auto& p : request.searchPaths) {
        searchPathStrings.push_back(p.string());
    }
    for (const auto& p : impl_->config.searchPaths) {
        searchPathStrings.push_back(p.string());
    }

    std::vector<const char*> searchPathPtrs;
    searchPathPtrs.reserve(searchPathStrings.size());
    for (const auto& s : searchPathStrings) {
        searchPathPtrs.push_back(s.c_str());
    }

    std::vector<slang::PreprocessorMacroDesc> macros;
    macros.reserve(request.defines.size());
    for (const auto& [k, v] : request.defines) {
        macros.push_back(slang::PreprocessorMacroDesc{k.c_str(), v.c_str()});
    }

    slang::SessionDesc sessionDesc{};
    sessionDesc.targets = &targetDesc;
    sessionDesc.targetCount = 1;
    sessionDesc.defaultMatrixLayoutMode = SLANG_MATRIX_LAYOUT_COLUMN_MAJOR;
    sessionDesc.searchPaths = searchPathPtrs.empty() ? nullptr : searchPathPtrs.data();
    sessionDesc.searchPathCount = static_cast<SlangInt>(searchPathPtrs.size());
    sessionDesc.preprocessorMacros = macros.empty() ? nullptr : macros.data();
    sessionDesc.preprocessorMacroCount = static_cast<SlangInt>(macros.size());

    Slang::ComPtr<slang::ISession> session;
    if (SLANG_FAILED(impl_->globalSession->createSession(sessionDesc, session.writeRef())) || !session) {
        result.diagnostics = "Failed to create Slang session";
        impl_->EmitDiagnostic(rhi::DiagnosticSeverity::Error, result.diagnostics);
        return result;
    }

    auto appendBlobDiagnostics = [&](slang::IBlob* blob) {
        if (blob != nullptr && blob->getBufferSize() > 0u) {
            if (!result.diagnostics.empty() && result.diagnostics.back() != '\n') {
                result.diagnostics.push_back('\n');
            }
            result.diagnostics.append(
                static_cast<const char*>(blob->getBufferPointer()),
                blob->getBufferSize());
        }
    };

    // 3. Load main module
    Slang::ComPtr<slang::IBlob> diagBlob;
    slang::IModule* mainModule = nullptr;
    if (!request.inlineSource.empty()) {
        const std::string virtualPath = request.sourcePath.empty()
            ? (result.name + ".slang")
            : request.sourcePath.string();
        mainModule = session->loadModuleFromSourceString(
            result.name.c_str(),
            virtualPath.c_str(),
            request.inlineSource.c_str(),
            diagBlob.writeRef());
    } else {
        std::vector<uint8_t> sourceBytes;
        if (!ReadFileBytes(request.sourcePath, sourceBytes)) {
            result.diagnostics = "Failed to read shader source file: " + request.sourcePath.string();
            impl_->EmitDiagnostic(rhi::DiagnosticSeverity::Error, result.diagnostics);
            return result;
        }
        std::string sourceText(reinterpret_cast<const char*>(sourceBytes.data()), sourceBytes.size());
        const std::string modulePath = NormalizePathString(request.sourcePath);
        mainModule = session->loadModuleFromSourceString(
            result.name.c_str(),
            modulePath.c_str(),
            sourceText.c_str(),
            diagBlob.writeRef());
    }
    appendBlobDiagnostics(diagBlob);

    if (mainModule == nullptr) {
        if (result.diagnostics.empty()) {
            result.diagnostics = "Slang failed to load module: " + result.name;
        }
        impl_->EmitDiagnostic(rhi::DiagnosticSeverity::Error, result.diagnostics);
        return result;
    }

    // 4. Find entry points & compose program
    std::vector<Slang::ComPtr<slang::IEntryPoint>> entryPoints;
    std::vector<slang::IComponentType*> components;
    components.push_back(mainModule);

    for (const auto& st : stages) {
        Slang::ComPtr<slang::IEntryPoint> ep;
        Slang::ComPtr<slang::IBlob> epDiag;
        const SlangResult epRes = mainModule->findAndCheckEntryPoint(
            st.entryPoint.c_str(),
            ToSlangStage(st.stage),
            ep.writeRef(),
            epDiag.writeRef());
        appendBlobDiagnostics(epDiag);
        if (SLANG_FAILED(epRes) || !ep) {
            result.diagnostics += "\nFailed to find entry point '" + st.entryPoint + "' in " + result.name;
            impl_->EmitDiagnostic(rhi::DiagnosticSeverity::Error, result.diagnostics);
            return result;
        }
        components.push_back(ep.get());
        entryPoints.push_back(std::move(ep));
    }

    Slang::ComPtr<slang::IComponentType> composite;
    {
        Slang::ComPtr<slang::IBlob> compDiag;
        const SlangResult compRes = session->createCompositeComponentType(
            components.data(),
            static_cast<SlangInt>(components.size()),
            composite.writeRef(),
            compDiag.writeRef());
        appendBlobDiagnostics(compDiag);
        if (SLANG_FAILED(compRes) || !composite) {
            impl_->EmitDiagnostic(rhi::DiagnosticSeverity::Error, result.diagnostics);
            return result;
        }
    }

    Slang::ComPtr<slang::IComponentType> linked;
    {
        Slang::ComPtr<slang::IBlob> linkDiag;
        const SlangResult linkRes = composite->link(linked.writeRef(), linkDiag.writeRef());
        appendBlobDiagnostics(linkDiag);
        if (SLANG_FAILED(linkRes) || !linked) {
            impl_->EmitDiagnostic(rhi::DiagnosticSeverity::Error, result.diagnostics);
            return result;
        }
    }

    // 5. Extract SPIR-V for each entry point
    result.stages.reserve(stages.size());
    for (size_t i = 0; i < stages.size(); ++i) {
        Slang::ComPtr<slang::IBlob> spirvBlob;
        Slang::ComPtr<slang::IBlob> codeDiag;
        const SlangResult codeRes = linked->getEntryPointCode(
            static_cast<SlangInt>(i),
            0,
            spirvBlob.writeRef(),
            codeDiag.writeRef());
        appendBlobDiagnostics(codeDiag);
        if (SLANG_FAILED(codeRes) || !spirvBlob || spirvBlob->getBufferSize() == 0u ||
            (spirvBlob->getBufferSize() % sizeof(uint32_t)) != 0u) {
            result.diagnostics += "\nFailed to generate SPIR-V for entry point '" + stages[i].entryPoint + "'";
            impl_->EmitDiagnostic(rhi::DiagnosticSeverity::Error, result.diagnostics);
            return result;
        }

        CompiledShaderStage compiledStage{};
        compiledStage.stage = stages[i].stage;
        compiledStage.entryPoint = stages[i].entryPoint;
        const size_t wordCount = spirvBlob->getBufferSize() / sizeof(uint32_t);
        compiledStage.spirv.resize(wordCount);
        std::memcpy(compiledStage.spirv.data(), spirvBlob->getBufferPointer(), spirvBlob->getBufferSize());
        result.stages.push_back(std::move(compiledStage));
    }

    // 6. Extract graphics-API-agnostic ShaderReflection
    Slang::ComPtr<slang::IBlob> layoutDiag;
    slang::ProgramLayout* programLayout = linked->getLayout(0, layoutDiag.writeRef());
    appendBlobDiagnostics(layoutDiag);
    if (programLayout == nullptr) {
        result.diagnostics += "\nFailed to extract Slang ProgramLayout for " + result.name;
        impl_->EmitDiagnostic(rhi::DiagnosticSeverity::Error, result.diagnostics);
        return result;
    }
    result.reflection = ExtractReflection(programLayout, stages);

    // 7. Collect all dependency files across every loaded module in the session (including imports!)
    std::set<std::string> uniqueDeps;
    if (!request.sourcePath.empty() && std::filesystem::exists(request.sourcePath)) {
        uniqueDeps.insert(NormalizePathString(request.sourcePath));
    }
    const SlangInt loadedModuleCount = session->getLoadedModuleCount();
    for (SlangInt m = 0; m < loadedModuleCount; ++m) {
        slang::IModule* mod = session->getLoadedModule(m);
        if (mod == nullptr) {
            continue;
        }
        if (const char* modPath = mod->getFilePath(); modPath != nullptr && modPath[0] != '\0') {
            std::filesystem::path p(modPath);
            if (std::filesystem::exists(p)) {
                uniqueDeps.insert(NormalizePathString(p));
            }
        }
        const SlangInt32 depCount = mod->getDependencyFileCount();
        for (SlangInt32 d = 0; d < depCount; ++d) {
            if (const char* depPath = mod->getDependencyFilePath(d); depPath != nullptr && depPath[0] != '\0') {
                std::filesystem::path p(depPath);
                if (std::filesystem::exists(p)) {
                    uniqueDeps.insert(NormalizePathString(p));
                }
            }
        }
    }
    for (const auto& depStr : uniqueDeps) {
        result.dependencyFiles.emplace_back(depStr);
    }

    // 8. Compute content hash & write disk cache
    uint64_t contentHash = 0;
    if (!ComputeContentHash(request, stages, result.dependencyFiles, contentHash)) {
        contentHash = ComputeRequestKeyHash(request, stages);
    }
    result.sourceHash = contentHash;
    result.success = true;

    if (useCache) {
        WriteDiskCache(cachePath, result);
    }

    return result;
}

} // namespace renderer
