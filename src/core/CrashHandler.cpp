#include "core/CrashHandler.h"

#include "utils/PathUtils.h"
#include "utils/RaiiWrappers.h"

#include <windows.h>
#include <dbghelp.h>
#include <shellapi.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cwchar>
#include <mutex>
#include <string>
#include <vector>

namespace flextile {

namespace {

std::mutex g_dirMutex;
std::wstring g_dataDir;
std::atomic<bool> g_handlingCrash{false};

constexpr size_t kMaxCrashRecords = 5;
constexpr uint64_t kPromptCooldownSeconds = 10 * 60; // 10 minutes
constexpr wchar_t kPromptTimestampFile[] = L".last_prompt";

std::wstring ResolveFallbackDataDir() {
    std::wstring exeDir = PathUtils::GetExecutableDirectory();
    if (!exeDir.empty()) {
        std::wstring portable = PathUtils::JoinPath(exeDir, L"data");
        if (::CreateDirectoryW(portable.c_str(), nullptr) || ::GetLastError() == ERROR_ALREADY_EXISTS) {
            std::wstring probe = PathUtils::JoinPath(portable, L".crash_probe.tmp");
            HANDLE h = ::CreateFileW(probe.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                     FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
            if (h != INVALID_HANDLE_VALUE) {
                ::CloseHandle(h);
                return portable;
            }
        }
    }
    std::wstring localApp = PathUtils::GetLocalAppDataDirectory();
    if (!localApp.empty()) {
        std::wstring root = PathUtils::JoinPath(localApp, L"flex-tile");
        ::CreateDirectoryW(root.c_str(), nullptr);
        std::wstring data = PathUtils::JoinPath(root, L"data");
        ::CreateDirectoryW(data.c_str(), nullptr);
        return data;
    }
    return L"";
}

std::wstring GetCrashDirectory() {
    std::wstring baseDir;
    {
        std::lock_guard<std::mutex> lock(g_dirMutex);
        baseDir = g_dataDir;
    }
    if (baseDir.empty()) {
        baseDir = ResolveFallbackDataDir();
    }
    if (baseDir.empty()) {
        return L"";
    }
    ::CreateDirectoryW(baseDir.c_str(), nullptr);
    std::wstring crashDir = PathUtils::JoinPath(baseDir, L"crashes");
    ::CreateDirectoryW(crashDir.c_str(), nullptr);
    return crashDir;
}

std::wstring ReadWindowsBuildString() {
    wchar_t buildBuf[64]{};
    DWORD buildSize = sizeof(buildBuf);
    LSTATUS s1 = ::RegGetValueW(
        HKEY_LOCAL_MACHINE,
        L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion",
        L"CurrentBuildNumber",
        RRF_RT_REG_SZ,
        nullptr,
        buildBuf,
        &buildSize);

    DWORD ubr = 0;
    DWORD ubrSize = sizeof(ubr);
    LSTATUS s2 = ::RegGetValueW(
        HKEY_LOCAL_MACHINE,
        L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion",
        L"UBR",
        RRF_RT_REG_DWORD,
        nullptr,
        &ubr,
        &ubrSize);

    if (s1 == ERROR_SUCCESS && buildBuf[0] != L'\0') {
        if (s2 == ERROR_SUCCESS) {
            wchar_t out[96]{};
            std::swprintf(out, 96, L"%s.%lu", buildBuf, static_cast<unsigned long>(ubr));
            return out;
        }
        return buildBuf;
    }
    return L"Unknown";
}

std::wstring FormatModuleOffset(const void* address) {
    if (!address) {
        return L"<null>";
    }
    HMODULE hMod = nullptr;
    if (!::GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            static_cast<LPCWSTR>(address),
            &hMod) || hMod == nullptr) {
        wchar_t buf[64]{};
        std::swprintf(buf, 64, L"<unknown>@0x%llX",
                      static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(address)));
        return buf;
    }

