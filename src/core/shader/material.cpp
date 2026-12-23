#include <renderer/shader/material.hpp>

namespace renderer {

Material::Material(std::string name, RenderBucket bucket, RenderState renderState)
    : name_(std::move(name)), bucket_(bucket), renderState_(renderState) {}

void Material::SetShaderProgram(PassTag pass, std::shared_ptr<ShaderProgram> program) {
    passPrograms_[pass] = std::move(program);
}

std::shared_ptr<ShaderProgram> Material::GetShaderProgram(PassTag pass) const {
    const auto it = passPrograms_.find(pass);
    if (it == passPrograms_.end()) {
        return nullptr;
    }
    return it->second;
}

bool Material::HasPass(PassTag pass) const noexcept {
    const auto it = passPrograms_.find(pass);
    return it != passPrograms_.end() && it->second != nullptr && it->second->IsValid();
}

} // namespace renderer
