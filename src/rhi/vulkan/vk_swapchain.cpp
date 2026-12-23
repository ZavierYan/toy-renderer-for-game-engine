#include "vk_device.hpp"

#include <algorithm>
#include <string>

namespace renderer::rhi::vk {

VulkanSwapchain::VulkanSwapchain(VulkanRhiDevice& device, const SwapchainDesc& desc)
    : device_(device)
    , requestedFormat_(desc.format)
    , format_(desc.format)
    , requestedImageCount_(std::max(2u, desc.imageCount))
    , vsync_(desc.vsync) {
    if (desc.window.platform == NativeWindowPlatform::Headless) {
        headless_ = true;
        width_ = desc.width;
        height_ = desc.height;
        initialized_ = true;
        return;
    }

    if (!CreateSurface(desc.window)) {
        return;
    }

    EnsureImageAvailableSemaphoreCount(2u);
    if (desc.width > 0u && desc.height > 0u) {
        if (!CreateSwapchainResources(desc.width, desc.height)) {
            return;
        }
    }

    initialized_ = true;
}

VulkanSwapchain::~VulkanSwapchain() {
    if (device_.GetVkDevice() != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(device_.GetVkDevice());
    }
    DestroySwapchainResources();
    DestroySyncSemaphores();

    if (surface_ != VK_NULL_HANDLE && device_.GetInstance() != VK_NULL_HANDLE) {
        vkDestroySurfaceKHR(device_.GetInstance(), surface_, nullptr);
        surface_ = VK_NULL_HANDLE;
    }
}

bool VulkanSwapchain::CreateSurface(const NativeWindowHandle& window) {
#if defined(_WIN32)
    if (window.platform != NativeWindowPlatform::Win32 || window.windowHandle == nullptr) {
        device_.EmitDiagnostic(
            DiagnosticSubsystem::Rhi,
            DiagnosticSeverity::Error,
            "VulkanSwapchain::CreateSurface requires a valid Win32 HWND");
        return false;
    }

    VkWin32SurfaceCreateInfoKHR createInfo{};
    createInfo.sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR;
    createInfo.hwnd = static_cast<HWND>(window.windowHandle);
    createInfo.hinstance = window.displayOrInstance != nullptr
        ? static_cast<HINSTANCE>(window.displayOrInstance)
        : GetModuleHandleW(nullptr);

    if (vkCreateWin32SurfaceKHR(device_.GetInstance(), &createInfo, nullptr, &surface_) != VK_SUCCESS) {
        device_.EmitDiagnostic(
            DiagnosticSubsystem::Rhi,
            DiagnosticSeverity::Error,
            "vkCreateWin32SurfaceKHR failed");
        return false;
    }

    VkBool32 supported = VK_FALSE;
    vkGetPhysicalDeviceSurfaceSupportKHR(
        device_.GetPhysicalDevice(),
        device_.GetQueueFamilyIndex(QueueType::Graphics),
        surface_,
        &supported);
    if (supported != VK_TRUE) {
        device_.EmitDiagnostic(
            DiagnosticSubsystem::Rhi,
            DiagnosticSeverity::Error,
            "Graphics queue family does not support presentation to this Win32 surface");
        return false;
    }
    return true;
#elif defined(__APPLE__)
    if (window.platform != NativeWindowPlatform::Cocoa || window.windowHandle == nullptr) {
        device_.EmitDiagnostic(
            DiagnosticSubsystem::Rhi,
            DiagnosticSeverity::Error,
            "VulkanSwapchain::CreateSurface requires a valid Cocoa CAMetalLayer handle");
        return false;
    }
#if defined(VK_USE_PLATFORM_METAL_EXT)
    VkMetalSurfaceCreateInfoEXT createInfo{};
    createInfo.sType = VK_STRUCTURE_TYPE_METAL_SURFACE_CREATE_INFO_EXT;
    createInfo.pLayer = window.windowHandle;
    if (vkCreateMetalSurfaceEXT(device_.GetInstance(), &createInfo, nullptr, &surface_) != VK_SUCCESS) {
        device_.EmitDiagnostic(
            DiagnosticSubsystem::Rhi,
            DiagnosticSeverity::Error,
            "vkCreateMetalSurfaceEXT failed");
        return false;
    }
    VkBool32 supported = VK_FALSE;
    vkGetPhysicalDeviceSurfaceSupportKHR(
        device_.GetPhysicalDevice(),
        device_.GetQueueFamilyIndex(QueueType::Graphics),
        surface_,
        &supported);
    return supported == VK_TRUE;
#else
    device_.EmitDiagnostic(
        DiagnosticSubsystem::Rhi,
        DiagnosticSeverity::Error,
        "VK_EXT_metal_surface support not compiled into this build");
    return false;
#endif
#elif defined(__linux__)
    if (window.platform == NativeWindowPlatform::Xlib) {
#if defined(VK_USE_PLATFORM_XLIB_KHR)
        VkXlibSurfaceCreateInfoKHR createInfo{};
        createInfo.sType = VK_STRUCTURE_TYPE_XLIB_SURFACE_CREATE_INFO_KHR;
        createInfo.dpy = static_cast<Display*>(window.displayOrInstance);
        createInfo.window = reinterpret_cast<Window>(window.windowHandle);
        if (vkCreateXlibSurfaceKHR(device_.GetInstance(), &createInfo, nullptr, &surface_) != VK_SUCCESS) {
            device_.EmitDiagnostic(
                DiagnosticSubsystem::Rhi,
                DiagnosticSeverity::Error,
                "vkCreateXlibSurfaceKHR failed");
            return false;
        }
#else
        device_.EmitDiagnostic(
            DiagnosticSubsystem::Rhi,
            DiagnosticSeverity::Error,
            "VK_KHR_xlib_surface support not compiled into this build");
        return false;
#endif
    } else if (window.platform == NativeWindowPlatform::Wayland) {
#if defined(VK_USE_PLATFORM_WAYLAND_KHR)
        VkWaylandSurfaceCreateInfoKHR createInfo{};
        createInfo.sType = VK_STRUCTURE_TYPE_WAYLAND_SURFACE_CREATE_INFO_KHR;
        createInfo.display = static_cast<wl_display*>(window.displayOrInstance);
        createInfo.surface = static_cast<wl_surface*>(window.windowHandle);
        if (vkCreateWaylandSurfaceKHR(device_.GetInstance(), &createInfo, nullptr, &surface_) != VK_SUCCESS) {
            device_.EmitDiagnostic(
                DiagnosticSubsystem::Rhi,
                DiagnosticSeverity::Error,
                "vkCreateWaylandSurfaceKHR failed");
            return false;
        }
#else
        device_.EmitDiagnostic(
            DiagnosticSubsystem::Rhi,
            DiagnosticSeverity::Error,
            "VK_KHR_wayland_surface support not compiled into this build");
        return false;
#endif
    } else {
        device_.EmitDiagnostic(
            DiagnosticSubsystem::Rhi,
            DiagnosticSeverity::Error,
            "VulkanSwapchain::CreateSurface on Linux requires Xlib or Wayland window handle");
        return false;
    }

    VkBool32 supported = VK_FALSE;
    vkGetPhysicalDeviceSurfaceSupportKHR(
        device_.GetPhysicalDevice(),
        device_.GetQueueFamilyIndex(QueueType::Graphics),
        surface_,
        &supported);
    return supported == VK_TRUE;
#else
    (void)window;
    device_.EmitDiagnostic(
        DiagnosticSubsystem::Rhi,
        DiagnosticSeverity::Error,
        "VulkanSwapchain::CreateSurface is not supported on this platform");
    return false;
#endif
}

void VulkanSwapchain::EnsureImageAvailableSemaphoreCount(uint32_t requiredCount) {
    if (imageAvailableSemaphores_.size() >= requiredCount) {
        return;
    }

    VkSemaphoreCreateInfo semInfo{};
    semInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    while (imageAvailableSemaphores_.size() < requiredCount) {
        VkSemaphore sem = VK_NULL_HANDLE;
        if (vkCreateSemaphore(device_.GetVkDevice(), &semInfo, nullptr, &sem) != VK_SUCCESS) {
            device_.EmitDiagnostic(
                DiagnosticSubsystem::Rhi,
                DiagnosticSeverity::Error,
                "Failed to create Swapchain ImageAvailable binary semaphore");
            break;
        }
        SetDebugObjectName(
            device_.GetVkDevice(),
            VK_OBJECT_TYPE_SEMAPHORE,
            reinterpret_cast<uint64_t>(sem),
            "Swapchain_ImageAvailable_" + std::to_string(imageAvailableSemaphores_.size()),
            device_.IsDebugUtilsEnabled());
        imageAvailableSemaphores_.push_back(sem);
    }
}

void VulkanSwapchain::DestroySyncSemaphores() {
    VkDevice vkDevice = device_.GetVkDevice();
    if (vkDevice == VK_NULL_HANDLE) {
        return;
    }
    for (VkSemaphore sem : imageAvailableSemaphores_) {
        if (sem != VK_NULL_HANDLE) {
            vkDestroySemaphore(vkDevice, sem, nullptr);
        }
    }
    imageAvailableSemaphores_.clear();

    for (VkSemaphore sem : renderFinishedSemaphores_) {
        if (sem != VK_NULL_HANDLE) {
            vkDestroySemaphore(vkDevice, sem, nullptr);
        }
    }
    renderFinishedSemaphores_.clear();
}

void VulkanSwapchain::DestroySwapchainResources() {
    VkDevice vkDevice = device_.GetVkDevice();
    for (auto& slot : images_) {
        if (slot.handle.IsValid()) {
            device_.UnregisterExternalTexture(slot.handle);
            slot.handle = {};
        }
        if (slot.view != VK_NULL_HANDLE && vkDevice != VK_NULL_HANDLE) {
            vkDestroyImageView(vkDevice, slot.view, nullptr);
            slot.view = VK_NULL_HANDLE;
        }
        slot.image = VK_NULL_HANDLE;
    }
    images_.clear();

    if (swapchain_ != VK_NULL_HANDLE && vkDevice != VK_NULL_HANDLE) {
        vkDestroySwapchainKHR(vkDevice, swapchain_, nullptr);
        swapchain_ = VK_NULL_HANDLE;
    }
}

bool VulkanSwapchain::CreateSwapchainResources(uint32_t width, uint32_t height) {
    VkPhysicalDevice phys = device_.GetPhysicalDevice();
    VkDevice vkDevice = device_.GetVkDevice();

    VkSurfaceCapabilitiesKHR caps{};
    if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(phys, surface_, &caps) != VK_SUCCESS) {
        device_.EmitDiagnostic(
            DiagnosticSubsystem::Rhi,
            DiagnosticSeverity::Error,
            "vkGetPhysicalDeviceSurfaceCapabilitiesKHR failed");
        return false;
    }

