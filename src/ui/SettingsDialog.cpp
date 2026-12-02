#include "ui/SettingsDialog.h"
#include "graphics/GraphicsContext.h"
#include "resource.h"
#include "ui/FontLoader.h"
#include "utils/Logger.h"
#include "utils/PathUtils.h"

#include <commdlg.h>
#include <dwmapi.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace flextile {

namespace {

constexpr wchar_t kSettingsWindowClass[] = L"flextile_SettingsWindow";
constexpr wchar_t kRunRegPath[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kRunValueName[] = L"FlexTile";

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif

constexpr float kWinWidthDp = 960.0f;
constexpr float kWinHeightDp = 760.0f;

enum EditCtrlId : int {
    kIdEdtHotkey = 9001,
    kIdEdtHex = 9002,
    kIdEdtR = 9003,
    kIdEdtG = 9004,
    kIdEdtB = 9005
};

struct NamePromptState {
    std::wstring initial;
    std::wstring result;
    bool ok = false;
};

INT_PTR CALLBACK NamePromptProc(HWND hDlg, UINT msg, WPARAM wParam, LPARAM lParam) {
    constexpr int kEditId = 101;
    switch (msg) {
        case WM_INITDIALOG: {
            auto* st = reinterpret_cast<NamePromptState*>(lParam);
            ::SetWindowLongPtrW(hDlg, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
            ::SetDlgItemTextW(hDlg, kEditId, st->initial.c_str());
            HWND hEdit = ::GetDlgItem(hDlg, kEditId);
            if (hEdit) {
                ::SendMessageW(hEdit, EM_SETSEL, 0, -1);
                ::SetFocus(hEdit);
            }
            return FALSE;
        }
        case WM_COMMAND:
            if (LOWORD(wParam) == IDOK) {
                auto* st = reinterpret_cast<NamePromptState*>(::GetWindowLongPtrW(hDlg, GWLP_USERDATA));
                wchar_t buf[256]{};
                ::GetDlgItemTextW(hDlg, kEditId, buf, ARRAYSIZE(buf));
                if (st) {
                    st->result = buf;
                    st->ok = !st->result.empty();
                }
                ::EndDialog(hDlg, IDOK);
                return TRUE;
            }
            if (LOWORD(wParam) == IDCANCEL) {
                ::EndDialog(hDlg, IDCANCEL);
                return TRUE;
            }
            break;
        default:
            break;
    }
    return FALSE;
}

} // namespace

bool SettingsDialog::RegisterWindowClass(HINSTANCE hInstance) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = SettingsDialog::WndProc;
    wc.hInstance = hInstance;
    wc.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kSettingsWindowClass;
    return ::RegisterClassExW(&wc) != 0 || ::GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
}

SettingsDialog::SettingsDialog(ConfigManager& configManager, SettingsCallbacks callbacks)
    : configManager_(configManager), callbacks_(std::move(callbacks)) {}

SettingsDialog::~SettingsDialog() {
    Destroy();
}

bool SettingsDialog::IsOpen() const {
    return hwnd_ != nullptr && ::IsWindow(hwnd_);
}

void SettingsDialog::BringToFront() {
    if (IsOpen()) {
        ::ShowWindow(hwnd_, SW_RESTORE);
        ::SetForegroundWindow(hwnd_);
    }
}

void SettingsDialog::SelectBox(const std::string& boxId) {
    if (!IsOpen()) return;
    if (!boxId.empty()) {
        selectedBoxId_ = boxId;
    }
    SyncEditsFromConfig();
    RebuildWidgets();
    Render();
}

bool SettingsDialog::IsAutoStartEnabled() {
    HKEY hKey = nullptr;
    if (::RegOpenKeyExW(HKEY_CURRENT_USER, kRunRegPath, 0, KEY_READ, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    DWORD type = 0;
    DWORD size = 0;
    LONG res = ::RegQueryValueExW(hKey, kRunValueName, nullptr, &type, nullptr, &size);
    ::RegCloseKey(hKey);
    return res == ERROR_SUCCESS && (type == REG_SZ || type == REG_EXPAND_SZ) && size > 0;
}

bool SettingsDialog::SetAutoStartEnabled(bool enable) {
    HKEY hKey = nullptr;
    LONG res = ::RegOpenKeyExW(HKEY_CURRENT_USER, kRunRegPath, 0, KEY_SET_VALUE, &hKey);
    if (res != ERROR_SUCCESS) {
        Logger::Error(L"Failed to open HKCU Run key, err=" + std::to_wstring(res));
        return false;
    }

    if (enable) {
        std::vector<wchar_t> exePath(MAX_PATH, L'\0');
        DWORD len = ::GetModuleFileNameW(nullptr, exePath.data(), static_cast<DWORD>(exePath.size()));
        std::wstring quoted = L"\"" + std::wstring(exePath.data(), len) + L"\"";
        res = ::RegSetValueExW(
            hKey, kRunValueName, 0, REG_SZ,
            reinterpret_cast<const BYTE*>(quoted.c_str()),
            static_cast<DWORD>((quoted.size() + 1) * sizeof(wchar_t)));
    } else {
        res = ::RegDeleteValueW(hKey, kRunValueName);
        if (res == ERROR_FILE_NOT_FOUND) res = ERROR_SUCCESS;
    }
    ::RegCloseKey(hKey);
    return res == ERROR_SUCCESS;
}

float SettingsDialog::PxToDp(int px) const {
    return static_cast<float>(px) * 96.0f / static_cast<float>(dpi_);
}

int SettingsDialog::DpToPx(float dp) const {
    return ::MulDiv(static_cast<int>(std::round(dp)), static_cast<int>(dpi_), 96);
}

bool SettingsDialog::Create(HINSTANCE hInstance, const std::string& initialBoxId) {
    if (IsOpen()) {
        SelectBox(initialBoxId);
        BringToFront();
        return true;
    }

    hInstance_ = hInstance;
    RegisterWindowClass(hInstance_);
    selectedBoxId_ = initialBoxId;

    constexpr DWORD kDlgStyle = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
    hwnd_ = ::CreateWindowExW(
        WS_EX_APPWINDOW,
        kSettingsWindowClass,
        L"flex-tile 外观与全局设置",
        kDlgStyle,
        CW_USEDEFAULT, CW_USEDEFAULT,
        static_cast<int>(kWinWidthDp), static_cast<int>(kWinHeightDp),
        nullptr,
        nullptr,
        hInstance_,
        this);

    if (hwnd_ == nullptr) {
        Logger::Error(L"SettingsDialog CreateWindowExW failed, err=" + std::to_wstring(::GetLastError()));
        return false;
    }

    dpi_ = ::GetDpiForWindow(hwnd_);
    if (dpi_ == 0) dpi_ = 96;

    BOOL darkMode = TRUE;
    ::DwmSetWindowAttribute(hwnd_, DWMWA_USE_IMMERSIVE_DARK_MODE, &darkMode, sizeof(darkMode));

    HICON bigIcon = static_cast<HICON>(::LoadImageW(
        hInstance_, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON,
        ::GetSystemMetrics(SM_CXICON), ::GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR | LR_SHARED));
    HICON smallIcon = static_cast<HICON>(::LoadImageW(
        hInstance_, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON,
        ::GetSystemMetrics(SM_CXSMICON), ::GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR | LR_SHARED));
    if (bigIcon) ::SendMessageW(hwnd_, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(bigIcon));
    if (smallIcon) ::SendMessageW(hwnd_, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(smallIcon));

    RECT adj{0, 0, DpToPx(kWinWidthDp), DpToPx(kWinHeightDp)};
    ::AdjustWindowRectExForDpi(&adj, kDlgStyle, FALSE, WS_EX_APPWINDOW, dpi_);
    ::SetWindowPos(hwnd_, nullptr, 0, 0, adj.right - adj.left, adj.bottom - adj.top,
                   SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);

    LayoutEditControls();
    InitD2D();
    SyncEditsFromConfig();
    RebuildWidgets();

    ::ShowWindow(hwnd_, SW_SHOWNORMAL);
    ::UpdateWindow(hwnd_);
    Logger::Info(L"Polished Direct2D SettingsDialog created on demand");
    return true;
}

void SettingsDialog::Destroy() {
    ReleaseD2D();
    if (hwnd_ != nullptr && ::IsWindow(hwnd_)) {
        ::DestroyWindow(hwnd_);
    }
    hwnd_ = nullptr;
    if (editFont_ != nullptr) {
        ::DeleteObject(editFont_);
        editFont_ = nullptr;
    }
    if (editBgBrush_ != nullptr) {
        ::DeleteObject(editBgBrush_);
        editBgBrush_ = nullptr;
    }
}

void SettingsDialog::InitD2D() {
    if (hwnd_ == nullptr || renderTarget_) return;
    auto factory = GraphicsContext::Instance().GetD2DFactory();
    if (!factory) return;

    RECT rc{};
    ::GetClientRect(hwnd_, &rc);
    D2D1_SIZE_U size = D2D1::SizeU(
        static_cast<UINT32>(std::max<LONG>(1, rc.right - rc.left)),
        static_cast<UINT32>(std::max<LONG>(1, rc.bottom - rc.top)));

    D2D1_RENDER_TARGET_PROPERTIES rtProps = D2D1::RenderTargetProperties();
    rtProps.dpiX = static_cast<float>(dpi_);
    rtProps.dpiY = static_cast<float>(dpi_);

    factory->CreateHwndRenderTarget(
        rtProps,
        D2D1::HwndRenderTargetProperties(hwnd_, size),
        &renderTarget_);
}

void SettingsDialog::ReleaseD2D() {
    renderTarget_.Reset();
}

void SettingsDialog::CreateEditControls() {
    editBgBrush_ = ::CreateSolidBrush(RGB(11, 15, 22));
    editFont_ = ::CreateFontW(
        -DpToPx(14.0f), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");

    auto makeEdit = [&](int id, DWORD extraStyle) -> HWND {
        HWND h = ::CreateWindowExW(
            0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | extraStyle,
            0, 0, 60, 20, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), hInstance_, nullptr);
        if (h && editFont_) {
            ::SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(editFont_), TRUE);
        }
        return h;
    };

    edtHotkey_ = makeEdit(kIdEdtHotkey, ES_AUTOHSCROLL);
    edtHex_ = makeEdit(kIdEdtHex, ES_AUTOHSCROLL | ES_UPPERCASE);
    edtR_ = makeEdit(kIdEdtR, ES_NUMBER | ES_CENTER);
    edtG_ = makeEdit(kIdEdtG, ES_NUMBER | ES_CENTER);
    edtB_ = makeEdit(kIdEdtB, ES_NUMBER | ES_CENTER);
}

void SettingsDialog::LayoutEditControls() {
    // Center 20dp-high single-line EDIT inside 28dp / 26dp D2D rounded frames
    if (edtHotkey_) {
        ::MoveWindow(edtHotkey_, DpToPx(124), DpToPx(98), DpToPx(180), DpToPx(20), TRUE);
    }
    if (edtHex_) {
        ::MoveWindow(edtHex_, DpToPx(584), DpToPx(300), DpToPx(90), DpToPx(20), TRUE);
    }
    if (edtR_) {
        ::MoveWindow(edtR_, DpToPx(874), DpToPx(339), DpToPx(48), DpToPx(20), TRUE);
    }
    if (edtG_) {
        ::MoveWindow(edtG_, DpToPx(874), DpToPx(371), DpToPx(48), DpToPx(20), TRUE);
    }
    if (edtB_) {
        ::MoveWindow(edtB_, DpToPx(874), DpToPx(403), DpToPx(48), DpToPx(20), TRUE);
    }
}

TileBoxConfig* SettingsDialog::GetSelectedBox(AppConfig& cfg) {
    for (auto& b : cfg.boxes) {
        if (b.id == selectedBoxId_) return &b;
    }
    return cfg.boxes.empty() ? nullptr : &cfg.boxes.front();
}

std::string& SettingsDialog::GetActiveColorField(TileBoxConfig& box) {
    switch (colorTargetIndex_) {
        case 1: return box.textColor;
        case 2: return box.accentColor;
        case 3: return box.borderColor;
        default: return box.bgColor;
    }
}

void SettingsDialog::SyncEditsFromConfig() {
    updatingControls_ = true;
    AppConfig cfg = configManager_.GetConfigCopy();
    ::SetWindowTextW(edtHotkey_, PathUtils::Utf8ToWide(cfg.global.hotkey).c_str());

    TileBoxConfig* box = GetSelectedBox(cfg);
    if (box != nullptr) {
        if (selectedBoxId_.empty()) {
            selectedBoxId_ = box->id;
        }
        std::string hex = GetActiveColorField(*box);
        int r = 28, g = 32, b = 40;
        ParseHexRgb(hex, r, g, b);
        ::SetWindowTextW(edtHex_, PathUtils::Utf8ToWide(hex).c_str());
        ::SetWindowTextW(edtR_, std::to_wstring(r).c_str());
        ::SetWindowTextW(edtG_, std::to_wstring(g).c_str());
        ::SetWindowTextW(edtB_, std::to_wstring(b).c_str());
    }
    updatingControls_ = false;
}

void SettingsDialog::RebuildWidgets() {
    widgets_.clear();
    AppConfig cfg = configManager_.GetConfigCopy();
    TileBoxConfig* box = GetSelectedBox(cfg);

    auto add = [&](int id, WidgetKind kind, float x, float y, float w, float h,
                   const std::wstring& label, bool active = false, bool checked = false, bool dimmed = false) {
        Widget wg;
        wg.id = id;
        wg.kind = kind;
        wg.rect = D2D1::RectF(x, y, x + w, y + h);
        wg.label = label;
        wg.active = active;
        wg.checked = checked;
        wg.dimmed = dimmed;
        widgets_.push_back(std::move(wg));
    };

    auto addSlider = [&](int id, float x, float y, float w, int minV, int maxV, int curV, bool dimmed = false) {
        Widget wg;
        wg.id = id;
        wg.kind = WidgetKind::Slider;
        wg.rect = D2D1::RectF(x, y, x + w, y + 20.0f);
        wg.minVal = minV;
        wg.maxVal = maxV;
        wg.curVal = std::clamp(curV, minV, maxV);
        wg.dimmed = dimmed;
        widgets_.push_back(std::move(wg));
    };

    // ==================== Left Column (x = 18..466, w = 448) ====================
    // Card 1: 交互、快捷键与动画 (y=16, h=330)
    add(kW_ToggleHotkey, WidgetKind::Toggle, 34, 62, 240, 24, L"启用全局显示/隐藏快捷键", false, cfg.global.enableGlobalHotkey);
    add(kW_ApplyHotkey, WidgetKind::PrimaryButton, 316, 94, 72, 28, L"应用");

    add(kW_TrigClick, WidgetKind::SegButton, 200, 134, 120, 28, L"点击展开", cfg.global.triggerMode != "hover");
    add(kW_TrigHover, WidgetKind::SegButton, 324, 134, 120, 28, L"悬停展开", cfg.global.triggerMode == "hover");

    add(kW_EaseOut, WidgetKind::SegButton, 168, 172, 90, 28, L"平滑缓出", cfg.global.animEasing != "spring" && cfg.global.animEasing != "linear");
    add(kW_EaseSpring, WidgetKind::SegButton, 260, 172, 90, 28, L"微弹回弹", cfg.global.animEasing == "spring");
    add(kW_EaseLinear, WidgetKind::SegButton, 352, 172, 92, 28, L"线性匀速", cfg.global.animEasing == "linear");

    addSlider(kW_SldAnimDur, 34, 228, 412, 80, 600, cfg.global.animDurationMs);
    bool isHover = (cfg.global.triggerMode == "hover");
    addSlider(kW_SldHoverDelay, 34, 276, 412, 50, 600, cfg.global.hoverDelayMs, !isHover);

    add(kW_ToggleLockPos, WidgetKind::Toggle, 34, 310, 200, 24, L"全局锁定磁贴位置", false, cfg.global.lockPosition);
    add(kW_ToggleAutoStart, WidgetKind::Toggle, 254, 310, 195, 24, L"开机自动启动", false, IsAutoStartEnabled());

    // Card 2: 盒子管理、形态与材质 (y=358, h=386)
    // "样式应用到全部" strictly inside Card 2 header (10dp from top edge)
    add(kW_ApplyAll, WidgetKind::Button, 310, 366, 140, 26, L"样式应用到全部");

    // Dynamic wrapping Box Chips starting at y=408
    float chipX = 34.0f;
    float chipY = 408.0f;
    const float chipH = 28.0f;
    for (int i = 0; i < static_cast<int>(cfg.boxes.size()); ++i) {
        const auto& b = cfg.boxes[i];
        std::wstring wName = PathUtils::Utf8ToWide(b.name);
        if (wName.size() > 10) wName = wName.substr(0, 9) + L"…";
        float chipW = std::clamp(38.0f + static_cast<float>(wName.size()) * 13.0f, 76.0f, 148.0f);
        if (chipX + chipW > 450.0f) {
            chipX = 34.0f;
            chipY += chipH + 8.0f;
        }
        Widget cw;
        cw.id = kW_BoxChipBase + i;
        cw.kind = WidgetKind::BoxChip;
        cw.rect = D2D1::RectF(chipX, chipY, chipX + chipW, chipY + chipH);
        cw.label = wName;
        cw.active = (b.id == selectedBoxId_);
        cw.dotColor = HexToD2D(b.accentColor, 1.0f);
        cw.extraId = b.id;
        widgets_.push_back(std::move(cw));
        chipX += chipW + 8.0f;
    }
    chipsBottomY_ = cfg.boxes.empty() ? 408.0f : (chipY + chipH);

    float btnRowY = chipsBottomY_ + 12.0f;
    add(kW_NewBox, WidgetKind::PrimaryButton, 34, btnRowY, 132, 30, L"+ 新建盒子");
    add(kW_RenameBox, WidgetKind::Button, 176, btnRowY, 132, 30, L"重命名");
    add(kW_DeleteBox, WidgetKind::DangerButton, 318, btnRowY, 132, 30, L"删除此盒子");

    if (box != nullptr) {
        float shapeRowY = btnRowY + 46.0f;
        float matRowY = shapeRowY + 44.0f;
        add(kW_ShapeLine, WidgetKind::SegButton, 142, shapeRowY, 84, 28, L"细长横线", box->shape == "line");
        add(kW_Shape1x1, WidgetKind::SegButton, 228, shapeRowY, 70, 28, L"1×1", box->shape == "1x1");
        add(kW_Shape2x1, WidgetKind::SegButton, 300, shapeRowY, 70, 28, L"2×1", box->shape == "2x1");
        add(kW_Shape2x2, WidgetKind::SegButton, 372, shapeRowY, 72, 28, L"2×2", box->shape == "2x2");

        add(kW_MatGlass, WidgetKind::SegButton, 142, matRowY, 98, 28, L"毛玻璃", box->material == "glass");
        add(kW_MatGhost, WidgetKind::SegButton, 242, matRowY, 100, 28, L"极简线框", box->material == "ghost");
        add(kW_MatSolid, WidgetKind::SegButton, 344, matRowY, 100, 28, L"纯色卡片", box->material == "solid");

        // ==================== Right Column (x = 484..942, w = 458) ====================
        // Card 3: 字体排版 (y=16, h=188)
        add(kW_ImportFont, WidgetKind::PrimaryButton, 782, 24, 142, 26, L"导入 .ttf / .otf...");
        add(kW_FontDropdown, WidgetKind::FontDropdown, 594, 64, 330, 28, PathUtils::Utf8ToWide(box->fontFamily));

        addSlider(kW_SldFontSize, 500, 160, 240, 10, 24, box->fontSize);
        add(kW_Weight400, WidgetKind::SegButton, 750, 156, 86, 28, L"常规 400", box->fontWeight < 600);
        add(kW_Weight700, WidgetKind::SegButton, 838, 156, 86, 28, L"加粗 700", box->fontWeight >= 600);

        // Card 4: 独立色彩 (RGB / HEX) (y=216, h=266)
        add(kW_ColorTargetBg, WidgetKind::SegButton, 502, 260, 102, 26, L"盒子底色", colorTargetIndex_ == 0);
        add(kW_ColorTargetText, WidgetKind::SegButton, 606, 260, 102, 26, L"字体颜色", colorTargetIndex_ == 1);
        add(kW_ColorTargetAcc, WidgetKind::SegButton, 710, 260, 104, 26, L"强调圆点", colorTargetIndex_ == 2);
        add(kW_ColorTargetBorder, WidgetKind::SegButton, 816, 260, 104, 26, L"边框颜色", colorTargetIndex_ == 3);

        // HEX row strictly horizontally middle-aligned at y=296..324 (h=28)
        Widget sw;
        sw.id = kW_None;
        sw.kind = WidgetKind::ColorSwatch;
        sw.rect = D2D1::RectF(686, 298, 718, 322);
        sw.dotColor = HexToD2D(GetActiveColorField(*box), 1.0f);
        widgets_.push_back(std::move(sw));
        add(kW_ChooseColor, WidgetKind::Button, 730, 296, 100, 28, L"取色器...");

        int r = 28, g = 32, b = 40;
        ParseHexRgb(GetActiveColorField(*box), r, g, b);
        addSlider(kW_SldR, 528, 339, 332, 0, 255, r);
        addSlider(kW_SldG, 528, 371, 332, 0, 255, g);
        addSlider(kW_SldB, 528, 403, 332, 0, 255, b);

        addSlider(kW_SldBgAlpha, 500, 454, 424, 10, 100, static_cast<int>(box->bgAlpha * 100.0 + 0.5));

        // Card 5: 边框、圆角与几何参数 (y=494, h=250)
        addSlider(kW_SldBoxWidth, 500, 558, 202, 60, 600, box->width);
        addSlider(kW_SldBoxHeight, 722, 558, 202, 32, 450, box->height);
        addSlider(kW_SldBorderWidth, 500, 610, 202, 0, 30, static_cast<int>(box->borderWidth * 10.0 + 0.5));
        addSlider(kW_SldGridAlpha, 722, 610, 202, 0, 50, static_cast<int>(box->gridBorderAlpha * 100.0 + 0.5));
        addSlider(kW_SldBorderRadius, 500, 662, 202, 0, 99, box->borderRadius);
        addSlider(kW_SldDotSize, 722, 662, 202, 4, 16, box->dotSize);
        addSlider(kW_SldIconRadius, 500, 714, 424, 2, 20, box->iconRadius);
    }
}

void SettingsDialog::Render() {
    if (!renderTarget_) return;
    auto dwrite = GraphicsContext::Instance().GetDWriteFactory();
    if (!dwrite) return;

    AppConfig cfg = configManager_.GetConfigCopy();
    TileBoxConfig* box = GetSelectedBox(cfg);

    renderTarget_->BeginDraw();
    renderTarget_->Clear(D2D1::ColorF(16.0f / 255.0f, 20.0f / 255.0f, 28.0f / 255.0f, 1.0f));

    ComPtr<ID2D1SolidColorBrush> cardBg, cardHeaderBg, cardBorder, secHeaderBrush, textBrush, mutedBrush, valueBrush;
    ComPtr<ID2D1SolidColorBrush> segBgBrush, accentBrush, primaryBrush, dangerBgBrush, dangerBorderBrush;
    ComPtr<ID2D1SolidColorBrush> editBoxBgBrush, editBoxBorderBrush, trackBgBrush, whiteBrush;

    renderTarget_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.035f), &cardBg);
    renderTarget_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.045f), &cardHeaderBg);
    renderTarget_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.09f), &cardBorder);
    renderTarget_->CreateSolidColorBrush(D2D1::ColorF(147.0f / 255.0f, 197.0f / 255.0f, 253.0f / 255.0f, 1.0f), &secHeaderBrush);
    renderTarget_->CreateSolidColorBrush(D2D1::ColorF(214.0f / 255.0f, 222.0f / 255.0f, 235.0f / 255.0f, 1.0f), &textBrush);
    renderTarget_->CreateSolidColorBrush(D2D1::ColorF(148.0f / 255.0f, 163.0f / 255.0f, 184.0f / 255.0f, 1.0f), &mutedBrush);
    renderTarget_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.98f), &valueBrush);
    renderTarget_->CreateSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.42f), &segBgBrush);
    renderTarget_->CreateSolidColorBrush(D2D1::ColorF(59.0f / 255.0f, 130.0f / 255.0f, 246.0f / 255.0f, 1.0f), &accentBrush);
    renderTarget_->CreateSolidColorBrush(D2D1::ColorF(37.0f / 255.0f, 99.0f / 255.0f, 235.0f / 255.0f, 1.0f), &primaryBrush);
    renderTarget_->CreateSolidColorBrush(D2D1::ColorF(239.0f / 255.0f, 68.0f / 255.0f, 68.0f / 255.0f, 0.16f), &dangerBgBrush);
    renderTarget_->CreateSolidColorBrush(D2D1::ColorF(239.0f / 255.0f, 68.0f / 255.0f, 68.0f / 255.0f, 0.50f), &dangerBorderBrush);
    renderTarget_->CreateSolidColorBrush(D2D1::ColorF(11.0f / 255.0f, 15.0f / 255.0f, 22.0f / 255.0f, 1.0f), &editBoxBgBrush);
    renderTarget_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.18f), &editBoxBorderBrush);
    renderTarget_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.14f), &trackBgBrush);
    renderTarget_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f), &whiteBrush);

    ComPtr<IDWriteTextFormat> hdrFmt, labelFmt, btnFmt, numFmt;
    dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_BOLD, DWRITE_FONT_STYLE_NORMAL,
                             DWRITE_FONT_STRETCH_NORMAL, 15.5f, L"zh-CN", &hdrFmt);
    dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                             DWRITE_FONT_STRETCH_NORMAL, 14.0f, L"zh-CN", &labelFmt);
    dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_FONT_STYLE_NORMAL,
                             DWRITE_FONT_STRETCH_NORMAL, 13.5f, L"zh-CN", &btnFmt);
    dwrite->CreateTextFormat(L"Consolas", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL,
                             DWRITE_FONT_STRETCH_NORMAL, 13.5f, L"en-US", &numFmt);

    auto drawCard = [&](float x, float y, float w, float h, const wchar_t* title) {
        D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(D2D1::RectF(x, y, x + w, y + h), 12.0f, 12.0f);
        renderTarget_->FillRoundedRectangle(rr, cardBg.Get());

        // Soft top header band
        D2D1_ROUNDED_RECT hdrBand = D2D1::RoundedRect(D2D1::RectF(x + 1.0f, y + 1.0f, x + w - 1.0f, y + 38.0f), 11.0f, 11.0f);
        renderTarget_->FillRoundedRectangle(hdrBand, cardHeaderBg.Get());

        // 3dp accent vertical bar on left of header title
        renderTarget_->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(x + 12.0f, y + 11.0f, x + 15.0f, y + 29.0f), 1.5f, 1.5f),
            accentBrush.Get());

        renderTarget_->DrawRoundedRectangle(rr, cardBorder.Get(), 1.0f);

        if (hdrFmt) {
            hdrFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            renderTarget_->DrawTextW(title, static_cast<UINT32>(wcslen(title)), hdrFmt.Get(),
                                     D2D1::RectF(x + 24.0f, y + 4.0f, x + w - 14.0f, y + 36.0f),
                                     secHeaderBrush.Get());
        }
    };

    auto drawText = [&](const std::wstring& s, float x, float y, float w, float h,
                        IDWriteTextFormat* fmt, ID2D1Brush* br,
                        DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING) {
        if (!fmt || !br) return;
        fmt->SetTextAlignment(align);
        fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        renderTarget_->DrawTextW(s.c_str(), static_cast<UINT32>(s.size()), fmt,
                                 D2D1::RectF(x, y, x + w, y + h), br);
    };

    auto drawEditFrame = [&](float x, float y, float w, float h) {
        D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(D2D1::RectF(x - 6.0f, y - 4.0f, x + w + 6.0f, y + h + 4.0f), 6.0f, 6.0f);
        renderTarget_->FillRoundedRectangle(rr, editBoxBgBrush.Get());
        renderTarget_->DrawRoundedRectangle(rr, editBoxBorderBrush.Get(), 1.0f);
    };

    // Draw 5 Section Cards
    drawCard(18, 16, 448, 330, L"1. 交互、快捷键与动画");
    drawCard(18, 358, 448, 386, L"2. 盒子管理、形态与材质");
    drawCard(484, 16, 458, 188, L"3. 字体排版 (Typography)");
    drawCard(484, 216, 458, 266, L"4. 独立色彩 (RGB / HEX)");
    drawCard(484, 494, 458, 250, L"5. 边框、圆角与几何参数");

    // Segmented group backdrops
    auto drawSegTrack = [&](float x, float y, float w, float h) {
        renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x, y, x + w, y + h), 7.0f, 7.0f), segBgBrush.Get());
    };
    drawSegTrack(198, 132, 248, 32);
    drawSegTrack(166, 170, 280, 32);

    float btnRowY = chipsBottomY_ + 12.0f;
    float shapeRowY = btnRowY + 46.0f;
    float matRowY = shapeRowY + 44.0f;
    drawSegTrack(140, shapeRowY - 2.0f, 306, 32);
    drawSegTrack(140, matRowY - 2.0f, 306, 32);

    drawSegTrack(748, 154, 178, 32);
    drawSegTrack(500, 258, 422, 30);

    // Static Labels
    drawText(L"快捷键组合:", 34, 94, 86, 28, labelFmt.Get(), textBrush.Get());
    drawEditFrame(124, 98, 180, 20);
    drawText(L"展开方式", 34, 134, 140, 28, labelFmt.Get(), textBrush.Get());
    drawText(L"动画曲线", 34, 172, 120, 28, labelFmt.Get(), textBrush.Get());

    drawText(L"动画时长", 34, 208, 140, 20, labelFmt.Get(), textBrush.Get());
    drawText(std::to_wstring(cfg.global.animDurationMs) + L" ms", 340, 208, 106, 20, numFmt.Get(), valueBrush.Get(), DWRITE_TEXT_ALIGNMENT_TRAILING);

    drawText(L"悬停触发延迟", 34, 256, 160, 20, labelFmt.Get(),
             cfg.global.triggerMode == "hover" ? textBrush.Get() : mutedBrush.Get());
    drawText(std::to_wstring(cfg.global.hoverDelayMs) + L" ms", 340, 256, 106, 20, numFmt.Get(),
             cfg.global.triggerMode == "hover" ? valueBrush.Get() : mutedBrush.Get(), DWRITE_TEXT_ALIGNMENT_TRAILING);

    drawText(L"盒子形态", 34, shapeRowY, 100, 28, labelFmt.Get(), textBrush.Get());
    drawText(L"盒子材质", 34, matRowY, 100, 28, labelFmt.Get(), textBrush.Get());

    if (box != nullptr) {
        drawText(L"系统字体:", 500, 64, 90, 28, labelFmt.Get(), textBrush.Get());
        drawText(L"当前外部字体:", 500, 100, 118, 22, labelFmt.Get(), mutedBrush.Get());
        std::wstring customFontDisp = box->customFontFile.empty()
                                          ? L"(使用系统字体)"
                                          : PathUtils::Utf8ToWide(box->customFontFile);
        drawText(customFontDisp, 622, 100, 302, 22, btnFmt.Get(),
                 box->customFontFile.empty() ? mutedBrush.Get() : secHeaderBrush.Get());

        drawText(L"字体大小: " + std::to_wstring(box->fontSize) + L" dp", 500, 134, 220, 20, labelFmt.Get(), textBrush.Get());

        drawText(L"HEX 色值:", 500, 296, 80, 28, labelFmt.Get(), textBrush.Get());
        drawEditFrame(584, 300, 90, 20);

        drawText(L"R", 504, 339, 20, 20, numFmt.Get(), mutedBrush.Get());
        drawEditFrame(874, 339, 48, 20);
        drawText(L"G", 504, 371, 20, 20, numFmt.Get(), mutedBrush.Get());
        drawEditFrame(874, 371, 48, 20);
        drawText(L"B", 504, 403, 20, 20, numFmt.Get(), mutedBrush.Get());
        drawEditFrame(874, 403, 48, 20);

        drawText(L"背景不透明度", 500, 434, 160, 20, labelFmt.Get(), textBrush.Get());
        drawText(std::to_wstring(static_cast<int>(box->bgAlpha * 100.0 + 0.5)) + L"%", 820, 434, 104, 20,
                 numFmt.Get(), valueBrush.Get(), DWRITE_TEXT_ALIGNMENT_TRAILING);

        drawText(L"盒子宽度", 500, 538, 120, 20, labelFmt.Get(), textBrush.Get());
        drawText(std::to_wstring(box->width) + L" dp", 624, 538, 78, 20,
                 numFmt.Get(), valueBrush.Get(), DWRITE_TEXT_ALIGNMENT_TRAILING);

        drawText(L"盒子高度", 722, 538, 120, 20, labelFmt.Get(), textBrush.Get());
        drawText(std::to_wstring(box->height) + L" dp", 846, 538, 78, 20,
                 numFmt.Get(), valueBrush.Get(), DWRITE_TEXT_ALIGNMENT_TRAILING);

        wchar_t bwBuf[32]{};
        swprintf_s(bwBuf, L"%.1f dp", box->borderWidth);
        drawText(L"外边框粗细", 500, 590, 120, 20, labelFmt.Get(), textBrush.Get());
        drawText(bwBuf, 624, 590, 78, 20, numFmt.Get(), valueBrush.Get(), DWRITE_TEXT_ALIGNMENT_TRAILING);

        drawText(L"格框透明度", 722, 590, 120, 20, labelFmt.Get(), textBrush.Get());
        drawText(std::to_wstring(static_cast<int>(box->gridBorderAlpha * 100.0 + 0.5)) + L"%", 846, 590, 78, 20,
                 numFmt.Get(), valueBrush.Get(), DWRITE_TEXT_ALIGNMENT_TRAILING);

        drawText(L"卡片圆角", 500, 642, 120, 20, labelFmt.Get(), textBrush.Get());
        drawText(std::to_wstring(box->borderRadius) + L" dp", 624, 642, 78, 20,
                 numFmt.Get(), valueBrush.Get(), DWRITE_TEXT_ALIGNMENT_TRAILING);

        drawText(L"指示圆点直径", 722, 642, 120, 20, labelFmt.Get(), textBrush.Get());
        drawText(std::to_wstring(box->dotSize) + L" dp", 846, 642, 78, 20,
                 numFmt.Get(), valueBrush.Get(), DWRITE_TEXT_ALIGNMENT_TRAILING);

        drawText(L"内部图标圆角", 500, 694, 160, 20, labelFmt.Get(), textBrush.Get());
        drawText(std::to_wstring(box->iconRadius) + L" dp", 820, 694, 104, 20,
                 numFmt.Get(), valueBrush.Get(), DWRITE_TEXT_ALIGNMENT_TRAILING);
    }

    // Draw all interactive widgets
    for (const auto& w : widgets_) {
        bool hovered = (w.id != kW_None && w.id == hoveredWidgetId_);
        switch (w.kind) {
            case WidgetKind::Button:
            case WidgetKind::PrimaryButton:
            case WidgetKind::DangerButton: {
                D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(w.rect, 6.0f, 6.0f);
                ID2D1Brush* fill = nullptr;
                ID2D1Brush* border = editBoxBorderBrush.Get();
                ComPtr<ID2D1SolidColorBrush> hoverFill;
                if (w.kind == WidgetKind::PrimaryButton) {
                    fill = hovered ? accentBrush.Get() : primaryBrush.Get();
                    border = accentBrush.Get();
                } else if (w.kind == WidgetKind::DangerButton) {
                    fill = dangerBgBrush.Get();
                    border = dangerBorderBrush.Get();
                } else {
                    renderTarget_->CreateSolidColorBrush(
                        D2D1::ColorF(1.0f, 1.0f, 1.0f, hovered ? 0.16f : 0.08f), &hoverFill);
                    fill = hoverFill.Get();
                }
                renderTarget_->FillRoundedRectangle(rr, fill);
                renderTarget_->DrawRoundedRectangle(rr, border, 1.0f);
                drawText(w.label, w.rect.left, w.rect.top,
                         w.rect.right - w.rect.left, w.rect.bottom - w.rect.top,
                         btnFmt.Get(), valueBrush.Get(), DWRITE_TEXT_ALIGNMENT_CENTER);
                break;
            }

            case WidgetKind::SegButton: {
                D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(w.rect, 5.0f, 5.0f);
                if (w.active) {
                    renderTarget_->FillRoundedRectangle(rr, accentBrush.Get());
                } else if (hovered) {
                    ComPtr<ID2D1SolidColorBrush> hb;
                    renderTarget_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.09f), &hb);
                    renderTarget_->FillRoundedRectangle(rr, hb.Get());
                }
                drawText(w.label, w.rect.left, w.rect.top,
                         w.rect.right - w.rect.left, w.rect.bottom - w.rect.top,
                         btnFmt.Get(), w.active ? whiteBrush.Get() : mutedBrush.Get(), DWRITE_TEXT_ALIGNMENT_CENTER);
                break;
            }

            case WidgetKind::Toggle: {
                float cy = (w.rect.top + w.rect.bottom) * 0.5f;
                D2D1_ROUNDED_RECT pill = D2D1::RoundedRect(
                    D2D1::RectF(w.rect.left, cy - 9.5f, w.rect.left + 36.0f, cy + 9.5f), 9.5f, 9.5f);
                renderTarget_->FillRoundedRectangle(pill, w.checked ? accentBrush.Get() : trackBgBrush.Get());
                float knobX = w.checked ? (w.rect.left + 26.0f) : (w.rect.left + 10.0f);
                renderTarget_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(knobX, cy), 6.5f, 6.5f), whiteBrush.Get());
                drawText(w.label, w.rect.left + 44.0f, w.rect.top,
                         w.rect.right - w.rect.left - 44.0f, w.rect.bottom - w.rect.top,
                         labelFmt.Get(), textBrush.Get());
                break;
            }

            case WidgetKind::BoxChip: {
                D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(w.rect, 8.0f, 8.0f);
                ComPtr<ID2D1SolidColorBrush> chipBg, chipBorder, dotBr;
                renderTarget_->CreateSolidColorBrush(
                    w.active ? D2D1::ColorF(59.0f / 255.0f, 130.0f / 255.0f, 246.0f / 255.0f, 0.25f)
                             : D2D1::ColorF(1.0f, 1.0f, 1.0f, hovered ? 0.12f : 0.06f),
                    &chipBg);
                renderTarget_->CreateSolidColorBrush(
                    w.active ? D2D1::ColorF(96.0f / 255.0f, 165.0f / 255.0f, 250.0f / 255.0f, 1.0f)
                             : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.10f),
                    &chipBorder);
                renderTarget_->CreateSolidColorBrush(w.dotColor, &dotBr);
                renderTarget_->FillRoundedRectangle(rr, chipBg.Get());
                renderTarget_->DrawRoundedRectangle(rr, chipBorder.Get(), 1.0f);
                float cy = (w.rect.top + w.rect.bottom) * 0.5f;
                renderTarget_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(w.rect.left + 13.0f, cy), 4.5f, 4.5f), dotBr.Get());
                drawText(w.label, w.rect.left + 23.0f, w.rect.top,
                         w.rect.right - w.rect.left - 27.0f, w.rect.bottom - w.rect.top,
                         btnFmt.Get(), w.active ? whiteBrush.Get() : textBrush.Get());
                break;
            }

            case WidgetKind::Slider: {
                float cy = (w.rect.top + w.rect.bottom) * 0.5f;
                float pad = 7.0f;
                float left = w.rect.left + pad;
                float right = w.rect.right - pad;
                float span = std::max(1.0f, right - left);
                float ratio = (w.maxVal > w.minVal)
                                  ? static_cast<float>(w.curVal - w.minVal) / static_cast<float>(w.maxVal - w.minVal)
                                  : 0.0f;
                float thumbX = left + span * std::clamp(ratio, 0.0f, 1.0f);

                D2D1_ROUNDED_RECT track = D2D1::RoundedRect(D2D1::RectF(left, cy - 2.5f, right, cy + 2.5f), 2.5f, 2.5f);
                renderTarget_->FillRoundedRectangle(track, trackBgBrush.Get());

                ComPtr<ID2D1SolidColorBrush> fillBr;
                D2D1_COLOR_F fillCol = D2D1::ColorF(59.0f / 255.0f, 130.0f / 255.0f, 246.0f / 255.0f, w.dimmed ? 0.35f : 1.0f);
                if (w.id == kW_SldR) fillCol = D2D1::ColorF(0.94f, 0.27f, 0.27f, 1.0f);
                else if (w.id == kW_SldG) fillCol = D2D1::ColorF(0.20f, 0.83f, 0.60f, 1.0f);
                else if (w.id == kW_SldB) fillCol = D2D1::ColorF(0.38f, 0.65f, 0.98f, 1.0f);
                renderTarget_->CreateSolidColorBrush(fillCol, &fillBr);

                D2D1_ROUNDED_RECT activeTrack = D2D1::RoundedRect(D2D1::RectF(left, cy - 2.5f, thumbX, cy + 2.5f), 2.5f, 2.5f);
                renderTarget_->FillRoundedRectangle(activeTrack, fillBr.Get());

                // 14dp diameter thumb (7dp radius, 8dp on hover/drag)
                float thumbR = (hovered || draggingSliderId_ == w.id) ? 8.0f : 7.0f;
                renderTarget_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(thumbX, cy), thumbR, thumbR), whiteBrush.Get());
                renderTarget_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(thumbX, cy), thumbR, thumbR), fillBr.Get(), 1.8f);
                break;
            }

            case WidgetKind::FontDropdown: {
                D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(w.rect, 6.0f, 6.0f);
                renderTarget_->FillRoundedRectangle(rr, editBoxBgBrush.Get());
                renderTarget_->DrawRoundedRectangle(rr, hovered ? accentBrush.Get() : editBoxBorderBrush.Get(), 1.0f);
                drawText(w.label, w.rect.left + 10.0f, w.rect.top,
                         w.rect.right - w.rect.left - 28.0f, w.rect.bottom - w.rect.top,
                         btnFmt.Get(), valueBrush.Get());
                drawText(L"▾", w.rect.right - 22.0f, w.rect.top, 18.0f, w.rect.bottom - w.rect.top,
                         btnFmt.Get(), mutedBrush.Get(), DWRITE_TEXT_ALIGNMENT_CENTER);
                break;
            }

            case WidgetKind::ColorSwatch: {
                D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(w.rect, 6.0f, 6.0f);
                ComPtr<ID2D1SolidColorBrush> swBr, swBorder;
                renderTarget_->CreateSolidColorBrush(w.dotColor, &swBr);
                renderTarget_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.70f), &swBorder);
                renderTarget_->FillRoundedRectangle(rr, swBr.Get());
                renderTarget_->DrawRoundedRectangle(rr, swBorder.Get(), 1.0f);
                break;
            }

            default:
                break;
        }
    }

    HRESULT hr = renderTarget_->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        ReleaseD2D();
        InitD2D();
    }
}

