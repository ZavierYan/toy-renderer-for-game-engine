#pragma once

#include <renderer/rhi/rhi.hpp>

#include <cstdint>
#include <memory>

namespace renderer::frame {

struct ThreadFrameContext {
    uint32_t workerIndex = 0u;
    std::unique_ptr<rhi::RhiCommandPool> commandPool;
    std::unique_ptr<rhi::RhiDescriptorPool> descriptorPool;

    [[nodiscard]] rhi::RhiCommandList* AllocateCommandList() {
        return (commandPool != nullptr) ? commandPool->AllocateCommandList() : nullptr;
    }

    void Reset() {
        if (commandPool != nullptr) {
            commandPool->Reset();
        }
        if (descriptorPool != nullptr) {
            descriptorPool->Reset();
        }
    }
};

} // namespace renderer::frame
