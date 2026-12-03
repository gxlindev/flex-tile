#pragma once

#include <string>

namespace flextile {

/// Native Windows Minidump & crash summary handler.
/// Installs SetUnhandledExceptionFilter at startup and writes MiniDumpNormal
/// (.dmp) + human-readable (.txt) reports under <dataDir>/crashes/.
class CrashHandler {
public:
    static constexpr const wchar_t* kAppVersion = L"1.0.1";
    static constexpr const wchar_t* kIssueUrl = L"https://github.com/gxlindev/flex-tile/issues/new";

    /// Registers the unhandled exception filter. Call at the very beginning of wWinMain.
    static void Install();

    /// Updates the active data directory once ConfigManager has resolved portable vs fallback.
    static void SetDataDirectory(const std::wstring& dataDir);
};

} // namespace flextile
