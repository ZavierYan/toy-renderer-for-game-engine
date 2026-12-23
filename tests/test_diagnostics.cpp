#include <doctest/doctest.h>

#include <renderer/rhi/diagnostics.hpp>

#include <atomic>
#include <string>
#include <thread>
#include <vector>

using namespace renderer::rhi;

namespace {

struct CapturedDiagnostic {
    DiagnosticSubsystem subsystem;
    DiagnosticSeverity severity;
    std::string message;
};

} // namespace

TEST_CASE("DiagnosticSink dispatches categorized and severity-tagged messages") {
    std::vector<CapturedDiagnostic> captured;
    DiagnosticSink sink([&](const DiagnosticMessage& msg) {
        captured.push_back(CapturedDiagnostic{msg.subsystem, msg.severity, std::string(msg.message)});
    });

    sink.Emit(DiagnosticSubsystem::Rhi, DiagnosticSeverity::Info, "Null backend initialized");
    sink.Emit(DiagnosticSubsystem::Validation, DiagnosticSeverity::Warn, "Validation layer unavailable");
    sink.Emit(DiagnosticSubsystem::RenderGraph, DiagnosticSeverity::Error, "Cyclic pass dependency");
    sink.Emit(DiagnosticSubsystem::Shader, DiagnosticSeverity::Fatal, "Slang session failed");

    REQUIRE(captured.size() == 4u);

    CHECK(captured[0].subsystem == DiagnosticSubsystem::Rhi);
    CHECK(captured[0].severity == DiagnosticSeverity::Info);
    CHECK(captured[0].message == "Null backend initialized");

    CHECK(captured[1].subsystem == DiagnosticSubsystem::Validation);
    CHECK(captured[1].severity == DiagnosticSeverity::Warn);
    CHECK(captured[1].message == "Validation layer unavailable");

    CHECK(captured[2].subsystem == DiagnosticSubsystem::RenderGraph);
    CHECK(captured[2].severity == DiagnosticSeverity::Error);
    CHECK(captured[2].message == "Cyclic pass dependency");

    CHECK(captured[3].subsystem == DiagnosticSubsystem::Shader);
    CHECK(captured[3].severity == DiagnosticSeverity::Fatal);
    CHECK(captured[3].message == "Slang session failed");
}

TEST_CASE("DiagnosticSink formats subsystem and severity labels and falls back safely to stderr") {
    const std::string formatted = FormatDiagnosticMessage(DiagnosticMessage{
        DiagnosticSubsystem::Resource,
        DiagnosticSeverity::Error,
        "Stale buffer handle",
    });
    CHECK(formatted == "[Resource][Error] Stale buffer handle");

    // Default-constructed sink uses stderr fallback and must not throw or crash.
    DiagnosticSink defaultSink;
    CHECK_FALSE(defaultSink.HasCustomCallback());
    defaultSink.Emit(DiagnosticSubsystem::Rhi, DiagnosticSeverity::Trace, "stderr fallback check");

    // Setting and clearing a callback restores the default fallback.
    int count = 0;
    defaultSink.SetCallback([&](const DiagnosticMessage&) { ++count; });
    CHECK(defaultSink.HasCustomCallback());
    defaultSink.Emit(DiagnosticSubsystem::Profiler, DiagnosticSeverity::Info, "captured");
    CHECK(count == 1);

    defaultSink.SetCallback(nullptr);
    CHECK_FALSE(defaultSink.HasCustomCallback());
    defaultSink.Emit(DiagnosticSubsystem::Profiler, DiagnosticSeverity::Trace, "back to stderr");
    CHECK(count == 1);
}

TEST_CASE("DiagnosticSink supports concurrent emission across threads") {
    std::atomic<int> received{0};
    DiagnosticSink sink([&](const DiagnosticMessage&) {
        received.fetch_add(1, std::memory_order_relaxed);
    });

    constexpr int kThreads = 4;
    constexpr int kPerThread = 50;
    std::vector<std::thread> threads;
    threads.reserve(kThreads);

    for (int t = 0; t < kThreads; ++t) {
        threads.emplace_back([&]() {
            for (int i = 0; i < kPerThread; ++i) {
                sink.Emit(DiagnosticSubsystem::Rhi, DiagnosticSeverity::Info, "concurrent");
            }
        });
    }
    for (auto& thread : threads) {
        thread.join();
    }

    CHECK(received.load(std::memory_order_relaxed) == kThreads * kPerThread);
}
