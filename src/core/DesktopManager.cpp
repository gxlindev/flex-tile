#include "core/DesktopManager.h"
#include "core/MonitorManager.h"
#include "graphics/GraphicsContext.h"
#include "resource.h"
#include "shell/IconCache.h"
#include "ui/FontLoader.h"
#include "utils/I18n.h"
#include "utils/Logger.h"
#include "utils/PathUtils.h"

#include <shellapi.h>
#include <wtsapi32.h>

#include <algorithm>

namespace flextile {

namespace {

constexpr wchar_t kMsgWindowClass[] = L"flextile_MessageWindow";

enum TrayMenuCmd : UINT {
    kCmdToggleTiles = 1001,
    kCmdToggleHotkey = 1002,
    kCmdOpenSettings = 1005,
    kCmdResetAllPositions = 1006,
    kCmdSaveLayout = 1007,
    kCmdOpenDataDir = 1003,
    kCmdExit = 1004
};

} // namespace

DesktopManager* DesktopManager::s_instance_ = nullptr;

DesktopManager::DesktopManager(HINSTANCE hInstance, ConfigManager& configManager, UINT activateInstanceMsg)
    : hInstance_(hInstance),
      configManager_(configManager),
      activateInstanceMsg_(activateInstanceMsg) {
    s_instance_ = this;
}

DesktopManager::~DesktopManager() {
    Shutdown();
    if (s_instance_ == this) {
        s_instance_ = nullptr;
    }
}

bool DesktopManager::Initialize(ConfigLoadStatus loadStatus) {
    I18n::Instance().Initialize(configManager_.GetDataDir(), configManager_.GetConfigCopy().global.language);
    taskbarCreatedMsg_ = ::RegisterWindowMessageW(L"TaskbarCreated");

    if (!CreateMessageWindow()) {
        return false;
    }

    configManager_.SetDebounceHostWindow(msgHwnd_, kDebounceSaveTimerId);

    if (!TileWindow::RegisterWindowClass(hInstance_)) {
        Logger::Error(L"Failed to register TileWindow class");
        return false;
    }

    CreateTrayIcon();

    if (loadStatus == ConfigLoadStatus::RestoredFromBackup) {
        ShowTrayBalloon(L"flex-tile 配置已恢复",
                        L"检测到 config.json 损坏，已自动从备份 config.json.bak 恢复。",
                        NIIF_WARNING);
    } else if (loadStatus == ConfigLoadStatus::RecoveredWithDefault) {
        ShowTrayBalloon(L"flex-tile 已重置默认配置",
                        L"配置文件及备份均无法解析，已生成默认配置，原文件已保留为 config.json.corrupt。",
                        NIIF_WARNING);
    }

    GraphicsContext::Instance().RegisterDeviceLostCallback([this]() {
        for (auto& tile : tiles_) {
            if (tile) {
                tile->RebuildRenderResources();
            }
        }
    });

    MonitorManager::Instance().Refresh();
    FontLoader::Instance().SetDataDir(configManager_.GetDataDir());
    IconCache::Instance().Start();
    CreateTileWindows();
    UpdateGlobalHotkey();

    if (HMODULE wts = ::LoadLibraryW(L"wtsapi32.dll")) {
        using WtsRegFn = BOOL(WINAPI*)(HWND, DWORD);
        if (auto regFn = reinterpret_cast<WtsRegFn>(::GetProcAddress(wts, "WTSRegisterSessionNotification"))) {
            regFn(msgHwnd_, NOTIFY_FOR_THIS_SESSION);
        }
    }

    winEventHook_.reset(::SetWinEventHook(
        EVENT_SYSTEM_FOREGROUND,
        EVENT_SYSTEM_FOREGROUND,
        nullptr,
        DesktopManager::WinEventProc,
        0,
        0,
        WINEVENT_OUTOFCONTEXT));

    if (!winEventHook_) {
        Logger::Warning(L"SetWinEventHook failed, err=" + std::to_wstring(::GetLastError()));
    }

    return true;
}

void DesktopManager::Shutdown() {
    winEventHook_.reset();

    if (hotkeyRegistered_ && msgHwnd_ != nullptr) {
        ::UnregisterHotKey(msgHwnd_, kHotkeyId);
        hotkeyRegistered_ = false;
    }

    configManager_.FlushPendingSave();

    if (settingsDialog_) {
        settingsDialog_->Destroy();
        settingsDialog_.reset();
    }

    tiles_.clear();
    IconCache::Instance().Shutdown();
    FontLoader::Instance().ClearCache();
    RemoveTrayIcon();

    if (msgHwnd_ != nullptr) {
        if (HMODULE wts = ::GetModuleHandleW(L"wtsapi32.dll")) {
            using WtsUnregFn = BOOL(WINAPI*)(HWND);
            if (auto unregFn = reinterpret_cast<WtsUnregFn>(::GetProcAddress(wts, "WTSUnRegisterSessionNotification"))) {
                unregFn(msgHwnd_);
            }
        }
        ::DestroyWindow(msgHwnd_);
        msgHwnd_ = nullptr;
    }
}

bool DesktopManager::CreateMessageWindow() {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = DesktopManager::MsgWndProc;
    wc.hInstance = hInstance_;
    wc.lpszClassName = kMsgWindowClass;
    if (::RegisterClassExW(&wc) == 0 && ::GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        Logger::Error(L"RegisterClassExW for message window failed");
        return false;
    }

    msgHwnd_ = ::CreateWindowExW(
        0,
        kMsgWindowClass,
        L"flex-tile Message Host",
        WS_OVERLAPPED,
        0, 0, 0, 0,
        nullptr,
        nullptr,
        hInstance_,
        this);

    if (msgHwnd_ == nullptr) {
        Logger::Error(L"CreateWindowExW for message window failed, err=" + std::to_wstring(::GetLastError()));
        return false;
    }
    return true;
}

void DesktopManager::CreateTrayIcon() {
    if (msgHwnd_ == nullptr) return;

    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = msgHwnd_;
    nid.uID = kTrayIconId;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid.uCallbackMessage = kTrayCallbackMsg;
    HICON appIcon = static_cast<HICON>(::LoadImageW(
        hInstance_, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON,
        ::GetSystemMetrics(SM_CXSMICON), ::GetSystemMetrics(SM_CYSMICON),
        LR_DEFAULTCOLOR | LR_SHARED));
    nid.hIcon = appIcon ? appIcon : ::LoadIconW(nullptr, IDI_APPLICATION);
    wcscpy_s(nid.szTip, L"flex-tile");

    if (::Shell_NotifyIconW(NIM_ADD, &nid)) {
        trayAdded_ = true;
    } else {
        Logger::Warning(L"Shell_NotifyIconW(NIM_ADD) failed, err=" + std::to_wstring(::GetLastError()));
    }
}

void DesktopManager::RemoveTrayIcon() {
    if (!trayAdded_ || msgHwnd_ == nullptr) return;
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = msgHwnd_;
    nid.uID = kTrayIconId;
    ::Shell_NotifyIconW(NIM_DELETE, &nid);
    trayAdded_ = false;
}

void DesktopManager::ShowTrayBalloon(const wchar_t* title, const wchar_t* text, DWORD infoFlags) {
    if (!trayAdded_ || msgHwnd_ == nullptr) return;

    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = msgHwnd_;
    nid.uID = kTrayIconId;
    nid.uFlags = NIF_INFO;
    nid.dwInfoFlags = infoFlags;
    wcsncpy_s(nid.szInfoTitle, title, _TRUNCATE);
    wcsncpy_s(nid.szInfo, text, _TRUNCATE);
    ::Shell_NotifyIconW(NIM_MODIFY, &nid);
}

void DesktopManager::ShowTrayContextMenu() {
    UniqueMenu menu(::CreatePopupMenu());
    if (!menu) return;

    AppConfig cfg = configManager_.GetConfigCopy();
    ::AppendMenuW(menu.get(), MF_STRING, kCmdOpenSettings, Tr("tray.open_settings").c_str());
    ::AppendMenuW(menu.get(), MF_STRING, kCmdSaveLayout, Tr("tray.save_layout").c_str());
    ::AppendMenuW(menu.get(), MF_STRING, kCmdToggleTiles,
                  tilesVisible_ ? Tr("tray.hide_tiles").c_str() : Tr("tray.show_tiles").c_str());
    ::AppendMenuW(menu.get(), MF_STRING, kCmdResetAllPositions, Tr("tray.reset_positions").c_str());
    ::AppendMenuW(menu.get(),
                  MF_STRING | (cfg.global.enableGlobalHotkey ? MF_CHECKED : MF_UNCHECKED),
                  kCmdToggleHotkey,
                  (Tr("tray.enable_hotkey") + L" (" + PathUtils::Utf8ToWide(cfg.global.hotkey) + L")").c_str());
    ::AppendMenuW(menu.get(), MF_SEPARATOR, 0, nullptr);
    ::AppendMenuW(menu.get(), MF_STRING, kCmdOpenDataDir, Tr("tray.open_data_dir").c_str());
    ::AppendMenuW(menu.get(), MF_STRING, kCmdExit, Tr("tray.exit").c_str());

    POINT pt{};
    ::GetCursorPos(&pt);
    ::SetForegroundWindow(msgHwnd_);
    ::TrackPopupMenu(menu.get(), TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, 0, msgHwnd_, nullptr);
    ::PostMessageW(msgHwnd_, WM_NULL, 0, 0);
}

void DesktopManager::UpdateGlobalHotkey() {
    if (msgHwnd_ == nullptr) return;

    if (hotkeyRegistered_) {
        ::UnregisterHotKey(msgHwnd_, kHotkeyId);
        hotkeyRegistered_ = false;
    }

    AppConfig cfg = configManager_.GetConfigCopy();
    if (!cfg.global.enableGlobalHotkey) {
        Logger::Info(L"Global hotkey disabled by configuration");
        return;
    }

    ParsedHotkey parsed = ConfigSchema::ParseHotkeyString(cfg.global.hotkey);
    if (!parsed.valid) {
        Logger::Warning(L"Invalid hotkey string in config: " + PathUtils::Utf8ToWide(cfg.global.hotkey));
        return;
    }

    if (::RegisterHotKey(msgHwnd_, kHotkeyId, parsed.modifiers | MOD_NOREPEAT, parsed.vk)) {
        hotkeyRegistered_ = true;
        Logger::Info(L"Registered global hotkey: " + PathUtils::Utf8ToWide(cfg.global.hotkey));
    } else {
        DWORD err = ::GetLastError();
        Logger::Warning(L"RegisterHotKey failed for " + PathUtils::Utf8ToWide(cfg.global.hotkey) +
                        L", err=" + std::to_wstring(err));
        ShowTrayBalloon(L"flex-tile 全局热键冲突",
                        (L"热键 " + PathUtils::Utf8ToWide(cfg.global.hotkey) + L" 已被其他程序占用。").c_str(),
                        NIIF_WARNING);
    }
}

void DesktopManager::ToggleAllTilesVisibility() {
    tilesVisible_ = !tilesVisible_;
    for (auto& tile : tiles_) {
        if (tile) {
            tile->Show(tilesVisible_);
        }
    }
}

void DesktopManager::ShowAllTiles() {
    tilesVisible_ = true;
    for (auto& tile : tiles_) {
        if (tile) {
            tile->Show(true);
        }
    }
}

std::unique_ptr<TileWindow> DesktopManager::CreateSingleTileWindow(const TileBoxConfig& box, const GlobalConfig& globalCfg) {
    TileCallbacks cbs;
    cbs.onPlacementChanged = [this](const std::string& boxId, const std::string& monId, int dpX, int dpY) {
        configManager_.UpdateBoxPlacement(boxId, monId, dpX, dpY);
    };
    cbs.onSizeChanged = [this](const std::string& boxId, int widthDp, int heightDp) {
        configManager_.UpdateBoxSize(boxId, widthDp, heightDp);
        if (settingsDialog_ && settingsDialog_->IsOpen()) {
            settingsDialog_->SelectBox(boxId);
        }
    };
    cbs.onAddItems = [this](const std::string& boxId, const std::vector<TileItemConfig>& added) {
        configManager_.AddTileItems(boxId, added);
    };
    cbs.onReorderItem = [this](const std::string& boxId, int fromIdx, int toIdx) {
        configManager_.ReorderTileItem(boxId, fromIdx, toIdx);
    };
    cbs.onRenameItem = [this](const std::string& boxId, const std::string& itemId, const std::string& newTitle) {
        configManager_.RenameTileItem(boxId, itemId, newTitle);
    };
    cbs.onRemoveItem = [this](const std::string& boxId, const std::string& itemId) {
        configManager_.RemoveTileItem(boxId, itemId);
    };
    cbs.onOpenSettings = [this](const std::string& boxId) {
        OpenSettingsDialog(boxId);
    };
    cbs.onNewBox = [this]() {
        CreateNewBoxFromMenu();
    };
    cbs.onRemoveBox = [this](const std::string& boxId) {
        RemoveBoxFromMenu(boxId);
    };
    cbs.onBoxQuickUpdate = [this](const TileBoxConfig& updatedBox) {
        configManager_.UpdateBoxConfig(updatedBox);
        if (settingsDialog_ && settingsDialog_->IsOpen()) {
            settingsDialog_->SelectBox(updatedBox.id);
        }
    };
    cbs.onSaveLayoutNow = [this]() {
        SaveCurrentLayoutNow();
    };
    cbs.getOtherTileRects = [this](const std::string& excludeBoxId) {
        std::vector<RECT> rects;
        for (const auto& t : tiles_) {
            if (t && t->IsVisible() && t->GetId() != excludeBoxId && t->GetHwnd() != nullptr) {
                RECT rc{};
                if (::GetWindowRect(t->GetHwnd(), &rc)) {
                    rects.push_back(rc);
                }
            }
        }
        return rects;
    };
    cbs.onNotifyWarning = [this](const std::wstring& title, const std::wstring& message) {
        ShowTrayBalloon(title.c_str(), message.c_str(), NIIF_WARNING);
    };

    auto tile = std::make_unique<TileWindow>(box, globalCfg, std::move(cbs));
    if (tile->Create(hInstance_)) {
        return tile;
    }
    return nullptr;
}

void DesktopManager::CreateTileWindows() {
    tiles_.clear();
    AppConfig cfg = configManager_.GetConfigCopy();
    for (const auto& box : cfg.boxes) {
        auto tile = CreateSingleTileWindow(box, cfg.global);
        if (tile) {
            tiles_.push_back(std::move(tile));
        }
    }
}

void DesktopManager::OpenSettingsDialog(const std::string& selectBoxId) {
    if (settingsDialog_ && settingsDialog_->IsOpen()) {
        if (!selectBoxId.empty()) {
            settingsDialog_->SelectBox(selectBoxId);
        }
        settingsDialog_->BringToFront();
        return;
    }

    SettingsCallbacks cbs;
    cbs.onGlobalChanged = [this](const GlobalConfig& global, bool hotkeyChanged) {
        for (auto& t : tiles_) {
            if (t) t->UpdateGlobalConfig(global);
        }
        if (hotkeyChanged) {
            UpdateGlobalHotkey();
        }
    };
    cbs.onBoxUpdated = [this](const TileBoxConfig& box) {
        for (auto& t : tiles_) {
            if (t && t->GetId() == box.id) {
                t->UpdateBoxConfig(box);
                break;
            }
        }
    };
    cbs.onBoxCreated = [this](const TileBoxConfig& newBox) {
        AppConfig cfg = configManager_.GetConfigCopy();
        auto tile = CreateSingleTileWindow(newBox, cfg.global);
        if (tile) {
            tiles_.push_back(std::move(tile));
        }
    };
    cbs.onBoxRemoved = [this](const std::string& boxId) {
        for (auto it = tiles_.begin(); it != tiles_.end(); ++it) {
            if (*it && (*it)->GetId() == boxId) {
                (*it)->Destroy();
                tiles_.erase(it);
                break;
            }
        }
    };
    cbs.onApplyStyleToAll = [this](const TileBoxConfig& /*styleSource*/) {
        AppConfig cfg = configManager_.GetConfigCopy();
        for (const auto& box : cfg.boxes) {
            for (auto& t : tiles_) {
                if (t && t->GetId() == box.id) {
                    t->UpdateBoxConfig(box);
                    break;
                }
            }
        }
    };
    cbs.onBeforeExport = [this]() {
        SyncLiveTileStatesToConfig(false);
    };
    cbs.onSaveLayoutNow = [this]() {
        SaveCurrentLayoutNow();
    };
    cbs.onConfigReloaded = [this]() {
        CreateTileWindows();
        tilesVisible_ = true;
        UpdateGlobalHotkey();
        Logger::Info(L"Reloaded all tile windows from imported/restored config");
    };
    cbs.onClosed = [this]() {
        // Postpone reset safely; window is already destroyed in WM_DESTROY
        Logger::Info(L"SettingsDialog closed callback invoked");
    };

    settingsDialog_ = std::make_unique<SettingsDialog>(configManager_, std::move(cbs));
    settingsDialog_->Create(hInstance_, selectBoxId);
}

void DesktopManager::SyncLiveTileStatesToConfig(bool saveAndSnapshot) {
    std::vector<TileBoxConfig> liveBoxes;
    liveBoxes.reserve(tiles_.size());
    for (const auto& t : tiles_) {
        if (t) {
            TileBoxConfig live;
            t->CaptureLiveState(live);
            liveBoxes.push_back(std::move(live));
        }
    }
    if (!liveBoxes.empty()) {
        configManager_.SyncLiveBoxesAndSave(liveBoxes, saveAndSnapshot);
    } else if (saveAndSnapshot) {
        configManager_.SaveNow();
    }
}

void DesktopManager::SaveCurrentLayoutNow() {
    SyncLiveTileStatesToConfig(true);
    Logger::Info(L"Saved current layout and positions manually");
    ShowTrayBalloon(L"flex-tile", L"当前布局与位置已保存", NIIF_INFO);
}

void DesktopManager::CreateNewBoxFromMenu() {
    AppConfig cfg = configManager_.GetConfigCopy();
    TileBoxConfig nb;
    nb.id = "box_" + std::to_string(::GetTickCount64());
    nb.name = "新磁贴盒子";
    nb.x = 140;
    nb.y = 140;
    configManager_.AddBox(nb);
    auto tile = CreateSingleTileWindow(nb, cfg.global);
    if (tile) {
        tiles_.push_back(std::move(tile));
    }
    if (settingsDialog_ && settingsDialog_->IsOpen()) {
        settingsDialog_->SelectBox(nb.id);
    }
}

void DesktopManager::RemoveBoxFromMenu(const std::string& boxId) {
    AppConfig cfg = configManager_.GetConfigCopy();
    if (cfg.boxes.size() <= 1) {
        ShowTrayBalloon(L"flex-tile 提示", L"至少需要保留一个磁贴盒子。", NIIF_INFO);
        return;
    }
    configManager_.RemoveBox(boxId);
    for (auto it = tiles_.begin(); it != tiles_.end(); ++it) {
        if (*it && (*it)->GetId() == boxId) {
            (*it)->Destroy();
            tiles_.erase(it);
            break;
        }
    }
    if (settingsDialog_ && settingsDialog_->IsOpen()) {
        settingsDialog_->SelectBox("");
    }
}

void CALLBACK DesktopManager::WinEventProc(HWINEVENTHOOK /*hook*/, DWORD event, HWND hwnd,
                                           LONG /*idObject*/, LONG /*idChild*/,
                                           DWORD /*eventThread*/, DWORD /*eventTime*/) {
    if (s_instance_ == nullptr || event != EVENT_SYSTEM_FOREGROUND || hwnd == nullptr) {
        return;
    }

    wchar_t cls[64]{};
    if (::GetClassNameW(hwnd, cls, ARRAYSIZE(cls)) > 0) {
        if (wcscmp(cls, L"Progman") == 0 || wcscmp(cls, L"WorkerW") == 0) {
            // Desktop became foreground (e.g. click on desktop or Win+D); gently ensure bottom Z-order
            for (auto& tile : s_instance_->tiles_) {
                if (tile && tile->IsVisible()) {
                    tile->SendToDesktopBottom();
                }
            }
        }
    }
}

LRESULT CALLBACK DesktopManager::MsgWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    DesktopManager* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<DesktopManager*>(cs->lpCreateParams);
        ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->msgHwnd_ = hwnd;
    } else {
        self = reinterpret_cast<DesktopManager*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }

    if (self != nullptr) {
        return self->HandleMessage(msg, wParam, lParam);
    }
    return ::DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT DesktopManager::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == activateInstanceMsg_ && activateInstanceMsg_ != 0) {
        Logger::Info(L"Received single-instance activation message; showing all tiles");
        ShowAllTiles();
        if (settingsDialog_ && settingsDialog_->IsOpen()) {
            settingsDialog_->BringToFront();
        }
        return 0;
    }

    if (msg == taskbarCreatedMsg_ && taskbarCreatedMsg_ != 0) {
        Logger::Info(L"TaskbarCreated received; rebuilding tray icon and tile Z-order");
        trayAdded_ = false;
        CreateTrayIcon();
        for (auto& tile : tiles_) {
            if (tile && tile->IsVisible()) {
                tile->SendToDesktopBottom();
            }
        }
        return 0;
    }

    switch (msg) {
        case WM_TIMER:
            if (wParam == kDebounceSaveTimerId) {
                configManager_.OnDebounceTimer();
                return 0;
            }
            break;

        case WM_HOTKEY:
            if (static_cast<int>(wParam) == kHotkeyId) {
                ToggleAllTilesVisibility();
                return 0;
            }
            break;

        case kTrayCallbackMsg:
            if (lParam == WM_RBUTTONUP || lParam == WM_CONTEXTMENU) {
                ShowTrayContextMenu();
                return 0;
            }
            if (lParam == WM_LBUTTONDBLCLK) {
                ToggleAllTilesVisibility();
                return 0;
            }
            break;

        case WM_COMMAND:
            switch (LOWORD(wParam)) {
                case kCmdOpenSettings:
                    OpenSettingsDialog();
                    return 0;

                case kCmdSaveLayout:
                    SaveCurrentLayoutNow();
                    return 0;

                case kCmdToggleTiles:
                    ToggleAllTilesVisibility();
                    return 0;

                case kCmdResetAllPositions: {
                    const MonitorInfo* mon = MonitorManager::Instance().GetPrimaryMonitor();
                    if (mon) {
                        const RECT& work = mon->workRectPx;
                        int workW_dp = ::MulDiv(work.right - work.left, 96, static_cast<int>(mon->dpi));
                        int workH_dp = ::MulDiv(work.bottom - work.top, 96, static_cast<int>(mon->dpi));
                        AppConfig cfg = configManager_.GetConfigCopy();
                        constexpr int kGapDp = 12;
                        int totalH = 0;
                        for (size_t i = 0; i < cfg.boxes.size(); ++i) {
                            totalH += std::clamp(cfg.boxes[i].height, 32, 450);
                            if (i + 1 < cfg.boxes.size()) totalH += kGapDp;
                        }
                        int curY = std::max(12, (workH_dp - totalH) / 2);
                        for (auto& box : cfg.boxes) {
                            int bw = std::clamp(box.width, 60, 600);
                            int bh = std::clamp(box.height, 32, 450);
                            int bx = std::max(12, (workW_dp - bw) / 2);
                            box.monitorId = mon->monitorDeviceId;
                            box.x = bx;
                            box.y = curY;
                            curY += bh + kGapDp;
                            configManager_.UpdateBoxPlacement(box.id, box.monitorId, box.x, box.y);
                            for (auto& tile : tiles_) {
                                if (tile && tile->GetId() == box.id) {
                                    tile->UpdateBoxConfig(box);
                                    tile->Show(true);
                                    break;
                                }
                            }
                        }
                        tilesVisible_ = true;
                        if (settingsDialog_ && settingsDialog_->IsOpen() && !cfg.boxes.empty()) {
                            settingsDialog_->SelectBox(cfg.boxes.front().id);
                        }
                        Logger::Info(L"Reset all tile boxes to primary monitor center");
                    }
                    return 0;
                }

                case kCmdToggleHotkey: {
                    AppConfig cfg = configManager_.GetConfigCopy();
                    configManager_.SetEnableGlobalHotkey(!cfg.global.enableGlobalHotkey);
                    UpdateGlobalHotkey();
                    return 0;
                }

                case kCmdOpenDataDir:
                    ::ShellExecuteW(nullptr, L"open", configManager_.GetDataDir().c_str(),
                                    nullptr, nullptr, SW_SHOWNORMAL);
                    return 0;

                case kCmdExit:
                    ::PostQuitMessage(0);
                    return 0;
            }
            break;

        case WM_DISPLAYCHANGE:
            Logger::Info(L"WM_DISPLAYCHANGE received; refreshing monitors and relocating out-of-bounds tiles");
            MonitorManager::Instance().Refresh();
            for (auto& tile : tiles_) {
                if (tile) {
                    tile->RelocateToValidMonitor();
                }
            }
            return 0;

        case WM_POWERBROADCAST:
            if (wParam == PBT_APMRESUMEAUTOMATIC || wParam == PBT_APMRESUMESUSPEND) {
                Logger::Info(L"WM_POWERBROADCAST resume received; refreshing monitors and tile Z-order");
                MonitorManager::Instance().Refresh();
                for (auto& tile : tiles_) {
                    if (tile && tile->IsVisible()) {
                        tile->RelocateToValidMonitor();
                        tile->SendToDesktopBottom();
                        ::InvalidateRect(tile->GetHwnd(), nullptr, FALSE);
                    }
                }
            }
            return TRUE;

        case WM_WTSSESSION_CHANGE:
            if (wParam == WTS_SESSION_UNLOCK || wParam == WTS_REMOTE_CONNECT || wParam == WTS_CONSOLE_CONNECT) {
                Logger::Info(L"WM_WTSSESSION_CHANGE unlock/connect received; restoring tile Z-order and repainting");
                MonitorManager::Instance().Refresh();
                for (auto& tile : tiles_) {
                    if (tile && tile->IsVisible()) {
                        tile->SendToDesktopBottom();
                        ::InvalidateRect(tile->GetHwnd(), nullptr, FALSE);
                    }
                }
            }
            return 0;

        case WM_QUERYENDSESSION:
            configManager_.FlushPendingSave();
            return TRUE;

        case WM_ENDSESSION:
            if (wParam) {
                configManager_.FlushPendingSave();
            }
            return 0;

        default:
            break;
    }

    return ::DefWindowProcW(msgHwnd_, msg, wParam, lParam);
}

} // namespace flextile