int SettingsDialog::HitTestWidget(float dpX, float dpY) const {
    for (auto it = widgets_.rbegin(); it != widgets_.rend(); ++it) {
        if (it->id != kW_None &&
            dpX >= it->rect.left && dpX <= it->rect.right &&
            dpY >= it->rect.top && dpY <= it->rect.bottom) {
            return it->id;
        }
    }
    return kW_None;
}

void SettingsDialog::UpdateSliderValue(int widgetId, int newVal) {
    if (widgetId == kW_SldAnimDur || widgetId == kW_SldHoverDelay) {
        AppConfig cfg = configManager_.GetConfigCopy();
        if (widgetId == kW_SldAnimDur) cfg.global.animDurationMs = newVal;
        else cfg.global.hoverDelayMs = newVal;
        configManager_.UpdateGlobalConfig(cfg.global);
        if (callbacks_.onGlobalChanged) callbacks_.onGlobalChanged(cfg.global, false);
        RebuildWidgets();
        Render();
        return;
    }

    AppConfig cfg = configManager_.GetConfigCopy();
    TileBoxConfig* box = GetSelectedBox(cfg);
    if (box == nullptr) return;

    if (widgetId == kW_SldR || widgetId == kW_SldG || widgetId == kW_SldB) {
        int r = 0, g = 0, b = 0;
        ParseHexRgb(GetActiveColorField(*box), r, g, b);
        if (widgetId == kW_SldR) r = newVal;
        if (widgetId == kW_SldG) g = newVal;
        if (widgetId == kW_SldB) b = newVal;
        std::string hex = FormatHexRgb(r, g, b);
        GetActiveColorField(*box) = hex;
        configManager_.UpdateBoxConfig(*box);
        if (callbacks_.onBoxUpdated) callbacks_.onBoxUpdated(*box);
        SyncEditsFromConfig();
        RebuildWidgets();
        Render();
        return;
    }

    switch (widgetId) {
        case kW_SldFontSize: box->fontSize = newVal; break;
        case kW_SldBgAlpha: box->bgAlpha = static_cast<double>(newVal) / 100.0; break;
        case kW_SldBoxWidth: box->width = newVal; break;
        case kW_SldBoxHeight: box->height = newVal; break;
        case kW_SldBorderWidth: box->borderWidth = static_cast<double>(newVal) / 10.0; break;
        case kW_SldGridAlpha: box->gridBorderAlpha = static_cast<double>(newVal) / 100.0; break;
        case kW_SldBorderRadius: box->borderRadius = newVal; break;
        case kW_SldDotSize: box->dotSize = newVal; break;
        case kW_SldIconRadius: box->iconRadius = newVal; break;
        default: return;
    }
    configManager_.UpdateBoxConfig(*box);
    if (callbacks_.onBoxUpdated) callbacks_.onBoxUpdated(*box);
    RebuildWidgets();
    Render();
}

