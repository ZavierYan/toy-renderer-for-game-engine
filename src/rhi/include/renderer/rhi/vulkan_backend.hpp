#pragma once

#include <renderer/rhi/rhi.hpp>

#include <memory>

namespace renderer::rhi {

// Creates a Vulkan 1.3 RhiDevice (volk + VMA 3.x + dynamicRendering + synchronization2 + timelineSemaphore).
// Returns nullptr if no compatible Vulkan 1.3 GPU/driver is available or required validation layers are missing.
[[nodiscard]] std::unique_ptr<RhiDevice> CreateVulkanDevice(const DeviceDesc& desc = {});

} // namespace renderer::rhi
