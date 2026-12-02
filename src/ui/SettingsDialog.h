#pragma once

#include "core/ConfigManager.h"
#include "core/ConfigSchema.h"
#include "utils/RaiiWrappers.h"

#include <d2d1_1.h>
#include <dwrite_3.h>
#include <windows.h>

#include <functional>
#include <string>
#include <vector>

namespace flextile {

struct SettingsCallbacks {
    std::function<void(const GlobalConfig& global, bool hotkeyChanged)> onGlobalChanged;
    std::function<void(const TileBoxConfig& box)> onBoxUpdated;
    std::function<void(const TileBoxConfig& newBox)> onBoxCreated;
    std::function<void(const std::string& boxId)> onBoxRemoved;
    std::function<void(const TileBoxConfig& styleSource)> onApplyStyleToAll;
    std::function<void()> onBeforeExport;
    std::function<void()> onSaveLayoutNow;
    std::function<void()> onConfigReloaded;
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
    enum class WidgetKind {
        None,
        Button,
        PrimaryButton,
        DangerButton,
        SegButton,
        Toggle,
        BoxChip,
        Slider,
        FontDropdown,
        ColorSwatch
    };

    enum WidgetId : int {
        kW_None = 0,
        kW_ToggleHotkey = 10,
        kW_ApplyHotkey = 11,
        kW_TrigClick = 12,
        kW_TrigHover = 13,
        kW_EaseOut = 14,
        kW_EaseSpring = 15,
        kW_EaseLinear = 16,
        kW_SldAnimDur = 17,
        kW_SldHoverDelay = 18,
        kW_ToggleLockPos = 19,
        kW_ToggleAutoStart = 20,

        kW_ApplyAll = 30,
        kW_NewBox = 31,
        kW_RenameBox = 32,
        kW_DeleteBox = 33,
        kW_ShapeLine = 34,
        kW_Shape1x1 = 35,
        kW_Shape2x1 = 36,
        kW_Shape2x2 = 37,
        kW_MatGlass = 38,
        kW_MatGhost = 39,
        kW_MatSolid = 40,
        kW_ExpGrid = 41,
        kW_ExpHoriz = 42,
        kW_ExpVert = 43,
        kW_ExpRadial = 44,
        kW_ExportConfig = 45,
        kW_ImportConfig = 46,
        kW_RestoreHistory = 47,
        kW_DirAuto = 48,
        kW_DirLeft = 49,
        kW_DirRight = 148,
        kW_DirUp = 149,
        kW_DirDown = 150,
        kW_AlignStart = 151,
        kW_AlignEnd = 152,
        kW_AlignAuto = 153,
        kW_ExpHoneycomb = 154,
        kW_CenterBox = 155,
        kW_SaveLayout = 156,
        kW_SaveLayoutBackup = 157,
        kW_ModeSimple = 158,
        kW_ModeAdvanced = 159,

        kW_SldPadTop = 160,
        kW_SldPadBottom = 161,
        kW_SldPadLeft = 162,
        kW_SldPadRight = 163,
        kW_SldHeaderGap = 164,
        kW_SldHeaderOffsetX = 165,
        kW_SldItemGap = 166,
        kW_EaseInOut = 167,
        kW_EaseNone = 168,
        kW_DurFast = 169,
        kW_DurStd = 170,
        kW_DurSmooth = 171,
        kW_LangZh = 172,
        kW_LangEn = 173,
        kW_LangEs = 174,

        kW_ImportFont = 50,
        kW_FontDropdown = 51,
        kW_SldFontSize = 52,
        kW_Weight400 = 53,
        kW_Weight700 = 54,
        kW_FontTargetBox = 55,
        kW_FontTargetItem = 56,

        kW_ColorTargetBg = 60,
        kW_ColorTargetText = 61,
        kW_ColorTargetAcc = 62,
        kW_ColorTargetBorder = 63,
        kW_ChooseColor = 64,
        kW_SldR = 65,
        kW_SldG = 66,
        kW_SldB = 67,
        kW_SldBgAlpha = 68,