    VkExtent2D extent{};
    if (caps.currentExtent.width != UINT32_MAX) {
        extent = caps.currentExtent;
    } else {
        extent.width = std::clamp(width, caps.minImageExtent.width, caps.maxImageExtent.width);
        extent.height = std::clamp(height, caps.minImageExtent.height, caps.maxImageExtent.height);
    }

    if (extent.width == 0u || extent.height == 0u) {
        width_ = 0u;
        height_ = 0u;
        return true;
    }

    uint32_t formatCount = 0u;
    vkGetPhysicalDeviceSurfaceFormatsKHR(phys, surface_, &formatCount, nullptr);
    if (formatCount == 0u) {
        device_.EmitDiagnostic(
            DiagnosticSubsystem::Rhi,
            DiagnosticSeverity::Error,
            "No Vulkan surface formats available");
        return false;
    }
    std::vector<VkSurfaceFormatKHR> surfaceFormats(formatCount);
    vkGetPhysicalDeviceSurfaceFormatsKHR(phys, surface_, &formatCount, surfaceFormats.data());

    const VkFormat desiredVkFormat = ToVkFormat(requestedFormat_);
    VkSurfaceFormatKHR chosenFormat = surfaceFormats[0];
    for (const auto& sf : surfaceFormats) {
        if (sf.format == desiredVkFormat && sf.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
            chosenFormat = sf;
            break;
        }
        if (sf.format == VK_FORMAT_B8G8R8A8_SRGB && sf.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
            chosenFormat = sf;
        }
    }

