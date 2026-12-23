#pragma once

#include <cstdint>
#include <functional>

namespace renderer {

// Host-injectable synchronous fork-join TaskScheduler interface (ADR-0008).
// Defaults to inline single-threaded execution so the renderer never owns a private thread pool.
class TaskScheduler {
public:
    using ParallelForFn = std::function<void(uint32_t itemIndex, uint32_t workerIndex)>;

    virtual ~TaskScheduler() = default;

    virtual void ParallelFor(uint32_t count, const ParallelForFn& fn) = 0;
    [[nodiscard]] virtual uint32_t GetWorkerCount() const noexcept = 0;
};

class InlineTaskScheduler final : public TaskScheduler {
public:
    void ParallelFor(uint32_t count, const ParallelForFn& fn) override {
        for (uint32_t i = 0u; i < count; ++i) {
            fn(i, 0u);
        }
    }

    [[nodiscard]] uint32_t GetWorkerCount() const noexcept override { return 1u; }
};

} // namespace renderer
