#include "vk_command.hpp"
#include "vk_device.hpp"

#include <renderer/rhi/vulkan_backend.hpp>

#include <algorithm>
#include <cassert>
#include <cstring>
#include <set>
#include <string>
#include <vector>

namespace renderer::rhi::vk {

namespace {

[[maybe_unused]] bool HasLayer(const std::vector<VkLayerProperties>& layers, const char* name) {
    for (const auto& layer : layers) {
        if (std::strcmp(layer.layerName, name) == 0) {
            return true;
        }
    }
    return false;
}

bool HasExtension(const std::vector<VkExtensionProperties>& extensions, const char* name) {
    for (const auto& ext : extensions) {
        if (std::strcmp(ext.extensionName, name) == 0) {
            return true;
        }
    }
    return false;
}

} // namespace

// -----------------------------------------------------------------------------
// VulkanRhiDevice
// -----------------------------------------------------------------------------
VulkanRhiDevice::~VulkanRhiDevice() {
    if (device_ != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(device_);
    }

    const uint32_t liveCount = GetLiveResourceCount();
    if (liveCount > 0u) {
        EmitDiagnostic(
            DiagnosticSubsystem::Resource,
            DiagnosticSeverity::Error,
            "VulkanRhiDevice destroyed with " + std::to_string(liveCount) + " unreleased resource(s) (leak)");
    }

    if (allocator_ != VK_NULL_HANDLE) {
        vmaDestroyAllocator(allocator_);
        allocator_ = VK_NULL_HANDLE;
    }

    if (device_ != VK_NULL_HANDLE) {
        vkDestroyDevice(device_, nullptr);
        device_ = VK_NULL_HANDLE;
    }

#if defined(RENDERER_ENABLE_DEBUG_UTILS) && RENDERER_ENABLE_DEBUG_UTILS
    if (debugMessenger_ != VK_NULL_HANDLE && instance_ != VK_NULL_HANDLE &&
        vkDestroyDebugUtilsMessengerEXT != nullptr) {
        vkDestroyDebugUtilsMessengerEXT(instance_, debugMessenger_, nullptr);
        debugMessenger_ = VK_NULL_HANDLE;
    }
#endif

    if (instance_ != VK_NULL_HANDLE) {
        vkDestroyInstance(instance_, nullptr);
        instance_ = VK_NULL_HANDLE;
    }
}

void VulkanRhiDevice::EmitDiagnostic(
    DiagnosticSubsystem subsystem,
    DiagnosticSeverity severity,
    std::string_view message) const {
    if (diagnostics_ != nullptr) {
        diagnostics_->Emit(subsystem, severity, message);
    } else {
        DefaultStderrDiagnosticCallback(DiagnosticMessage{subsystem, severity, message});
    }
}

void VulkanRhiDevice::SetDeviceLostContext(uint64_t lastTimelineValue, std::string_view activePasses) {
    lastSubmittedTimelineValue_ = lastTimelineValue;
    activePassContext_ = std::string(activePasses);
}

void VulkanRhiDevice::ReportDeviceLost(std::string_view operation) {
    deviceLost_ = true;
    std::string msg = "VK_ERROR_DEVICE_LOST during ";
    msg += operation;
    msg += " (lastFrameTimeline=";
    msg += std::to_string(lastSubmittedTimelineValue_);
    msg += ", activePasses=[";
    msg += activePassContext_.empty() ? "none" : activePassContext_;
    msg += "])";
    EmitDiagnostic(DiagnosticSubsystem::Rhi, DiagnosticSeverity::Fatal, msg);
}

VKAPI_ATTR VkBool32 VKAPI_CALL VulkanRhiDevice::DebugUtilsCallback(
    VkDebugUtilsMessageSeverityFlagBitsEXT severity,
    VkDebugUtilsMessageTypeFlagsEXT type,
    const VkDebugUtilsMessengerCallbackDataEXT* callbackData,
    void* userData) {
    auto* self = static_cast<VulkanRhiDevice*>(userData);
    const char* msg = (callbackData != nullptr && callbackData->pMessage != nullptr)
        ? callbackData->pMessage
        : "(empty Vulkan validation message)";

    DiagnosticSeverity diagSeverity = DiagnosticSeverity::Info;
    if ((severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) != 0u) {
        diagSeverity = DiagnosticSeverity::Error;
    } else if ((severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT) != 0u) {
        diagSeverity = DiagnosticSeverity::Warn;
    } else if ((severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_VERBOSE_BIT_EXT) != 0u) {
        diagSeverity = DiagnosticSeverity::Trace;
    }

    const DiagnosticSubsystem subsystem =
        ((type & (VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                  VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT)) != 0u)
            ? DiagnosticSubsystem::Validation
            : DiagnosticSubsystem::Rhi;

    if (self != nullptr) {
        self->EmitDiagnostic(subsystem, diagSeverity, msg);
        if (subsystem == DiagnosticSubsystem::Validation && diagSeverity == DiagnosticSeverity::Error) {
            if (self->validationErrorAction_ == ValidationErrorAction::BreakInDebugger) {
#if defined(_MSC_VER)
                __debugbreak();
#endif
            } else if (self->validationErrorAction_ == ValidationErrorAction::Assert) {
                assert(false && "Vulkan validation error");
            }
        }
    } else {
        DefaultStderrDiagnosticCallback(DiagnosticMessage{subsystem, diagSeverity, msg});
    }

    return VK_FALSE;
}

bool VulkanRhiDevice::Initialize(const DeviceDesc& desc) {
    diagnostics_ = desc.diagnostics;
    validationErrorAction_ = desc.validationErrorAction;

    if (volkInitialize() != VK_SUCCESS) {
        EmitDiagnostic(
            DiagnosticSubsystem::Rhi,
            DiagnosticSeverity::Error,
            "volkInitialize() failed: Vulkan loader not found");
        return false;
    }

    if (!CreateInstance(desc)) {
        return false;
    }
    if (!SelectPhysicalDevice()) {
        return false;
    }
    if (!CreateLogicalDevice()) {
        return false;
    }
    if (!CreateAllocator()) {
        return false;
    }

    return true;
}

bool VulkanRhiDevice::CreateInstance(const DeviceDesc& desc) {
    uint32_t layerCount = 0u;
    vkEnumerateInstanceLayerProperties(&layerCount, nullptr);
    std::vector<VkLayerProperties> availableLayers(layerCount);
    if (layerCount > 0u) {
        vkEnumerateInstanceLayerProperties(&layerCount, availableLayers.data());
    }

    uint32_t extCount = 0u;
    vkEnumerateInstanceExtensionProperties(nullptr, &extCount, nullptr);
    std::vector<VkExtensionProperties> availableExtensions(extCount);
    if (extCount > 0u) {
        vkEnumerateInstanceExtensionProperties(nullptr, &extCount, availableExtensions.data());
    }

    std::vector<const char*> enabledLayers;
#if !defined(RENDERER_BUILD_RELEASE) || !RENDERER_BUILD_RELEASE
    if (desc.validationMode != ValidationMode::Disabled) {
        constexpr const char* kValidationLayer = "VK_LAYER_KHRONOS_validation";
        if (HasLayer(availableLayers, kValidationLayer)) {
            enabledLayers.push_back(kValidationLayer);
            validationEnabled_ = true;
        } else if (desc.validationMode == ValidationMode::Required) {
            EmitDiagnostic(
                DiagnosticSubsystem::Validation,
                DiagnosticSeverity::Error,
                "Required Vulkan validation layer VK_LAYER_KHRONOS_validation is not installed");
            return false;
        } else {
            EmitDiagnostic(
                DiagnosticSubsystem::Validation,
                DiagnosticSeverity::Warn,
                "VK_LAYER_KHRONOS_validation not found; continuing without validation (EnabledBestEffort)");
        }
    }
#else
    (void)availableLayers;
    (void)desc;
#endif

    std::vector<const char*> enabledExtensions;
    if (HasExtension(availableExtensions, VK_KHR_SURFACE_EXTENSION_NAME)) {
        enabledExtensions.push_back(VK_KHR_SURFACE_EXTENSION_NAME);
    }
#if defined(_WIN32)
    if (HasExtension(availableExtensions, VK_KHR_WIN32_SURFACE_EXTENSION_NAME)) {
        enabledExtensions.push_back(VK_KHR_WIN32_SURFACE_EXTENSION_NAME);
    }
#elif defined(__APPLE__)
    if (HasExtension(availableExtensions, "VK_EXT_metal_surface")) {
        enabledExtensions.push_back("VK_EXT_metal_surface");
    }
#elif defined(__linux__)
    if (HasExtension(availableExtensions, "VK_KHR_xlib_surface")) {
        enabledExtensions.push_back("VK_KHR_xlib_surface");
    }
    if (HasExtension(availableExtensions, "VK_KHR_wayland_surface")) {
        enabledExtensions.push_back("VK_KHR_wayland_surface");
    }
#endif

#if defined(RENDERER_ENABLE_DEBUG_UTILS) && RENDERER_ENABLE_DEBUG_UTILS
    if ((desc.enableDebugUtils || validationEnabled_) &&
        HasExtension(availableExtensions, VK_EXT_DEBUG_UTILS_EXTENSION_NAME)) {
        enabledExtensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
        debugUtilsEnabled_ = true;
    }
#endif

    VkApplicationInfo appInfo{};
    appInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    appInfo.pApplicationName = "renderer_for_game_engine";
    appInfo.applicationVersion = VK_MAKE_API_VERSION(0, 0, 1, 0);
    appInfo.pEngineName = "renderer_core";
    appInfo.engineVersion = VK_MAKE_API_VERSION(0, 0, 1, 0);
    appInfo.apiVersion = VK_API_VERSION_1_3;

    void* pNextChain = nullptr;
#if !defined(RENDERER_BUILD_RELEASE) || !RENDERER_BUILD_RELEASE
    // Enable Synchronization Validation alongside Core Validation (ADR-0007).
    const VkValidationFeatureEnableEXT validationEnables[] = {
        VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT,
    };
    VkValidationFeaturesEXT validationFeatures{};
    validationFeatures.sType = VK_STRUCTURE_TYPE_VALIDATION_FEATURES_EXT;
    validationFeatures.enabledValidationFeatureCount = 1u;
    validationFeatures.pEnabledValidationFeatures = validationEnables;
    if (validationEnabled_) {
        validationFeatures.pNext = pNextChain;
        pNextChain = &validationFeatures;
    }
#endif

#if defined(RENDERER_ENABLE_DEBUG_UTILS) && RENDERER_ENABLE_DEBUG_UTILS
    VkDebugUtilsMessengerCreateInfoEXT debugCreateInfo{};
    debugCreateInfo.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
    debugCreateInfo.messageSeverity =
        VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
        VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
    debugCreateInfo.messageType =
        VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
        VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
        VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
    debugCreateInfo.pfnUserCallback = &VulkanRhiDevice::DebugUtilsCallback;
    debugCreateInfo.pUserData = this;
    if (debugUtilsEnabled_) {
        debugCreateInfo.pNext = pNextChain;
        pNextChain = &debugCreateInfo;
    }
#endif

    VkInstanceCreateInfo createInfo{};
    createInfo.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    createInfo.pNext = pNextChain;
    createInfo.pApplicationInfo = &appInfo;
    createInfo.enabledLayerCount = static_cast<uint32_t>(enabledLayers.size());
    createInfo.ppEnabledLayerNames = enabledLayers.empty() ? nullptr : enabledLayers.data();
    createInfo.enabledExtensionCount = static_cast<uint32_t>(enabledExtensions.size());
    createInfo.ppEnabledExtensionNames = enabledExtensions.empty() ? nullptr : enabledExtensions.data();

    if (vkCreateInstance(&createInfo, nullptr, &instance_) != VK_SUCCESS) {
        EmitDiagnostic(
            DiagnosticSubsystem::Rhi,
            DiagnosticSeverity::Error,
            "vkCreateInstance failed");
        return false;
    }

    volkLoadInstanceOnly(instance_);

#if defined(RENDERER_ENABLE_DEBUG_UTILS) && RENDERER_ENABLE_DEBUG_UTILS
    if (debugUtilsEnabled_ && vkCreateDebugUtilsMessengerEXT != nullptr) {
        if (vkCreateDebugUtilsMessengerEXT(instance_, &debugCreateInfo, nullptr, &debugMessenger_) != VK_SUCCESS) {
            EmitDiagnostic(
                DiagnosticSubsystem::Validation,
                DiagnosticSeverity::Warn,
                "Failed to create VkDebugUtilsMessengerEXT");
            debugMessenger_ = VK_NULL_HANDLE;
        }
    }
#endif

    EmitDiagnostic(
        DiagnosticSubsystem::Rhi,
        DiagnosticSeverity::Info,
        std::string("Vulkan 1.3 instance created (validation=") +
            (validationEnabled_ ? "Core+SyncVal" : "off") +
            ", debugUtils=" + (debugUtilsEnabled_ ? "on" : "off") + ")");
    return true;
}

bool VulkanRhiDevice::SelectPhysicalDevice() {
    uint32_t deviceCount = 0u;
    vkEnumeratePhysicalDevices(instance_, &deviceCount, nullptr);
    if (deviceCount == 0u) {
        EmitDiagnostic(
            DiagnosticSubsystem::Rhi,
            DiagnosticSeverity::Error,
            "No Vulkan physical devices found");
        return false;
    }

    std::vector<VkPhysicalDevice> devices(deviceCount);
    vkEnumeratePhysicalDevices(instance_, &deviceCount, devices.data());

    int bestScore = -1;
    VkPhysicalDevice bestDevice = VK_NULL_HANDLE;
    uint32_t bestGraphicsFamily = UINT32_MAX;
    uint32_t bestComputeFamily = UINT32_MAX;
    uint32_t bestTransferFamily = UINT32_MAX;
    bool bestHasSwapchain = false;
    bool bestHasAnisotropy = false;
    VkPhysicalDeviceProperties bestProps{};

    for (VkPhysicalDevice candidate : devices) {
        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(candidate, &props);
        if (props.apiVersion < VK_API_VERSION_1_3) {
            continue;
        }

        VkPhysicalDeviceVulkan13Features vk13{};
        vk13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
        VkPhysicalDeviceVulkan12Features vk12{};
        vk12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
        vk12.pNext = &vk13;
        VkPhysicalDeviceFeatures2 features2{};
        features2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
        features2.pNext = &vk12;
        vkGetPhysicalDeviceFeatures2(candidate, &features2);

        const bool requiredFeaturesOk =
            (vk13.dynamicRendering == VK_TRUE) &&
            (vk13.synchronization2 == VK_TRUE) &&
            (vk12.timelineSemaphore == VK_TRUE) &&
            (vk12.descriptorIndexing == VK_TRUE) &&
            (vk12.shaderSampledImageArrayNonUniformIndexing == VK_TRUE) &&
            (vk12.descriptorBindingPartiallyBound == VK_TRUE) &&
            (vk12.descriptorBindingSampledImageUpdateAfterBind == VK_TRUE) &&
            (vk12.descriptorBindingStorageBufferUpdateAfterBind == VK_TRUE) &&
            (vk12.descriptorBindingVariableDescriptorCount == VK_TRUE) &&
            (vk12.runtimeDescriptorArray == VK_TRUE) &&
            (vk12.bufferDeviceAddress == VK_TRUE) &&
            (vk12.drawIndirectCount == VK_TRUE) &&
            (features2.features.multiDrawIndirect == VK_TRUE);

        if (!requiredFeaturesOk) {
            continue;
        }

        uint32_t qfCount = 0u;
        vkGetPhysicalDeviceQueueFamilyProperties(candidate, &qfCount, nullptr);
        std::vector<VkQueueFamilyProperties> qfProps(qfCount);
        vkGetPhysicalDeviceQueueFamilyProperties(candidate, &qfCount, qfProps.data());

        uint32_t gfxFamily = UINT32_MAX;
        uint32_t cmpFamily = UINT32_MAX;
        uint32_t xferFamily = UINT32_MAX;
        for (uint32_t i = 0u; i < qfCount; ++i) {
            if ((qfProps[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) != 0u && gfxFamily == UINT32_MAX) {
                gfxFamily = i;
            }
            if ((qfProps[i].queueFlags & VK_QUEUE_COMPUTE_BIT) != 0u &&
                (qfProps[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) == 0u &&
                cmpFamily == UINT32_MAX) {
                cmpFamily = i;
            }
            if ((qfProps[i].queueFlags & VK_QUEUE_TRANSFER_BIT) != 0u &&
                (qfProps[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) == 0u &&
                (qfProps[i].queueFlags & VK_QUEUE_COMPUTE_BIT) == 0u &&
                xferFamily == UINT32_MAX) {
                xferFamily = i;
            }
        }
        if (gfxFamily == UINT32_MAX) {
            continue;
        }
        if (cmpFamily == UINT32_MAX) {
            cmpFamily = gfxFamily;
        }
        if (xferFamily == UINT32_MAX) {
            xferFamily = gfxFamily;
        }

        uint32_t devExtCount = 0u;
        vkEnumerateDeviceExtensionProperties(candidate, nullptr, &devExtCount, nullptr);
        std::vector<VkExtensionProperties> devExts(devExtCount);
        if (devExtCount > 0u) {
            vkEnumerateDeviceExtensionProperties(candidate, nullptr, &devExtCount, devExts.data());
        }
        const bool hasSwapchain = HasExtension(devExts, VK_KHR_SWAPCHAIN_EXTENSION_NAME);

        int score = 0;
        if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) {
            score += 1000;
        } else if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) {
            score += 100;
        }
        if (hasSwapchain) {
            score += 50;
        }

        if (score > bestScore) {
            bestScore = score;
            bestDevice = candidate;
            bestGraphicsFamily = gfxFamily;
            bestComputeFamily = cmpFamily;
            bestTransferFamily = xferFamily;
            bestHasSwapchain = hasSwapchain;
            bestHasAnisotropy = (features2.features.samplerAnisotropy == VK_TRUE);
            bestProps = props;
        }
    }

    if (bestDevice == VK_NULL_HANDLE) {
        EmitDiagnostic(
            DiagnosticSubsystem::Rhi,
            DiagnosticSeverity::Error,
            "No physical device meets Vulkan 1.3 feature requirements");
        return false;
    }

    physicalDevice_ = bestDevice;
    graphicsQueueFamily_ = bestGraphicsFamily;
    computeQueueFamily_ = bestComputeFamily;
    transferQueueFamily_ = bestTransferFamily;
    swapchainExtensionEnabled_ = bestHasSwapchain;
    samplerAnisotropyEnabled_ = bestHasAnisotropy;

    capabilities_.timestampPeriodNs = bestProps.limits.timestampPeriod;
    capabilities_.minUniformBufferOffsetAlignment = bestProps.limits.minUniformBufferOffsetAlignment;
    capabilities_.minStorageBufferOffsetAlignment = bestProps.limits.minStorageBufferOffsetAlignment;
    capabilities_.maxPushConstantsSize = bestProps.limits.maxPushConstantsSize;
    capabilities_.maxDescriptorSetSampledImages = bestProps.limits.maxDescriptorSetSampledImages;
    capabilities_.maxDrawIndirectCount = bestProps.limits.maxDrawIndirectCount;
    capabilities_.supportsTimestampQueries = (bestProps.limits.timestampComputeAndGraphics == VK_TRUE);
    capabilities_.supportsIndirectDraw = true;
    capabilities_.supportsDrawIndirectCount = true;
    capabilities_.supportsDescriptorIndexing = true;
    capabilities_.supportsBufferDeviceAddress = true;
    capabilities_.supportsMeshShaders = false;
    capabilities_.supportsRayTracing = false;

    EmitDiagnostic(
        DiagnosticSubsystem::Rhi,
        DiagnosticSeverity::Info,
        std::string("Selected Vulkan 1.3 GPU: ") + bestProps.deviceName);
    return true;
}

bool VulkanRhiDevice::CreateLogicalDevice() {
    std::set<uint32_t> uniqueFamilies{graphicsQueueFamily_, computeQueueFamily_, transferQueueFamily_};
    const float priority = 1.0f;
    std::vector<VkDeviceQueueCreateInfo> queueInfos;
    queueInfos.reserve(uniqueFamilies.size());
    for (uint32_t family : uniqueFamilies) {
        VkDeviceQueueCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        info.queueFamilyIndex = family;
        info.queueCount = 1u;
        info.pQueuePriorities = &priority;
        queueInfos.push_back(info);
    }

    std::vector<const char*> deviceExtensions;
    if (swapchainExtensionEnabled_) {
        deviceExtensions.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
    }

    VkPhysicalDeviceVulkan13Features vk13{};
    vk13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
    vk13.dynamicRendering = VK_TRUE;
    vk13.synchronization2 = VK_TRUE;

    VkPhysicalDeviceVulkan12Features vk12{};
    vk12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
    vk12.pNext = &vk13;
    vk12.timelineSemaphore = VK_TRUE;
    vk12.descriptorIndexing = VK_TRUE;
    vk12.shaderSampledImageArrayNonUniformIndexing = VK_TRUE;
    vk12.descriptorBindingPartiallyBound = VK_TRUE;
    vk12.descriptorBindingSampledImageUpdateAfterBind = VK_TRUE;
    vk12.descriptorBindingStorageBufferUpdateAfterBind = VK_TRUE;
    vk12.descriptorBindingVariableDescriptorCount = VK_TRUE;
    vk12.runtimeDescriptorArray = VK_TRUE;
    vk12.bufferDeviceAddress = VK_TRUE;
    vk12.drawIndirectCount = VK_TRUE;

    VkPhysicalDeviceVulkan11Features vk11{};
    vk11.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES;
    vk11.pNext = &vk12;
    vk11.shaderDrawParameters = VK_TRUE;

    VkPhysicalDeviceFeatures2 features2{};
    features2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
    features2.pNext = &vk11;
    features2.features.multiDrawIndirect = VK_TRUE;
    features2.features.samplerAnisotropy = samplerAnisotropyEnabled_ ? VK_TRUE : VK_FALSE;

    VkDeviceCreateInfo createInfo{};
    createInfo.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    createInfo.pNext = &features2;
    createInfo.queueCreateInfoCount = static_cast<uint32_t>(queueInfos.size());
    createInfo.pQueueCreateInfos = queueInfos.data();
    createInfo.enabledExtensionCount = static_cast<uint32_t>(deviceExtensions.size());
    createInfo.ppEnabledExtensionNames = deviceExtensions.empty() ? nullptr : deviceExtensions.data();

    if (vkCreateDevice(physicalDevice_, &createInfo, nullptr, &device_) != VK_SUCCESS) {
        EmitDiagnostic(
            DiagnosticSubsystem::Rhi,
            DiagnosticSeverity::Error,
            "vkCreateDevice failed");
        return false;
    }

    volkLoadDevice(device_);

    vkGetDeviceQueue(device_, graphicsQueueFamily_, 0u, &graphicsQueue_);
    vkGetDeviceQueue(device_, computeQueueFamily_, 0u, &computeQueue_);
    vkGetDeviceQueue(device_, transferQueueFamily_, 0u, &transferQueue_);
    return true;
}

bool VulkanRhiDevice::CreateAllocator() {
    VmaVulkanFunctions vmaFuncs{};
    vmaFuncs.vkGetInstanceProcAddr = vkGetInstanceProcAddr;
    vmaFuncs.vkGetDeviceProcAddr = vkGetDeviceProcAddr;

    VmaAllocatorCreateInfo allocInfo{};
    allocInfo.flags = VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT;
    allocInfo.physicalDevice = physicalDevice_;
    allocInfo.device = device_;
    allocInfo.instance = instance_;
    allocInfo.pVulkanFunctions = &vmaFuncs;
    allocInfo.vulkanApiVersion = VK_API_VERSION_1_3;

    if (vmaCreateAllocator(&allocInfo, &allocator_) != VK_SUCCESS) {
        EmitDiagnostic(
            DiagnosticSubsystem::Rhi,
            DiagnosticSeverity::Error,
            "vmaCreateAllocator failed");
        return false;
    }
    return true;
}

VkQueue VulkanRhiDevice::GetQueue(QueueType type) const noexcept {
    switch (type) {
    case QueueType::Compute: return computeQueue_;
    case QueueType::Transfer: return transferQueue_;
    case QueueType::Graphics:
    default: return graphicsQueue_;
    }
}

uint32_t VulkanRhiDevice::GetQueueFamilyIndex(QueueType type) const noexcept {
    switch (type) {
    case QueueType::Compute: return computeQueueFamily_;
    case QueueType::Transfer: return transferQueueFamily_;
    case QueueType::Graphics:
    default: return graphicsQueueFamily_;
    }
}

BufferHandle VulkanRhiDevice::CreateBuffer(const BufferDesc& desc) {
    if (desc.size == 0u) {
        EmitDiagnostic(DiagnosticSubsystem::Rhi, DiagnosticSeverity::Warn, "CreateBuffer called with size == 0");
        return {};
    }

    VkBufferUsageFlags usage = VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
    if (HasFlag(desc.usage, BufferUsageFlags::Vertex)) {
        usage |= VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
    }
    if (HasFlag(desc.usage, BufferUsageFlags::Index)) {
        usage |= VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
    }
    if (HasFlag(desc.usage, BufferUsageFlags::Uniform)) {
        usage |= VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
    }
    if (HasFlag(desc.usage, BufferUsageFlags::Storage)) {
        usage |= VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    }
    if (HasFlag(desc.usage, BufferUsageFlags::Indirect)) {
        usage |= VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT;
    }
    if (HasFlag(desc.usage, BufferUsageFlags::TransferSrc)) {
        usage |= VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    }
    if (HasFlag(desc.usage, BufferUsageFlags::TransferDst)) {
        usage |= VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    }

    VkBufferCreateInfo bufInfo{};
    bufInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bufInfo.size = desc.size;
    bufInfo.usage = usage;
    bufInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

    VmaAllocationCreateInfo vmaInfo{};
    bool persistentlyMapped = false;
    switch (desc.memoryUsage) {
    case MemoryUsage::GpuOnly:
        vmaInfo.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        break;
    case MemoryUsage::CpuToGpu:
        vmaInfo.usage = VMA_MEMORY_USAGE_AUTO;
        vmaInfo.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                        VMA_ALLOCATION_CREATE_MAPPED_BIT;
        persistentlyMapped = true;
        break;
    case MemoryUsage::GpuToCpu:
        vmaInfo.usage = VMA_MEMORY_USAGE_AUTO;
        vmaInfo.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT |
                        VMA_ALLOCATION_CREATE_MAPPED_BIT;
        persistentlyMapped = true;
        break;
    }

    VulkanBufferEntry entry{};
    entry.size = desc.size;
    entry.memoryUsage = desc.memoryUsage;
    entry.persistentlyMapped = persistentlyMapped;
    entry.debugName = std::string(desc.debugName);

    if (vmaCreateBuffer(allocator_, &bufInfo, &vmaInfo, &entry.buffer, &entry.allocation, &entry.allocInfo) !=
        VK_SUCCESS) {
        EmitDiagnostic(DiagnosticSubsystem::Rhi, DiagnosticSeverity::Error, "vmaCreateBuffer failed");
        return {};
    }

    SetDebugObjectName(
        device_,
        VK_OBJECT_TYPE_BUFFER,
        reinterpret_cast<uint64_t>(entry.buffer),
        desc.debugName,
        debugUtilsEnabled_);

    std::lock_guard<std::mutex> lock(resourceMutex_);
    return buffers_.Allocate(std::move(entry));
}

void VulkanRhiDevice::DestroyBuffer(BufferHandle handle) {
    VulkanBufferEntry entry{};
    {
        std::lock_guard<std::mutex> lock(resourceMutex_);
        if (!buffers_.Release(handle, &entry)) {
            EmitDiagnostic(
                DiagnosticSubsystem::Resource,
                DiagnosticSeverity::Warn,
                "DestroyBuffer called with invalid or stale handle");
            return;
        }
    }

    if (entry.buffer != VK_NULL_HANDLE && entry.allocation != VK_NULL_HANDLE) {
        vmaDestroyBuffer(allocator_, entry.buffer, entry.allocation);
    }
}

void* VulkanRhiDevice::MapBuffer(BufferHandle handle) {
    std::lock_guard<std::mutex> lock(resourceMutex_);
    VulkanBufferEntry* entry = buffers_.Get(handle);
    if (entry == nullptr) {
        EmitDiagnostic(DiagnosticSubsystem::Resource, DiagnosticSeverity::Warn, "MapBuffer called with invalid handle");
        return nullptr;
    }
    if (entry->memoryUsage == MemoryUsage::GpuOnly) {
        EmitDiagnostic(
            DiagnosticSubsystem::Resource,
            DiagnosticSeverity::Warn,
            "MapBuffer called on GpuOnly buffer '" + entry->debugName + "'");
        return nullptr;
    }
    if (entry->persistentlyMapped && entry->allocInfo.pMappedData != nullptr) {
        entry->mapped = true;
        return entry->allocInfo.pMappedData;
    }
    void* ptr = nullptr;
    if (vmaMapMemory(allocator_, entry->allocation, &ptr) != VK_SUCCESS) {
        EmitDiagnostic(DiagnosticSubsystem::Rhi, DiagnosticSeverity::Error, "vmaMapMemory failed");
        return nullptr;
    }
    entry->mapped = true;
    return ptr;
}

void VulkanRhiDevice::UnmapBuffer(BufferHandle handle) {
    std::lock_guard<std::mutex> lock(resourceMutex_);
    VulkanBufferEntry* entry = buffers_.Get(handle);
    if (entry == nullptr || !entry->mapped) {
        return;
    }
    if (!entry->persistentlyMapped) {
        vmaUnmapMemory(allocator_, entry->allocation);
    }
    entry->mapped = false;
}

TextureHandle VulkanRhiDevice::CreateTexture(const TextureDesc& desc) {
    const VkFormat vkFormat = ToVkFormat(desc.format);
    if (vkFormat == VK_FORMAT_UNDEFINED || desc.width == 0u || desc.height == 0u) {
        EmitDiagnostic(DiagnosticSubsystem::Rhi, DiagnosticSeverity::Warn, "CreateTexture called with invalid format or dimensions");
        return {};
    }

    VkImageUsageFlags usage = 0u;
    if (HasFlag(desc.usage, TextureUsageFlags::Sampled)) {
        usage |= VK_IMAGE_USAGE_SAMPLED_BIT;
    }
    if (HasFlag(desc.usage, TextureUsageFlags::Storage)) {
        usage |= VK_IMAGE_USAGE_STORAGE_BIT;
    }
    if (HasFlag(desc.usage, TextureUsageFlags::ColorAttachment)) {
        usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    }
    if (HasFlag(desc.usage, TextureUsageFlags::DepthStencilAttachment)) {
        usage |= VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    }
    if (HasFlag(desc.usage, TextureUsageFlags::TransferSrc)) {
        usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    }
    if (HasFlag(desc.usage, TextureUsageFlags::TransferDst)) {
        usage |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    }

    VkImageCreateInfo imgInfo{};
    imgInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    imgInfo.imageType = (desc.depth > 1u) ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
    imgInfo.format = vkFormat;
    imgInfo.extent = {desc.width, desc.height, std::max(1u, desc.depth)};
    imgInfo.mipLevels = std::max(1u, desc.mipLevels);
    imgInfo.arrayLayers = std::max(1u, desc.arrayLayers);
    imgInfo.samples = static_cast<VkSampleCountFlagBits>(std::max(1u, desc.sampleCount));
    imgInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
    imgInfo.usage = usage;
    imgInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    imgInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    VmaAllocationCreateInfo vmaInfo{};
    vmaInfo.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;

    VulkanTextureEntry entry{};
    entry.width = desc.width;
    entry.height = desc.height;
    entry.mipLevels = imgInfo.mipLevels;
    entry.arrayLayers = imgInfo.arrayLayers;
    entry.format = desc.format;
    entry.ownsImage = true;
    entry.debugName = std::string(desc.debugName);

    if (vmaCreateImage(allocator_, &imgInfo, &vmaInfo, &entry.image, &entry.allocation, nullptr) != VK_SUCCESS) {
        EmitDiagnostic(DiagnosticSubsystem::Rhi, DiagnosticSeverity::Error, "vmaCreateImage failed");
        return {};
    }

    VkImageViewCreateInfo viewInfo{};
    viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    viewInfo.image = entry.image;
    viewInfo.viewType = (desc.depth > 1u) ? VK_IMAGE_VIEW_TYPE_3D
                                          : (desc.arrayLayers > 1u ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D);
    viewInfo.format = vkFormat;
    viewInfo.subresourceRange.aspectMask = GetImageAspectFlags(desc.format);
    viewInfo.subresourceRange.baseMipLevel = 0u;
    viewInfo.subresourceRange.levelCount = imgInfo.mipLevels;
    viewInfo.subresourceRange.baseArrayLayer = 0u;
    viewInfo.subresourceRange.layerCount = imgInfo.arrayLayers;

    if (vkCreateImageView(device_, &viewInfo, nullptr, &entry.imageView) != VK_SUCCESS) {
        vmaDestroyImage(allocator_, entry.image, entry.allocation);
        EmitDiagnostic(DiagnosticSubsystem::Rhi, DiagnosticSeverity::Error, "vkCreateImageView failed");
        return {};
    }

    SetDebugObjectName(
        device_,
        VK_OBJECT_TYPE_IMAGE,
        reinterpret_cast<uint64_t>(entry.image),
        desc.debugName,
        debugUtilsEnabled_);
    SetDebugObjectName(
        device_,
        VK_OBJECT_TYPE_IMAGE_VIEW,
        reinterpret_cast<uint64_t>(entry.imageView),
        desc.debugName.empty() ? std::string() : std::string(desc.debugName) + "_View",
        debugUtilsEnabled_);

    std::lock_guard<std::mutex> lock(resourceMutex_);
    return textures_.Allocate(std::move(entry));
}

void VulkanRhiDevice::DestroyTexture(TextureHandle handle) {
    VulkanTextureEntry entry{};
    {
        std::lock_guard<std::mutex> lock(resourceMutex_);
        if (!textures_.Release(handle, &entry)) {
            EmitDiagnostic(
                DiagnosticSubsystem::Resource,
                DiagnosticSeverity::Warn,
                "DestroyTexture called with invalid or stale handle");
            return;
        }
    }

    if (entry.ownsImage) {
        if (entry.imageView != VK_NULL_HANDLE) {
            vkDestroyImageView(device_, entry.imageView, nullptr);
        }
        if (entry.image != VK_NULL_HANDLE && entry.allocation != VK_NULL_HANDLE) {
            vmaDestroyImage(allocator_, entry.image, entry.allocation);
        }
    }
}

SamplerHandle VulkanRhiDevice::CreateSampler(const SamplerDesc& desc) {
    VkSamplerCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    info.magFilter = ToVkFilter(desc.magFilter);
    info.minFilter = ToVkFilter(desc.minFilter);
    info.mipmapMode = ToVkMipmapMode(desc.mipmapMode);
    info.addressModeU = ToVkAddressMode(desc.addressModeU);
    info.addressModeV = ToVkAddressMode(desc.addressModeV);
    info.addressModeW = ToVkAddressMode(desc.addressModeW);
    info.mipLodBias = desc.mipLodBias;
    info.anisotropyEnable = (desc.anisotropyEnable && samplerAnisotropyEnabled_) ? VK_TRUE : VK_FALSE;
    info.maxAnisotropy = desc.maxAnisotropy;
    info.compareEnable = VK_FALSE;
    info.minLod = desc.minLod;
    info.maxLod = desc.maxLod;
    info.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK;

    VulkanSamplerEntry entry{};
    entry.debugName = std::string(desc.debugName);
    if (vkCreateSampler(device_, &info, nullptr, &entry.sampler) != VK_SUCCESS) {
        EmitDiagnostic(DiagnosticSubsystem::Rhi, DiagnosticSeverity::Error, "vkCreateSampler failed");
        return {};
    }

    SetDebugObjectName(
        device_,
        VK_OBJECT_TYPE_SAMPLER,
        reinterpret_cast<uint64_t>(entry.sampler),
        desc.debugName,
        debugUtilsEnabled_);

    std::lock_guard<std::mutex> lock(resourceMutex_);
    return samplers_.Allocate(std::move(entry));
}

void VulkanRhiDevice::DestroySampler(SamplerHandle handle) {
    VulkanSamplerEntry entry{};
    {
        std::lock_guard<std::mutex> lock(resourceMutex_);
        if (!samplers_.Release(handle, &entry)) {
            EmitDiagnostic(
                DiagnosticSubsystem::Resource,
                DiagnosticSeverity::Warn,
                "DestroySampler called with invalid or stale handle");
            return;
        }
    }
    if (entry.sampler != VK_NULL_HANDLE) {
        vkDestroySampler(device_, entry.sampler, nullptr);
    }
}

ShaderModuleHandle VulkanRhiDevice::CreateShaderModule(const ShaderModuleDesc& desc) {
    const std::span<const uint32_t> words = desc.GetSpirvWords();
    if (words.empty()) {
        EmitDiagnostic(DiagnosticSubsystem::Rhi, DiagnosticSeverity::Error, "CreateShaderModule called with empty SPIR-V");
        return {};
    }

    VkShaderModuleCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    info.codeSize = words.size() * sizeof(uint32_t);
    info.pCode = words.data();

    VulkanShaderModuleEntry entry{};
    entry.stage = desc.stage;
    entry.entryPoint = desc.entryPoint.empty() ? "main" : std::string(desc.entryPoint);
    entry.debugName = std::string(desc.debugName);

    if (vkCreateShaderModule(device_, &info, nullptr, &entry.module) != VK_SUCCESS) {
        EmitDiagnostic(DiagnosticSubsystem::Rhi, DiagnosticSeverity::Error, "vkCreateShaderModule failed");
        return {};
    }

    SetDebugObjectName(
        device_,
        VK_OBJECT_TYPE_SHADER_MODULE,
        reinterpret_cast<uint64_t>(entry.module),
        desc.debugName,
        debugUtilsEnabled_);

    std::lock_guard<std::mutex> lock(resourceMutex_);
    return shaderModules_.Allocate(std::move(entry));
}

void VulkanRhiDevice::DestroyShaderModule(ShaderModuleHandle handle) {
    VulkanShaderModuleEntry entry{};
    {
        std::lock_guard<std::mutex> lock(resourceMutex_);
        if (!shaderModules_.Release(handle, &entry)) {
            EmitDiagnostic(
                DiagnosticSubsystem::Resource,
                DiagnosticSeverity::Warn,
                "DestroyShaderModule called with invalid or stale handle");
            return;
        }
    }
    if (entry.module != VK_NULL_HANDLE) {
        vkDestroyShaderModule(device_, entry.module, nullptr);
    }
}

DescriptorSetLayoutHandle VulkanRhiDevice::CreateDescriptorSetLayout(const DescriptorSetLayoutDesc& desc) {
    std::vector<VkDescriptorSetLayoutBinding> vkBindings;
    std::vector<VkDescriptorBindingFlags> vkBindingFlags;
    std::vector<std::vector<VkSampler>> immutableSamplerArrays;
    vkBindings.reserve(desc.bindings.size());
    vkBindingFlags.reserve(desc.bindings.size());
    immutableSamplerArrays.reserve(desc.bindings.size());

    bool hasAnyBindingFlags = false;
    for (const auto& b : desc.bindings) {
        VkDescriptorSetLayoutBinding binding{};
        binding.binding = b.binding;
        binding.descriptorType = ToVkDescriptorType(b.type);
        binding.descriptorCount = b.count;
        binding.stageFlags = ToVkShaderStageFlags(b.stageFlags);

        if (b.immutableSampler.IsValid() && b.count > 0u) {
            VulkanSamplerEntry sampEntry{};
            if (TryGetSampler(b.immutableSampler, sampEntry)) {
                immutableSamplerArrays.emplace_back(b.count, sampEntry.sampler);
                binding.pImmutableSamplers = immutableSamplerArrays.back().data();
            }
        }
        vkBindings.push_back(binding);

        VkDescriptorBindingFlags flags = 0u;
        if (HasFlag(b.flags, DescriptorBindingFlags::UpdateAfterBind)) {
            flags |= VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT;
        }
        if (HasFlag(b.flags, DescriptorBindingFlags::PartiallyBound)) {
            flags |= VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT;
        }
        if (HasFlag(b.flags, DescriptorBindingFlags::VariableDescriptorCount)) {
            flags |= VK_DESCRIPTOR_BINDING_VARIABLE_DESCRIPTOR_COUNT_BIT;
        }
        if (flags != 0u) {
            hasAnyBindingFlags = true;
        }
        vkBindingFlags.push_back(flags);
    }

    VkDescriptorSetLayoutBindingFlagsCreateInfo flagsInfo{};
    flagsInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO;
    flagsInfo.bindingCount = static_cast<uint32_t>(vkBindingFlags.size());
    flagsInfo.pBindingFlags = vkBindingFlags.data();

    VkDescriptorSetLayoutCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    info.pNext = hasAnyBindingFlags ? &flagsInfo : nullptr;
    info.flags = desc.updateAfterBindPool ? VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT : 0u;
    info.bindingCount = static_cast<uint32_t>(vkBindings.size());
    info.pBindings = vkBindings.empty() ? nullptr : vkBindings.data();

    VulkanDescriptorSetLayoutEntry entry{};
    entry.debugName = std::string(desc.debugName);
    if (vkCreateDescriptorSetLayout(device_, &info, nullptr, &entry.layout) != VK_SUCCESS) {
        EmitDiagnostic(DiagnosticSubsystem::Rhi, DiagnosticSeverity::Error, "vkCreateDescriptorSetLayout failed");
        return {};
    }

    SetDebugObjectName(
        device_,
        VK_OBJECT_TYPE_DESCRIPTOR_SET_LAYOUT,
        reinterpret_cast<uint64_t>(entry.layout),
        desc.debugName,
        debugUtilsEnabled_);

    std::lock_guard<std::mutex> lock(resourceMutex_);
    return descriptorSetLayouts_.Allocate(std::move(entry));
}

void VulkanRhiDevice::DestroyDescriptorSetLayout(DescriptorSetLayoutHandle handle) {
    VulkanDescriptorSetLayoutEntry entry{};
    {
        std::lock_guard<std::mutex> lock(resourceMutex_);
        if (!descriptorSetLayouts_.Release(handle, &entry)) {
            EmitDiagnostic(
                DiagnosticSubsystem::Resource,
                DiagnosticSeverity::Warn,
                "DestroyDescriptorSetLayout called with invalid or stale handle");
            return;
        }
    }
    if (entry.layout != VK_NULL_HANDLE) {
        vkDestroyDescriptorSetLayout(device_, entry.layout, nullptr);
    }
}

PipelineLayoutHandle VulkanRhiDevice::CreatePipelineLayout(const PipelineLayoutDesc& desc) {
    std::vector<VkDescriptorSetLayout> vkSetLayouts;
    vkSetLayouts.reserve(desc.setLayouts.size());
    for (size_t i = 0; i < desc.setLayouts.size(); ++i) {
        const DescriptorSetLayoutHandle h = desc.setLayouts[i];
        VulkanDescriptorSetLayoutEntry setEntry{};
        if (!TryGetDescriptorSetLayout(h, setEntry)) {
            EmitDiagnostic(
                DiagnosticSubsystem::Rhi,
                DiagnosticSeverity::Error,
                "CreatePipelineLayout failed: invalid or stale DescriptorSetLayoutHandle at set index " +
                    std::to_string(i));
            return {};
        }
        vkSetLayouts.push_back(setEntry.layout);
    }

    std::vector<VkPushConstantRange> vkRanges;
    VkShaderStageFlags combinedStages = 0u;
    if (!desc.pushConstantRanges.empty()) {
        vkRanges.reserve(desc.pushConstantRanges.size());
        for (const auto& r : desc.pushConstantRanges) {
            if (r.size == 0u) {
                continue;
            }
            VkPushConstantRange range{};
            range.stageFlags = ToVkShaderStageFlags(r.stageFlags);
            range.offset = r.offset;
            range.size = r.size;
            combinedStages |= range.stageFlags;
            vkRanges.push_back(range);
        }
    } else if (desc.pushConstantSize > 0u) {
        VkPushConstantRange range{};
        range.stageFlags = VK_SHADER_STAGE_ALL;
        range.offset = 0u;
        range.size = desc.pushConstantSize;
        combinedStages = VK_SHADER_STAGE_ALL;
        vkRanges.push_back(range);
    }

    VkPipelineLayoutCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    info.setLayoutCount = static_cast<uint32_t>(vkSetLayouts.size());
    info.pSetLayouts = vkSetLayouts.empty() ? nullptr : vkSetLayouts.data();
    info.pushConstantRangeCount = static_cast<uint32_t>(vkRanges.size());
    info.pPushConstantRanges = vkRanges.empty() ? nullptr : vkRanges.data();

    VulkanPipelineLayoutEntry entry{};
    entry.pushConstantStages = (combinedStages != 0u) ? combinedStages : VK_SHADER_STAGE_ALL;
    entry.debugName = std::string(desc.debugName);

    if (vkCreatePipelineLayout(device_, &info, nullptr, &entry.layout) != VK_SUCCESS) {
        EmitDiagnostic(DiagnosticSubsystem::Rhi, DiagnosticSeverity::Error, "vkCreatePipelineLayout failed");
        return {};
    }

    SetDebugObjectName(
        device_,
        VK_OBJECT_TYPE_PIPELINE_LAYOUT,
        reinterpret_cast<uint64_t>(entry.layout),
        desc.debugName,
        debugUtilsEnabled_);

    std::lock_guard<std::mutex> lock(resourceMutex_);
    return pipelineLayouts_.Allocate(std::move(entry));
}

void VulkanRhiDevice::DestroyPipelineLayout(PipelineLayoutHandle handle) {
    VulkanPipelineLayoutEntry entry{};
    {
        std::lock_guard<std::mutex> lock(resourceMutex_);
        if (!pipelineLayouts_.Release(handle, &entry)) {
            EmitDiagnostic(
                DiagnosticSubsystem::Resource,
                DiagnosticSeverity::Warn,
                "DestroyPipelineLayout called with invalid or stale handle");
            return;
        }
    }
    if (entry.layout != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(device_, entry.layout, nullptr);
    }
}

PipelineHandle VulkanRhiDevice::CreatePipeline(const PipelineDesc& desc) {
    VulkanPipelineLayoutEntry layoutEntry{};
    if (!TryGetPipelineLayout(desc.layout, layoutEntry)) {
        EmitDiagnostic(DiagnosticSubsystem::Rhi, DiagnosticSeverity::Error, "CreatePipeline called with invalid PipelineLayoutHandle");
        return {};
    }

    VulkanPipelineEntry entry{};
    entry.debugName = std::string(desc.debugName);

    if (desc.computeShader.IsValid()) {
        VulkanShaderModuleEntry csEntry{};
        {
            std::lock_guard<std::mutex> lock(resourceMutex_);
            const VulkanShaderModuleEntry* ptr = shaderModules_.Get(desc.computeShader);
            if (ptr == nullptr) {
                EmitDiagnostic(DiagnosticSubsystem::Rhi, DiagnosticSeverity::Error, "CreatePipeline: invalid compute shader handle");
                return {};
            }
            csEntry = *ptr;
        }

        VkComputePipelineCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
        info.layout = layoutEntry.layout;
        info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        info.stage.module = csEntry.module;
        info.stage.pName = csEntry.entryPoint.c_str();

        if (vkCreateComputePipelines(device_, VK_NULL_HANDLE, 1u, &info, nullptr, &entry.pipeline) != VK_SUCCESS) {
            EmitDiagnostic(DiagnosticSubsystem::Rhi, DiagnosticSeverity::Error, "vkCreateComputePipelines failed");
            return {};
        }
        entry.bindPoint = VK_PIPELINE_BIND_POINT_COMPUTE;
    } else {
        std::vector<VkPipelineShaderStageCreateInfo> stages;
        VulkanShaderModuleEntry vsEntry{};
        VulkanShaderModuleEntry fsEntry{};
        {
            std::lock_guard<std::mutex> lock(resourceMutex_);
            if (desc.vertexShader.IsValid()) {
                if (const auto* ptr = shaderModules_.Get(desc.vertexShader)) {
                    vsEntry = *ptr;
                }
            }
            if (desc.fragmentShader.IsValid()) {
                if (const auto* ptr = shaderModules_.Get(desc.fragmentShader)) {
                    fsEntry = *ptr;
                }
            }
        }

        if (vsEntry.module != VK_NULL_HANDLE) {
            VkPipelineShaderStageCreateInfo stage{};
            stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            stage.stage = VK_SHADER_STAGE_VERTEX_BIT;
            stage.module = vsEntry.module;
            stage.pName = vsEntry.entryPoint.c_str();
            stages.push_back(stage);
        }
        if (fsEntry.module != VK_NULL_HANDLE) {
            VkPipelineShaderStageCreateInfo stage{};
            stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            stage.stage = VK_SHADER_STAGE_FRAGMENT_BIT;
            stage.module = fsEntry.module;
            stage.pName = fsEntry.entryPoint.c_str();
            stages.push_back(stage);
        }

        if (stages.empty()) {
            EmitDiagnostic(DiagnosticSubsystem::Rhi, DiagnosticSeverity::Error, "CreatePipeline: no valid shader stages");
            return {};
        }

        std::vector<VkVertexInputBindingDescription> vkBindings;
        vkBindings.reserve(desc.vertexBindings.size());
        for (const auto& b : desc.vertexBindings) {
            VkVertexInputBindingDescription binding{};
            binding.binding = b.binding;
            binding.stride = b.stride;
            binding.inputRate = (b.inputRate == VertexInputRate::PerInstance)
                ? VK_VERTEX_INPUT_RATE_INSTANCE
                : VK_VERTEX_INPUT_RATE_VERTEX;
            vkBindings.push_back(binding);
        }

        std::vector<VkVertexInputAttributeDescription> vkAttrs;
        vkAttrs.reserve(desc.vertexAttributes.size());
        for (const auto& a : desc.vertexAttributes) {
            VkVertexInputAttributeDescription attr{};
            attr.location = a.location;
            attr.binding = a.binding;
            attr.format = ToVkFormat(a.format);
            attr.offset = a.offset;
            vkAttrs.push_back(attr);
        }

        VkPipelineVertexInputStateCreateInfo vertexInput{};
        vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
        vertexInput.vertexBindingDescriptionCount = static_cast<uint32_t>(vkBindings.size());
        vertexInput.pVertexBindingDescriptions = vkBindings.empty() ? nullptr : vkBindings.data();
        vertexInput.vertexAttributeDescriptionCount = static_cast<uint32_t>(vkAttrs.size());
        vertexInput.pVertexAttributeDescriptions = vkAttrs.empty() ? nullptr : vkAttrs.data();

        VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
        inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
        inputAssembly.topology = ToVkTopology(desc.topology);

        VkPipelineViewportStateCreateInfo viewportState{};
        viewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
        viewportState.viewportCount = 1u;
        viewportState.scissorCount = 1u;

        VkPipelineRasterizationStateCreateInfo rasterizer{};
        rasterizer.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
        rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
        rasterizer.cullMode = ToVkCullMode(desc.cullMode);
        rasterizer.frontFace = ToVkFrontFace(desc.frontFace);
        rasterizer.lineWidth = 1.0f;

        VkPipelineMultisampleStateCreateInfo multisample{};
        multisample.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
        multisample.rasterizationSamples = static_cast<VkSampleCountFlagBits>(std::max(1u, desc.sampleCount));

        VkPipelineDepthStencilStateCreateInfo depthStencil{};
        depthStencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
        depthStencil.depthTestEnable = desc.depthTestEnable ? VK_TRUE : VK_FALSE;
        depthStencil.depthWriteEnable = desc.depthWriteEnable ? VK_TRUE : VK_FALSE;
        depthStencil.depthCompareOp = ToVkCompareOp(desc.depthCompareOp);

        std::vector<VkFormat> colorFormats;
        colorFormats.reserve(desc.colorAttachmentFormats.size());
        for (const Format f : desc.colorAttachmentFormats) {
            colorFormats.push_back(ToVkFormat(f));
        }

        std::vector<VkPipelineColorBlendAttachmentState> blendAttachments(colorFormats.size());
        for (auto& att : blendAttachments) {
            att.colorWriteMask =
                VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
            if (desc.blendMode == BlendMode::AlphaBlend) {
                att.blendEnable = VK_TRUE;
                att.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
                att.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
                att.colorBlendOp = VK_BLEND_OP_ADD;
                att.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
                att.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
                att.alphaBlendOp = VK_BLEND_OP_ADD;
            } else if (desc.blendMode == BlendMode::Additive) {
                att.blendEnable = VK_TRUE;
                att.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
                att.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
                att.colorBlendOp = VK_BLEND_OP_ADD;
                att.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
                att.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
                att.alphaBlendOp = VK_BLEND_OP_ADD;
            }
        }

        VkPipelineColorBlendStateCreateInfo colorBlend{};
        colorBlend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
        colorBlend.attachmentCount = static_cast<uint32_t>(blendAttachments.size());
        colorBlend.pAttachments = blendAttachments.empty() ? nullptr : blendAttachments.data();

        const VkDynamicState dynamicStates[] = {
            VK_DYNAMIC_STATE_VIEWPORT,
            VK_DYNAMIC_STATE_SCISSOR,
        };
        VkPipelineDynamicStateCreateInfo dynamicState{};
        dynamicState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
        dynamicState.dynamicStateCount = 2u;
        dynamicState.pDynamicStates = dynamicStates;

        VkPipelineRenderingCreateInfo renderingInfo{};
        renderingInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
        renderingInfo.colorAttachmentCount = static_cast<uint32_t>(colorFormats.size());
        renderingInfo.pColorAttachmentFormats = colorFormats.empty() ? nullptr : colorFormats.data();
        renderingInfo.depthAttachmentFormat = ToVkFormat(desc.depthAttachmentFormat);

        VkGraphicsPipelineCreateInfo pipelineInfo{};
        pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
        pipelineInfo.pNext = &renderingInfo;
        pipelineInfo.stageCount = static_cast<uint32_t>(stages.size());
        pipelineInfo.pStages = stages.data();
        pipelineInfo.pVertexInputState = &vertexInput;
        pipelineInfo.pInputAssemblyState = &inputAssembly;
        pipelineInfo.pViewportState = &viewportState;
        pipelineInfo.pRasterizationState = &rasterizer;
        pipelineInfo.pMultisampleState = &multisample;
        pipelineInfo.pDepthStencilState = &depthStencil;
        pipelineInfo.pColorBlendState = &colorBlend;
        pipelineInfo.pDynamicState = &dynamicState;
        pipelineInfo.layout = layoutEntry.layout;

        if (vkCreateGraphicsPipelines(device_, VK_NULL_HANDLE, 1u, &pipelineInfo, nullptr, &entry.pipeline) !=
            VK_SUCCESS) {
            EmitDiagnostic(DiagnosticSubsystem::Rhi, DiagnosticSeverity::Error, "vkCreateGraphicsPipelines failed");
            return {};
        }
        entry.bindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    }

    SetDebugObjectName(
        device_,
        VK_OBJECT_TYPE_PIPELINE,
        reinterpret_cast<uint64_t>(entry.pipeline),
        desc.debugName,
        debugUtilsEnabled_);

    std::lock_guard<std::mutex> lock(resourceMutex_);
    return pipelines_.Allocate(std::move(entry));
}

void VulkanRhiDevice::DestroyPipeline(PipelineHandle handle) {
    VulkanPipelineEntry entry{};
    {
        std::lock_guard<std::mutex> lock(resourceMutex_);
        if (!pipelines_.Release(handle, &entry)) {
            EmitDiagnostic(
                DiagnosticSubsystem::Resource,
                DiagnosticSeverity::Warn,
                "DestroyPipeline called with invalid or stale handle");
            return;
        }
    }
    if (entry.pipeline != VK_NULL_HANDLE) {
        vkDestroyPipeline(device_, entry.pipeline, nullptr);
    }
}

QueryPoolHandle VulkanRhiDevice::CreateQueryPool(const QueryPoolDesc& desc) {
    if (desc.queryCount == 0u) {
        return {};
    }

    VkQueryPoolCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
    info.queryType = VK_QUERY_TYPE_TIMESTAMP;
    info.queryCount = desc.queryCount;

    VulkanQueryPoolEntry entry{};
    entry.queryCount = desc.queryCount;
    entry.debugName = std::string(desc.debugName);

    if (vkCreateQueryPool(device_, &info, nullptr, &entry.queryPool) != VK_SUCCESS) {
        EmitDiagnostic(DiagnosticSubsystem::Rhi, DiagnosticSeverity::Error, "vkCreateQueryPool failed");
        return {};
    }

    SetDebugObjectName(
        device_,
        VK_OBJECT_TYPE_QUERY_POOL,
        reinterpret_cast<uint64_t>(entry.queryPool),
        desc.debugName,
        debugUtilsEnabled_);

    std::lock_guard<std::mutex> lock(resourceMutex_);
    return queryPools_.Allocate(std::move(entry));
}

void VulkanRhiDevice::DestroyQueryPool(QueryPoolHandle handle) {
    VulkanQueryPoolEntry entry{};
    {
        std::lock_guard<std::mutex> lock(resourceMutex_);
        if (!queryPools_.Release(handle, &entry)) {
            EmitDiagnostic(
                DiagnosticSubsystem::Resource,
                DiagnosticSeverity::Warn,
                "DestroyQueryPool called with invalid or stale handle");
            return;
        }
    }
    if (entry.queryPool != VK_NULL_HANDLE) {
        vkDestroyQueryPool(device_, entry.queryPool, nullptr);
    }
}

TimelineSemaphoreHandle VulkanRhiDevice::CreateTimelineSemaphore(
    uint64_t initialValue,
    std::string_view debugName) {
    VkSemaphoreTypeCreateInfo typeInfo{};
    typeInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO;
    typeInfo.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
    typeInfo.initialValue = initialValue;

    VkSemaphoreCreateInfo createInfo{};
    createInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    createInfo.pNext = &typeInfo;

    VulkanTimelineEntry entry{};
    entry.debugName = std::string(debugName);

    if (vkCreateSemaphore(device_, &createInfo, nullptr, &entry.semaphore) != VK_SUCCESS) {
        EmitDiagnostic(DiagnosticSubsystem::Rhi, DiagnosticSeverity::Error, "vkCreateSemaphore (timeline) failed");
        return {};
    }

    SetDebugObjectName(
        device_,
        VK_OBJECT_TYPE_SEMAPHORE,
        reinterpret_cast<uint64_t>(entry.semaphore),
        debugName,
        debugUtilsEnabled_);

    std::lock_guard<std::mutex> lock(resourceMutex_);
    return timelines_.Allocate(std::move(entry));
}

void VulkanRhiDevice::DestroyTimelineSemaphore(TimelineSemaphoreHandle handle) {
    VulkanTimelineEntry entry{};
    {
        std::lock_guard<std::mutex> lock(resourceMutex_);
        if (!timelines_.Release(handle, &entry)) {
            EmitDiagnostic(
                DiagnosticSubsystem::Resource,
                DiagnosticSeverity::Warn,
                "DestroyTimelineSemaphore called with invalid or stale handle");
            return;
        }
    }
    if (entry.semaphore != VK_NULL_HANDLE) {
        vkDestroySemaphore(device_, entry.semaphore, nullptr);
    }
}

uint64_t VulkanRhiDevice::GetTimelineValue(TimelineSemaphoreHandle handle) const {
    VkSemaphore sem = VK_NULL_HANDLE;
    if (!TryGetTimeline(handle, sem)) {
        return 0u;
    }
    uint64_t value = 0u;
    vkGetSemaphoreCounterValue(device_, sem, &value);
    return value;
}

void VulkanRhiDevice::SignalTimeline(TimelineSemaphoreHandle handle, uint64_t value) {
    VkSemaphore sem = VK_NULL_HANDLE;
    if (!TryGetTimeline(handle, sem)) {
        return;
    }
    VkSemaphoreSignalInfo info{};
    info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO;
    info.semaphore = sem;
    info.value = value;
    vkSignalSemaphore(device_, &info);
}

void VulkanRhiDevice::WaitTimeline(TimelineSemaphoreHandle handle, uint64_t value) {
    VkSemaphore sem = VK_NULL_HANDLE;
    if (!TryGetTimeline(handle, sem)) {
        return;
    }
    VkSemaphoreWaitInfo info{};
    info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO;
    info.semaphoreCount = 1u;
    info.pSemaphores = &sem;
    info.pValues = &value;
    const VkResult res = vkWaitSemaphores(device_, &info, UINT64_MAX);
    if (res == VK_ERROR_DEVICE_LOST) {
        ReportDeviceLost("vkWaitSemaphores");
    } else if (res != VK_SUCCESS) {
        EmitDiagnostic(DiagnosticSubsystem::Rhi, DiagnosticSeverity::Error, "vkWaitSemaphores failed");
    }
}

bool VulkanRhiDevice::GetQueryPoolResults(
    QueryPoolHandle handle,
    uint32_t firstQuery,
    uint32_t queryCount,
    std::vector<uint64_t>& outResults) const {
    VulkanQueryPoolEntry entry{};
    if (!TryGetQueryPool(handle, entry) || firstQuery + queryCount > entry.queryCount) {
        return false;
    }
    outResults.resize(queryCount, 0u);
    if (queryCount == 0u) {
        return true;
    }
    const VkResult res = vkGetQueryPoolResults(
        device_,
        entry.queryPool,
        firstQuery,
        queryCount,
        queryCount * sizeof(uint64_t),
        outResults.data(),
        sizeof(uint64_t),
        VK_QUERY_RESULT_64_BIT);
    return res == VK_SUCCESS;
}

std::unique_ptr<RhiCommandPool> VulkanRhiDevice::CreateCommandPool(QueueType queueType) {
    auto pool = std::make_unique<VulkanCommandPool>(*this, queueType);
    if (!pool->IsValid()) {
        return nullptr;
    }
    return pool;
}

std::unique_ptr<RhiDescriptorPool> VulkanRhiDevice::CreateDescriptorPool(const DescriptorPoolDesc& desc) {
    auto pool = std::make_unique<VulkanDescriptorPool>(*this, desc);
    if (!pool->IsValid()) {
        return nullptr;
    }
    return pool;
}

std::unique_ptr<RhiSwapchain> VulkanRhiDevice::CreateSwapchain(const SwapchainDesc& desc) {
    auto swapchain = std::make_unique<VulkanSwapchain>(*this, desc);
    if (!swapchain->IsInitialized()) {
        return nullptr;
    }
    return swapchain;
}

void VulkanRhiDevice::Submit(const SubmitInfo& submitInfo) {
    std::vector<VkSemaphoreSubmitInfo> waitInfos;
    waitInfos.reserve(submitInfo.waitTimelines.size() + 1u);
    for (const auto& w : submitInfo.waitTimelines) {
        VkSemaphore sem = VK_NULL_HANDLE;
        if (!TryGetTimeline(w.semaphore, sem)) {
            continue;
        }
        VkSemaphoreSubmitInfo info{};
        info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
        info.semaphore = sem;
        info.value = w.value;
        info.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        waitInfos.push_back(info);
    }

    std::vector<VkSemaphoreSubmitInfo> signalInfos;
    signalInfos.reserve(submitInfo.signalTimelines.size() + 1u);
    for (const auto& s : submitInfo.signalTimelines) {
        VkSemaphore sem = VK_NULL_HANDLE;
        if (!TryGetTimeline(s.semaphore, sem)) {
            continue;
        }
        VkSemaphoreSubmitInfo info{};
        info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
        info.semaphore = sem;
        info.value = s.value;
        info.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        signalInfos.push_back(info);
    }

    if (submitInfo.swapchainSync.IsValid()) {
        auto* vkSwapchain = dynamic_cast<VulkanSwapchain*>(submitInfo.swapchainSync.swapchain);
        if (vkSwapchain != nullptr) {
            const VkSemaphore imgAvail =
                vkSwapchain->GetImageAvailableSemaphore(submitInfo.swapchainSync.frameSlot);
            if (imgAvail != VK_NULL_HANDLE) {
                VkSemaphoreSubmitInfo waitInfo{};
                waitInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
                waitInfo.semaphore = imgAvail;
                waitInfo.stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
                waitInfos.push_back(waitInfo);
            }

            const VkSemaphore renderDone =
                vkSwapchain->GetRenderFinishedSemaphore(submitInfo.swapchainSync.imageIndex);
            if (renderDone != VK_NULL_HANDLE) {
                VkSemaphoreSubmitInfo sigInfo{};
                sigInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
                sigInfo.semaphore = renderDone;
                sigInfo.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
                signalInfos.push_back(sigInfo);
            }
        }
    }

    std::vector<VkCommandBufferSubmitInfo> cmdInfos;
    cmdInfos.reserve(submitInfo.commandLists.size());
    for (RhiCommandList* cmd : submitInfo.commandLists) {
        auto* vkCmd = dynamic_cast<VulkanCommandList*>(cmd);
        if (vkCmd == nullptr) {
            continue;
        }
        VkCommandBufferSubmitInfo info{};
        info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
        info.commandBuffer = vkCmd->GetVkCommandBuffer();
        cmdInfos.push_back(info);
    }

    VkSubmitInfo2 vkSubmit{};
    vkSubmit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
    vkSubmit.waitSemaphoreInfoCount = static_cast<uint32_t>(waitInfos.size());
    vkSubmit.pWaitSemaphoreInfos = waitInfos.empty() ? nullptr : waitInfos.data();
    vkSubmit.commandBufferInfoCount = static_cast<uint32_t>(cmdInfos.size());
    vkSubmit.pCommandBufferInfos = cmdInfos.empty() ? nullptr : cmdInfos.data();
    vkSubmit.signalSemaphoreInfoCount = static_cast<uint32_t>(signalInfos.size());
    vkSubmit.pSignalSemaphoreInfos = signalInfos.empty() ? nullptr : signalInfos.data();

    for (const auto& s : submitInfo.signalTimelines) {
        if (s.value > lastSubmittedTimelineValue_) {
            lastSubmittedTimelineValue_ = s.value;
        }
    }

    const VkResult res = vkQueueSubmit2(GetQueue(submitInfo.queue), 1u, &vkSubmit, VK_NULL_HANDLE);
    if (res == VK_ERROR_DEVICE_LOST) {
        ReportDeviceLost("vkQueueSubmit2");
    } else if (res != VK_SUCCESS) {
        EmitDiagnostic(DiagnosticSubsystem::Rhi, DiagnosticSeverity::Error, "vkQueueSubmit2 failed");
    }
}

void VulkanRhiDevice::WaitIdle() {
    if (device_ != VK_NULL_HANDLE) {
        const VkResult res = vkDeviceWaitIdle(device_);
        if (res == VK_ERROR_DEVICE_LOST) {
            ReportDeviceLost("vkDeviceWaitIdle");
        }
    }
}

uint32_t VulkanRhiDevice::GetLiveResourceCount() const noexcept {
    std::lock_guard<std::mutex> lock(resourceMutex_);
    return buffers_.LiveCount() + textures_.LiveCount() + samplers_.LiveCount() +
           shaderModules_.LiveCount() + descriptorSetLayouts_.LiveCount() +
           pipelineLayouts_.LiveCount() + pipelines_.LiveCount() +
           queryPools_.LiveCount() + timelines_.LiveCount();
}

TextureHandle VulkanRhiDevice::RegisterExternalTexture(
    VkImage image,
    VkImageView imageView,
    uint32_t width,
    uint32_t height,
    Format format,
    std::string_view debugName) {
    VulkanTextureEntry entry{};
    entry.image = image;
    entry.imageView = imageView;
    entry.width = width;
    entry.height = height;
    entry.format = format;
    entry.ownsImage = false;
    entry.debugName = std::string(debugName);

    std::lock_guard<std::mutex> lock(resourceMutex_);
    return textures_.Allocate(std::move(entry));
}

void VulkanRhiDevice::UnregisterExternalTexture(TextureHandle handle) {
    std::lock_guard<std::mutex> lock(resourceMutex_);
    (void)textures_.Release(handle);
}

DescriptorSetHandle VulkanRhiDevice::RegisterDescriptorSet(VkDescriptorSet set) {
    std::lock_guard<std::mutex> lock(resourceMutex_);
    return descriptorSets_.Allocate(VulkanDescriptorSetEntry{set});
}

void VulkanRhiDevice::UnregisterDescriptorSet(DescriptorSetHandle handle) {
    std::lock_guard<std::mutex> lock(resourceMutex_);
    (void)descriptorSets_.Release(handle);
}

bool VulkanRhiDevice::TryGetBuffer(BufferHandle handle, VulkanBufferEntry& outEntry) const {
    std::lock_guard<std::mutex> lock(resourceMutex_);
    const VulkanBufferEntry* ptr = buffers_.Get(handle);
    if (ptr == nullptr) {
        return false;
    }
    outEntry = *ptr;
    return true;
}

bool VulkanRhiDevice::TryGetTexture(TextureHandle handle, VulkanTextureEntry& outEntry) const {
    std::lock_guard<std::mutex> lock(resourceMutex_);
    const VulkanTextureEntry* ptr = textures_.Get(handle);
    if (ptr == nullptr) {
        return false;
    }
    outEntry = *ptr;
    return true;
}

bool VulkanRhiDevice::TryGetSampler(SamplerHandle handle, VulkanSamplerEntry& outEntry) const {
    std::lock_guard<std::mutex> lock(resourceMutex_);
    const VulkanSamplerEntry* ptr = samplers_.Get(handle);
    if (ptr == nullptr) {
        return false;
    }
    outEntry = *ptr;
    return true;
}

bool VulkanRhiDevice::TryGetDescriptorSetLayout(
    DescriptorSetLayoutHandle handle,
    VulkanDescriptorSetLayoutEntry& outEntry) const {
    std::lock_guard<std::mutex> lock(resourceMutex_);
    const VulkanDescriptorSetLayoutEntry* ptr = descriptorSetLayouts_.Get(handle);
    if (ptr == nullptr) {
        return false;
    }
    outEntry = *ptr;
    return true;
}

bool VulkanRhiDevice::TryGetDescriptorSet(DescriptorSetHandle handle, VkDescriptorSet& outSet) const {
    std::lock_guard<std::mutex> lock(resourceMutex_);
    const VulkanDescriptorSetEntry* ptr = descriptorSets_.Get(handle);
    if (ptr == nullptr) {
        return false;
    }
    outSet = ptr->set;
    return true;
}

bool VulkanRhiDevice::TryGetPipelineLayout(
    PipelineLayoutHandle handle,
    VulkanPipelineLayoutEntry& outEntry) const {
    std::lock_guard<std::mutex> lock(resourceMutex_);
    const VulkanPipelineLayoutEntry* ptr = pipelineLayouts_.Get(handle);
    if (ptr == nullptr) {
        return false;
    }
    outEntry = *ptr;
    return true;
}

bool VulkanRhiDevice::TryGetPipeline(PipelineHandle handle, VulkanPipelineEntry& outEntry) const {
    std::lock_guard<std::mutex> lock(resourceMutex_);
    const VulkanPipelineEntry* ptr = pipelines_.Get(handle);
    if (ptr == nullptr) {
        return false;
    }
    outEntry = *ptr;
    return true;
}

bool VulkanRhiDevice::TryGetQueryPool(QueryPoolHandle handle, VulkanQueryPoolEntry& outEntry) const {
    std::lock_guard<std::mutex> lock(resourceMutex_);
    const VulkanQueryPoolEntry* ptr = queryPools_.Get(handle);
    if (ptr == nullptr) {
        return false;
    }
    outEntry = *ptr;
    return true;
}

bool VulkanRhiDevice::TryGetTimeline(TimelineSemaphoreHandle handle, VkSemaphore& outSemaphore) const {
    std::lock_guard<std::mutex> lock(resourceMutex_);
    const VulkanTimelineEntry* ptr = timelines_.Get(handle);
    if (ptr == nullptr) {
        return false;
    }
    outSemaphore = ptr->semaphore;
    return true;
}

} // namespace renderer::rhi::vk

namespace renderer::rhi {

std::unique_ptr<RhiDevice> CreateVulkanDevice(const DeviceDesc& desc) {
    auto device = std::make_unique<vk::VulkanRhiDevice>();
    if (!device->Initialize(desc)) {
        return nullptr;
    }
    return device;
}

} // namespace renderer::rhi
