#include <renderer/shader/shader_reflection.hpp>

#include <algorithm>
#include <cctype>
#include <cstring>

namespace renderer {

namespace {

constexpr uint32_t kReflectionMagic = 0x52464C31u; // 'RFL1'
constexpr uint32_t kReflectionVersion = 1u;

void AppendU8(std::vector<uint8_t>& out, uint8_t value) {
    out.push_back(value);
}

void AppendU16(std::vector<uint8_t>& out, uint16_t value) {
    out.push_back(static_cast<uint8_t>(value & 0xFFu));
    out.push_back(static_cast<uint8_t>((value >> 8u) & 0xFFu));
}

void AppendU32(std::vector<uint8_t>& out, uint32_t value) {
    out.push_back(static_cast<uint8_t>(value & 0xFFu));
    out.push_back(static_cast<uint8_t>((value >> 8u) & 0xFFu));
    out.push_back(static_cast<uint8_t>((value >> 16u) & 0xFFu));
    out.push_back(static_cast<uint8_t>((value >> 24u) & 0xFFu));
}

void AppendString(std::vector<uint8_t>& out, std::string_view str) {
    AppendU32(out, static_cast<uint32_t>(str.size()));
    out.insert(out.end(), str.begin(), str.end());
}

class ByteReader {
public:
    explicit ByteReader(std::span<const uint8_t> data) noexcept : data_(data) {}

    bool ReadU8(uint8_t& out) noexcept {
        if (offset_ + 1u > data_.size()) {
            return false;
        }
        out = data_[offset_++];
        return true;
    }

    bool ReadU16(uint16_t& out) noexcept {
        if (offset_ + 2u > data_.size()) {
            return false;
        }
        out = static_cast<uint16_t>(data_[offset_]) |
              static_cast<uint16_t>(static_cast<uint16_t>(data_[offset_ + 1u]) << 8u);
        offset_ += 2u;
        return true;
    }

    bool ReadU32(uint32_t& out) noexcept {
        if (offset_ + 4u > data_.size()) {
            return false;
        }
        out = static_cast<uint32_t>(data_[offset_]) |
              (static_cast<uint32_t>(data_[offset_ + 1u]) << 8u) |
              (static_cast<uint32_t>(data_[offset_ + 2u]) << 16u) |
              (static_cast<uint32_t>(data_[offset_ + 3u]) << 24u);
        offset_ += 4u;
        return true;
    }

