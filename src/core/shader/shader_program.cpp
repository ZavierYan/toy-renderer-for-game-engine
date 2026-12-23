#include <renderer/shader/shader_program.hpp>

#include <algorithm>
#include <atomic>

namespace renderer {

namespace {

std::atomic<uint64_t> gNextShaderProgramId{1u};

} // namespace

ShaderProgram::ShaderProgram(rhi::RhiDevice& device)
    : device_(device), id_(gNextShaderProgramId.fetch_add(1u, std::memory_order_relaxed)) {}

ShaderProgram::~ShaderProgram() {
    if (pipelineLayout_.IsValid()) {
        if (retireCallbacks_.retirePipelineLayout) {
            retireCallbacks_.retirePipelineLayout(pipelineLayout_);
        } else {
            device_.DestroyPipelineLayout(pipelineLayout_);
        }
        pipelineLayout_ = {};
    }

    for (auto& layout : descriptorSetLayouts_) {
        if (layout.IsValid()) {
            if (retireCallbacks_.retireDescriptorSetLayout) {
                retireCallbacks_.retireDescriptorSetLayout(layout);
            } else {
                device_.DestroyDescriptorSetLayout(layout);
            }
            layout = {};
        }
    }
    descriptorSetLayouts_.clear();

    auto destroyModule = [&](rhi::ShaderModuleHandle& mod) {
        if (mod.IsValid()) {
            if (retireCallbacks_.retireShaderModule) {
                retireCallbacks_.retireShaderModule(mod);
            } else {
                device_.DestroyShaderModule(mod);
            }
            mod = {};
        }
    };
    destroyModule(vertexShader_);
    destroyModule(fragmentShader_);
    destroyModule(computeShader_);
}

void ShaderProgram::SetRetireCallbacks(ShaderProgramRetireCallbacks callbacks) {
    retireCallbacks_ = std::move(callbacks);
}

rhi::DescriptorSetLayoutHandle ShaderProgram::GetDescriptorSetLayout(uint32_t setIndex) const noexcept {
    if (setIndex >= descriptorSetLayouts_.size()) {
        return {};
    }
    return descriptorSetLayouts_[setIndex];
}

std::shared_ptr<ShaderProgram> ShaderProgram::Create(
    rhi::RhiDevice& device,
    const ShaderCompileResult& compileResult,
    rhi::DiagnosticSink* diagnostics) {
    if (!compileResult.success || compileResult.stages.empty()) {
        if (diagnostics != nullptr) {
            diagnostics->Emit(
                rhi::DiagnosticSubsystem::Shader,
                rhi::DiagnosticSeverity::Error,
                "Cannot create ShaderProgram from failed or empty ShaderCompileResult");
        }
        return nullptr;
    }

    auto program = std::shared_ptr<ShaderProgram>(new ShaderProgram(device));
    program->name_ = compileResult.name;
    program->isErrorFallback_ = compileResult.isErrorFallback;
    program->reflection_ = compileResult.reflection;
    program->dependencyFiles_ = compileResult.dependencyFiles;

    // 1. Create RHI ShaderModules for each compiled stage
    for (const auto& stage : compileResult.stages) {
        rhi::ShaderModuleDesc modDesc{};
        modDesc.stage = stage.stage;
        modDesc.spirv = stage.spirv;
        modDesc.entryPoint = stage.entryPoint;
        modDesc.debugName = program->name_;

        const rhi::ShaderModuleHandle handle = device.CreateShaderModule(modDesc);
        if (!handle.IsValid()) {
            if (diagnostics != nullptr) {
                diagnostics->Emit(
                    rhi::DiagnosticSubsystem::Shader,
                    rhi::DiagnosticSeverity::Error,
                    "Failed to create RHI ShaderModule for " + program->name_);
            }
            return nullptr;
        }

        switch (stage.stage) {
        case rhi::ShaderStage::Vertex:
            program->vertexShader_ = handle;
            break;
        case rhi::ShaderStage::Fragment:
            program->fragmentShader_ = handle;
            break;
        case rhi::ShaderStage::Compute:
            program->computeShader_ = handle;
            break;
        }
    }

    // 2. Create DescriptorSetLayouts for 0..maxSetIndex (contiguous for Vulkan PipelineLayout)
    if (!program->reflection_.descriptorSets.empty()) {
        uint32_t maxSet = 0u;
        for (const auto& set : program->reflection_.descriptorSets) {
            maxSet = std::max(maxSet, set.setIndex);
        }
        program->descriptorSetLayouts_.resize(static_cast<size_t>(maxSet) + 1u);
        for (uint32_t s = 0u; s <= maxSet; ++s) {
            const std::string debugName = program->name_ + "_Set" + std::to_string(s);
            const rhi::DescriptorSetLayoutDesc setDesc =
                program->reflection_.BuildDescriptorSetLayoutDesc(s, debugName);
            const rhi::DescriptorSetLayoutHandle dsl = device.CreateDescriptorSetLayout(setDesc);
            if (!dsl.IsValid()) {
                if (diagnostics != nullptr) {
                    diagnostics->Emit(
                        rhi::DiagnosticSubsystem::Shader,
                        rhi::DiagnosticSeverity::Error,
                        "Failed to create DescriptorSetLayout for " + debugName);
                }
                return nullptr;
            }
            program->descriptorSetLayouts_[s] = dsl;
        }
    }

    // 3. Create PipelineLayout
    rhi::PipelineLayoutDesc plDesc{};
    plDesc.setLayouts = program->descriptorSetLayouts_;
    plDesc.debugName = program->name_;
    uint32_t maxPushEnd = 0u;
    for (const auto& pc : program->reflection_.pushConstantRanges) {
        plDesc.pushConstantRanges.push_back(rhi::PushConstantRange{
            .stageFlags = pc.stageFlags,
            .offset = pc.offset,
            .size = pc.size,
        });
        maxPushEnd = std::max(maxPushEnd, pc.offset + pc.size);
    }
    plDesc.pushConstantSize = maxPushEnd;

    program->pipelineLayout_ = device.CreatePipelineLayout(plDesc);
    if (!program->pipelineLayout_.IsValid()) {
        if (diagnostics != nullptr) {
            diagnostics->Emit(
                rhi::DiagnosticSubsystem::Shader,
                rhi::DiagnosticSeverity::Error,
                "Failed to create PipelineLayout for " + program->name_);
        }
        return nullptr;
    }

    program->valid_ = true;
    return program;
}

} // namespace renderer