void SettingsDialog::ShowFontMenu(const D2D1_RECT_F& anchorDp) {
    const wchar_t* sysFonts[] = {L"Segoe UI", L"Microsoft YaHei", L"Consolas", L"KaiTi", L"SimSun", L"Arial"};
    UniqueMenu menu(::CreatePopupMenu());
    if (!menu) return;
    for (int i = 0; i < ARRAYSIZE(sysFonts); ++i) {
        ::AppendMenuW(menu.get(), MF_STRING, 500 + i, sysFonts[i]);
    }
    POINT pt{DpToPx(anchorDp.left), DpToPx(anchorDp.bottom)};
    ::ClientToScreen(hwnd_, &pt);
    UINT cmd = ::TrackPopupMenu(menu.get(), TPM_RETURNCMD | TPM_LEFTALIGN, pt.x, pt.y, 0, hwnd_, nullptr);
    if (cmd >= 500 && cmd < 500 + ARRAYSIZE(sysFonts)) {
        AppConfig cfg = configManager_.GetConfigCopy();
        TileBoxConfig* box = GetSelectedBox(cfg);
        if (box != nullptr) {
            box->fontFamily = PathUtils::WideToUtf8(sysFonts[cmd - 500]);
            box->customFontFile.clear();
            configManager_.UpdateBoxConfig(*box);
            if (callbacks_.onBoxUpdated) callbacks_.onBoxUpdated(*box);
            RebuildWidgets();
            Render();
        }
    }
}

