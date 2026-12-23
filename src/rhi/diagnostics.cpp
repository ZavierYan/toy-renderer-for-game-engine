#include <renderer/rhi/diagnostics.hpp>

#include <cstdio>
#include <utility>

namespace renderer::rhi {

std::string_view ToString(DiagnosticSeverity severity) noexcept {
    switch (severity) {
        case DiagnosticSeverity::Trace: return "Trace";
        case DiagnosticSeverity::Info: return "Info";
        case DiagnosticSeverity::Warn: return "Warn";
        case DiagnosticSeverity::Error: return "Error";
        case DiagnosticSeverity::Fatal: return "Fatal";
    }
    return "Unknown";
}

std::string_view ToString(DiagnosticSubsystem subsystem) noexcept {
    switch (subsystem) {
        case DiagnosticSubsystem::Rhi: return "Rhi";
        case DiagnosticSubsystem::Validation: return "Validation";
        case DiagnosticSubsystem::RenderGraph: return "RenderGraph";
        case DiagnosticSubsystem::Shader: return "Shader";
        case DiagnosticSubsystem::Resource: return "Resource";
        case DiagnosticSubsystem::Profiler: return "Profiler";
        case DiagnosticSubsystem::Host: return "Host";
    }
    return "Unknown";
}

std::string FormatDiagnosticMessage(const DiagnosticMessage& message) {
    std::string formatted;
    const std::string_view subsystem = ToString(message.subsystem);
    const std::string_view severity = ToString(message.severity);
    formatted.reserve(subsystem.size() + severity.size() + message.message.size() + 5u);
    formatted.push_back('[');
    formatted.append(subsystem);
    formatted.append("][");
    formatted.append(severity);
    formatted.append("] ");
    formatted.append(message.message);
    return formatted;
}

void DefaultStderrDiagnosticCallback(const DiagnosticMessage& message) {
    const std::string formatted = FormatDiagnosticMessage(message);
    std::fwrite(formatted.data(), 1u, formatted.size(), stderr);
    std::fputc('\n', stderr);
}

DiagnosticSink::DiagnosticSink(DiagnosticCallback callback) : callback_(std::move(callback)) {}

void DiagnosticSink::SetCallback(DiagnosticCallback callback) {
    std::lock_guard<std::mutex> lock(mutex_);
    callback_ = std::move(callback);
}

bool DiagnosticSink::HasCustomCallback() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return static_cast<bool>(callback_);
}

void DiagnosticSink::Emit(DiagnosticSubsystem subsystem, DiagnosticSeverity severity, std::string_view message) const {
    DiagnosticCallback activeCallback;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        activeCallback = callback_;
    }

    const DiagnosticMessage payload{subsystem, severity, message};
    if (activeCallback) {
        activeCallback(payload);
    } else {
        DefaultStderrDiagnosticCallback(payload);
    }
}

} // namespace renderer::rhi
