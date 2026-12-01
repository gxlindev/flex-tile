#include "shell/ShellHelper.h"
#include "utils/Logger.h"
#include "utils/PathUtils.h"

#include <shellapi.h>
#include <shlobj.h>

#include <algorithm>
#include <cwctype>
#include <vector>

namespace flextile::ShellHelper {

namespace {

bool EndsWithCaseInsensitive(const std::wstring& str, const std::wstring& suffix) {
    if (str.size() < suffix.size()) {
        return false;
    }
    return ::CompareStringOrdinal(
               str.c_str() + (str.size() - suffix.size()),
               static_cast<int>(suffix.size()),
               suffix.c_str(),
               static_cast<int>(suffix.size()),
               TRUE) == CSTR_EQUAL;
}

} // namespace

bool ResolveTargetPath(const std::wstring& targetPath, std::wstring& outResolved) {
    outResolved.clear();
    if (targetPath.empty()) {
        return false;
    }

    DWORD attrs = ::GetFileAttributesW(targetPath.c_str());
    if (attrs != INVALID_FILE_ATTRIBUTES) {
        outResolved = targetPath;
        return true;
    }

    // If bare executable name (no path separator), search PATH / System32
    if (targetPath.find_first_of(L"\\/") == std::wstring::npos) {
        std::vector<wchar_t> buf(MAX_PATH, L'\0');
        DWORD len = ::SearchPathW(nullptr, targetPath.c_str(), L".exe",
                                  static_cast<DWORD>(buf.size()), buf.data(), nullptr);
        if (len > buf.size()) {
            buf.resize(len + 1, L'\0');
            len = ::SearchPathW(nullptr, targetPath.c_str(), L".exe",
                                static_cast<DWORD>(buf.size()), buf.data(), nullptr);
        }
        if (len > 0 && len < buf.size()) {
            outResolved.assign(buf.data(), len);
            return true;
        }
    }

    return false;
}

bool IsTargetValid(const std::wstring& targetPath) {
    std::wstring resolved;
    return ResolveTargetPath(targetPath, resolved);
}

bool LaunchItem(const TileItemConfig& item, HWND ownerHwnd, std::wstring& outError) {
    outError.clear();
    std::wstring rawTarget = PathUtils::Utf8ToWide(item.targetPath);
    std::wstring resolved;
    if (!ResolveTargetPath(rawTarget, resolved)) {
        outError = L"目标路径不存在或无法访问：\n" + rawTarget;
        Logger::Warning(L"LaunchItem: invalid target path: " + rawTarget);
        return false;
    }

    DWORD attrs = ::GetFileAttributesW(resolved.c_str());
    bool isDir = (attrs != INVALID_FILE_ATTRIBUTES) && ((attrs & FILE_ATTRIBUTE_DIRECTORY) != 0);
    bool isLnk = EndsWithCaseInsensitive(resolved, L".lnk");

    std::wstring args = PathUtils::Utf8ToWide(item.args);
    std::wstring workDir = PathUtils::Utf8ToWide(item.workingDir);

    // Per M2 spec: .lnk and folders ignore args/workingDir; .exe supports args and workingDir
    const wchar_t* paramsPtr = (!isDir && !isLnk && !args.empty()) ? args.c_str() : nullptr;
    const wchar_t* dirPtr = (!isDir && !isLnk && !workDir.empty()) ? workDir.c_str() : nullptr;

    HINSTANCE res = ::ShellExecuteW(ownerHwnd, L"open", resolved.c_str(), paramsPtr, dirPtr, SW_SHOWNORMAL);
    INT_PTR code = reinterpret_cast<INT_PTR>(res);
    if (code <= 32) {
        outError = L"无法启动目标程序（错误码 " + std::to_wstring(code) + L"）：\n" + resolved;
        Logger::Error(L"ShellExecuteW failed for " + resolved + L", code=" + std::to_wstring(code));
        return false;
    }

    Logger::Info(L"Launched item: " + resolved);
    return true;
}

bool OpenItemLocation(const std::wstring& targetPath, std::wstring& outError) {
    outError.clear();
    std::wstring resolved;
    if (!ResolveTargetPath(targetPath, resolved)) {
        outError = L"目标路径不存在，无法定位所在位置：\n" + targetPath;
        Logger::Warning(L"OpenItemLocation: invalid target path: " + targetPath);
        return false;
    }

    PIDLIST_ABSOLUTE pidl = ::ILCreateFromPathW(resolved.c_str());
    if (pidl == nullptr) {
        outError = L"无法解析目标路径：\n" + resolved;
        Logger::Error(L"ILCreateFromPathW failed for " + resolved);
        return false;
    }

    HRESULT hr = ::SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0);
    ::ILFree(pidl);
    if (FAILED(hr)) {
        outError = L"打开文件所在位置失败。";
        Logger::Error(L"SHOpenFolderAndSelectItems failed for " + resolved);
        return false;
    }

    Logger::Info(L"Opened item location: " + resolved);
    return true;
}

} // namespace flextile::ShellHelper
