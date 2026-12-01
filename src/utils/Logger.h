#pragma once

#include <string>

namespace flextile {

enum class LogLevel {
    Info,
    Warning,
    Error
};

class Logger {
public:
    static void Initialize(const std::wstring& dataDir);
    static void Log(LogLevel level, const std::wstring& message);

    static void Info(const std::wstring& message) { Log(LogLevel::Info, message); }
    static void Warning(const std::wstring& message) { Log(LogLevel::Warning, message); }
    static void Error(const std::wstring& message) { Log(LogLevel::Error, message); }
};

} // namespace flextile
