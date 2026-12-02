#include "utils/Logger.h"
#include "utils/PathUtils.h"
#include "utils/RaiiWrappers.h"

#include <windows.h>

#include <cstdio>
#include <mutex>

namespace flextile {

namespace {

constexpr ULONGLONG kMaxLogBytes = 1024ULL * 1024ULL; // 1 MB

std::mutex g_logMutex;
std::wstring g_dataDir;
std::wstring g_logPath;
std::wstring g_backupLogPath;
bool g_initialized = false;

const char* LevelToTag(LogLevel level) {
    switch (level) {
        case LogLevel::Info: return "INFO";
        case LogLevel::Warning: return "WARNING";
        case LogLevel::Error: return "ERROR";
    }
    return "INFO";
}

void RotateIfNeededLocked() {
    if (g_logPath.empty()) {
        return;
    }

    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (!::GetFileAttributesExW(g_logPath.c_str(), GetFileExInfoStandard, &fad)) {
        return;
    }

    ULONGLONG size = (static_cast<ULONGLONG>(fad.nFileSizeHigh) << 32) | fad.nFileSizeLow;
    if (size < kMaxLogBytes) {
        return;
    }

    if (PathUtils::IsReparsePoint(g_logPath) || PathUtils::IsReparsePoint(g_backupLogPath)) {
        return;
    }

    ::MoveFileExW(g_logPath.c_str(), g_backupLogPath.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
}

} // namespace

void Logger::Initialize(const std::wstring& dataDir) {
    try {
        std::lock_guard<std::mutex> lock(g_logMutex);
        g_dataDir = dataDir;
        g_logPath = PathUtils::JoinPath(dataDir, L"app.log");
        g_backupLogPath = PathUtils::JoinPath(dataDir, L"app.log.1");
        g_initialized = true;
    } catch (...) {
        // Logging must never crash the application
    }
}

void Logger::Log(LogLevel level, const std::wstring& message) {
    try {
        std::lock_guard<std::mutex> lock(g_logMutex);
        if (!g_initialized || g_logPath.empty()) {
            return;
        }

        RotateIfNeededLocked();

        if (PathUtils::IsReparsePoint(g_logPath)) {
            return;
        }

        UniqueHandle file(::CreateFileW(
            g_logPath.c_str(),
            FILE_APPEND_DATA,
            FILE_SHARE_READ | FILE_SHARE_WRITE,
            nullptr,
            OPEN_ALWAYS,
            FILE_ATTRIBUTE_NORMAL,
            nullptr));
        if (!file.isValid()) {
            return;
        }

        SYSTEMTIME st{};
        ::GetLocalTime(&st);

        char prefix[96]{};
        std::snprintf(prefix, sizeof(prefix),
                      "[%04u-%02u-%02u %02u:%02u:%02u.%03u] [%s] ",
                      st.wYear, st.wMonth, st.wDay,
                      st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
                      LevelToTag(level));

        std::string utf8Msg = PathUtils::WideToUtf8(message);
        std::string line = std::string(prefix) + utf8Msg + "\r\n";

        DWORD written = 0;
        ::WriteFile(file.get(), line.data(), static_cast<DWORD>(line.size()), &written, nullptr);
    } catch (...) {
        // Logging must never crash the application
    }
}

} // namespace flextile
