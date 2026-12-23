#include <renderer/graph/frame_arena.hpp>

#include <algorithm>
#include <cassert>
#include <cstring>

namespace renderer {

namespace {

[[nodiscard]] uintptr_t AlignUp(uintptr_t value, size_t alignment) noexcept {
    assert(alignment > 0u && (alignment & (alignment - 1u)) == 0u);
    const uintptr_t mask = static_cast<uintptr_t>(alignment - 1u);
    return (value + mask) & ~mask;
}

} // namespace

FrameArena::FrameArena(size_t defaultChunkSize)
    : defaultChunkSize_(std::max<size_t>(defaultChunkSize, 256u)) {}

FrameArena::~FrameArena() {
    Reset();
}

void* FrameArena::Allocate(size_t size, size_t alignment) {
    if (size == 0u) {
        size = 1u;
    }
    if (alignment == 0u) {
        alignment = 1u;
    }

    auto tryAllocateFromChunk = [&](Chunk& chunk) -> void* {
        const uintptr_t base = reinterpret_cast<uintptr_t>(chunk.data.get());
        const uintptr_t current = base + chunk.offset;
        const uintptr_t aligned = AlignUp(current, alignment);
        const size_t newOffset = static_cast<size_t>(aligned - base) + size;
        if (newOffset > chunk.capacity) {
            return nullptr;
        }
        usedBytes_ += (newOffset - chunk.offset);
        chunk.offset = newOffset;
        return reinterpret_cast<void*>(aligned);
    };

    if (chunks_.empty()) {
        AllocateChunk(std::max(defaultChunkSize_, size + alignment));
    }

    while (activeChunkIndex_ < chunks_.size()) {
        if (void* ptr = tryAllocateFromChunk(chunks_[activeChunkIndex_]); ptr != nullptr) {
            return ptr;
        }
        ++activeChunkIndex_;
    }

    AllocateChunk(std::max(defaultChunkSize_, size + alignment));
    void* ptr = tryAllocateFromChunk(chunks_.back());
    assert(ptr != nullptr);
    return ptr;
}

std::string_view FrameArena::CopyString(std::string_view str) {
    if (str.empty()) {
        return {};
    }
    auto* buffer = static_cast<char*>(Allocate(str.size() + 1u, alignof(char)));
    std::memcpy(buffer, str.data(), str.size());
    buffer[str.size()] = '\0';
    return std::string_view(buffer, str.size());
}

void FrameArena::Reset() noexcept {
    for (auto it = destructors_.rbegin(); it != destructors_.rend(); ++it) {
        if (it->destroy != nullptr && it->object != nullptr) {
            it->destroy(it->object);
        }
    }
    destructors_.clear();

    for (Chunk& chunk : chunks_) {
        chunk.offset = 0u;
    }
    activeChunkIndex_ = 0u;
    usedBytes_ = 0u;
}

void FrameArena::RegisterDestructor(void* object, void (*destroy)(void*) noexcept) {
    destructors_.push_back(DestructorRecord{object, destroy});
}

void FrameArena::AllocateChunk(size_t minCapacity) {
    Chunk chunk{};
    chunk.data = std::make_unique<std::byte[]>(minCapacity);
    chunk.capacity = minCapacity;
    chunk.offset = 0u;
    capacityBytes_ += minCapacity;
    chunks_.push_back(std::move(chunk));
    activeChunkIndex_ = chunks_.size() - 1u;
}

} // namespace renderer