    uint32_t presentModeCount = 0u;
    vkGetPhysicalDeviceSurfacePresentModesKHR(phys, surface_, &presentModeCount, nullptr);
    std::vector<VkPresentModeKHR> presentModes(presentModeCount);
    if (presentModeCount > 0u) {
        vkGetPhysicalDeviceSurfacePresentModesKHR(phys, surface_, &presentModeCount, presentModes.data());
    }

    VkPresentModeKHR chosenPresentMode = VK_PRESENT_MODE_FIFO_KHR;
    if (!vsync_) {
        for (const auto mode : presentModes) {
            if (mode == VK_PRESENT_MODE_MAILBOX_KHR) {
                chosenPresentMode = mode;
                break;
            }
            if (mode == VK_PRESENT_MODE_IMMEDIATE_KHR) {
                chosenPresentMode = mode;
            }
        }
    }

    uint32_t imageCount = std::max(requestedImageCount_, caps.minImageCount);
    if (caps.maxImageCount > 0u && imageCount > caps.maxImageCount) {
        imageCount = caps.maxImageCount;
    }

    VkSwapchainCreateInfoKHR createInfo{};
    createInfo.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    createInfo.surface = surface_;
    createInfo.minImageCount = imageCount;
    createInfo.imageFormat = chosenFormat.format;
    createInfo.imageColorSpace = chosenFormat.colorSpace;
    createInfo.imageExtent = extent;
    createInfo.imageArrayLayers = 1u;
    createInfo.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    createInfo.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    createInfo.preTransform = caps.currentTransform;
    createInfo.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    createInfo.presentMode = chosenPresentMode;
    createInfo.clipped = VK_TRUE;
    createInfo.oldSwapchain = VK_NULL_HANDLE;

