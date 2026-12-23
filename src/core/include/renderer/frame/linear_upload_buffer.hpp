#pragma once

#include <renderer/rhi/handle.hpp>
#include <renderer/rhi/rhi.hpp>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace renderer::frame {

struct LinearAllocation {
    rhi::BufferHandle buffer{};
    uint64_t offset = 0;
    uint64_t size = 0;
    void* mappedPtr = nullptr;

    [[nodiscard]] constexpr bool IsValid() const noexcept {
        return buffer.IsValid() && mappedPtr != nullptr;
    }
};

class LinearUploadBuffer {
public:
    static constexpr uint64_t kDefaultPageSize = 256u * 1024u;

    explicit LinearUploadBuffer(
        rhi::RhiDevice& device,
        uint64_t pageSize = kDefaultPageSize,
        std::string_view debugName = "LinearUploadBuffer");
    ~LinearUploadBuffer();

    LinearUploadBuffer(const LinearUploadBuffer&) = delete;
    LinearUploadBuffer& operator=(const LinearUploadBuffer&) = delete;

    [[nodiscard]] LinearAllocation Allocate(uint64_t size, uint64_t alignment = 1u);
    [[nodiscard]] LinearAllocation AllocateUniform(uint64_t size);
    [[nodiscard]] LinearAllocation AllocateStorage(uint64_t size);

    void Reset() noexcept;

    [[nodiscard]] uint64_t GetPageSize() const noexcept { return pageSize_; }
    [[nodiscard]] size_t GetPageCount() const noexcept { return pages_.size(); }
    [[nodiscard]] uint64_t GetUsedBytes() const noexcept { return usedBytes_; }

private:
    struct Page {
        rhi::BufferHandle buffer{};
        uint64_t capacity = 0;
        uint64_t offset = 0;
        uint8_t* mappedPtr = nullptr;
    };

    Page* AllocateNewPage(uint64_t minCapacity);

    rhi::RhiDevice& device_;
    uint64_t pageSize_ = kDefaultPageSize;
    std::string debugName_;
    std::vector<Page> pages_;
    size_t currentPageIndex_ = 0;
    uint64_t usedBytes_ = 0;
};

} // namespace renderer::frame
