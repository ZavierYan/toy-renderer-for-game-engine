#include <renderer/frame/thread_affinity.hpp>

#include <cstdio>
#include <mutex>

namespace renderer::frame {

namespace {

std::mutex& ViolationHandlerMutex() {
    static std::mutex mutex;
    return mutex;
}

ThreadAffinityViolationHandler& ViolationHandlerSlot() {
    static ThreadAffinityViolationHandler handler;
    return handler;
}

} // namespace

void SetThreadAffinityViolationHandler(ThreadAffinityViolationHandler handler) {
    std::lock_guard<std::mutex> lock(ViolationHandlerMutex());
    ViolationHandlerSlot() = std::move(handler);
}

ScopedThreadAffinityViolationHandler::ScopedThreadAffinityViolationHandler(
    ThreadAffinityViolationHandler handler) {
    std::lock_guard<std::mutex> lock(ViolationHandlerMutex());
    previous_ = std::move(ViolationHandlerSlot());
    ViolationHandlerSlot() = std::move(handler);
}

ScopedThreadAffinityViolationHandler::~ScopedThreadAffinityViolationHandler() {
    std::lock_guard<std::mutex> lock(ViolationHandlerMutex());
    ViolationHandlerSlot() = std::move(previous_);
}

void ThreadAffinityGuard::ReportViolation(std::string_view context) {
    ThreadAffinityViolationHandler handlerCopy;
    {
        std::lock_guard<std::mutex> lock(ViolationHandlerMutex());
        handlerCopy = ViolationHandlerSlot();
    }

    if (handlerCopy) {
        handlerCopy(context);
        return;
    }

    std::fprintf(
        stderr,
        "[Renderer][ThreadAffinity] Fatal: Render-Owner thread violation in '%.*s'\n",
        static_cast<int>(context.size()),
        context.data());
    std::fflush(stderr);
    assert(false && "Render-Owner thread affinity violation");
    std::abort();
}

} // namespace renderer::frame
