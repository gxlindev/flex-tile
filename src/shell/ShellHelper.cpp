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

std::wstring CleanDroppedPath(const std::wstring& rawPath) {
    if (rawPath.empty()) return {};
    std::wstring s;
    s.reserve(rawPath.size());

    bool isUnc = (rawPath.size() >= 2 &&
                  (rawPath[0] == L'\\' || rawPath[0] == L'/') &&
                  (rawPath[1] == L'\\' || rawPath[1] == L'/'));
    if (isUnc) {
        s += L"\\\\";
    }

    size_t i = isUnc ? 2 : 0;
    bool prevSlash = isUnc;
    for (; i < rawPath.size(); ++i) {
        wchar_t ch = (rawPath[i] == L'/') ? L'\\' : rawPath[i];
        if (ch == L'\\') {
            if (!prevSlash) {
                s.push_back(L'\\');
                prevSlash = true;
            }
        } else {
            s.push_back(ch);
            prevSlash = false;
        }
    }

    // Strip trailing backslash except drive root like "C:\"
    while (s.size() > 3 && s.back() == L'\\') {
        s.pop_back();
    }
    if (s.size() >= 2 && s[1] == L':') {
        s[0] = static_cast<wchar_t>(std::towupper(s[0]));
    }
    return s;
}

std::wstring NormalizePathForDedup(const std::wstring& rawPath) {
    std::wstring cleaned = CleanDroppedPath(rawPath);
    for (wchar_t& ch : cleaned) {
        ch = static_cast<wchar_t>(std::towlower(ch));
    }
    return cleaned;
}

std::wstring ExtractDisplayTitleFromPath(const std::wstring& path) {
    if (path.empty()) return L"Untitled";
    size_t sep = path.find_last_of(L"\\/");
    std::wstring name = (sep == std::wstring::npos) ? path : path.substr(sep + 1);
    if (name.empty()) {
        return path;
    }
    if (EndsWithCaseInsensitive(name, L".lnk") || EndsWithCaseInsensitive(name, L".exe")) {
        if (name.size() > 4) {
            name.resize(name.size() - 4);
        }
    }
    return name;
}

TileDropTarget::TileDropTarget(DropCallback onDrop)
    : onDrop_(std::move(onDrop)) {}

void TileDropTarget::Detach() {
    onDrop_ = nullptr;
}

HRESULT STDMETHODCALLTYPE TileDropTarget::QueryInterface(REFIID riid, void** ppvObject) {
    if (ppvObject == nullptr) return E_POINTER;
    if (riid == IID_IUnknown || riid == IID_IDropTarget) {
        *ppvObject = static_cast<IDropTarget*>(this);
        AddRef();
        return S_OK;
    }
    *ppvObject = nullptr;
    return E_NOINTERFACE;
}

ULONG STDMETHODCALLTYPE TileDropTarget::AddRef() {
    return ++refCount_;
}

ULONG STDMETHODCALLTYPE TileDropTarget::Release() {
    ULONG count = --refCount_;
    if (count == 0) {
        delete this;
    }
    return count;
}

bool TileDropTarget::HasHDrop(IDataObject* pDataObj) {
    if (pDataObj == nullptr) return false;
    FORMATETC fmt{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    return pDataObj->QueryGetData(&fmt) == S_OK;
}

HRESULT STDMETHODCALLTYPE TileDropTarget::DragEnter(IDataObject* pDataObj, DWORD /*grfKeyState*/,
                                                    POINTL /*pt*/, DWORD* pdwEffect) {
    if (pdwEffect == nullptr) return E_INVALIDARG;
    *pdwEffect = HasHDrop(pDataObj) ? DROPEFFECT_COPY : DROPEFFECT_NONE;
    return S_OK;
}

HRESULT STDMETHODCALLTYPE TileDropTarget::DragOver(DWORD /*grfKeyState*/, POINTL /*pt*/, DWORD* pdwEffect) {
    if (pdwEffect == nullptr) return E_INVALIDARG;
    if (*pdwEffect & DROPEFFECT_COPY) {
        *pdwEffect = DROPEFFECT_COPY;
    }
    return S_OK;
}

HRESULT STDMETHODCALLTYPE TileDropTarget::DragLeave() {
    return S_OK;
}

HRESULT STDMETHODCALLTYPE TileDropTarget::Drop(IDataObject* pDataObj, DWORD /*grfKeyState*/,
                                               POINTL /*pt*/, DWORD* pdwEffect) {
    if (pdwEffect == nullptr) return E_INVALIDARG;
    *pdwEffect = DROPEFFECT_NONE;
    if (pDataObj == nullptr) return E_INVALIDARG;

    FORMATETC fmt{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    STGMEDIUM stg{};
    if (FAILED(pDataObj->GetData(&fmt, &stg))) {
        return S_OK;
    }

    std::vector<std::wstring> paths;
    bool truncated = false;
    if (stg.tymed == TYMED_HGLOBAL && stg.hGlobal != nullptr) {
        HDROP hDrop = static_cast<HDROP>(::GlobalLock(stg.hGlobal));
        if (hDrop != nullptr) {
            UINT totalCount = ::DragQueryFileW(hDrop, 0xFFFFFFFF, nullptr, 0);
            UINT processCount = totalCount;
            if (processCount > kMaxDropItems) {
                processCount = kMaxDropItems;
                truncated = true;
            }
            paths.reserve(processCount);
            for (UINT i = 0; i < processCount; ++i) {
                UINT len = ::DragQueryFileW(hDrop, i, nullptr, 0);
                if (len > 0) {
                    std::wstring buf(len + 1, L'\0');
                    if (::DragQueryFileW(hDrop, i, buf.data(), len + 1) > 0) {
                        buf.resize(len);
                        std::wstring cleaned = CleanDroppedPath(buf);
                        if (!cleaned.empty()) {
                            paths.push_back(std::move(cleaned));
                        }
                    }
                }
            }
            ::GlobalUnlock(stg.hGlobal);
        }
    }
    ::ReleaseStgMedium(&stg);

    if (!paths.empty()) {
        *pdwEffect = DROPEFFECT_COPY;
        if (onDrop_) {
            onDrop_(paths, truncated);
        }
    }
    return S_OK;
}

} // namespace flextile::ShellHelper
