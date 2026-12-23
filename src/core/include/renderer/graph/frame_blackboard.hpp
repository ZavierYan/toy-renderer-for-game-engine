#pragma once

#include <any>
#include <cassert>
#include <string>
#include <string_view>
#include <typeindex>
#include <unordered_map>
#include <utility>

namespace renderer {

// Per-frame typed registry used by a RenderPath to share TransientResource / ImportedResource
// handles and pass data across GraphPasses without coupling pass implementations directly.
class FrameBlackboard {
public:
    FrameBlackboard() = default;
    ~FrameBlackboard() = default;

    FrameBlackboard(const FrameBlackboard&) = delete;
    FrameBlackboard& operator=(const FrameBlackboard&) = delete;
    FrameBlackboard(FrameBlackboard&&) noexcept = default;
    FrameBlackboard& operator=(FrameBlackboard&&) noexcept = default;

    template <typename T, typename... Args>
    T& Add(Args&&... args) {
        const std::type_index key(typeid(T));
        auto [it, inserted] = typedEntries_.insert_or_assign(
            key,
            std::make_any<T>(std::forward<Args>(args)...));
        (void)inserted;
        return *std::any_cast<T>(&it->second);
    }

    template <typename T>
    [[nodiscard]] bool Has() const noexcept {
        return typedEntries_.find(std::type_index(typeid(T))) != typedEntries_.end();
    }

    template <typename T>
    [[nodiscard]] T* TryGet() noexcept {
        const auto it = typedEntries_.find(std::type_index(typeid(T)));
        if (it == typedEntries_.end()) {
            return nullptr;
        }
        return std::any_cast<T>(&it->second);
    }

    template <typename T>
    [[nodiscard]] const T* TryGet() const noexcept {
        const auto it = typedEntries_.find(std::type_index(typeid(T)));
        if (it == typedEntries_.end()) {
            return nullptr;
        }
        return std::any_cast<T>(&it->second);
    }

    template <typename T>
    [[nodiscard]] T& Get() {
        T* ptr = TryGet<T>();
        assert(ptr != nullptr && "FrameBlackboard::Get<T>() called for missing type");
        return *ptr;
    }

    template <typename T>
    [[nodiscard]] const T& Get() const {
        const T* ptr = TryGet<T>();
        assert(ptr != nullptr && "FrameBlackboard::Get<T>() called for missing type");
        return *ptr;
    }

    template <typename T>
    T& Set(std::string_view name, T value) {
        auto [it, inserted] = namedEntries_.insert_or_assign(
            std::string(name),
            std::make_any<T>(std::move(value)));
        (void)inserted;
        return *std::any_cast<T>(&it->second);
    }

    template <typename T>
    [[nodiscard]] T* TryGet(std::string_view name) noexcept {
        const auto it = namedEntries_.find(std::string(name));
        if (it == namedEntries_.end()) {
            return nullptr;
        }
        return std::any_cast<T>(&it->second);
    }

    template <typename T>
    [[nodiscard]] const T* TryGet(std::string_view name) const noexcept {
        const auto it = namedEntries_.find(std::string(name));
        if (it == namedEntries_.end()) {
            return nullptr;
        }
        return std::any_cast<T>(&it->second);
    }

    void Reset() noexcept {
        typedEntries_.clear();
        namedEntries_.clear();
    }

private:
    std::unordered_map<std::type_index, std::any> typedEntries_;
    std::unordered_map<std::string, std::any> namedEntries_;
};

} // namespace renderer