void SettingsDialog::OnWidgetClicked(const Widget& w) {
    AppConfig cfg = configManager_.GetConfigCopy();
    TileBoxConfig* box = GetSelectedBox(cfg);

    if (w.id >= kW_BoxChipBase && w.kind == WidgetKind::BoxChip) {
        selectedBoxId_ = w.extraId;
        SyncEditsFromConfig();
        RebuildWidgets();
        Render();
        return;
    }

    switch (w.id) {
        case kW_ToggleHotkey:
            cfg.global.enableGlobalHotkey = !cfg.global.enableGlobalHotkey;
            configManager_.UpdateGlobalConfig(cfg.global);
            if (callbacks_.onGlobalChanged) callbacks_.onGlobalChanged(cfg.global, true);
            break;

        case kW_ApplyHotkey: {
            wchar_t buf[64]{};
            ::GetWindowTextW(edtHotkey_, buf, ARRAYSIZE(buf));
            std::string hk = PathUtils::WideToUtf8(buf);
            if (!ConfigSchema::ParseHotkeyString(hk).valid) {
                ::MessageBoxW(hwnd_, L"快捷键格式无效，请使用如 Ctrl+Alt+T 的组合。", L"flex-tile", MB_OK | MB_ICONWARNING);
                return;
            }
            cfg.global.hotkey = hk;
            configManager_.UpdateGlobalConfig(cfg.global);
            if (callbacks_.onGlobalChanged) callbacks_.onGlobalChanged(cfg.global, true);
            break;
        }

        case kW_TrigClick:
        case kW_TrigHover:
            cfg.global.triggerMode = (w.id == kW_TrigHover) ? "hover" : "click";
            configManager_.UpdateGlobalConfig(cfg.global);
            if (callbacks_.onGlobalChanged) callbacks_.onGlobalChanged(cfg.global, false);
            break;

        case kW_EaseOut:
        case kW_EaseSpring:
        case kW_EaseLinear:
            cfg.global.animEasing = (w.id == kW_EaseSpring) ? "spring" : (w.id == kW_EaseLinear ? "linear" : "easeOut");
            configManager_.UpdateGlobalConfig(cfg.global);
            if (callbacks_.onGlobalChanged) callbacks_.onGlobalChanged(cfg.global, false);
            break;

        case kW_ToggleLockPos:
            cfg.global.lockPosition = !cfg.global.lockPosition;
            configManager_.UpdateGlobalConfig(cfg.global);
            if (callbacks_.onGlobalChanged) callbacks_.onGlobalChanged(cfg.global, false);
            break;

        case kW_ToggleAutoStart:
            SetAutoStartEnabled(!IsAutoStartEnabled());
            break;

        case kW_NewBox: {
            std::wstring newName;
            if (PromptBoxName(hwnd_, L"新建磁贴盒子", L"新磁贴盒子", newName)) {
                TileBoxConfig nb;
                nb.id = "box_" + std::to_string(::GetTickCount64());
                nb.name = PathUtils::WideToUtf8(newName);
                nb.x = 120;
                nb.y = 120;
                configManager_.AddBox(nb);
                if (callbacks_.onBoxCreated) callbacks_.onBoxCreated(nb);
                selectedBoxId_ = nb.id;
                SyncEditsFromConfig();
            }
            break;
        }

        case kW_RenameBox:
            if (box != nullptr) {
                std::wstring newName;
                if (PromptBoxName(hwnd_, L"重命名磁贴盒子", PathUtils::Utf8ToWide(box->name), newName)) {
                    box->name = PathUtils::WideToUtf8(newName);
                    configManager_.UpdateBoxConfig(*box);
                    if (callbacks_.onBoxUpdated) callbacks_.onBoxUpdated(*box);
                }
            }
            break;

        case kW_DeleteBox:
            if (cfg.boxes.size() <= 1) {
                ::MessageBoxW(hwnd_, L"至少需要保留一个磁贴盒子。", L"flex-tile", MB_OK | MB_ICONINFORMATION);
                return;
            }
            if (box != nullptr) {
                std::string delId = box->id;
                configManager_.RemoveBox(delId);
                if (callbacks_.onBoxRemoved) callbacks_.onBoxRemoved(delId);
                selectedBoxId_.clear();
                SyncEditsFromConfig();
            }
            break;

        case kW_ApplyAll:
            if (box != nullptr) {
                configManager_.ApplyStyleToAllBoxes(*box);
                if (callbacks_.onApplyStyleToAll) callbacks_.onApplyStyleToAll(*box);
                ::MessageBoxW(hwnd_, L"已将当前盒子的外观样式应用到全部盒子。", L"flex-tile", MB_OK | MB_ICONINFORMATION);
            }
            break;

        case kW_ShapeLine:
        case kW_Shape1x1:
        case kW_Shape2x1:
        case kW_Shape2x2:
            if (box != nullptr) {
                box->shape = (w.id == kW_Shape1x1) ? "1x1" : (w.id == kW_Shape2x1 ? "2x1" : (w.id == kW_Shape2x2 ? "2x2" : "line"));
                ConfigSchema::GetDefaultSizeForShape(box->shape, box->width, box->height);
                configManager_.UpdateBoxConfig(*box);
                if (callbacks_.onBoxUpdated) callbacks_.onBoxUpdated(*box);
            }
            break;

        case kW_MatGlass:
        case kW_MatGhost:
        case kW_MatSolid:
            if (box != nullptr) {
                box->material = (w.id == kW_MatGhost) ? "ghost" : (w.id == kW_MatSolid ? "solid" : "glass");
                configManager_.UpdateBoxConfig(*box);
                if (callbacks_.onBoxUpdated) callbacks_.onBoxUpdated(*box);
            }
            break;

        case kW_FontDropdown:
            ShowFontMenu(w.rect);
            return;

        case kW_ImportFont: {
            wchar_t fileBuf[MAX_PATH]{};
            OPENFILENAMEW ofn{};
            ofn.lStructSize = sizeof(ofn);
            ofn.hwndOwner = hwnd_;
            ofn.lpstrFilter = L"字体文件 (*.ttf;*.otf)\0*.ttf;*.otf\0";
            ofn.lpstrFile = fileBuf;
            ofn.nMaxFile = ARRAYSIZE(fileBuf);
            ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
            if (::GetOpenFileNameW(&ofn)) {
                std::string storedFilename;
                std::wstring familyName;
                std::wstring err;
                if (FontLoader::Instance().ImportFontFile(fileBuf, storedFilename, familyName, err)) {
                    if (box != nullptr) {
                        box->customFontFile = storedFilename;
                        configManager_.UpdateBoxConfig(*box);
                        if (callbacks_.onBoxUpdated) callbacks_.onBoxUpdated(*box);
                    }
                } else {
                    ::MessageBoxW(hwnd_, err.c_str(), L"flex-tile 字体导入失败", MB_OK | MB_ICONWARNING);
                }
            }
            break;
        }

        case kW_Weight400:
        case kW_Weight700:
            if (box != nullptr) {
                box->fontWeight = (w.id == kW_Weight700) ? 700 : 400;
                configManager_.UpdateBoxConfig(*box);
                if (callbacks_.onBoxUpdated) callbacks_.onBoxUpdated(*box);
            }
            break;

        case kW_ColorTargetBg:
        case kW_ColorTargetText:
        case kW_ColorTargetAcc:
        case kW_ColorTargetBorder:
            colorTargetIndex_ = w.id - kW_ColorTargetBg;
            SyncEditsFromConfig();
            break;

        case kW_ChooseColor:
            if (box != nullptr) {
                int r = 28, g = 32, b = 40;
                ParseHexRgb(GetActiveColorField(*box), r, g, b);
                static COLORREF customColors[16]{};
                CHOOSECOLORW cc{};
                cc.lStructSize = sizeof(cc);
                cc.hwndOwner = hwnd_;
                cc.rgbResult = RGB(r, g, b);
                cc.lpCustColors = customColors;
                cc.Flags = CC_FULLOPEN | CC_RGBINIT;
                if (::ChooseColorW(&cc)) {
                    std::string hex = FormatHexRgb(GetRValue(cc.rgbResult), GetGValue(cc.rgbResult), GetBValue(cc.rgbResult));
                    ApplyColorChange(hex);
                    SyncEditsFromConfig();
                }
            }
            break;

        default:
            break;
    }

    RebuildWidgets();
    Render();
}