    if (vkCreateSwapchainKHR(vkDevice, &createInfo, nullptr, &swapchain_) != VK_SUCCESS) {
        device_.EmitDiagnostic(
            DiagnosticSubsystem::Rhi,
            DiagnosticSeverity::Error,
            "vkCreateSwapchainKHR failed");
        return false;
    }

    vkFormat_ = chosenFormat.format;
    vkColorSpace_ = chosenFormat.colorSpace;
    format_ = FromVkFormat(vkFormat_);
    width_ = extent.width;
    height_ = extent.height;

    uint32_t actualImageCount = 0u;
    vkGetSwapchainImagesKHR(vkDevice, swapchain_, &actualImageCount, nullptr);
    std::vector<VkImage> vkImages(actualImageCount);
    vkGetSwapchainImagesKHR(vkDevice, swapchain_, &actualImageCount, vkImages.data());

    images_.resize(actualImageCount);
    for (uint32_t i = 0u; i < actualImageCount; ++i) {
        VkImageViewCreateInfo viewInfo{};
        viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        viewInfo.image = vkImages[i];
        viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
        viewInfo.format = vkFormat_;
        viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        viewInfo.subresourceRange.baseMipLevel = 0u;
        viewInfo.subresourceRange.levelCount = 1u;
        viewInfo.subresourceRange.baseArrayLayer = 0u;
        viewInfo.subresourceRange.layerCount = 1u;

        VkImageView view = VK_NULL_HANDLE;
        if (vkCreateImageView(vkDevice, &viewInfo, nullptr, &view) != VK_SUCCESS) {
            device_.EmitDiagnostic(
                DiagnosticSubsystem::Rhi,
                DiagnosticSeverity::Error,
                "Failed to create VkImageView for swapchain image");
            DestroySwapchainResources();
            return false;
        }

        const std::string debugName = "SwapchainImage_" + std::to_string(i);
        SetDebugObjectName(
            vkDevice,
            VK_OBJECT_TYPE_IMAGE,
            reinterpret_cast<uint64_t>(vkImages[i]),
            debugName,
            device_.IsDebugUtilsEnabled());
        SetDebugObjectName(
            vkDevice,
            VK_OBJECT_TYPE_IMAGE_VIEW,
            reinterpret_cast<uint64_t>(view),
            debugName + "_View",
            device_.IsDebugUtilsEnabled());

        images_[i].image = vkImages[i];
        images_[i].view = view;
        images_[i].handle = device_.RegisterExternalTexture(
            vkImages[i],
            view,
            width_,
            height_,
            format_,
            debugName);
    }

    // Recreate RenderFinished binary semaphores sized to Swapchain image count (ADR-0004).
    for (VkSemaphore sem : renderFinishedSemaphores_) {
        if (sem != VK_NULL_HANDLE) {
            vkDestroySemaphore(vkDevice, sem, nullptr);
        }
    }
    renderFinishedSemaphores_.clear();
    renderFinishedSemaphores_.resize(actualImageCount, VK_NULL_HANDLE);

    VkSemaphoreCreateInfo semInfo{};
    semInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    for (uint32_t i = 0u; i < actualImageCount; ++i) {
        if (vkCreateSemaphore(vkDevice, &semInfo, nullptr, &renderFinishedSemaphores_[i]) != VK_SUCCESS) {
            device_.EmitDiagnostic(
                DiagnosticSubsystem::Rhi,
                DiagnosticSeverity::Error,
                "Failed to create Swapchain RenderFinished binary semaphore");
            DestroySwapchainResources();
            return false;
        }
        SetDebugObjectName(
            vkDevice,
            VK_OBJECT_TYPE_SEMAPHORE,
            reinterpret_cast<uint64_t>(renderFinishedSemaphores_[i]),
            "Swapchain_RenderFinished_" + std::to_string(i),
            device_.IsDebugUtilsEnabled());
    }

