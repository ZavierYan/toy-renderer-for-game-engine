#pragma once

#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>

namespace renderer::rhi {

enum class DiagnosticSeverity : uint8_t {
    Trace = 0,
    Info,
    Warn,
    Error,
    Fatal,
};

enum class DiagnosticSubsystem : uint8_t {
    Rhi = 0,
    Validation,
    RenderGraph,
    Shader,
    Resource,
    Profiler,
    Host,
};

struct DiagnosticMessage {
    DiagnosticSubsystem subsystem = DiagnosticSubsystem::Rhi;
    DiagnosticSeverity severity = DiagnosticSeverity::Info;
    std::string_view message;
};

using DiagnosticCallback = std::function<void(const DiagnosticMessage&)>;

[[nodiscard]] std::string_view ToString(DiagnosticSeverity severity) noexcept;
[[nodiscard]] std::string_view ToString(DiagnosticSubsystem subsystem) noexcept;
[[nodiscard]] std::string FormatDiagnosticMessage(const DiagnosticMessage& message);

void DefaultStderrDiagnosticCallback(const DiagnosticMessage& message);

class DiagnosticSink {
public:
    DiagnosticSink() = default;
    explicit DiagnosticSink(DiagnosticCallback callback);

    void SetCallback(DiagnosticCallback callback);
    [[nodiscard]] bool HasCustomCallback() const;

    void Emit(DiagnosticSubsystem subsystem, DiagnosticSeverity severity, std::string_view message) const;

private:
    mutable std::mutex mutex_;
    DiagnosticCallback callback_;
};

} // namespace renderer::rhi