void SettingsDialog::ApplyColorChange(const std::string& newHex) {
    AppConfig cfg = configManager_.GetConfigCopy();
    TileBoxConfig* box = GetSelectedBox(cfg);
    if (box == nullptr) return;
    GetActiveColorField(*box) = newHex;
    configManager_.UpdateBoxConfig(*box);
    if (callbacks_.onBoxUpdated) callbacks_.onBoxUpdated(*box);
}

bool SettingsDialog::ParseHexRgb(const std::string& hex, int& r, int& g, int& b) {
    if (hex.size() != 7 || hex[0] != '#') return false;
    for (size_t i = 1; i < 7; ++i) {
        if (!std::isxdigit(static_cast<unsigned char>(hex[i]))) return false;
    }
    unsigned long rgb = std::strtoul(hex.c_str() + 1, nullptr, 16);
    r = static_cast<int>((rgb >> 16) & 0xFF);
    g = static_cast<int>((rgb >> 8) & 0xFF);
    b = static_cast<int>(rgb & 0xFF);
    return true;
}

std::string SettingsDialog::FormatHexRgb(int r, int g, int b) {
    char buf[16]{};
    std::snprintf(buf, sizeof(buf), "#%02X%02X%02X",
                  std::clamp(r, 0, 255), std::clamp(g, 0, 255), std::clamp(b, 0, 255));
    return buf;
}

