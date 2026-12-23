#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace renderer {

// Per-frame linear bump arena for RenderGraph nodes, typed PassData, and temporary strings.
// Chunks are retained across Reset() calls to avoid steady-state per-frame heap allocations.
class FrameArena {
public:
    explicit FrameArena(size_t defaultChunkSize = 64u * 1024u);
    ~FrameArena();

    FrameArena(const FrameArena&) = delete;
    FrameArena& operator=(const FrameArena&) = delete;

    [[nodiscard]] void* Allocate(size_t size, size_t alignment = alignof(std::max_align_t));

    template <typename T, typename... Args>
    [[nodiscard]] T* Emplace(Args&&... args) {
        void* mem = Allocate(sizeof(T), alignof(T));
        T* obj = ::new (mem) T(std::forward<Args>(args)...);
        if constexpr (!std::is_trivially_destructible_v<T>) {
            RegisterDestructor(obj, [](void* ptr) noexcept { static_cast<T*>(ptr)->~T(); });
        }
        return obj;
    }

    [[nodiscard]] std::string_view CopyString(std::string_view str);

    void Reset() noexcept;

    [[nodiscard]] size_t GetUsedBytes() const noexcept { return usedBytes_; }
    [[nodiscard]] size_t GetCapacityBytes() const noexcept { return capacityBytes_; }
    [[nodiscard]] size_t GetChunkCount() const noexcept { return chunks_.size(); }

private:
    struct Chunk {
        std::unique_ptr<std::byte[]> data;
        size_t capacity = 0;
        size_t offset = 0;
    };

    struct DestructorRecord {
        void* object = nullptr;
        void (*destroy)(void*) noexcept = nullptr;
    };

    void RegisterDestructor(void* object, void (*destroy)(void*) noexcept);
    void AllocateChunk(size_t minCapacity);

    size_t defaultChunkSize_ = 64u * 1024u;
    std::vector<Chunk> chunks_;
    size_t activeChunkIndex_ = 0;
    size_t usedBytes_ = 0;
    size_t capacityBytes_ = 0;
    std::vector<DestructorRecord> destructors_;
};

} // namespace renderer