        kW_SldBorderWidth = 70,
        kW_SldGridAlpha = 71,
        kW_SldBorderRadius = 72,
        kW_SldDotSize = 73,
        kW_SldIconRadius = 74,
        kW_SldBoxWidth = 75,
        kW_SldBoxHeight = 76,

        kW_BoxChipBase = 1000
    };

    struct Widget {
        int id = 0;
        WidgetKind kind = WidgetKind::None;
        D2D1_RECT_F rect{};
        std::wstring label;
        bool active = false;
        bool checked = false;
        bool dimmed = false;
        int minVal = 0;
        int maxVal = 100;
        int curVal = 0;
        D2D1_COLOR_F dotColor{};
        std::string extraId;
    };

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    void InitD2D();
    void ReleaseD2D();
    void CreateEditControls();
    void RecalculateLayout(float clientW, float clientH);
    void LayoutEditControls();
    void RebuildWidgets();
    void Render();

    void SyncEditsFromConfig();
    void UpdateSliderValue(int widgetId, int newVal);
    void OnWidgetClicked(const Widget& w);
    void ShowFontMenu(const D2D1_RECT_F& anchorDp);
    void ShowHistoryMenu(const D2D1_RECT_F& anchorDp);

    int HitTestWidget(float dpX, float dpY) const;
    int HitTestPanelHeader(float dpX, float dpY) const;
    bool IsPanelCollapsed(int panelId) const;
    float GetPanelExpandedHeightDp(int panelId, const AppConfig& cfg, float colW) const;
    void UpdateDragTarget(float dpX, float dpY);
    void CommitPanelDrag(int panelId, int targetCol, int targetIndex);
    void TogglePanelCollapse(int panelId);
    float PxToDp(int px) const;
    int DpToPx(float dp) const;

    TileBoxConfig* GetSelectedBox(AppConfig& cfg);
    std::string& GetActiveColorField(TileBoxConfig& box);
    void ApplyColorChange(const std::string& newHex);

    static bool ParseHexRgb(const std::string& hex, int& r, int& g, int& b);
    static std::string FormatHexRgb(int r, int g, int b);
    static D2D1_COLOR_F HexToD2D(const std::string& hex, float alpha = 1.0f);
    static bool PromptBoxName(HWND owner, const std::wstring& title, const std::wstring& initial, std::wstring& outName);

    ConfigManager& configManager_;
    SettingsCallbacks callbacks_;
    HINSTANCE hInstance_ = nullptr;
    HWND hwnd_ = nullptr;
    UINT dpi_ = 96;

    ComPtr<ID2D1HwndRenderTarget> renderTarget_;
    HFONT editFont_ = nullptr;
    HBRUSH editBgBrush_ = nullptr;

    HWND edtHotkey_ = nullptr;
    HWND edtHex_ = nullptr;
    HWND edtR_ = nullptr;
    HWND edtG_ = nullptr;
    HWND edtB_ = nullptr;

    bool updatingControls_ = false;
    std::string selectedBoxId_;
    int colorTargetIndex_ = 0; // 0: bgColor, 1: textColor, 2: accentColor, 3: borderColor
    int fontTargetIndex_ = 0;  // 0: box title font, 1: item app font

    int hoveredWidgetId_ = kW_None;
    int draggingSliderId_ = kW_None;
    int pendingPanelId_ = 0;
    bool draggingPanel_ = false;
    float panelDragStartX_ = 0.0f;
    float panelDragStartY_ = 0.0f;
    float dragCurX_ = 0.0f;
    float dragCurY_ = 0.0f;
    int dragTargetCol_ = 0;
    int dragTargetIndex_ = 0;
    float scrollY_dp_ = 0.0f;
    float maxScrollY_dp_ = 0.0f;
    float clientW_dp_ = 960.0f;
    float clientH_dp_ = 760.0f;
    D2D1_RECT_F card1_{};
    D2D1_RECT_F card2_{};
    D2D1_RECT_F card3_{};
    D2D1_RECT_F card4_{};
    D2D1_RECT_F card5_{};
    D2D1_RECT_F card6_{};
    float chipsBottomY_ = 436.0f;
    std::vector<Widget> widgets_;
};

} // namespace flextile