    bool ReadString(std::string& out) {
        uint32_t len = 0;
        if (!ReadU32(len) || offset_ + len > data_.size()) {
            return false;
        }
        out.assign(reinterpret_cast<const char*>(data_.data() + offset_), len);
        offset_ += len;
        return true;
    }

private:
    std::span<const uint8_t> data_;
    size_t offset_ = 0;
};

std::string ToUpperAscii(std::string_view input) {
    std::string out(input);
    for (char& ch : out) {
        ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    }
    return out;
}

} // namespace

std::string_view ToString(ShaderValueType type) noexcept {
    switch (type) {
    case ShaderValueType::Unknown: return "Unknown";
    case ShaderValueType::Bool: return "Bool";
    case ShaderValueType::Int: return "Int";
    case ShaderValueType::Uint: return "Uint";
    case ShaderValueType::Float: return "Float";
    case ShaderValueType::Vec2: return "Vec2";
    case ShaderValueType::Vec3: return "Vec3";
    case ShaderValueType::Vec4: return "Vec4";
    case ShaderValueType::Mat3: return "Mat3";
    case ShaderValueType::Mat4: return "Mat4";
    case ShaderValueType::Texture2D: return "Texture2D";
    case ShaderValueType::Sampler: return "Sampler";
    }
    return "Unknown";
}

const ReflectedBinding* ReflectedDescriptorSet::FindBinding(uint32_t bindingIndex) const noexcept {
    for (const auto& b : bindings) {
        if (b.binding == bindingIndex) {
            return &b;
        }
    }
    return nullptr;
}

const ReflectedBinding* ReflectedDescriptorSet::FindBindingByName(std::string_view name) const noexcept {
    for (const auto& b : bindings) {
        if (b.name == name) {
            return &b;
        }
    }
    return nullptr;
}

const ReflectedDescriptorSet* ShaderReflection::FindSet(uint32_t setIndex) const noexcept {
    for (const auto& set : descriptorSets) {
        if (set.setIndex == setIndex) {
            return &set;
        }
    }
    return nullptr;
}

const ReflectedMaterialParam* ShaderReflection::FindMaterialParam(std::string_view name) const noexcept {
    for (const auto& param : materialParams) {
        if (param.name == name) {
            return &param;
        }
    }
    return nullptr;
}

rhi::DescriptorSetLayoutDesc ShaderReflection::BuildDescriptorSetLayoutDesc(
    uint32_t setIndex,
    std::string_view debugName) const {
    rhi::DescriptorSetLayoutDesc desc{};
    desc.debugName = debugName;
    const ReflectedDescriptorSet* set = FindSet(setIndex);
    if (set == nullptr) {
        return desc;
    }

    desc.updateAfterBindPool = set->hasUpdateAfterBind;
    desc.bindings.reserve(set->bindings.size());
    for (const auto& b : set->bindings) {
        rhi::DescriptorBindingDesc rhiBinding{};
        rhiBinding.binding = b.binding;
        rhiBinding.type = b.descriptorType;
        rhiBinding.count = b.count;
        rhiBinding.stageFlags = b.stageFlags;
        rhiBinding.flags = b.bindingFlags;
        desc.bindings.push_back(rhiBinding);
    }
    return desc;
}

bool ShaderReflection::ValidateGltfVertexInputs(std::vector<std::string>* outErrors) const {
    if (vertexInputs.empty()) {
        return true; // Fullscreen pass or vertex-pulling shader
    }

    bool valid = true;
    auto reportError = [&](std::string msg) {
        valid = false;
        if (outErrors != nullptr) {
            outErrors->push_back(std::move(msg));
        }
    };

    for (const auto& input : vertexInputs) {
        const std::string semantic = ToUpperAscii(input.semanticName);
        switch (input.location) {
        case 0u:
            if (input.format != rhi::Format::R32G32B32_SFLOAT) {
                reportError("Vertex location 0 (POSITION) must have format R32G32B32_SFLOAT");
            }
            if (!semantic.empty() && semantic != "POSITION") {
                reportError("Vertex location 0 expected semantic POSITION, got " + input.semanticName);
            }
            break;
        case 1u:
            if (input.format != rhi::Format::R32G32B32_SFLOAT) {
                reportError("Vertex location 1 (NORMAL) must have format R32G32B32_SFLOAT");
            }
            if (!semantic.empty() && semantic != "NORMAL") {
                reportError("Vertex location 1 expected semantic NORMAL, got " + input.semanticName);
            }
            break;
        case 2u:
            if (input.format != rhi::Format::R32G32B32A32_SFLOAT) {
                reportError("Vertex location 2 (TANGENT) must have format R32G32B32A32_SFLOAT");
            }
            if (!semantic.empty() && semantic != "TANGENT") {
                reportError("Vertex location 2 expected semantic TANGENT, got " + input.semanticName);
            }
            break;
        case 3u:
            if (input.format != rhi::Format::R32G32_SFLOAT) {
                reportError("Vertex location 3 (TEXCOORD0) must have format R32G32_SFLOAT");
            }
            if (!semantic.empty() && semantic != "TEXCOORD" && semantic != "TEXCOORD0") {
                reportError("Vertex location 3 expected semantic TEXCOORD0, got " + input.semanticName);
            }
            break;
        default:
            reportError("Unexpected glTF vertex input location " + std::to_string(input.location));
            break;
        }
    }

    return valid;
}

void ShaderReflection::BuildGltfVertexInputLayout(
    std::vector<rhi::VertexBindingDesc>& outBindings,
    std::vector<rhi::VertexAttributeDesc>& outAttributes) const {
    outBindings.clear();
    outAttributes.clear();
    if (vertexInputs.empty()) {
        return;
    }

    // Standard interleaved glTF vertex struct (ADR-0005):
    // float3 position (offset 0), float3 normal (offset 12), float4 tangent (offset 24), float2 uv0 (offset 40), stride 48.
    constexpr uint32_t kGltfVertexStride = 48u;
    outBindings.push_back(rhi::VertexBindingDesc{
        .binding = 0u,
        .stride = kGltfVertexStride,
        .inputRate = rhi::VertexInputRate::PerVertex,
    });

    for (const auto& input : vertexInputs) {
        uint32_t offset = 0u;
        switch (input.location) {
        case 0u: offset = 0u; break;
        case 1u: offset = 12u; break;
        case 2u: offset = 24u; break;
        case 3u: offset = 40u; break;
        default: continue;
        }
        outAttributes.push_back(rhi::VertexAttributeDesc{
            .location = input.location,
            .binding = 0u,
            .format = input.format,
            .offset = offset,
        });
    }
}

void ShaderReflection::Serialize(std::vector<uint8_t>& outBytes) const {
    AppendU32(outBytes, kReflectionMagic);
    AppendU32(outBytes, kReflectionVersion);

    AppendU8(outBytes, hasMaterialUniformBuffer ? 1u : 0u);
    AppendU32(outBytes, materialUniformSet);
    AppendU32(outBytes, materialUniformBinding);
    AppendU32(outBytes, materialUniformBufferSize);

    AppendU32(outBytes, static_cast<uint32_t>(descriptorSets.size()));
    for (const auto& set : descriptorSets) {
        AppendU32(outBytes, set.setIndex);
        AppendU8(outBytes, set.hasUpdateAfterBind ? 1u : 0u);
        AppendU32(outBytes, static_cast<uint32_t>(set.bindings.size()));
        for (const auto& b : set.bindings) {
            AppendU32(outBytes, b.set);
            AppendU32(outBytes, b.binding);
            AppendString(outBytes, b.name);
            AppendU8(outBytes, static_cast<uint8_t>(b.descriptorType));
            AppendU32(outBytes, b.count);
            AppendU32(outBytes, static_cast<uint32_t>(b.stageFlags));
            AppendU32(outBytes, static_cast<uint32_t>(b.bindingFlags));
        }
    }

    AppendU32(outBytes, static_cast<uint32_t>(pushConstantRanges.size()));
    for (const auto& pc : pushConstantRanges) {
        AppendString(outBytes, pc.name);
        AppendU32(outBytes, pc.offset);
        AppendU32(outBytes, pc.size);
        AppendU32(outBytes, static_cast<uint32_t>(pc.stageFlags));
    }

    AppendU32(outBytes, static_cast<uint32_t>(vertexInputs.size()));
    for (const auto& vi : vertexInputs) {
        AppendU32(outBytes, vi.location);
        AppendString(outBytes, vi.name);
        AppendString(outBytes, vi.semanticName);
        AppendU32(outBytes, vi.semanticIndex);
        AppendU16(outBytes, static_cast<uint16_t>(vi.format));
    }

    AppendU32(outBytes, static_cast<uint32_t>(materialParams.size()));
    for (const auto& mp : materialParams) {
        AppendString(outBytes, mp.name);
        AppendU8(outBytes, static_cast<uint8_t>(mp.type));
        AppendU32(outBytes, mp.set);
        AppendU32(outBytes, mp.binding);
        AppendU32(outBytes, mp.byteOffset);
        AppendU32(outBytes, mp.byteSize);
    }
}

bool ShaderReflection::Deserialize(std::span<const uint8_t> bytes, ShaderReflection& outReflection) {
    outReflection = {};
    ByteReader reader(bytes);

    uint32_t magic = 0;
    uint32_t version = 0;
    if (!reader.ReadU32(magic) || !reader.ReadU32(version) ||
        magic != kReflectionMagic || version != kReflectionVersion) {
        return false;
    }

    uint8_t hasMatUbo = 0;
    if (!reader.ReadU8(hasMatUbo) ||
        !reader.ReadU32(outReflection.materialUniformSet) ||
        !reader.ReadU32(outReflection.materialUniformBinding) ||
        !reader.ReadU32(outReflection.materialUniformBufferSize)) {
        return false;
    }
    outReflection.hasMaterialUniformBuffer = (hasMatUbo != 0u);

    uint32_t setCount = 0;
    if (!reader.ReadU32(setCount)) {
        return false;
    }
    outReflection.descriptorSets.resize(setCount);
    for (auto& set : outReflection.descriptorSets) {
        uint8_t uab = 0;
        uint32_t bindingCount = 0;
        if (!reader.ReadU32(set.setIndex) || !reader.ReadU8(uab) || !reader.ReadU32(bindingCount)) {
            return false;
        }
        set.hasUpdateAfterBind = (uab != 0u);
        set.bindings.resize(bindingCount);
        for (auto& b : set.bindings) {
            uint8_t descType = 0;
            uint32_t stageFlags = 0;
            uint32_t bindingFlags = 0;
            if (!reader.ReadU32(b.set) || !reader.ReadU32(b.binding) ||
                !reader.ReadString(b.name) || !reader.ReadU8(descType) ||
                !reader.ReadU32(b.count) || !reader.ReadU32(stageFlags) ||
                !reader.ReadU32(bindingFlags)) {
                return false;
            }
            b.descriptorType = static_cast<rhi::DescriptorType>(descType);
            b.stageFlags = static_cast<rhi::ShaderStageFlags>(stageFlags);
            b.bindingFlags = static_cast<rhi::DescriptorBindingFlags>(bindingFlags);
        }
    }

    uint32_t pcCount = 0;
    if (!reader.ReadU32(pcCount)) {
        return false;
    }
    outReflection.pushConstantRanges.resize(pcCount);
    for (auto& pc : outReflection.pushConstantRanges) {
        uint32_t stageFlags = 0;
        if (!reader.ReadString(pc.name) || !reader.ReadU32(pc.offset) ||
            !reader.ReadU32(pc.size) || !reader.ReadU32(stageFlags)) {
            return false;
        }
        pc.stageFlags = static_cast<rhi::ShaderStageFlags>(stageFlags);
    }

    uint32_t viCount = 0;
    if (!reader.ReadU32(viCount)) {
        return false;
    }
    outReflection.vertexInputs.resize(viCount);
    for (auto& vi : outReflection.vertexInputs) {
        uint16_t fmt = 0;
        if (!reader.ReadU32(vi.location) || !reader.ReadString(vi.name) ||
            !reader.ReadString(vi.semanticName) || !reader.ReadU32(vi.semanticIndex) ||
            !reader.ReadU16(fmt)) {
            return false;
        }
        vi.format = static_cast<rhi::Format>(fmt);
    }

    uint32_t mpCount = 0;
    if (!reader.ReadU32(mpCount)) {
        return false;
    }
    outReflection.materialParams.resize(mpCount);
    for (auto& mp : outReflection.materialParams) {
        uint8_t valType = 0;
        if (!reader.ReadString(mp.name) || !reader.ReadU8(valType) ||
            !reader.ReadU32(mp.set) || !reader.ReadU32(mp.binding) ||
            !reader.ReadU32(mp.byteOffset) || !reader.ReadU32(mp.byteSize)) {
            return false;
        }
        mp.type = static_cast<ShaderValueType>(valType);
    }

    return true;
}

} // namespace renderer
