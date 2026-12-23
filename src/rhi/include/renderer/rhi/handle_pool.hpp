#pragma once

#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

namespace renderer::rhi {

template <typename HandleT, typename EntryT>
class HandlePool {
public:
    HandlePool() = default;

    template <typename... Args>
    [[nodiscard]] HandleT Emplace(Args&&... args) {
        uint32_t index = 0;
        if (!freeList_.empty()) {
            index = freeList_.back();
            freeList_.pop_back();
            Slot& slot = slots_[index];
            slot.entry.emplace(std::forward<Args>(args)...);
            slot.alive = true;
            ++liveCount_;
            return HandleT{index, slot.generation};
        }

        index = static_cast<uint32_t>(slots_.size());
        Slot slot;
        slot.generation = 1u;
        slot.alive = true;
        slot.entry.emplace(std::forward<Args>(args)...);
        slots_.push_back(std::move(slot));
        ++liveCount_;
        return HandleT{index, 1u};
    }

    [[nodiscard]] HandleT Allocate(EntryT entry) {
        return Emplace(std::move(entry));
    }

    [[nodiscard]] bool IsAlive(HandleT handle) const noexcept {
        if (!handle.IsValid() || handle.index >= slots_.size()) {
            return false;
        }
        const Slot& slot = slots_[handle.index];
        return slot.alive && slot.generation == handle.generation;
    }

    [[nodiscard]] EntryT* Get(HandleT handle) noexcept {
        if (!IsAlive(handle)) {
            return nullptr;
        }
        return &(*slots_[handle.index].entry);
    }

    [[nodiscard]] const EntryT* Get(HandleT handle) const noexcept {
        if (!IsAlive(handle)) {
            return nullptr;
        }
        return &(*slots_[handle.index].entry);
    }

    bool Release(HandleT handle, EntryT* outEntry = nullptr) {
        if (!IsAlive(handle)) {
            return false;
        }

        Slot& slot = slots_[handle.index];
        if (outEntry != nullptr) {
            *outEntry = std::move(*slot.entry);
        }
        slot.entry.reset();
        slot.alive = false;

        // Increment generation; skip 0 so generation == 0 always means invalid handle.
        ++slot.generation;
        if (slot.generation == 0u) {
            slot.generation = 1u;
        }

        freeList_.push_back(handle.index);
        --liveCount_;
        return true;
    }

    [[nodiscard]] uint32_t LiveCount() const noexcept { return liveCount_; }
    [[nodiscard]] uint32_t Capacity() const noexcept { return static_cast<uint32_t>(slots_.size()); }

    template <typename Fn>
    void ForEachLive(Fn&& fn) const {
        for (uint32_t i = 0; i < static_cast<uint32_t>(slots_.size()); ++i) {
            const Slot& slot = slots_[i];
            if (slot.alive && slot.entry.has_value()) {
                fn(HandleT{i, slot.generation}, *slot.entry);
            }
        }
    }

    template <typename Fn>
    void ForEachLive(Fn&& fn) {
        for (uint32_t i = 0; i < static_cast<uint32_t>(slots_.size()); ++i) {
            Slot& slot = slots_[i];
            if (slot.alive && slot.entry.has_value()) {
                fn(HandleT{i, slot.generation}, *slot.entry);
            }
        }
    }

private:
    struct Slot {
        uint32_t generation = 0;
        bool alive = false;
        std::optional<EntryT> entry;
    };

    std::vector<Slot> slots_;
    std::vector<uint32_t> freeList_;
    uint32_t liveCount_ = 0;
};

} // namespace renderer::rhi
