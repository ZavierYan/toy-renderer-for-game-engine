#pragma once

#include <renderer/rhi/diagnostics.hpp>
#include <renderer/rhi/rhi.hpp>
#include <renderer/shader/shader_compiler.hpp>
#include <renderer/shader/shader_reflection.hpp>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace renderer {

struct ShaderProgramRetireCallbacks {
    std::function<void(rhi::ShaderModuleHandle)> retireShaderModule;
    std::function<void(rhi::DescriptorSetLayoutHandle)> retireDescriptorSetLayout;
    std::function<void(rhi::PipelineLayoutHandle)> retirePipelineLayout;
};

class ShaderProgram {
public:
    ~ShaderProgram();

    ShaderProgram(const ShaderProgram&) = delete;
    ShaderProgram& operator=(const ShaderProgram&) = delete;

    [[nodiscard]] static std::shared_ptr<ShaderProgram> Create(
        rhi::RhiDevice& device,
        const ShaderCompileResult& compileResult,
        rhi::DiagnosticSink* diagnostics = nullptr);

    [[nodiscard]] uint64_t GetId() const noexcept { return id_; }
    [[nodiscard]] std::string_view GetName() const noexcept { return name_; }
    [[nodiscard]] bool IsValid() const noexcept { return valid_; }
    [[nodiscard]] bool IsErrorFallback() const noexcept { return isErrorFallback_; }

    [[nodiscard]] const ShaderReflection& GetReflection() const noexcept { return reflection_; }
    [[nodiscard]] const std::vector<std::filesystem::path>& GetDependencyFiles() const noexcept {
        return dependencyFiles_;
    }

    [[nodiscard]] rhi::ShaderModuleHandle GetVertexShader() const noexcept { return vertexShader_; }
    [[nodiscard]] rhi::ShaderModuleHandle GetFragmentShader() const noexcept { return fragmentShader_; }
    [[nodiscard]] rhi::ShaderModuleHandle GetComputeShader() const noexcept { return computeShader_; }
    [[nodiscard]] rhi::PipelineLayoutHandle GetPipelineLayout() const noexcept { return pipelineLayout_; }
    [[nodiscard]] rhi::DescriptorSetLayoutHandle GetDescriptorSetLayout(uint32_t setIndex) const noexcept;
    [[nodiscard]] uint32_t GetDescriptorSetLayoutCount() const noexcept {
        return static_cast<uint32_t>(descriptorSetLayouts_.size());
    }

    void SetRetireCallbacks(ShaderProgramRetireCallbacks callbacks);

private:
    explicit ShaderProgram(rhi::RhiDevice& device);

    rhi::RhiDevice& device_;
    uint64_t id_ = 0;
    std::string name_;
    bool valid_ = false;
    bool isErrorFallback_ = false;

    ShaderReflection reflection_;
    std::vector<std::filesystem::path> dependencyFiles_;

    rhi::ShaderModuleHandle vertexShader_{};
    rhi::ShaderModuleHandle fragmentShader_{};
    rhi::ShaderModuleHandle computeShader_{};
    std::vector<rhi::DescriptorSetLayoutHandle> descriptorSetLayouts_;
    rhi::PipelineLayoutHandle pipelineLayout_{};

    ShaderProgramRetireCallbacks retireCallbacks_{};
};

} // namespace renderer
