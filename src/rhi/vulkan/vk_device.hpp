#pragma once

#include <renderer/rhi/diagnostics.hpp>
#include <renderer/rhi/handle_pool.hpp>
#include <renderer/rhi/rhi.hpp>

#include "vk_common.hpp"

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace renderer::rhi::vk {

struct VulkanBufferEntry {
    VkBuffer buffer = VK_NULL_HANDLE;
    VmaAllocation allocation = VK_NULL_HANDLE;
    VmaAllocationInfo allocInfo{};
    uint64_t size = 0;
    MemoryUsage memoryUsage = MemoryUsage::GpuOnly;
    bool persistentlyMapped = false;
    bool mapped = false;
    std::string debugName;
};

struct VulkanTextureEntry {
    VkImage image = VK_NULL_HANDLE;
    VkImageView imageView = VK_NULL_HANDLE;
    VmaAllocation allocation = VK_NULL_HANDLE;
    uint32_t width = 1;
    uint32_t height = 1;
    uint32_t mipLevels = 1;
    uint32_t arrayLayers = 1;
    Format format = Format::Unknown;
    bool ownsImage = true;
    std::string debugName;
};

struct VulkanSamplerEntry {
    VkSampler sampler = VK_NULL_HANDLE;
    std::string debugName;
};

struct VulkanShaderModuleEntry {
    VkShaderModule module = VK_NULL_HANDLE;
    ShaderStage stage = ShaderStage::Vertex;
    std::string entryPoint = "main";
    std::string debugName;
};

struct VulkanDescriptorSetLayoutEntry {
    VkDescriptorSetLayout layout = VK_NULL_HANDLE;
    std::string debugName;
};

struct VulkanDescriptorSetEntry {
    VkDescriptorSet set = VK_NULL_HANDLE;
};

struct VulkanPipelineLayoutEntry {
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkShaderStageFlags pushConstantStages = VK_SHADER_STAGE_ALL;
    std::string debugName;
};

struct VulkanPipelineEntry {
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkPipelineBindPoint bindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    std::string debugName;
};

struct VulkanQueryPoolEntry {
    VkQueryPool queryPool = VK_NULL_HANDLE;
    uint32_t queryCount = 0;
    std::string debugName;
};

struct VulkanTimelineEntry {
    VkSemaphore semaphore = VK_NULL_HANDLE;
    std::string debugName;
};

class VulkanRhiDevice final : public RhiDevice {
public:
    VulkanRhiDevice() = default;
    ~VulkanRhiDevice() override;

    VulkanRhiDevice(const VulkanRhiDevice&) = delete;
    VulkanRhiDevice& operator=(const VulkanRhiDevice&) = delete;

    bool Initialize(const DeviceDesc& desc);

    [[nodiscard]] BufferHandle CreateBuffer(const BufferDesc& desc) override;
    void DestroyBuffer(BufferHandle handle) override;
    [[nodiscard]] void* MapBuffer(BufferHandle handle) override;
    void UnmapBuffer(BufferHandle handle) override;

    [[nodiscard]] TextureHandle CreateTexture(const TextureDesc& desc) override;
    void DestroyTexture(TextureHandle handle) override;

    [[nodiscard]] SamplerHandle CreateSampler(const SamplerDesc& desc) override;
    void DestroySampler(SamplerHandle handle) override;

    [[nodiscard]] ShaderModuleHandle CreateShaderModule(const ShaderModuleDesc& desc) override;
    void DestroyShaderModule(ShaderModuleHandle handle) override;

    [[nodiscard]] DescriptorSetLayoutHandle CreateDescriptorSetLayout(
        const DescriptorSetLayoutDesc& desc) override;
    void DestroyDescriptorSetLayout(DescriptorSetLayoutHandle handle) override;

    [[nodiscard]] PipelineLayoutHandle CreatePipelineLayout(const PipelineLayoutDesc& desc) override;
    void DestroyPipelineLayout(PipelineLayoutHandle handle) override;

    [[nodiscard]] PipelineHandle CreatePipeline(const PipelineDesc& desc) override;
    void DestroyPipeline(PipelineHandle handle) override;

    [[nodiscard]] QueryPoolHandle CreateQueryPool(const QueryPoolDesc& desc) override;
    void DestroyQueryPool(QueryPoolHandle handle) override;

    [[nodiscard]] TimelineSemaphoreHandle CreateTimelineSemaphore(
        uint64_t initialValue = 0,
        std::string_view debugName = {}) override;
    void DestroyTimelineSemaphore(TimelineSemaphoreHandle handle) override;

    [[nodiscard]] uint64_t GetTimelineValue(TimelineSemaphoreHandle handle) const override;
    void SignalTimeline(TimelineSemaphoreHandle handle, uint64_t value) override;
    void WaitTimeline(TimelineSemaphoreHandle handle, uint64_t value) override;

    bool GetQueryPoolResults(
        QueryPoolHandle handle,
        uint32_t firstQuery,
        uint32_t queryCount,
        std::vector<uint64_t>& outResults) const override;

    [[nodiscard]] std::unique_ptr<RhiCommandPool> CreateCommandPool(QueueType queueType) override;
    [[nodiscard]] std::unique_ptr<RhiDescriptorPool> CreateDescriptorPool(
        const DescriptorPoolDesc& desc) override;
    [[nodiscard]] std::unique_ptr<RhiSwapchain> CreateSwapchain(const SwapchainDesc& desc) override;

    void Submit(const SubmitInfo& submitInfo) override;
    void WaitIdle() override;

    [[nodiscard]] DeviceCapabilities GetCapabilities() const noexcept override { return capabilities_; }
    [[nodiscard]] uint32_t GetLiveResourceCount() const noexcept override;
    [[nodiscard]] bool IsDeviceLost() const noexcept override { return deviceLost_; }
    void SetDeviceLostContext(uint64_t lastTimelineValue, std::string_view activePasses) override;

    // Internal Vulkan accessors for Swapchain, CommandList, and DescriptorPool.
    [[nodiscard]] VkInstance GetInstance() const noexcept { return instance_; }
    [[nodiscard]] VkPhysicalDevice GetPhysicalDevice() const noexcept { return physicalDevice_; }
    [[nodiscard]] VkDevice GetVkDevice() const noexcept { return device_; }
    [[nodiscard]] VkQueue GetQueue(QueueType type) const noexcept;
    [[nodiscard]] uint32_t GetQueueFamilyIndex(QueueType type) const noexcept;
    [[nodiscard]] bool IsDebugUtilsEnabled() const noexcept { return debugUtilsEnabled_; }

    void EmitDiagnostic(DiagnosticSubsystem subsystem, DiagnosticSeverity severity, std::string_view message) const;
    void ReportDeviceLost(std::string_view operation);

    // External swapchain image registration (not owned by VMA).
    [[nodiscard]] TextureHandle RegisterExternalTexture(
        VkImage image,
        VkImageView imageView,
        uint32_t width,
        uint32_t height,
        Format format,
        std::string_view debugName);
    void UnregisterExternalTexture(TextureHandle handle);

    // Descriptor set handle registry (owned by VulkanDescriptorPool).
    [[nodiscard]] DescriptorSetHandle RegisterDescriptorSet(VkDescriptorSet set);
    void UnregisterDescriptorSet(DescriptorSetHandle handle);

    // Thread-safe handle lookups.
    [[nodiscard]] bool TryGetBuffer(BufferHandle handle, VulkanBufferEntry& outEntry) const;
    [[nodiscard]] bool TryGetTexture(TextureHandle handle, VulkanTextureEntry& outEntry) const;
    [[nodiscard]] bool TryGetSampler(SamplerHandle handle, VulkanSamplerEntry& outEntry) const;
    [[nodiscard]] bool TryGetDescriptorSetLayout(
        DescriptorSetLayoutHandle handle,
        VulkanDescriptorSetLayoutEntry& outEntry) const;
    [[nodiscard]] bool TryGetDescriptorSet(DescriptorSetHandle handle, VkDescriptorSet& outSet) const;
    [[nodiscard]] bool TryGetPipelineLayout(
        PipelineLayoutHandle handle,
        VulkanPipelineLayoutEntry& outEntry) const;
    [[nodiscard]] bool TryGetPipeline(PipelineHandle handle, VulkanPipelineEntry& outEntry) const;
    [[nodiscard]] bool TryGetQueryPool(QueryPoolHandle handle, VulkanQueryPoolEntry& outEntry) const;
    [[nodiscard]] bool TryGetTimeline(TimelineSemaphoreHandle handle, VkSemaphore& outSemaphore) const;

    static VKAPI_ATTR VkBool32 VKAPI_CALL DebugUtilsCallback(
        VkDebugUtilsMessageSeverityFlagBitsEXT severity,
        VkDebugUtilsMessageTypeFlagsEXT type,
        const VkDebugUtilsMessengerCallbackDataEXT* callbackData,
        void* userData);

private:
    bool CreateInstance(const DeviceDesc& desc);
    bool SelectPhysicalDevice();
    bool CreateLogicalDevice();
    bool CreateAllocator();

    DiagnosticSink* diagnostics_ = nullptr;
    ValidationErrorAction validationErrorAction_ = ValidationErrorAction::LogOnly;
    bool debugUtilsEnabled_ = false;
    bool validationEnabled_ = false;
    bool swapchainExtensionEnabled_ = false;
    bool samplerAnisotropyEnabled_ = false;
    bool deviceLost_ = false;
    uint64_t lastSubmittedTimelineValue_ = 0u;
    std::string activePassContext_;

    VkInstance instance_ = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT debugMessenger_ = VK_NULL_HANDLE;
    VkPhysicalDevice physicalDevice_ = VK_NULL_HANDLE;
    VkDevice device_ = VK_NULL_HANDLE;
    VmaAllocator allocator_ = VK_NULL_HANDLE;

    uint32_t graphicsQueueFamily_ = UINT32_MAX;
    uint32_t computeQueueFamily_ = UINT32_MAX;
    uint32_t transferQueueFamily_ = UINT32_MAX;
    VkQueue graphicsQueue_ = VK_NULL_HANDLE;
    VkQueue computeQueue_ = VK_NULL_HANDLE;
    VkQueue transferQueue_ = VK_NULL_HANDLE;

    DeviceCapabilities capabilities_{};

    mutable std::mutex resourceMutex_;
    HandlePool<BufferHandle, VulkanBufferEntry> buffers_;
    HandlePool<TextureHandle, VulkanTextureEntry> textures_;
    HandlePool<SamplerHandle, VulkanSamplerEntry> samplers_;
    HandlePool<ShaderModuleHandle, VulkanShaderModuleEntry> shaderModules_;
    HandlePool<DescriptorSetLayoutHandle, VulkanDescriptorSetLayoutEntry> descriptorSetLayouts_;
    HandlePool<DescriptorSetHandle, VulkanDescriptorSetEntry> descriptorSets_;
    HandlePool<PipelineLayoutHandle, VulkanPipelineLayoutEntry> pipelineLayouts_;
    HandlePool<PipelineHandle, VulkanPipelineEntry> pipelines_;
    HandlePool<QueryPoolHandle, VulkanQueryPoolEntry> queryPools_;
    HandlePool<TimelineSemaphoreHandle, VulkanTimelineEntry> timelines_;
};

class VulkanSwapchain final : public RhiSwapchain {
public:
    VulkanSwapchain(VulkanRhiDevice& device, const SwapchainDesc& desc);
    ~VulkanSwapchain() override;

    VulkanSwapchain(const VulkanSwapchain&) = delete;
    VulkanSwapchain& operator=(const VulkanSwapchain&) = delete;

    [[nodiscard]] bool IsInitialized() const noexcept { return initialized_; }

    [[nodiscard]] uint32_t GetWidth() const noexcept override { return width_; }
    [[nodiscard]] uint32_t GetHeight() const noexcept override { return height_; }
    [[nodiscard]] Format GetFormat() const noexcept override { return format_; }
    [[nodiscard]] uint32_t GetImageCount() const noexcept override { return static_cast<uint32_t>(images_.size()); }

    bool Resize(uint32_t width, uint32_t height) override;
    bool AcquireNextImage(uint32_t frameSlot, uint32_t& outImageIndex, TextureHandle& outTexture) override;
    bool Present(uint32_t imageIndex) override;

    // WSI binary semaphore accessors isolated inside Vulkan Backend.
    [[nodiscard]] VkSemaphore GetImageAvailableSemaphore(uint32_t frameSlot) const noexcept;
    [[nodiscard]] VkSemaphore GetRenderFinishedSemaphore(uint32_t imageIndex) const noexcept;

private:
    bool CreateSurface(const NativeWindowHandle& window);
    bool CreateSwapchainResources(uint32_t width, uint32_t height);
    void DestroySwapchainResources();
    void EnsureImageAvailableSemaphoreCount(uint32_t requiredCount);
    void DestroySyncSemaphores();

    VulkanRhiDevice& device_;
    VkSurfaceKHR surface_ = VK_NULL_HANDLE;
    VkSwapchainKHR swapchain_ = VK_NULL_HANDLE;
    Format requestedFormat_ = Format::B8G8R8A8_SRGB;
    Format format_ = Format::B8G8R8A8_SRGB;
    VkFormat vkFormat_ = VK_FORMAT_B8G8R8A8_SRGB;
    VkColorSpaceKHR vkColorSpace_ = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    uint32_t requestedImageCount_ = 3u;
    bool vsync_ = true;
    bool headless_ = false;
    bool initialized_ = false;

    uint32_t width_ = 0u;
    uint32_t height_ = 0u;
    uint32_t headlessImageCursor_ = 0u;

    struct SwapchainImageSlot {
        VkImage image = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
        TextureHandle handle{};
    };

    std::vector<SwapchainImageSlot> images_;
    // ImageAvailable indexed by FrameContext slot (FramesInFlight).
    std::vector<VkSemaphore> imageAvailableSemaphores_;
    // RenderFinished indexed by Swapchain image index (avoids WSI semaphore reuse hazards).
    std::vector<VkSemaphore> renderFinishedSemaphores_;
};

} // namespace renderer::rhi::vk
