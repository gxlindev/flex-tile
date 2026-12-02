#pragma once

#include "core/ConfigManager.h"
#include "ui/SettingsDialog.h"
#include "ui/TileWindow.h"
#include "utils/RaiiWrappers.h"

#include <windows.h>

#include <memory>
#include <vector>

namespace flextile {

class DesktopManager {
public:
    DesktopManager(HINSTANCE hInstance, ConfigManager& configManager, UINT activateInstanceMsg);
    ~DesktopManager();

    DesktopManager(const DesktopManager&) = delete;
    DesktopManager& operator=(const DesktopManager&) = delete;

    bool Initialize(ConfigLoadStatus loadStatus);
    void Shutdown();

    HWND GetMessageWindow() const { return msgHwnd_; }

private:
    static constexpr UINT kTrayCallbackMsg = WM_APP + 100;
    static constexpr UINT kTrayIconId = 1;
    static constexpr int kHotkeyId = 1;
    static constexpr UINT_PTR kDebounceSaveTimerId = 1001;

    static LRESULT CALLBACK MsgWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static void CALLBACK WinEventProc(HWINEVENTHOOK hook, DWORD event, HWND hwnd,
                                      LONG idObject, LONG idChild,
                                      DWORD eventThread, DWORD eventTime);

    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    bool CreateMessageWindow();
    void CreateTrayIcon();
    void RemoveTrayIcon();
    void ShowTrayBalloon(const wchar_t* title, const wchar_t* text, DWORD infoFlags);
    void ShowTrayContextMenu();

    void UpdateGlobalHotkey();
    void ToggleAllTilesVisibility();
    void ShowAllTiles();
    void CreateTileWindows();
    std::unique_ptr<TileWindow> CreateSingleTileWindow(const TileBoxConfig& box, const GlobalConfig& globalCfg);
    void OpenSettingsDialog(const std::string& selectBoxId = "");
    void CreateNewBoxFromMenu();
    void RemoveBoxFromMenu(const std::string& boxId);
    void SyncLiveTileStatesToConfig(bool saveAndSnapshot);
    void SaveCurrentLayoutNow();

    HINSTANCE hInstance_ = nullptr;
    ConfigManager& configManager_;
    UINT activateInstanceMsg_ = 0;
    UINT taskbarCreatedMsg_ = 0;

    HWND msgHwnd_ = nullptr;
    bool trayAdded_ = false;
    bool hotkeyRegistered_ = false;
    bool tilesVisible_ = true;

    UniqueWinEventHook winEventHook_;
    std::vector<std::unique_ptr<TileWindow>> tiles_;
    std::unique_ptr<SettingsDialog> settingsDialog_;

    static DesktopManager* s_instance_;
};

} // namespace flextile