    return true;
}

bool VulkanSwapchain::Resize(uint32_t width, uint32_t height) {
    if (headless_) {
        width_ = width;
        height_ = height;
        return true;
    }

    vkDeviceWaitIdle(device_.GetVkDevice());
    DestroySwapchainResources();

    if (width == 0u || height == 0u) {
        width_ = 0u;
        height_ = 0u;
        return true;
    }

    return CreateSwapchainResources(width, height);
}

bool VulkanSwapchain::AcquireNextImage(uint32_t frameSlot, uint32_t& outImageIndex, TextureHandle& outTexture) {
    if (width_ == 0u || height_ == 0u) {
        outImageIndex = 0u;
        outTexture = {};
        return false;
    }

    if (headless_) {
        outImageIndex = headlessImageCursor_;
        headlessImageCursor_ = (headlessImageCursor_ + 1u) % std::max(1u, requestedImageCount_);
        outTexture = {};
        return true;
    }

    if (swapchain_ == VK_NULL_HANDLE) {
        outImageIndex = 0u;
        outTexture = {};
        return false;
    }

    EnsureImageAvailableSemaphoreCount(frameSlot + 1u);
    VkSemaphore acquireSemaphore = imageAvailableSemaphores_[frameSlot];

    uint32_t imageIndex = 0u;
    const VkResult res = vkAcquireNextImageKHR(
        device_.GetVkDevice(),
        swapchain_,
        UINT64_MAX,
        acquireSemaphore,
        VK_NULL_HANDLE,
        &imageIndex);

    if (res == VK_ERROR_OUT_OF_DATE_KHR) {
        outImageIndex = 0u;
        outTexture = {};
        return false;
    }
    if (res == VK_ERROR_DEVICE_LOST) {
        device_.ReportDeviceLost("vkAcquireNextImageKHR");
        outImageIndex = 0u;
        outTexture = {};
        return false;
    }
    if (res != VK_SUCCESS && res != VK_SUBOPTIMAL_KHR) {
        device_.EmitDiagnostic(
            DiagnosticSubsystem::Rhi,
            DiagnosticSeverity::Error,
            "vkAcquireNextImageKHR failed");
        outImageIndex = 0u;
        outTexture = {};
        return false;
    }

    outImageIndex = imageIndex;
    outTexture = images_[imageIndex].handle;
    return true;
}

bool VulkanSwapchain::Present(uint32_t imageIndex) {
    if (headless_) {
        return width_ > 0u && height_ > 0u;
    }

    if (swapchain_ == VK_NULL_HANDLE || imageIndex >= renderFinishedSemaphores_.size()) {
        return false;
    }

    VkSemaphore waitSem = renderFinishedSemaphores_[imageIndex];
    VkPresentInfoKHR presentInfo{};
    presentInfo.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    presentInfo.waitSemaphoreCount = 1u;
    presentInfo.pWaitSemaphores = &waitSem;
    presentInfo.swapchainCount = 1u;
    presentInfo.pSwapchains = &swapchain_;
    presentInfo.pImageIndices = &imageIndex;

    const VkResult res = vkQueuePresentKHR(device_.GetQueue(QueueType::Graphics), &presentInfo);
    if (res == VK_ERROR_OUT_OF_DATE_KHR || res == VK_SUBOPTIMAL_KHR) {
        return false;
    }
    if (res == VK_ERROR_DEVICE_LOST) {
        device_.ReportDeviceLost("vkQueuePresentKHR");
        return false;
    }
    if (res != VK_SUCCESS) {
        device_.EmitDiagnostic(
            DiagnosticSubsystem::Rhi,
            DiagnosticSeverity::Error,
            "vkQueuePresentKHR failed");
        return false;
    }
    return true;
}

VkSemaphore VulkanSwapchain::GetImageAvailableSemaphore(uint32_t frameSlot) const noexcept {
    if (frameSlot < imageAvailableSemaphores_.size()) {
        return imageAvailableSemaphores_[frameSlot];
    }
    return VK_NULL_HANDLE;
}

VkSemaphore VulkanSwapchain::GetRenderFinishedSemaphore(uint32_t imageIndex) const noexcept {
    if (imageIndex < renderFinishedSemaphores_.size()) {
        return renderFinishedSemaphores_[imageIndex];
    }
    return VK_NULL_HANDLE;
}

} // namespace renderer::rhi::vk
