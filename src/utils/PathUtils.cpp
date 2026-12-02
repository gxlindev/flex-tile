#include "utils/PathUtils.h"
#include "utils/Logger.h"
#include "utils/RaiiWrappers.h"

#include <shlobj.h>
#include <shlwapi.h>

#include <cwctype>
#include <vector>

namespace flextile::PathUtils {

namespace {

std::wstring StripExtendedPrefix(const std::wstring& path) {
    if (path.rfind(L"\\\\?\\UNC\\", 0) == 0) {
        return L"\\\\" + path.substr(8);
    }
    if (path.rfind(L"\\\\?\\", 0) == 0) {
        return path.substr(4);
    }
    return path;
}

bool EqualsCaseInsensitivePrefix(const std::wstring& str, const std::wstring& prefix) {
    if (str.size() < prefix.size()) {
        return false;
    }
    return ::CompareStringOrdinal(str.c_str(), static_cast<int>(prefix.size()),
                                  prefix.c_str(), static_cast<int>(prefix.size()), TRUE) == CSTR_EQUAL;
}

bool IsValidSingleFilename(const std::wstring& name) {
    if (name.empty() || name == L"." || name == L"..") {
        return false;
    }
    for (wchar_t ch : name) {
        if (ch == L'\\' || ch == L'/' || ch == L':' || ch == L'\0') {
            return false;
        }
    }
    return true;
}

} // namespace

std::wstring Utf8ToWide(const std::string& utf8) {
    if (utf8.empty()) {
        return {};
    }
    int len = ::MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (len <= 0) {
        return {};
    }
    std::wstring wide(static_cast<size_t>(len), L'\0');
    ::MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), wide.data(), len);
    return wide;
}

std::string WideToUtf8(const std::wstring& wide) {
    if (wide.empty()) {
        return {};
    }
    int len = ::WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    if (len <= 0) {
        return {};
    }
    std::string utf8(static_cast<size_t>(len), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), utf8.data(), len, nullptr, nullptr);
    return utf8;
}

std::wstring GetExecutableDirectory() {
    std::vector<wchar_t> buffer(MAX_PATH, L'\0');
    DWORD len = 0;
    while (true) {
        len = ::GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (len == 0) {
            return {};
        }
        if (len < buffer.size() - 1) {
            break;
        }
        buffer.resize(buffer.size() * 2, L'\0');
    }
    std::wstring exePath(buffer.data(), len);
    size_t pos = exePath.find_last_of(L"\\/");
    if (pos == std::wstring::npos) {
        return {};
    }
    return exePath.substr(0, pos);
}

std::wstring GetLocalAppDataDirectory() {
    PWSTR rawPath = nullptr;
    HRESULT hr = ::SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_CREATE, nullptr, &rawPath);
    if (FAILED(hr) || rawPath == nullptr) {
        return {};
    }
    std::wstring result(rawPath);
    ::CoTaskMemFree(rawPath);
    return result;
}

std::wstring EnsureTrailingSlash(const std::wstring& path) {
    if (path.empty()) {
        return {};
    }
    if (path.back() == L'\\' || path.back() == L'/') {
        std::wstring copy = path;
        copy.back() = L'\\';
        return copy;
    }
    return path + L'\\';
}

std::wstring JoinPath(const std::wstring& dir, const std::wstring& name) {
    if (dir.empty()) {
        return name;
    }
    return EnsureTrailingSlash(dir) + name;
}