D2D1_COLOR_F SettingsDialog::HexToD2D(const std::string& hex, float alpha) {
    int r = 28, g = 32, b = 40;
    ParseHexRgb(hex, r, g, b);
    return D2D1::ColorF(static_cast<float>(r) / 255.0f,
                        static_cast<float>(g) / 255.0f,
                        static_cast<float>(b) / 255.0f, alpha);
}

bool SettingsDialog::PromptBoxName(HWND owner, const std::wstring& title, const std::wstring& initial, std::wstring& outName) {
    alignas(4) BYTE buf[1024]{};
    BYTE* p = buf;
    auto align4 = [&]() {
        uintptr_t addr = reinterpret_cast<uintptr_t>(p);
        p += (4 - (addr & 3)) & 3;
    };
    auto writeWord = [&](WORD v) {
        *reinterpret_cast<WORD*>(p) = v;
        p += sizeof(WORD);
    };
    auto writeStr = [&](const wchar_t* s) {
        size_t len = wcslen(s) + 1;
        memcpy(p, s, len * sizeof(wchar_t));
        p += len * sizeof(wchar_t);
    };

    auto* dlg = reinterpret_cast<DLGTEMPLATE*>(p);
    dlg->style = DS_MODALFRAME | DS_CENTER | WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE;
    dlg->cdit = 3;
    dlg->cx = 190; dlg->cy = 68;
    p += sizeof(DLGTEMPLATE);
    writeWord(0);
    writeWord(0);
    writeStr(title.c_str());

    auto addCtrl = [&](DWORD style, short x, short y, short cx, short cy, WORD id, WORD atomClass, const wchar_t* text) {
        align4();
        auto* item = reinterpret_cast<DLGITEMTEMPLATE*>(p);
        item->style = WS_CHILD | WS_VISIBLE | style;
        item->x = x; item->y = y; item->cx = cx; item->cy = cy;
        item->id = id;
        p += sizeof(DLGITEMTEMPLATE);
        writeWord(0xFFFF);
        writeWord(atomClass);
        writeStr(text);
        writeWord(0);
    };

    addCtrl(WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL, 10, 12, 170, 14, 101, 0x0081, L"");
    addCtrl(BS_DEFPUSHBUTTON | WS_TABSTOP, 74, 40, 46, 16, IDOK, 0x0080, L"确定");
    addCtrl(BS_PUSHBUTTON | WS_TABSTOP, 126, 40, 46, 16, IDCANCEL, 0x0080, L"取消");

    NamePromptState st{initial, L"", false};
    ::DialogBoxIndirectParamW(
        reinterpret_cast<HINSTANCE>(::GetWindowLongPtrW(owner, GWLP_HINSTANCE)),
        reinterpret_cast<LPCDLGTEMPLATEW>(buf),
        owner,
        NamePromptProc,
        reinterpret_cast<LPARAM>(&st));
    if (st.ok) {
        outName = st.result;
        return true;
    }
    return false;
}

