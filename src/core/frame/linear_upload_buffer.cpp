#include <renderer/frame/linear_upload_buffer.hpp>

#include <algorithm>
#include <utility>

namespace renderer::frame {

namespace {

[[nodiscard]] constexpr uint64_t AlignUp(uint64_t value, uint64_t alignment) noexcept {
    if (alignment <= 1u) {
        return value;
    }
    const uint64_t remainder = value % alignment;
    return remainder == 0u ? value : (value + (alignment - remainder));
}

} // namespace

LinearUploadBuffer::LinearUploadBuffer(
    rhi::RhiDevice& device,
    uint64_t pageSize,
    std::string_view debugName)
    : device_(device)
    , pageSize_(std::max<uint64_t>(pageSize, 1024u))
    , debugName_(debugName) {}

LinearUploadBuffer::~LinearUploadBuffer() {
    for (Page& page : pages_) {
        if (page.buffer.IsValid()) {
            if (page.mappedPtr != nullptr) {
                device_.UnmapBuffer(page.buffer);
            }
            device_.DestroyBuffer(page.buffer);
        }
    }
    pages_.clear();
}

LinearUploadBuffer::Page* LinearUploadBuffer::AllocateNewPage(uint64_t minCapacity) {
    const uint64_t capacity = std::max(pageSize_, minCapacity);
    const std::string pageName = debugName_ + "_Page" + std::to_string(pages_.size());

    rhi::BufferDesc desc{};
    desc.size = capacity;
    desc.usage = rhi::BufferUsageFlags::Uniform |
        rhi::BufferUsageFlags::Storage |
        rhi::BufferUsageFlags::Vertex |
        rhi::BufferUsageFlags::Index |
        rhi::BufferUsageFlags::TransferSrc;
    desc.memoryUsage = rhi::MemoryUsage::CpuToGpu;
    desc.debugName = pageName;

    rhi::BufferHandle buffer = device_.CreateBuffer(desc);
    if (!buffer.IsValid()) {
        return nullptr;
    }

    auto* mapped = static_cast<uint8_t*>(device_.MapBuffer(buffer));
    if (mapped == nullptr) {
        device_.DestroyBuffer(buffer);
        return nullptr;
    }

    pages_.push_back(Page{buffer, capacity, 0u, mapped});
    return &pages_.back();
}

LinearAllocation LinearUploadBuffer::Allocate(uint64_t size, uint64_t alignment) {
    if (size == 0u) {
        return LinearAllocation{};
    }

    const uint64_t effectiveAlign = std::max<uint64_t>(alignment, 1u);

    for (size_t i = currentPageIndex_; i < pages_.size(); ++i) {
        Page& page = pages_[i];
        const uint64_t alignedOffset = AlignUp(page.offset, effectiveAlign);
        if (alignedOffset + size <= page.capacity) {
            currentPageIndex_ = i;
            page.offset = alignedOffset + size;
            usedBytes_ += size;
            return LinearAllocation{
                page.buffer,
                alignedOffset,
                size,
                page.mappedPtr + alignedOffset,
            };
        }
    }

    Page* newPage = AllocateNewPage(size);
    if (newPage == nullptr) {
        return LinearAllocation{};
    }

    currentPageIndex_ = pages_.size() - 1u;
    newPage->offset = size;
    usedBytes_ += size;
    return LinearAllocation{
        newPage->buffer,
        0u,
        size,
        newPage->mappedPtr,
    };
}

LinearAllocation LinearUploadBuffer::AllocateUniform(uint64_t size) {
    const uint64_t alignment = std::max<uint64_t>(
        device_.GetCapabilities().minUniformBufferOffsetAlignment,
        1u);
    return Allocate(size, alignment);
}

LinearAllocation LinearUploadBuffer::AllocateStorage(uint64_t size) {
    const uint64_t alignment = std::max<uint64_t>(
        device_.GetCapabilities().minStorageBufferOffsetAlignment,
        1u);
    return Allocate(size, alignment);
}

void LinearUploadBuffer::Reset() noexcept {
    for (Page& page : pages_) {
        page.offset = 0u;
    }
    currentPageIndex_ = 0u;
    usedBytes_ = 0u;
}

} // namespace renderer::frame