bool IsReparsePoint(const std::wstring& path) {
    DWORD attrs = ::GetFileAttributesW(path.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES) {
        return false;
    }
    return (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
}

bool ResolveFinalPath(const std::wstring& path, std::wstring& outFinalPath) {
    outFinalPath.clear();
    if (path.empty()) {
        return false;
    }

    if (IsReparsePoint(path)) {
        return false;
    }

    UniqueHandle handle(::CreateFileW(
        path.c_str(),
        FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS,
        nullptr));

    if (!handle.isValid()) {
        return false;
    }

    std::vector<wchar_t> buffer(MAX_PATH, L'\0');
    DWORD len = ::GetFinalPathNameByHandleW(handle.get(), buffer.data(), static_cast<DWORD>(buffer.size()), FILE_NAME_NORMALIZED);
    if (len == 0) {
        return false;
    }
    if (len >= buffer.size()) {
        buffer.resize(len + 1, L'\0');
        len = ::GetFinalPathNameByHandleW(handle.get(), buffer.data(), static_cast<DWORD>(buffer.size()), FILE_NAME_NORMALIZED);
        if (len == 0 || len >= buffer.size()) {
            return false;
        }
    }

    outFinalPath = StripExtendedPrefix(std::wstring(buffer.data(), len));
    return !outFinalPath.empty();
}

bool IsPathInsideDataDir(const std::wstring& canonicalDataDirWithSlash,
                         const std::wstring& targetPath,
                         bool targetMustExist) {
    if (canonicalDataDirWithSlash.empty() || canonicalDataDirWithSlash.back() != L'\\') {
        return false;
    }

    std::wstring resolvedTarget;
    if (ResolveFinalPath(targetPath, resolvedTarget)) {
        return EqualsCaseInsensitivePrefix(resolvedTarget, canonicalDataDirWithSlash) &&
               resolvedTarget.size() > canonicalDataDirWithSlash.size();
    }

    if (targetMustExist) {
        return false;
    }

    // Target does not exist yet: resolve its parent directory and validate leaf filename
    size_t sep = targetPath.find_last_of(L"\\/");
    if (sep == std::wstring::npos) {
        return false;
    }
    std::wstring parentDir = targetPath.substr(0, sep);
    std::wstring leafName = targetPath.substr(sep + 1);
    if (!IsValidSingleFilename(leafName)) {
        return false;
    }

    std::wstring resolvedParent;
    if (!ResolveFinalPath(parentDir, resolvedParent)) {
        return false;
    }

    std::wstring resolvedParentWithSlash = EnsureTrailingSlash(resolvedParent);
    return EqualsCaseInsensitivePrefix(resolvedParentWithSlash, canonicalDataDirWithSlash);
}

bool IsWhitelistedDeletableFilename(const std::wstring& filename) {
    if (!IsValidSingleFilename(filename)) {
        return false;
    }
    if (filename == L"config.json.tmp" || filename == L"config.json.bak" || filename == L"app.log.1") {
        return true;
    }
    const std::wstring probePrefix = L".write_probe_";
    const std::wstring probeSuffix = L".tmp";
    if (filename.size() > probePrefix.size() + probeSuffix.size() &&
        filename.rfind(probePrefix, 0) == 0 &&
        filename.compare(filename.size() - probeSuffix.size(), probeSuffix.size(), probeSuffix) == 0) {
        return true;
    }
    return false;
}

bool SafeDeleteDataFile(const std::wstring& dataDir, const std::wstring& targetPath) {
    std::wstring canonicalDataDir;
    if (!ResolveFinalPath(dataDir, canonicalDataDir)) {
        Logger::Error(L"SafeDeleteDataFile: failed to resolve dataDir: " + dataDir);
        return false;
    }
    canonicalDataDir = EnsureTrailingSlash(canonicalDataDir);

    if (IsReparsePoint(targetPath)) {
        Logger::Error(L"SafeDeleteDataFile: blocked reparse point target: " + targetPath);
        return false;
    }

    std::wstring resolvedTarget;
    if (!ResolveFinalPath(targetPath, resolvedTarget)) {
        DWORD err = ::GetLastError();
        if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) {
            return true;
        }
        Logger::Error(L"SafeDeleteDataFile: failed to resolve target path: " + targetPath);
        return false;
    }

    if (!EqualsCaseInsensitivePrefix(resolvedTarget, canonicalDataDir) ||
        resolvedTarget.size() <= canonicalDataDir.size()) {
        Logger::Error(L"SafeDeleteDataFile: target escaped dataDir boundary: " + resolvedTarget);
        return false;
    }

    size_t sep = resolvedTarget.find_last_of(L'\\');
    std::wstring filename = (sep == std::wstring::npos) ? resolvedTarget : resolvedTarget.substr(sep + 1);
    if (!IsWhitelistedDeletableFilename(filename)) {
        Logger::Error(L"SafeDeleteDataFile: filename not in deletion whitelist: " + filename);
        return false;
    }

    if (!::DeleteFileW(resolvedTarget.c_str())) {
        DWORD err = ::GetLastError();
        if (err == ERROR_FILE_NOT_FOUND) {
            return true;
        }
        Logger::Error(L"SafeDeleteDataFile: DeleteFileW failed, err=" + std::to_wstring(err));
        return false;
    }
    return true;
}

} // namespace flextile::PathUtils