LRESULT CALLBACK SettingsDialog::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    SettingsDialog* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<SettingsDialog*>(cs->lpCreateParams);
        ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = hwnd;
    } else {
        self = reinterpret_cast<SettingsDialog*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self != nullptr) {
        return self->HandleMessage(msg, wParam, lParam);
    }
    return ::DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT SettingsDialog::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE:
            CreateEditControls();
            return 0;

        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            ::BeginPaint(hwnd_, &ps);
            Render();
            ::EndPaint(hwnd_, &ps);
            return 0;
        }

        case WM_SIZE:
            if (renderTarget_) {
                UINT w = std::max<UINT>(1, LOWORD(lParam));
                UINT h = std::max<UINT>(1, HIWORD(lParam));
                renderTarget_->Resize(D2D1::SizeU(w, h));
            }
            return 0;

        case WM_DPICHANGED: {
            dpi_ = HIWORD(wParam);
            if (dpi_ == 0) dpi_ = 96;
            const RECT* suggested = reinterpret_cast<const RECT*>(lParam);
            ::SetWindowPos(hwnd_, nullptr, suggested->left, suggested->top,
                           suggested->right - suggested->left, suggested->bottom - suggested->top,
                           SWP_NOZORDER | SWP_NOACTIVATE);
            if (renderTarget_) {
                renderTarget_->SetDpi(static_cast<float>(dpi_), static_cast<float>(dpi_));
            }
            LayoutEditControls();
            Render();
            return 0;
        }

        case WM_CTLCOLOREDIT: {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            ::SetTextColor(hdc, RGB(248, 250, 252));
            ::SetBkColor(hdc, RGB(11, 15, 22));
            return reinterpret_cast<LRESULT>(editBgBrush_);
        }

        case WM_LBUTTONDOWN: {
            float dpX = PxToDp(GET_X_LPARAM(lParam));
            float dpY = PxToDp(GET_Y_LPARAM(lParam));
            int hitId = HitTestWidget(dpX, dpY);
            for (const auto& w : widgets_) {
                if (w.id == hitId && w.kind == WidgetKind::Slider) {
                    draggingSliderId_ = hitId;
                    ::SetCapture(hwnd_);
                    float left = w.rect.left + 7.0f;
                    float right = w.rect.right - 7.0f;
                    float ratio = std::clamp((dpX - left) / std::max(1.0f, right - left), 0.0f, 1.0f);
                    int val = w.minVal + static_cast<int>(std::round(ratio * (w.maxVal - w.minVal)));
                    UpdateSliderValue(hitId, val);
                    return 0;
                }
            }
            return 0;
        }

        case WM_MOUSEMOVE: {
            float dpX = PxToDp(GET_X_LPARAM(lParam));
            float dpY = PxToDp(GET_Y_LPARAM(lParam));
            if (draggingSliderId_ != kW_None) {
                for (const auto& w : widgets_) {
                    if (w.id == draggingSliderId_) {
                        float left = w.rect.left + 7.0f;
                        float right = w.rect.right - 7.0f;
                        float ratio = std::clamp((dpX - left) / std::max(1.0f, right - left), 0.0f, 1.0f);
                        int val = w.minVal + static_cast<int>(std::round(ratio * (w.maxVal - w.minVal)));
                        if (val != w.curVal) {
                            UpdateSliderValue(draggingSliderId_, val);
                        }
                        break;
                    }
                }
                return 0;
            }
            int newHover = HitTestWidget(dpX, dpY);
            if (newHover != hoveredWidgetId_) {
                hoveredWidgetId_ = newHover;
                Render();
            }
            return 0;
        }

        case WM_LBUTTONUP: {
            if (draggingSliderId_ != kW_None) {
                draggingSliderId_ = kW_None;
                if (::GetCapture() == hwnd_) ::ReleaseCapture();
                Render();
                return 0;
            }
            float dpX = PxToDp(GET_X_LPARAM(lParam));
            float dpY = PxToDp(GET_Y_LPARAM(lParam));
            int hitId = HitTestWidget(dpX, dpY);
            for (const auto& w : widgets_) {
                if (w.id == hitId && w.kind != WidgetKind::Slider) {
                    OnWidgetClicked(w);
                    break;
                }
            }
            return 0;
        }

        case WM_COMMAND: {
            if (updatingControls_) return 0;
            int id = LOWORD(wParam);
            int code = HIWORD(wParam);

            if (id == kIdEdtHex && code == EN_CHANGE) {
                wchar_t buf[16]{};
                ::GetWindowTextW(edtHex_, buf, ARRAYSIZE(buf));
                std::string hex = PathUtils::WideToUtf8(buf);
                int r = 0, g = 0, b = 0;
                if (ParseHexRgb(hex, r, g, b)) {
                    std::string normHex = FormatHexRgb(r, g, b);
                    updatingControls_ = true;
                    ::SetWindowTextW(edtR_, std::to_wstring(r).c_str());
                    ::SetWindowTextW(edtG_, std::to_wstring(g).c_str());
                    ::SetWindowTextW(edtB_, std::to_wstring(b).c_str());
                    updatingControls_ = false;
                    ApplyColorChange(normHex);
                    RebuildWidgets();
                    Render();
                }
                return 0;
            }

            if ((id == kIdEdtR || id == kIdEdtG || id == kIdEdtB) && code == EN_CHANGE) {
                auto readEdit = [](HWND h) {
                    wchar_t b[16]{};
                    ::GetWindowTextW(h, b, ARRAYSIZE(b));
                    return std::clamp(static_cast<int>(_wtoi(b)), 0, 255);
                };
                int r = readEdit(edtR_);
                int g = readEdit(edtG_);
                int b = readEdit(edtB_);
                std::string hex = FormatHexRgb(r, g, b);
                updatingControls_ = true;
                ::SetWindowTextW(edtHex_, PathUtils::Utf8ToWide(hex).c_str());
                updatingControls_ = false;
                ApplyColorChange(hex);
                RebuildWidgets();
                Render();
                return 0;
            }
            break;
        }

        case WM_CLOSE:
            configManager_.FlushPendingSave();
            ::DestroyWindow(hwnd_);
            return 0;

        case WM_DESTROY:
            ReleaseD2D();
            hwnd_ = nullptr;
            if (editFont_ != nullptr) {
                ::DeleteObject(editFont_);
                editFont_ = nullptr;
            }
            if (editBgBrush_ != nullptr) {
                ::DeleteObject(editBgBrush_);
                editBgBrush_ = nullptr;
            }
            Logger::Info(L"Polished Direct2D SettingsDialog destroyed and resources released");
            if (callbacks_.onClosed) {
                callbacks_.onClosed();
            }
            return 0;

        default:
            break;
    }
    return ::DefWindowProcW(hwnd_, msg, wParam, lParam);
}

} // namespace flextile