    wchar_t modPath[MAX_PATH]{};
    DWORD len = ::GetModuleFileNameW(hMod, modPath, MAX_PATH);
    std::wstring modName = L"<unknown>";
    if (len > 0 && len < MAX_PATH) {
        std::wstring full(modPath, len);
        size_t pos = full.find_last_of(L"\\/");
        modName = (pos != std::wstring::npos) ? full.substr(pos + 1) : full;
    }

    uintptr_t offset = reinterpret_cast<uintptr_t>(address) - reinterpret_cast<uintptr_t>(hMod);
    wchar_t out[320]{};
    std::swprintf(out, 320, L"%s+0x%llX", modName.c_str(), static_cast<unsigned long long>(offset));
    return out;
}

uint64_t GetCurrentFileTimeSeconds() {
    FILETIME ft{};
    ::GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER uli{};
    uli.LowPart = ft.dwLowDateTime;
    uli.HighPart = ft.dwHighDateTime;
    return uli.QuadPart / 10000000ULL;
}

bool ShouldShowCrashPromptAndUpdateTimestamp(const std::wstring& crashDir) {
    std::wstring stampPath = PathUtils::JoinPath(crashDir, kPromptTimestampFile);
    uint64_t nowSec = GetCurrentFileTimeSeconds();
    uint64_t lastSec = 0;

    UniqueHandle hRead(::CreateFileW(stampPath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                     OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (hRead.isValid()) {
        DWORD readBytes = 0;
        if (::ReadFile(hRead.get(), &lastSec, sizeof(lastSec), &readBytes, nullptr) &&
            readBytes == sizeof(lastSec)) {
            if (nowSec >= lastSec && (nowSec - lastSec) < kPromptCooldownSeconds) {
                return false;
            }
        }
    }
    hRead.reset();

    UniqueHandle hWrite(::CreateFileW(stampPath.c_str(), GENERIC_WRITE, 0, nullptr,
                                      CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (hWrite.isValid()) {
        DWORD written = 0;
        ::WriteFile(hWrite.get(), &nowSec, sizeof(nowSec), &written, nullptr);
    }
    return true;
}

void PruneOldCrashRecords(const std::wstring& crashDir) {
    std::wstring pattern = PathUtils::JoinPath(crashDir, L"crash_*.dmp");
    WIN32_FIND_DATAW fd{};
    HANDLE hFind = ::FindFirstFileW(pattern.c_str(), &fd);
    if (hFind == INVALID_HANDLE_VALUE) {
        return;
    }

    std::vector<std::wstring> dmpNames;
    do {
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0 &&
            (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0) {
            dmpNames.emplace_back(fd.cFileName);
        }
    } while (::FindNextFileW(hFind, &fd));
    ::FindClose(hFind);

    if (dmpNames.size() <= kMaxCrashRecords) {
        return;
    }

    // Filenames are crash_YYYYMMDD_HHMMSS.dmp so lexicographical order == chronological order.
    std::sort(dmpNames.begin(), dmpNames.end());
    size_t excess = dmpNames.size() - kMaxCrashRecords;
    for (size_t i = 0; i < excess; ++i) {
        const std::wstring& dmpFile = dmpNames[i];
        std::wstring dmpPath = PathUtils::JoinPath(crashDir, dmpFile);
        ::DeleteFileW(dmpPath.c_str());

        if (dmpFile.size() > 4) {
            std::wstring txtFile = dmpFile.substr(0, dmpFile.size() - 4) + L".txt";
            std::wstring txtPath = PathUtils::JoinPath(crashDir, txtFile);
            ::DeleteFileW(txtPath.c_str());
        }
    }
}

void WriteCrashSummaryText(const std::wstring& txtPath,
                           const EXCEPTION_POINTERS* exInfo,
                           const std::wstring& timestampStr) {
    DWORD exCode = (exInfo && exInfo->ExceptionRecord) ? exInfo->ExceptionRecord->ExceptionCode : 0;
    const void* exAddr = (exInfo && exInfo->ExceptionRecord) ? exInfo->ExceptionRecord->ExceptionAddress : nullptr;
    UINT dpi = ::GetDpiForSystem();
    std::wstring winBuild = ReadWindowsBuildString();
    std::wstring modOffset = FormatModuleOffset(exAddr);

    wchar_t wideBuf[1024]{};
    std::swprintf(
        wideBuf,
        1024,
        L"flex-tile Crash Summary\r\n"
        L"=======================\r\n"
        L"AppVersion   : %s\r\n"
        L"Timestamp    : %s\r\n"
        L"WindowsBuild : %s\r\n"
        L"SystemDPI    : %u\r\n"
        L"ExceptionCode: 0x%08lX\r\n"
        L"FaultLocation: %s\r\n",
        CrashHandler::kAppVersion,
        timestampStr.c_str(),
        winBuild.c_str(),
        dpi,
        static_cast<unsigned long>(exCode),
        modOffset.c_str());

    std::string utf8 = PathUtils::WideToUtf8(wideBuf);
    UniqueHandle hFile(::CreateFileW(txtPath.c_str(), GENERIC_WRITE, 0, nullptr,
                                     CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (hFile.isValid() && !utf8.empty()) {
        DWORD written = 0;
        ::WriteFile(hFile.get(), utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr);
        ::FlushFileBuffers(hFile.get());
    }
}

LONG WINAPI UnhandledExceptionFilterProc(EXCEPTION_POINTERS* exInfo) {
    if (g_handlingCrash.exchange(true)) {
        return EXCEPTION_EXECUTE_HANDLER;
    }

    std::wstring crashDir = GetCrashDirectory();
    if (!crashDir.empty()) {
        SYSTEMTIME st{};
        ::GetLocalTime(&st);

        wchar_t tsBuf[32]{};
        std::swprintf(tsBuf, 32, L"%04u%02u%02u_%02u%02u%02u",
                      st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
        std::wstring tsStr(tsBuf);

        std::wstring baseName = L"crash_" + tsStr;
        std::wstring dmpPath = PathUtils::JoinPath(crashDir, baseName + L".dmp");
        std::wstring txtPath = PathUtils::JoinPath(crashDir, baseName + L".txt");

        {
            UniqueHandle hDump(::CreateFileW(dmpPath.c_str(), GENERIC_WRITE, 0, nullptr,
                                             CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
            if (hDump.isValid()) {
                MINIDUMP_EXCEPTION_INFORMATION mei{};
                mei.ThreadId = ::GetCurrentThreadId();
                mei.ExceptionPointers = exInfo;
                mei.ClientPointers = FALSE;

                ::MiniDumpWriteDump(
                    ::GetCurrentProcess(),
                    ::GetCurrentProcessId(),
                    hDump.get(),
                    MiniDumpNormal,
                    exInfo ? &mei : nullptr,
                    nullptr,
                    nullptr);
                ::FlushFileBuffers(hDump.get());
            }
        }

        WriteCrashSummaryText(txtPath, exInfo, tsStr);
        PruneOldCrashRecords(crashDir);

        if (ShouldShowCrashPromptAndUpdateTimestamp(crashDir)) {
            std::wstring promptMsg =
                L"flex-tile 遇到意外错误并已自动保存崩溃转储与摘要至：\n" +
                crashDir + L"\n" +
                L"（" + baseName + L".dmp / .txt）\n\n" +
                L"是否立即打开 GitHub Issues 页面提交问题反馈？";

            int choice = ::MessageBoxW(
                nullptr,
                promptMsg.c_str(),
                L"flex-tile 崩溃捕获",
                MB_YESNO | MB_ICONERROR | MB_SETFOREGROUND);
            if (choice == IDYES) {
                ::ShellExecuteW(nullptr, L"open", CrashHandler::kIssueUrl,
                                nullptr, nullptr, SW_SHOWNORMAL);
            }
        }
    }

    return EXCEPTION_EXECUTE_HANDLER;
}

} // namespace

void CrashHandler::Install() {
    ::SetUnhandledExceptionFilter(&UnhandledExceptionFilterProc);
}

void CrashHandler::SetDataDirectory(const std::wstring& dataDir) {
    std::lock_guard<std::mutex> lock(g_dirMutex);
    g_dataDir = dataDir;
}

} // namespace flextile
