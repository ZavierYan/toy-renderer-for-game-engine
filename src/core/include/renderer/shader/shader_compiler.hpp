#pragma once

#include <renderer/rhi/diagnostics.hpp>
#include <renderer/rhi/types.hpp>
#include <renderer/shader/shader_reflection.hpp>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace renderer {

struct ShaderStageDesc {
    rhi::ShaderStage stage = rhi::ShaderStage::Vertex;
    std::string entryPoint;
};

struct ShaderCompileRequest {
    std::string name;
    std::filesystem::path sourcePath;
    std::string inlineSource;
    std::vector<ShaderStageDesc> stages;
    std::vector<std::filesystem::path> searchPaths;
    std::vector<std::pair<std::string, std::string>> defines;
};

struct CompiledShaderStage {
    rhi::ShaderStage stage = rhi::ShaderStage::Vertex;
    std::string entryPoint;
    std::vector<uint32_t> spirv;
};

struct ShaderCompileResult {
    bool success = false;
    bool fromDiskCache = false;
    bool isErrorFallback = false;
    std::string name;
    std::vector<CompiledShaderStage> stages;
    ShaderReflection reflection;
    std::vector<std::filesystem::path> dependencyFiles;
    uint64_t sourceHash = 0;
    std::string diagnostics;
};

struct ShaderCompilerConfig {
    std::vector<std::filesystem::path> searchPaths;
    std::filesystem::path cacheDirectory;
    bool enableDiskCache = true;
    rhi::DiagnosticSink* diagnostics = nullptr;
};

class ShaderCompiler {
public:
    explicit ShaderCompiler(const ShaderCompilerConfig& config = {});
    ~ShaderCompiler();

    ShaderCompiler(const ShaderCompiler&) = delete;
    ShaderCompiler& operator=(const ShaderCompiler&) = delete;
    ShaderCompiler(ShaderCompiler&&) noexcept;
    ShaderCompiler& operator=(ShaderCompiler&&) noexcept;

    [[nodiscard]] ShaderCompileResult Compile(const ShaderCompileRequest& request);
    [[nodiscard]] ShaderCompileResult CompileErrorFallback();

    void AddSearchPath(const std::filesystem::path& path);
    void SetCacheDirectory(const std::filesystem::path& path);

    [[nodiscard]] uint64_t GetCacheHitCount() const noexcept;
    [[nodiscard]] uint64_t GetCacheMissCount() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace renderer
