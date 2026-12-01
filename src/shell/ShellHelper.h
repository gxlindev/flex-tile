#pragma once

#include "core/ConfigSchema.h"

#include <oleidl.h>
#include <windows.h>

#include <atomic>
#include <functional>
#include <string>
#include <vector>

namespace flextile::ShellHelper {

bool ResolveTargetPath(const std::wstring& targetPath, std::wstring& outResolved);
bool IsTargetValid(const std::wstring& targetPath);

std::wstring CleanDroppedPath(const std::wstring& rawPath);
std::wstring NormalizePathForDedup(const std::wstring& rawPath);
std::wstring ExtractDisplayTitleFromPath(const std::wstring& path);

bool LaunchItem(const TileItemConfig& item, HWND ownerHwnd, std::wstring& outError);
bool OpenItemLocation(const std::wstring& targetPath, std::wstring& outError);

class TileDropTarget final : public IDropTarget {
public:
    static constexpr UINT kMaxDropItems = 200;
    using DropCallback = std::function<void(const std::vector<std::wstring>& paths, bool truncated)>;

    explicit TileDropTarget(DropCallback onDrop);
    void Detach();

    // IUnknown
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppvObject) override;
    ULONG STDMETHODCALLTYPE AddRef() override;
    ULONG STDMETHODCALLTYPE Release() override;

    // IDropTarget
    HRESULT STDMETHODCALLTYPE DragEnter(IDataObject* pDataObj, DWORD grfKeyState, POINTL pt, DWORD* pdwEffect) override;
    HRESULT STDMETHODCALLTYPE DragOver(DWORD grfKeyState, POINTL pt, DWORD* pdwEffect) override;
    HRESULT STDMETHODCALLTYPE DragLeave() override;
    HRESULT STDMETHODCALLTYPE Drop(IDataObject* pDataObj, DWORD grfKeyState, POINTL pt, DWORD* pdwEffect) override;

private:
    ~TileDropTarget() = default;
    static bool HasHDrop(IDataObject* pDataObj);

    std::atomic<ULONG> refCount_{1};
    DropCallback onDrop_;
};

} // namespace flextile::ShellHelper
