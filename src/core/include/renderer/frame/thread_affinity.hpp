#pragma once

#include <cassert>
#include <cstdlib>
#include <functional>
#include <string_view>
#include <thread>

namespace renderer::frame {

using ThreadAffinityViolationHandler = std::function<void(std::string_view context)>;

// Installs a custom handler for thread-affinity violations (used by tests to intercept Debug assertions).
// Passing nullptr restores the default aborting assertion handler.
void SetThreadAffinityViolationHandler(ThreadAffinityViolationHandler handler);

class ScopedThreadAffinityViolationHandler {
public:
    explicit ScopedThreadAffinityViolationHandler(ThreadAffinityViolationHandler handler);
    ~ScopedThreadAffinityViolationHandler();

    ScopedThreadAffinityViolationHandler(const ScopedThreadAffinityViolationHandler&) = delete;
    ScopedThreadAffinityViolationHandler& operator=(const ScopedThreadAffinityViolationHandler&) = delete;

private:
    ThreadAffinityViolationHandler previous_;
};

class ThreadAffinityGuard {
public:
    ThreadAffinityGuard() noexcept : ownerThreadId_(std::this_thread::get_id()) {}

    void BindCurrentThread() noexcept { ownerThreadId_ = std::this_thread::get_id(); }

    [[nodiscard]] std::thread::id GetOwnerThreadId() const noexcept { return ownerThreadId_; }

    [[nodiscard]] bool IsOnOwnerThread() const noexcept {
        return std::this_thread::get_id() == ownerThreadId_;
    }

    void AssertOwnerThread(std::string_view context = {}) const {
#if defined(RENDERER_ENABLE_THREAD_ASSERTIONS) && RENDERER_ENABLE_THREAD_ASSERTIONS
        if (!IsOnOwnerThread()) {
            ReportViolation(context);
        }
#else
        (void)context;
#endif
    }

private:
    static void ReportViolation(std::string_view context);

    std::thread::id ownerThreadId_;
};

} // namespace renderer::frame
