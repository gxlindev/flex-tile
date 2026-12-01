#pragma once

#include "core/ConfigManager.h"
#include "core/ConfigSchema.h"

#include <windows.h>

#include <functional>
#include <string>

namespace flextile {

struct SettingsCallbacks {
    std::function<void(const GlobalConfig& global, bool hotkeyChanged)> onGlobalChanged;
    std::function<void(const TileBoxConfig& box)> onBoxUpdated;
    std::function<void(const TileBoxConfig& newBox)> onBoxCreated;
    std::function<void(const std::string& boxId)> onBoxRemoved;
    std::function<void(const TileBoxConfig& styleSource)> onApplyStyleToAll;
    std::function<void()> onClosed;
};

class SettingsDialog {
public:
    SettingsDialog(ConfigManager& configManager, SettingsCallbacks callbacks);
    ~SettingsDialog();

    SettingsDialog(const SettingsDialog&) = delete;
    SettingsDialog& operator=(const SettingsDialog&) = delete;

    bool Create(HINSTANCE hInstance, const std::string& initialBoxId = "");
    void Destroy();
    bool IsOpen() const;
    void BringToFront();
    void SelectBox(const std::string& boxId);

    static bool IsAutoStartEnabled();
    static bool SetAutoStartEnabled(bool enable);
    static bool RegisterWindowClass(HINSTANCE hInstance);

private:
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    void CreateControls();
    void PopulateFromConfig(const std::string& selectBoxId);
    void PopulateBoxControls();
    void PopulateColorControls();
    void UpdateValueLabels();

    TileBoxConfig* GetSelectedBox(AppConfig& cfg);
    std::string& GetActiveColorField(TileBoxConfig& box);
    void ApplyColorChange(const std::string& newHex);

    static bool ParseHexRgb(const std::string& hex, int& r, int& g, int& b);
    static std::string FormatHexRgb(int r, int g, int b);
    static bool PromptBoxName(HWND owner, const std::wstring& title, const std::wstring& initial, std::wstring& outName);

    ConfigManager& configManager_;
    SettingsCallbacks callbacks_;
    HINSTANCE hInstance_ = nullptr;
    HWND hwnd_ = nullptr;
    HFONT uiFont_ = nullptr;
    HBRUSH swatchBrush_ = nullptr;
    COLORREF swatchColor_ = RGB(28, 32, 40);

    bool updatingControls_ = false;
    std::string selectedBoxId_;
    int colorTargetIndex_ = 0; // 0: bgColor, 1: textColor, 2: accentColor, 3: borderColor

    // Control handles
    HWND chkEnableHotkey_ = nullptr;
    HWND edtHotkey_ = nullptr;
    HWND btnApplyHotkey_ = nullptr;
    HWND cmbTriggerMode_ = nullptr;
    HWND sldHoverDelay_ = nullptr;
    HWND lblHoverDelay_ = nullptr;
    HWND sldAnimDur_ = nullptr;
    HWND lblAnimDur_ = nullptr;
    HWND cmbEasing_ = nullptr;
    HWND chkLockPos_ = nullptr;
    HWND chkAutoStart_ = nullptr;

    HWND cmbBoxSelect_ = nullptr;
    HWND btnNewBox_ = nullptr;
    HWND btnRenameBox_ = nullptr;
    HWND btnDeleteBox_ = nullptr;
    HWND cmbShape_ = nullptr;
    HWND cmbMaterial_ = nullptr;
    HWND btnApplyAll_ = nullptr;

    HWND cmbFontFamily_ = nullptr;
    HWND btnImportFont_ = nullptr;
    HWND lblCustomFont_ = nullptr;
    HWND sldFontSize_ = nullptr;
    HWND lblFontSize_ = nullptr;
    HWND cmbFontWeight_ = nullptr;

    HWND cmbColorTarget_ = nullptr;
    HWND edtHex_ = nullptr;
    HWND btnChooseColor_ = nullptr;
    HWND stcColorSwatch_ = nullptr;
    HWND sldR_ = nullptr, edtR_ = nullptr;
    HWND sldG_ = nullptr, edtG_ = nullptr;
    HWND sldB_ = nullptr, edtB_ = nullptr;

    HWND sldBgAlpha_ = nullptr, lblBgAlpha_ = nullptr;
    HWND sldBorderWidth_ = nullptr, lblBorderWidth_ = nullptr;
    HWND sldGridAlpha_ = nullptr, lblGridAlpha_ = nullptr;
    HWND sldBorderRadius_ = nullptr, lblBorderRadius_ = nullptr;
    HWND sldDotSize_ = nullptr, lblDotSize_ = nullptr;
    HWND sldIconRadius_ = nullptr, lblIconRadius_ = nullptr;
};

} // namespace flextile
