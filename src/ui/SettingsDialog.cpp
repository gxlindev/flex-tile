#include "ui/SettingsDialog.h"
#include "core/MonitorManager.h"
#include "graphics/GraphicsContext.h"
#include "resource.h"
#include "ui/FontLoader.h"
#include "utils/I18n.h"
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
constexpr float kWinHeightDp = 860.0f;
constexpr float kMinWinWidthDp = 820.0f;
constexpr float kMinWinHeightDp = 740.0f;
constexpr DWORD kDlgStyle = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN;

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

    RECT clientRc{};
    ::GetClientRect(hwnd_, &clientRc);
    RecalculateLayout(PxToDp(clientRc.right - clientRc.left), PxToDp(clientRc.bottom - clientRc.top));
    LayoutEditControls();
    InitD2D();
    SyncEditsFromConfig();
    RebuildWidgets();

    ::ShowWindow(hwnd_, SW_SHOWNORMAL);
    ::UpdateWindow(hwnd_);
    Logger::Info(L"Responsive Direct2D SettingsDialog created on demand");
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

constexpr float kPanelHeaderDp = 38.0f;
constexpr float kTopModeBarDp = 52.0f;

bool SettingsDialog::IsPanelCollapsed(int panelId) const {
    AppConfig cfg = configManager_.GetConfigCopy();
    const auto& col = cfg.global.panelCollapsedIds;
    return std::find(col.begin(), col.end(), panelId) != col.end();
}

float SettingsDialog::GetPanelExpandedHeightDp(int panelId, const AppConfig& cfg, float colW) const {
    constexpr float kInPad = 16.0f;
    float cW = colW - 2.0f * kInPad;
    bool adv = cfg.global.advancedSettingsMode;
    switch (panelId) {
        case 1: return adv ? 360.0f : 152.0f;
        case 2: {
            float chipX = 0.0f;
            float chipY = 48.0f;
            constexpr float kChipH = 28.0f;
            for (const auto& b : cfg.boxes) {
                std::wstring wName = PathUtils::Utf8ToWide(b.name);
                if (wName.size() > 10) wName = wName.substr(0, 9) + L"…";
                float chipW = std::clamp(38.0f + static_cast<float>(wName.size()) * 13.0f, 76.0f, 148.0f);
                if (chipX + chipW > cW + 1.0f) {
                    chipX = 0.0f;
                    chipY += kChipH + 8.0f;
                }
                chipX += chipW + 8.0f;
            }
            float chipsBottom = cfg.boxes.empty() ? 48.0f : (chipY + kChipH);
            float btnRowY = chipsBottom + 10.0f;
            float shapeRowY = btnRowY + 38.0f;
            float matRowY = shapeRowY + 36.0f;
            float expRowY = matRowY + 36.0f;
            float dirRowY = expRowY + 36.0f;
            float alignRowY = dirRowY + 36.0f;
            float backupRowY = alignRowY + 40.0f;
            float saveLayoutRowY = backupRowY + 36.0f;
            return saveLayoutRowY + 30.0f + 16.0f;
        }
        case 3: return adv ? 190.0f : 108.0f;
        case 4: return adv ? 272.0f : 168.0f;
        case 5: return adv ? 256.0f : 154.0f;
        case 6: return 256.0f;
        default: return 200.0f;
    }
}

void SettingsDialog::RecalculateLayout(float clientW, float clientH) {
    clientW_dp_ = std::max(kMinWinWidthDp, clientW);
    clientH_dp_ = std::max(kMinWinHeightDp, clientH);

    constexpr float kOuterPad = 16.0f;
    constexpr float kColGap = 14.0f;
    constexpr float kCardGap = 12.0f;

    float colW = (clientW_dp_ - 2.0f * kOuterPad - kColGap) * 0.5f;
    float leftX = kOuterPad;
    float rightX = kOuterPad + colW + kColGap;

    AppConfig cfg = configManager_.GetConfigCopy();
    bool adv = cfg.global.advancedSettingsMode;
    auto isCollapsed = [&](int pid) {
        const auto& c = cfg.global.panelCollapsedIds;
        return std::find(c.begin(), c.end(), pid) != c.end();
    };
    auto isPanelVisible = [&](int pid) {
        return adv || (pid >= 1 && pid <= 5);
    };
    auto panelH = [&](int pid) {
        return isCollapsed(pid) ? kPanelHeaderDp : GetPanelExpandedHeightDp(pid, cfg, colW);
    };

    float leftTotalH = kTopModeBarDp;
    int visLeft = 0;
    for (int pid : cfg.global.panelLeftOrder) {
        if (!isPanelVisible(pid)) continue;
        if (visLeft > 0) leftTotalH += kCardGap;
        leftTotalH += panelH(pid);
        ++visLeft;
    }
    leftTotalH += kOuterPad;

    float rightTotalH = kTopModeBarDp;
    int visRight = 0;
    for (int pid : cfg.global.panelRightOrder) {
        if (!isPanelVisible(pid)) continue;
        if (visRight > 0) rightTotalH += kCardGap;
        rightTotalH += panelH(pid);
        ++visRight;
    }
    rightTotalH += kOuterPad;

    float maxContentH = std::max(leftTotalH, rightTotalH);
    maxScrollY_dp_ = std::max(0.0f, maxContentH - clientH_dp_);
    scrollY_dp_ = std::clamp(scrollY_dp_, 0.0f, maxScrollY_dp_);

    auto assignRect = [&](int pid, const D2D1_RECT_F& r) {
        switch (pid) {
            case 1: card1_ = r; break;
            case 2: card2_ = r; break;
            case 3: card3_ = r; break;
            case 4: card4_ = r; break;
            case 5: card5_ = r; break;
            case 6: card6_ = r; break;
            default: break;
        }
    };
    card6_ = D2D1_RECT_F{};

    float yL = kTopModeBarDp - scrollY_dp_;
    for (int pid : cfg.global.panelLeftOrder) {
        if (!isPanelVisible(pid)) continue;
        float h = panelH(pid);
        assignRect(pid, D2D1::RectF(leftX, yL, leftX + colW, yL + h));
        yL += h + kCardGap;
    }

    float yR = kTopModeBarDp - scrollY_dp_;
    for (int pid : cfg.global.panelRightOrder) {
        if (!isPanelVisible(pid)) continue;
        float h = panelH(pid);
        assignRect(pid, D2D1::RectF(rightX, yR, rightX + colW, yR + h));
        yR += h + kCardGap;
    }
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
    constexpr float kInPad = 16.0f;
    float c1InX = card1_.left + kInPad;
    float c1InW = (card1_.right - card1_.left) - 2.0f * kInPad;
    float hotkeyW = std::max(110.0f, c1InW - 92.0f - 82.0f);

    float c4InX = card4_.left + kInPad;
    float c4InW = (card4_.right - card4_.left) - 2.0f * kInPad;
    float rgbEditX = c4InX + c4InW - 50.0f;

    AppConfig cfg = configManager_.GetConfigCopy();
    bool adv = cfg.global.advancedSettingsMode;
    bool p1Visible = !IsPanelCollapsed(1) && (card1_.top + 82.0f >= kTopModeBarDp - 4.0f) && (card1_.top + 102.0f <= clientH_dp_ - 4.0f);
    bool p4Collapsed = IsPanelCollapsed(4);

    auto syncVis = [](HWND h, bool vis) {
        if (h) ::ShowWindow(h, vis ? SW_SHOWNOACTIVATE : SW_HIDE);
    };
    syncVis(edtHotkey_, p1Visible);
    float hexTop = adv ? (card4_.top + 84.0f) : (card4_.top + 48.0f);
    syncVis(edtHex_, !p4Collapsed && (hexTop >= kTopModeBarDp - 4.0f) && (hexTop + 20.0f <= clientH_dp_ - 4.0f));
    syncVis(edtR_, adv && !p4Collapsed && (card4_.top + 122.0f >= kTopModeBarDp - 4.0f) && (card4_.top + 142.0f <= clientH_dp_ - 4.0f));
    syncVis(edtG_, adv && !p4Collapsed && (card4_.top + 154.0f >= kTopModeBarDp - 4.0f) && (card4_.top + 174.0f <= clientH_dp_ - 4.0f));
    syncVis(edtB_, adv && !p4Collapsed && (card4_.top + 186.0f >= kTopModeBarDp - 4.0f) && (card4_.top + 206.0f <= clientH_dp_ - 4.0f));

    HDWP hdwp = ::BeginDeferWindowPos(5);
    if (hdwp) {
        if (edtHotkey_) {
            ::DeferWindowPos(hdwp, edtHotkey_, nullptr,
                             DpToPx(c1InX + 92.0f), DpToPx(card1_.top + 82.0f),
                             DpToPx(hotkeyW), DpToPx(20.0f), SWP_NOZORDER | SWP_NOACTIVATE);
        }
        if (edtHex_) {
            ::DeferWindowPos(hdwp, edtHex_, nullptr,
                             DpToPx(c4InX + 86.0f), DpToPx(hexTop),
                             DpToPx(90.0f), DpToPx(20.0f), SWP_NOZORDER | SWP_NOACTIVATE);
        }
        if (edtR_) {
            ::DeferWindowPos(hdwp, edtR_, nullptr,
                             DpToPx(rgbEditX), DpToPx(card4_.top + 122.0f),
                             DpToPx(46.0f), DpToPx(20.0f), SWP_NOZORDER | SWP_NOACTIVATE);
        }
        if (edtG_) {
            ::DeferWindowPos(hdwp, edtG_, nullptr,
                             DpToPx(rgbEditX), DpToPx(card4_.top + 154.0f),
                             DpToPx(46.0f), DpToPx(20.0f), SWP_NOZORDER | SWP_NOACTIVATE);
        }
        if (edtB_) {
            ::DeferWindowPos(hdwp, edtB_, nullptr,
                             DpToPx(rgbEditX), DpToPx(card4_.top + 186.0f),
                             DpToPx(46.0f), DpToPx(20.0f), SWP_NOZORDER | SWP_NOACTIVATE);
        }
        ::EndDeferWindowPos(hdwp);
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

    auto addSegRow = [&](float startX, float y, float totalW, float h, float gap,
                         const std::vector<std::tuple<int, std::wstring, bool>>& items) {
        int count = static_cast<int>(items.size());
        if (count <= 0) return;
        float btnW = (totalW - gap * static_cast<float>(count - 1)) / static_cast<float>(count);
        for (int i = 0; i < count; ++i) {
            add(std::get<0>(items[i]), WidgetKind::SegButton,
                startX + static_cast<float>(i) * (btnW + gap), y, btnW, h,
                std::get<1>(items[i]), std::get<2>(items[i]));
        }
    };

    constexpr float kInPad = 16.0f;
    bool adv = cfg.global.advancedSettingsMode;

    // Top mode switcher bar + language switcher bar
    float modeW = std::max(260.0f, clientW_dp_ - 32.0f - 248.0f);
    addSegRow(16.0f, 12.0f, modeW, 30.0f, 6.0f, {
        {kW_ModeSimple, Tr("mode.simple"), !adv},
        {kW_ModeAdvanced, Tr("mode.advanced"), adv}
    });
    const std::string& curLang = cfg.global.language;
    addSegRow(16.0f + modeW + 12.0f, 12.0f, 236.0f, 30.0f, 4.0f, {
        {kW_LangZh, Tr("lang.zh"), curLang != "en-US" && curLang != "es-ES"},
        {kW_LangEn, Tr("lang.en"), curLang == "en-US"},
        {kW_LangEs, Tr("lang.es"), curLang == "es-ES"}
    });

    // ==================== Card 1: 交互、快捷键与动画 ====================
    if (!IsPanelCollapsed(1)) {
        float c1X = card1_.left + kInPad;
        float c1W = (card1_.right - card1_.left) - 2.0f * kInPad;
        float c1Top = card1_.top;

        add(kW_ToggleHotkey, WidgetKind::Toggle, c1X, c1Top + 46.0f, 240.0f, 24.0f, Tr("p1.enable_hotkey"), false, cfg.global.enableGlobalHotkey);
        add(kW_ApplyHotkey, WidgetKind::PrimaryButton, c1X + c1W - 76.0f, c1Top + 78.0f, 76.0f, 28.0f, Tr("p1.apply"));

        if (adv) {
            addSegRow(c1X + 86.0f, c1Top + 118.0f, c1W - 86.0f, 28.0f, 4.0f, {
                {kW_TrigClick, Tr("p1.click_expand"), cfg.global.triggerMode != "hover"},
                {kW_TrigHover, Tr("p1.hover_expand"), cfg.global.triggerMode == "hover"}
            });

            const std::string& e = cfg.global.animEasing;
            bool isNone = (e == "none");
            bool isLinear = (e == "linear");
            bool isBack = (e == "out-back" || e == "spring");
            bool isInOut = (e == "ease-in-out");
            bool isOut = (!isNone && !isLinear && !isBack && !isInOut);

            addSegRow(c1X + 86.0f, c1Top + 156.0f, c1W - 86.0f, 28.0f, 3.0f, {
                {kW_EaseOut, Tr("p1.ease_out"), isOut},
                {kW_EaseInOut, Tr("p1.ease_in_out"), isInOut},
                {kW_EaseSpring, Tr("p1.ease_back"), isBack},
                {kW_EaseLinear, Tr("p1.ease_linear"), isLinear},
                {kW_EaseNone, Tr("p1.ease_none"), isNone}
            });

            addSegRow(c1X + 86.0f, c1Top + 210.0f, c1W - 154.0f, 24.0f, 3.0f, {
                {kW_DurFast, Tr("p1.dur_fast"), cfg.global.animDurationMs == 120},
                {kW_DurStd, Tr("p1.dur_std"), cfg.global.animDurationMs == 180},
                {kW_DurSmooth, Tr("p1.dur_smooth"), cfg.global.animDurationMs == 260}
            });

            addSlider(kW_SldAnimDur, c1X, c1Top + 240.0f, c1W, 60, 600, cfg.global.animDurationMs, isNone);
            bool isHover = (cfg.global.triggerMode == "hover");
            addSlider(kW_SldHoverDelay, c1X, c1Top + 288.0f, c1W, 50, 600, cfg.global.hoverDelayMs, !isHover);

            add(kW_ToggleLockPos, WidgetKind::Toggle, c1X, c1Top + 322.0f, c1W * 0.52f, 24.0f, Tr("p1.lock_pos"), false, cfg.global.lockPosition);
            add(kW_ToggleAutoStart, WidgetKind::Toggle, c1X + c1W * 0.54f, c1Top + 322.0f, c1W * 0.46f, 24.0f, Tr("p1.autostart"), false, IsAutoStartEnabled());
        } else {
            add(kW_ToggleAutoStart, WidgetKind::Toggle, c1X, c1Top + 114.0f, c1W * 0.6f, 24.0f, Tr("p1.autostart"), false, IsAutoStartEnabled());
        }
    }

    // ==================== Card 2: 盒子管理、形态与材质 ====================
    if (!IsPanelCollapsed(2)) {
        float c2X = card2_.left + kInPad;
        float c2W = (card2_.right - card2_.left) - 2.0f * kInPad;
        float c2Top = card2_.top;

        add(kW_ApplyAll, WidgetKind::Button, c2X + c2W - 266.0f, c2Top + 8.0f, 118.0f, 26.0f, Tr("p2.apply_all"));
        add(kW_SaveLayout, WidgetKind::PrimaryButton, c2X + c2W - 142.0f, c2Top + 8.0f, 126.0f, 26.0f, Tr("p2.save_layout"));

        // Flex-wrap Box Chips
        float chipX = c2X;
        float chipY = c2Top + 48.0f;
        constexpr float kChipH = 28.0f;
        for (int i = 0; i < static_cast<int>(cfg.boxes.size()); ++i) {
            const auto& b = cfg.boxes[i];
            std::wstring wName = PathUtils::Utf8ToWide(b.name);
            if (wName.size() > 10) wName = wName.substr(0, 9) + L"…";
            float chipW = std::clamp(38.0f + static_cast<float>(wName.size()) * 13.0f, 76.0f, 148.0f);
            if (chipX + chipW > c2X + c2W + 1.0f) {
                chipX = c2X;
                chipY += kChipH + 8.0f;
            }
            Widget cw;
            cw.id = kW_BoxChipBase + i;
            cw.kind = WidgetKind::BoxChip;
            cw.rect = D2D1::RectF(chipX, chipY, chipX + chipW, chipY + kChipH);
            cw.label = wName;
            cw.active = (b.id == selectedBoxId_);
            cw.dotColor = HexToD2D(b.accentColor, 1.0f);
            cw.extraId = b.id;
            widgets_.push_back(std::move(cw));
            chipX += chipW + 8.0f;
        }
        chipsBottomY_ = cfg.boxes.empty() ? (c2Top + 48.0f) : (chipY + kChipH);

        float btnRowY = chipsBottomY_ + 10.0f;
        float btn4W = (c2W - 24.0f) / 4.0f;
        add(kW_NewBox, WidgetKind::PrimaryButton, c2X, btnRowY, btn4W, 28.0f, Tr("p2.new_box"));
        add(kW_RenameBox, WidgetKind::Button, c2X + btn4W + 8.0f, btnRowY, btn4W, 28.0f, Tr("p2.rename"));
        add(kW_CenterBox, WidgetKind::Button, c2X + (btn4W + 8.0f) * 2.0f, btnRowY, btn4W, 28.0f, Tr("p2.center_box"));
        add(kW_DeleteBox, WidgetKind::DangerButton, c2X + (btn4W + 8.0f) * 3.0f, btnRowY, btn4W, 28.0f, Tr("p2.delete_box"));

        if (box != nullptr) {
            float shapeRowY = btnRowY + 38.0f;
            float matRowY = shapeRowY + 36.0f;
            float expRowY = matRowY + 36.0f;
            float dirRowY = expRowY + 36.0f;
            float alignRowY = dirRowY + 36.0f;
            float backupRowY = alignRowY + 40.0f;
            float segX = c2X + 88.0f;
            float segW = c2W - 88.0f;

            addSegRow(segX, shapeRowY, segW, 28.0f, 4.0f, {
                {kW_ShapeLine, Tr("p2.shape_line"), box->shape == "line"},
                {kW_Shape1x1, Tr("p2.shape_1x1"), box->shape == "1x1"},
                {kW_Shape2x1, Tr("p2.shape_2x1"), box->shape == "2x1"},
                {kW_Shape2x2, Tr("p2.shape_2x2"), box->shape == "2x2"}
            });
            addSegRow(segX, matRowY, segW, 28.0f, 4.0f, {
                {kW_MatGlass, Tr("p2.mat_glass"), box->material == "glass"},
                {kW_MatGhost, Tr("p2.mat_ghost"), box->material == "ghost"},
                {kW_MatSolid, Tr("p2.mat_solid"), box->material == "solid"}
            });
            addSegRow(segX, expRowY, segW, 28.0f, 4.0f, {
                {kW_ExpGrid, Tr("p2.exp_grid"), box->expandLayout != "horizontal" && box->expandLayout != "vertical" && box->expandLayout != "radial" && box->expandLayout != "honeycomb"},
                {kW_ExpHoriz, Tr("p2.exp_horiz"), box->expandLayout == "horizontal"},
                {kW_ExpVert, Tr("p2.exp_vert"), box->expandLayout == "vertical"},
                {kW_ExpRadial, Tr("p2.exp_radial"), box->expandLayout == "radial"},
                {kW_ExpHoneycomb, Tr("p2.exp_honeycomb"), box->expandLayout == "honeycomb"}
            });
            addSegRow(segX, dirRowY, segW, 28.0f, 4.0f, {
                {kW_DirAuto, Tr("p2.dir_auto"), box->expandDirection != "left" && box->expandDirection != "right" && box->expandDirection != "up" && box->expandDirection != "down"},
                {kW_DirLeft, Tr("p2.dir_left"), box->expandDirection == "left"},
                {kW_DirRight, Tr("p2.dir_right"), box->expandDirection == "right"},
                {kW_DirUp, Tr("p2.dir_up"), box->expandDirection == "up"},
                {kW_DirDown, Tr("p2.dir_down"), box->expandDirection == "down"}
            });
            addSegRow(segX, alignRowY, segW, 28.0f, 4.0f, {
                {kW_AlignStart, Tr("p2.align_start"), box->contentAlign != "end" && box->contentAlign != "auto"},
                {kW_AlignEnd, Tr("p2.align_end"), box->contentAlign == "end"},
                {kW_AlignAuto, Tr("p2.align_auto"), box->contentAlign == "auto"}
            });

            float btn3W = (c2W - 16.0f) / 3.0f;
            float saveLayoutRowY = backupRowY + 36.0f;
            add(kW_ExportConfig, WidgetKind::Button, c2X, backupRowY, btn3W, 28.0f, Tr("p2.export"));
            add(kW_ImportConfig, WidgetKind::Button, c2X + btn3W + 8.0f, backupRowY, btn3W, 28.0f, Tr("p2.import"));
            add(kW_RestoreHistory, WidgetKind::Button, c2X + (btn3W + 8.0f) * 2.0f, backupRowY, btn3W, 28.0f, Tr("p2.restore"));
            add(kW_SaveLayoutBackup, WidgetKind::PrimaryButton, c2X, saveLayoutRowY, c2W, 30.0f, Tr("p2.save_layout_full"));
        }
    }

    if (box != nullptr) {
        // ==================== Card 3: 字体排版 ====================
        if (!IsPanelCollapsed(3)) {
            float c3X = card3_.left + kInPad;
            float c3W = (card3_.right - card3_.left) - 2.0f * kInPad;
            float c3Top = card3_.top;

            if (adv) {
                add(kW_ImportFont, WidgetKind::PrimaryButton, c3X + c3W - 148.0f, c3Top + 8.0f, 132.0f, 26.0f, Tr("p3.import_font"));
                addSegRow(c3X + c3W - 294.0f, c3Top + 9.0f, 138.0f, 24.0f, 4.0f, {
                    {kW_FontTargetBox, Tr("p3.target_box"), fontTargetIndex_ == 0},
                    {kW_FontTargetItem, Tr("p3.target_item"), fontTargetIndex_ == 1}
                });
            } else {
                addSegRow(c3X + c3W - 156.0f, c3Top + 9.0f, 140.0f, 24.0f, 4.0f, {
                    {kW_FontTargetBox, Tr("p3.target_box"), fontTargetIndex_ == 0},
                    {kW_FontTargetItem, Tr("p3.target_item"), fontTargetIndex_ == 1}
                });
            }

            const std::string& activeFamily = (fontTargetIndex_ == 1) ? box->itemFontFamily : box->fontFamily;
            int activeSize = (fontTargetIndex_ == 1) ? box->itemFontSize : box->fontSize;
            int activeWeight = (fontTargetIndex_ == 1) ? box->itemFontWeight : box->fontWeight;
            int minFSize = (fontTargetIndex_ == 1) ? 9 : 10;
            int maxFSize = (fontTargetIndex_ == 1) ? 20 : 24;

            if (adv) {
                add(kW_FontDropdown, WidgetKind::FontDropdown, c3X + 94.0f, c3Top + 48.0f, c3W - 94.0f, 28.0f, PathUtils::Utf8ToWide(activeFamily));
                addSlider(kW_SldFontSize, c3X, c3Top + 144.0f, c3W - 186.0f, minFSize, maxFSize, activeSize);
                addSegRow(c3X + c3W - 174.0f, c3Top + 140.0f, 174.0f, 28.0f, 4.0f, {
                    {kW_Weight400, Tr("p3.weight_400"), activeWeight < 600},
                    {kW_Weight700, Tr("p3.weight_700"), activeWeight >= 600}
                });
            } else {
                addSlider(kW_SldFontSize, c3X, c3Top + 72.0f, c3W, minFSize, maxFSize, activeSize);
            }
        }

        // ==================== Card 4: 独立色彩 (RGB / HEX) ====================
        if (!IsPanelCollapsed(4)) {
            float c4X = card4_.left + kInPad;
            float c4W = (card4_.right - card4_.left) - 2.0f * kInPad;
            float c4Top = card4_.top;

            if (adv) {
                addSegRow(c4X, c4Top + 44.0f, c4W, 26.0f, 4.0f, {
                    {kW_ColorTargetBg, Tr("p4.color_bg"), colorTargetIndex_ == 0},
                    {kW_ColorTargetText, Tr("p4.color_text"), colorTargetIndex_ == 1},
                    {kW_ColorTargetAcc, Tr("p4.color_acc"), colorTargetIndex_ == 2},
                    {kW_ColorTargetBorder, Tr("p4.color_border"), colorTargetIndex_ == 3}
                });

                Widget sw;
                sw.id = kW_None;
                sw.kind = WidgetKind::ColorSwatch;
                sw.rect = D2D1::RectF(c4X + 188.0f, c4Top + 82.0f, c4X + 220.0f, c4Top + 106.0f);
                sw.dotColor = HexToD2D(GetActiveColorField(*box), 1.0f);
                widgets_.push_back(std::move(sw));
                add(kW_ChooseColor, WidgetKind::Button, c4X + 232.0f, c4Top + 80.0f, 100.0f, 28.0f, Tr("p4.picker"));

                int r = 28, g = 32, b = 40;
                ParseHexRgb(GetActiveColorField(*box), r, g, b);
                float rgbSliderW = c4W - 28.0f - 64.0f;
                addSlider(kW_SldR, c4X + 28.0f, c4Top + 122.0f, rgbSliderW, 0, 255, r);
                addSlider(kW_SldG, c4X + 28.0f, c4Top + 154.0f, rgbSliderW, 0, 255, g);
                addSlider(kW_SldB, c4X + 28.0f, c4Top + 186.0f, rgbSliderW, 0, 255, b);

                addSlider(kW_SldBgAlpha, c4X, c4Top + 236.0f, c4W, 10, 100, static_cast<int>(box->bgAlpha * 100.0 + 0.5));
            } else {
                Widget sw;
                sw.id = kW_None;
                sw.kind = WidgetKind::ColorSwatch;
                sw.rect = D2D1::RectF(c4X + 188.0f, c4Top + 46.0f, c4X + 220.0f, c4Top + 70.0f);
                sw.dotColor = HexToD2D(GetActiveColorField(*box), 1.0f);
                widgets_.push_back(std::move(sw));
                add(kW_ChooseColor, WidgetKind::Button, c4X + 232.0f, c4Top + 44.0f, 100.0f, 28.0f, Tr("p4.picker"));
                addSlider(kW_SldBgAlpha, c4X, c4Top + 114.0f, c4W, 10, 100, static_cast<int>(box->bgAlpha * 100.0 + 0.5));
            }
        }

        // ==================== Card 5: 边框、圆角与几何参数 ====================
        if (!IsPanelCollapsed(5)) {
            float c5X = card5_.left + kInPad;
            float c5W = (card5_.right - card5_.left) - 2.0f * kInPad;
            float c5Top = card5_.top;
            float subW = (c5W - 16.0f) * 0.5f;
            float col2X = c5X + subW + 16.0f;

            addSlider(kW_SldBoxWidth, c5X, c5Top + 66.0f, subW, 60, 600, box->width);
            addSlider(kW_SldBoxHeight, col2X, c5Top + 66.0f, subW, 32, 450, box->height);
            if (adv) {
                addSlider(kW_SldBorderWidth, c5X, c5Top + 118.0f, subW, 0, 30, static_cast<int>(box->borderWidth * 10.0 + 0.5));
                addSlider(kW_SldGridAlpha, col2X, c5Top + 118.0f, subW, 0, 50, static_cast<int>(box->gridBorderAlpha * 100.0 + 0.5));
                addSlider(kW_SldBorderRadius, c5X, c5Top + 170.0f, subW, 0, 99, box->borderRadius);
                addSlider(kW_SldDotSize, col2X, c5Top + 170.0f, subW, 4, 16, box->dotSize);
                addSlider(kW_SldIconRadius, c5X, c5Top + 220.0f, c5W, 2, 20, box->iconRadius);
            } else {
                addSlider(kW_SldBorderRadius, c5X, c5Top + 118.0f, c5W, 0, 99, box->borderRadius);
            }
        }

        // ==================== Card 6: 盒模型与微调 (CSS Box Model) ====================
        if (adv && !IsPanelCollapsed(6)) {
            float c6X = card6_.left + kInPad;
            float c6W = (card6_.right - card6_.left) - 2.0f * kInPad;
            float c6Top = card6_.top;
            float subW = (c6W - 16.0f) * 0.5f;
            float col2X = c6X + subW + 16.0f;

            addSlider(kW_SldPadTop, c6X, c6Top + 66.0f, subW, 0, 48, box->paddingTop);
            addSlider(kW_SldPadBottom, col2X, c6Top + 66.0f, subW, 0, 48, box->paddingBottom);
            addSlider(kW_SldPadLeft, c6X, c6Top + 118.0f, subW, 0, 48, box->paddingLeft);
            addSlider(kW_SldPadRight, col2X, c6Top + 118.0f, subW, 0, 48, box->paddingRight);
            addSlider(kW_SldHeaderGap, c6X, c6Top + 170.0f, subW, 0, 40, box->headerGap);
            addSlider(kW_SldHeaderOffsetX, col2X, c6Top + 170.0f, subW, -80, 80, box->headerOffsetX);
            addSlider(kW_SldItemGap, c6X, c6Top + 220.0f, c6W, 0, 32, box->itemGap);
        }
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
                             DWRITE_FONT_STRETCH_NORMAL, 15.0f, L"zh-CN", &hdrFmt);
    dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                             DWRITE_FONT_STRETCH_NORMAL, 13.5f, L"zh-CN", &labelFmt);
    dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_FONT_STYLE_NORMAL,
                             DWRITE_FONT_STRETCH_NORMAL, 12.5f, L"zh-CN", &btnFmt);
    dwrite->CreateTextFormat(L"Consolas", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL,
                             DWRITE_FONT_STRETCH_NORMAL, 13.5f, L"en-US", &numFmt);

    auto setupTrim = [&](IDWriteTextFormat* fmt) {
        if (!fmt) return;
        fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        ComPtr<IDWriteInlineObject> ellipsis;
        dwrite->CreateEllipsisTrimmingSign(fmt, &ellipsis);
        fmt->SetTrimming(&trim, ellipsis.Get());
    };
    setupTrim(hdrFmt.Get());
    setupTrim(labelFmt.Get());
    setupTrim(btnFmt.Get());

    auto drawCard = [&](int panelId, const D2D1_RECT_F& r, const wchar_t* title) {
        bool collapsed = IsPanelCollapsed(panelId);
        D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(r, 12.0f, 12.0f);
        renderTarget_->FillRoundedRectangle(rr, cardBg.Get());

        D2D1_ROUNDED_RECT hdrBand = D2D1::RoundedRect(
            D2D1::RectF(r.left + 1.0f, r.top + 1.0f, r.right - 1.0f, r.top + 37.0f), 11.0f, 11.0f);
        renderTarget_->FillRoundedRectangle(hdrBand, cardHeaderBg.Get());

        renderTarget_->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(r.left + 12.0f, r.top + 11.0f, r.left + 15.0f, r.top + 27.0f), 1.5f, 1.5f),
            accentBrush.Get());

        renderTarget_->DrawRoundedRectangle(rr, cardBorder.Get(), 1.0f);

        // Collapse chevron (▼ / ▶)
        const wchar_t* chevron = collapsed ? L"▶" : L"▼";
        if (btnFmt) {
            btnFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            btnFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            renderTarget_->DrawTextW(chevron, 1, btnFmt.Get(),
                                     D2D1::RectF(r.left + 18.0f, r.top + 4.0f, r.left + 34.0f, r.top + 36.0f),
                                     mutedBrush.Get());
        }

        if (hdrFmt) {
            hdrFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            renderTarget_->DrawTextW(title, static_cast<UINT32>(wcslen(title)), hdrFmt.Get(),
                                     D2D1::RectF(r.left + 36.0f, r.top + 4.0f, r.right - 28.0f, r.top + 36.0f),
                                     secHeaderBrush.Get());
        }

        // Blender-style 2x3 drag handle dots on right
        for (int row = 0; row < 3; ++row) {
            for (int col = 0; col < 2; ++col) {
                float dx = r.right - 20.0f + col * 5.0f;
                float dy = r.top + 13.0f + row * 6.0f;
                renderTarget_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(dx, dy), 1.3f, 1.3f), mutedBrush.Get());
            }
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

    auto drawSegTrack = [&](float x, float y, float w, float h) {
        renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x, y, x + w, y + h), 7.0f, 7.0f), segBgBrush.Get());
    };

    bool adv = cfg.global.advancedSettingsMode;
    float modeW = std::max(260.0f, clientW_dp_ - 32.0f - 248.0f);
    drawSegTrack(14.0f, 10.0f, modeW + 4.0f, 34.0f);
    drawSegTrack(14.0f + modeW + 12.0f, 10.0f, 240.0f, 34.0f);

    drawCard(1, card1_, Tr("panel.1").c_str());
    drawCard(2, card2_, Tr("panel.2").c_str());
    drawCard(3, card3_, Tr("panel.3").c_str());
    drawCard(4, card4_, Tr("panel.4").c_str());
    drawCard(5, card5_, Tr("panel.5").c_str());
    if (adv) {
        drawCard(6, card6_, Tr("panel.6").c_str());
    }

    constexpr float kInPad = 16.0f;

    // Card 1 static labels
    if (!IsPanelCollapsed(1)) {
        float c1X = card1_.left + kInPad;
        float c1W = (card1_.right - card1_.left) - 2.0f * kInPad;
        float c1Top = card1_.top;
        float hotkeyW = std::max(110.0f, c1W - 92.0f - 82.0f);

        drawText(Tr("p1.hotkey_label"), c1X, c1Top + 78.0f, 86.0f, 28.0f, labelFmt.Get(), textBrush.Get());
        drawEditFrame(c1X + 92.0f, c1Top + 82.0f, hotkeyW, 20.0f);

        if (adv) {
            drawSegTrack(c1X + 84.0f, c1Top + 116.0f, c1W - 82.0f, 32.0f);
            drawSegTrack(c1X + 84.0f, c1Top + 154.0f, c1W - 82.0f, 32.0f);
            drawSegTrack(c1X + 84.0f, c1Top + 208.0f, c1W - 150.0f, 28.0f);

            drawText(Tr("p1.expand_mode"), c1X, c1Top + 118.0f, 82.0f, 28.0f, labelFmt.Get(), textBrush.Get());
            drawText(Tr("p1.easing"), c1X, c1Top + 156.0f, 82.0f, 28.0f, labelFmt.Get(), textBrush.Get());

            std::wstring easeDesc = Tr("p1.ease_desc_out");
            if (cfg.global.animEasing == "ease-in-out") {
                easeDesc = Tr("p1.ease_desc_in_out");
            } else if (cfg.global.animEasing == "out-back" || cfg.global.animEasing == "spring") {
                easeDesc = Tr("p1.ease_desc_back");
            } else if (cfg.global.animEasing == "linear") {
                easeDesc = Tr("p1.ease_desc_linear");
            } else if (cfg.global.animEasing == "none") {
                easeDesc = Tr("p1.ease_desc_none");
            }
            drawText(easeDesc, c1X + 86.0f, c1Top + 188.0f, c1W - 86.0f, 18.0f, btnFmt.Get(), mutedBrush.Get());

            bool animOff = (cfg.global.animEasing == "none");
            drawText(Tr("p1.anim_dur"), c1X, c1Top + 210.0f, 82.0f, 24.0f, labelFmt.Get(),
                     animOff ? mutedBrush.Get() : textBrush.Get());
            drawText(animOff ? L"0 ms" : (std::to_wstring(cfg.global.animDurationMs) + L" ms"),
                     c1X + c1W - 64.0f, c1Top + 210.0f, 64.0f, 24.0f,
                     numFmt.Get(), animOff ? mutedBrush.Get() : valueBrush.Get(), DWRITE_TEXT_ALIGNMENT_TRAILING);

            drawText(Tr("p1.hover_delay"), c1X, c1Top + 266.0f, 160.0f, 20.0f, labelFmt.Get(),
                     cfg.global.triggerMode == "hover" ? textBrush.Get() : mutedBrush.Get());
            drawText(std::to_wstring(cfg.global.hoverDelayMs) + L" ms", c1X + c1W - 106.0f, c1Top + 266.0f, 106.0f, 20.0f,
                     numFmt.Get(), cfg.global.triggerMode == "hover" ? valueBrush.Get() : mutedBrush.Get(), DWRITE_TEXT_ALIGNMENT_TRAILING);
        }
    }

    // Card 2 static labels
    if (!IsPanelCollapsed(2)) {
        float c2X = card2_.left + kInPad;
        float c2W = (card2_.right - card2_.left) - 2.0f * kInPad;
        float btnRowY = chipsBottomY_ + 10.0f;
        float shapeRowY = btnRowY + 38.0f;
        float matRowY = shapeRowY + 36.0f;
        float expRowY = matRowY + 36.0f;
        float dirRowY = expRowY + 36.0f;
        float alignRowY = dirRowY + 36.0f;

        drawSegTrack(c2X + 86.0f, shapeRowY - 2.0f, c2W - 84.0f, 32.0f);
        drawSegTrack(c2X + 86.0f, matRowY - 2.0f, c2W - 84.0f, 32.0f);
        drawSegTrack(c2X + 86.0f, expRowY - 2.0f, c2W - 84.0f, 32.0f);
        drawSegTrack(c2X + 86.0f, dirRowY - 2.0f, c2W - 84.0f, 32.0f);
        drawSegTrack(c2X + 86.0f, alignRowY - 2.0f, c2W - 84.0f, 32.0f);
        drawText(Tr("p2.shape"), c2X, shapeRowY, 84.0f, 28.0f, labelFmt.Get(), textBrush.Get());
        drawText(Tr("p2.material"), c2X, matRowY, 84.0f, 28.0f, labelFmt.Get(), textBrush.Get());
        drawText(Tr("p2.expand_layout"), c2X, expRowY, 84.0f, 28.0f, labelFmt.Get(), textBrush.Get());
        drawText(Tr("p2.expand_dir"), c2X, dirRowY, 84.0f, 28.0f, labelFmt.Get(), textBrush.Get());
        drawText(Tr("p2.content_align"), c2X, alignRowY, 84.0f, 28.0f, labelFmt.Get(), textBrush.Get());
    }

    if (box != nullptr) {
        // Card 3 static labels
        if (!IsPanelCollapsed(3)) {
            float c3X = card3_.left + kInPad;
            float c3W = (card3_.right - card3_.left) - 2.0f * kInPad;
            float c3Top = card3_.top;
            int activeSize = (fontTargetIndex_ == 1) ? box->itemFontSize : box->fontSize;

            if (adv) {
                drawSegTrack(c3X + c3W - 296.0f, c3Top + 7.0f, 142.0f, 28.0f);
                drawSegTrack(c3X + c3W - 176.0f, c3Top + 138.0f, 178.0f, 32.0f);

                const std::string& activeCustomFont = (fontTargetIndex_ == 1) ? box->itemCustomFontFile : box->customFontFile;
                drawText(Tr("p3.sys_font"), c3X, c3Top + 48.0f, 90.0f, 28.0f, labelFmt.Get(), textBrush.Get());
                drawText(Tr("p3.ext_font"), c3X, c3Top + 84.0f, 118.0f, 22.0f, labelFmt.Get(), mutedBrush.Get());
                std::wstring customFontDisp = activeCustomFont.empty() ? Tr("p3.using_sys_font") : PathUtils::Utf8ToWide(activeCustomFont);
                drawText(customFontDisp, c3X + 122.0f, c3Top + 84.0f, c3W - 122.0f, 22.0f, btnFmt.Get(),
                         activeCustomFont.empty() ? mutedBrush.Get() : secHeaderBrush.Get());
                drawText(Tr("p3.font_size") + L" " + std::to_wstring(activeSize) + L" dp", c3X, c3Top + 118.0f, 220.0f, 20.0f, labelFmt.Get(), textBrush.Get());
            } else {
                drawSegTrack(c3X + c3W - 158.0f, c3Top + 7.0f, 144.0f, 28.0f);
                drawText(Tr("p3.font_size") + L" " + std::to_wstring(activeSize) + L" dp", c3X, c3Top + 48.0f, 220.0f, 20.0f, labelFmt.Get(), textBrush.Get());
            }
        }

        // Card 4 static labels
        if (!IsPanelCollapsed(4)) {
            float c4X = card4_.left + kInPad;
            float c4W = (card4_.right - card4_.left) - 2.0f * kInPad;
            float c4Top = card4_.top;
            float rgbEditX = c4X + c4W - 50.0f;

            if (adv) {
                drawSegTrack(c4X - 2.0f, c4Top + 42.0f, c4W + 4.0f, 30.0f);
                drawText(Tr("p4.hex_label"), c4X, c4Top + 80.0f, 80.0f, 28.0f, labelFmt.Get(), textBrush.Get());
                drawEditFrame(c4X + 86.0f, c4Top + 84.0f, 90.0f, 20.0f);

                drawText(L"R", c4X + 4.0f, c4Top + 122.0f, 20.0f, 20.0f, numFmt.Get(), mutedBrush.Get());
                drawEditFrame(rgbEditX, c4Top + 122.0f, 46.0f, 20.0f);
                drawText(L"G", c4X + 4.0f, c4Top + 154.0f, 20.0f, 20.0f, numFmt.Get(), mutedBrush.Get());
                drawEditFrame(rgbEditX, c4Top + 154.0f, 46.0f, 20.0f);
                drawText(L"B", c4X + 4.0f, c4Top + 186.0f, 20.0f, 20.0f, numFmt.Get(), mutedBrush.Get());
                drawEditFrame(rgbEditX, c4Top + 186.0f, 46.0f, 20.0f);

                drawText(Tr("p4.bg_alpha"), c4X, c4Top + 216.0f, 160.0f, 20.0f, labelFmt.Get(), textBrush.Get());
                drawText(std::to_wstring(static_cast<int>(box->bgAlpha * 100.0 + 0.5)) + L"%",
                         c4X + c4W - 104.0f, c4Top + 216.0f, 104.0f, 20.0f,
                         numFmt.Get(), valueBrush.Get(), DWRITE_TEXT_ALIGNMENT_TRAILING);
            } else {
                drawText(Tr("p4.hex_label"), c4X, c4Top + 44.0f, 80.0f, 28.0f, labelFmt.Get(), textBrush.Get());
                drawEditFrame(c4X + 86.0f, c4Top + 48.0f, 90.0f, 20.0f);
                drawText(Tr("p4.bg_alpha"), c4X, c4Top + 90.0f, 160.0f, 20.0f, labelFmt.Get(), textBrush.Get());
                drawText(std::to_wstring(static_cast<int>(box->bgAlpha * 100.0 + 0.5)) + L"%",
                         c4X + c4W - 104.0f, c4Top + 90.0f, 104.0f, 20.0f,
                         numFmt.Get(), valueBrush.Get(), DWRITE_TEXT_ALIGNMENT_TRAILING);
            }
        }

        // Card 5 static labels
        if (!IsPanelCollapsed(5)) {
            float c5X = card5_.left + kInPad;
            float c5W = (card5_.right - card5_.left) - 2.0f * kInPad;
            float c5Top = card5_.top;
            float subW = (c5W - 16.0f) * 0.5f;
            float col2X = c5X + subW + 16.0f;

            drawText(Tr("p5.width"), c5X, c5Top + 46.0f, subW - 68.0f, 20.0f, labelFmt.Get(), textBrush.Get());
            drawText(std::to_wstring(box->width) + L" dp", c5X + subW - 70.0f, c5Top + 46.0f, 70.0f, 20.0f,
                     numFmt.Get(), valueBrush.Get(), DWRITE_TEXT_ALIGNMENT_TRAILING);

            drawText(Tr("p5.height"), col2X, c5Top + 46.0f, subW - 68.0f, 20.0f, labelFmt.Get(), textBrush.Get());
            drawText(std::to_wstring(box->height) + L" dp", col2X + subW - 70.0f, c5Top + 46.0f, 70.0f, 20.0f,
                     numFmt.Get(), valueBrush.Get(), DWRITE_TEXT_ALIGNMENT_TRAILING);

            if (adv) {
                wchar_t bwBuf[32]{};
                swprintf_s(bwBuf, L"%.1f dp", box->borderWidth);
                drawText(Tr("p5.border_w"), c5X, c5Top + 98.0f, subW - 68.0f, 20.0f, labelFmt.Get(), textBrush.Get());
                drawText(bwBuf, c5X + subW - 70.0f, c5Top + 98.0f, 70.0f, 20.0f,
                         numFmt.Get(), valueBrush.Get(), DWRITE_TEXT_ALIGNMENT_TRAILING);

                drawText(Tr("p5.grid_alpha"), col2X, c5Top + 98.0f, subW - 68.0f, 20.0f, labelFmt.Get(), textBrush.Get());
                drawText(std::to_wstring(static_cast<int>(box->gridBorderAlpha * 100.0 + 0.5)) + L"%",
                         col2X + subW - 70.0f, c5Top + 98.0f, 70.0f, 20.0f,
                         numFmt.Get(), valueBrush.Get(), DWRITE_TEXT_ALIGNMENT_TRAILING);

                drawText(Tr("p5.border_r"), c5X, c5Top + 150.0f, subW - 68.0f, 20.0f, labelFmt.Get(), textBrush.Get());
                drawText(std::to_wstring(box->borderRadius) + L" dp", c5X + subW - 70.0f, c5Top + 150.0f, 70.0f, 20.0f,
                         numFmt.Get(), valueBrush.Get(), DWRITE_TEXT_ALIGNMENT_TRAILING);

                drawText(Tr("p5.dot_size"), col2X, c5Top + 150.0f, subW - 68.0f, 20.0f, labelFmt.Get(), textBrush.Get());
                drawText(std::to_wstring(box->dotSize) + L" dp", col2X + subW - 70.0f, c5Top + 150.0f, 70.0f, 20.0f,
                         numFmt.Get(), valueBrush.Get(), DWRITE_TEXT_ALIGNMENT_TRAILING);

                drawText(Tr("p5.icon_r"), c5X, c5Top + 200.0f, 160.0f, 20.0f, labelFmt.Get(), textBrush.Get());
                drawText(std::to_wstring(box->iconRadius) + L" dp", c5X + c5W - 104.0f, c5Top + 200.0f, 104.0f, 20.0f,
                         numFmt.Get(), valueBrush.Get(), DWRITE_TEXT_ALIGNMENT_TRAILING);
            } else {
                drawText(Tr("p5.border_r"), c5X, c5Top + 98.0f, 160.0f, 20.0f, labelFmt.Get(), textBrush.Get());
                drawText(std::to_wstring(box->borderRadius) + L" dp", c5X + c5W - 104.0f, c5Top + 98.0f, 104.0f, 20.0f,
                         numFmt.Get(), valueBrush.Get(), DWRITE_TEXT_ALIGNMENT_TRAILING);
            }
        }

        // Card 6 static labels (CSS Box Model)
        if (adv && !IsPanelCollapsed(6)) {
            float c6X = card6_.left + kInPad;
            float c6W = (card6_.right - card6_.left) - 2.0f * kInPad;
            float c6Top = card6_.top;
            float subW = (c6W - 16.0f) * 0.5f;
            float col2X = c6X + subW + 16.0f;

            drawText(Tr("p6.pad_top"), c6X, c6Top + 46.0f, subW - 56.0f, 20.0f, labelFmt.Get(), textBrush.Get());
            drawText(std::to_wstring(box->paddingTop) + L" dp", c6X + subW - 60.0f, c6Top + 46.0f, 60.0f, 20.0f,
                     numFmt.Get(), valueBrush.Get(), DWRITE_TEXT_ALIGNMENT_TRAILING);

            drawText(Tr("p6.pad_bottom"), col2X, c6Top + 46.0f, subW - 56.0f, 20.0f, labelFmt.Get(), textBrush.Get());
            drawText(std::to_wstring(box->paddingBottom) + L" dp", col2X + subW - 60.0f, c6Top + 46.0f, 60.0f, 20.0f,
                     numFmt.Get(), valueBrush.Get(), DWRITE_TEXT_ALIGNMENT_TRAILING);

            drawText(Tr("p6.pad_left"), c6X, c6Top + 98.0f, subW - 56.0f, 20.0f, labelFmt.Get(), textBrush.Get());
            drawText(std::to_wstring(box->paddingLeft) + L" dp", c6X + subW - 60.0f, c6Top + 98.0f, 60.0f, 20.0f,
                     numFmt.Get(), valueBrush.Get(), DWRITE_TEXT_ALIGNMENT_TRAILING);

            drawText(Tr("p6.pad_right"), col2X, c6Top + 98.0f, subW - 56.0f, 20.0f, labelFmt.Get(), textBrush.Get());
            drawText(std::to_wstring(box->paddingRight) + L" dp", col2X + subW - 60.0f, c6Top + 98.0f, 60.0f, 20.0f,
                     numFmt.Get(), valueBrush.Get(), DWRITE_TEXT_ALIGNMENT_TRAILING);

            drawText(Tr("p6.hdr_gap"), c6X, c6Top + 150.0f, subW - 56.0f, 20.0f, labelFmt.Get(), textBrush.Get());
            drawText(std::to_wstring(box->headerGap) + L" dp", c6X + subW - 60.0f, c6Top + 150.0f, 60.0f, 20.0f,
                     numFmt.Get(), valueBrush.Get(), DWRITE_TEXT_ALIGNMENT_TRAILING);

            drawText(Tr("p6.hdr_offx"), col2X, c6Top + 150.0f, subW - 56.0f, 20.0f, labelFmt.Get(), textBrush.Get());
            drawText(std::to_wstring(box->headerOffsetX) + L" dp", col2X + subW - 60.0f, c6Top + 150.0f, 60.0f, 20.0f,
                     numFmt.Get(), valueBrush.Get(), DWRITE_TEXT_ALIGNMENT_TRAILING);

            drawText(Tr("p6.item_gap"), c6X, c6Top + 200.0f, 180.0f, 20.0f, labelFmt.Get(), textBrush.Get());
            drawText(std::to_wstring(box->itemGap) + L" dp", c6X + c6W - 104.0f, c6Top + 200.0f, 104.0f, 20.0f,
                     numFmt.Get(), valueBrush.Get(), DWRITE_TEXT_ALIGNMENT_TRAILING);
        }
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

    if (draggingPanel_ && pendingPanelId_ >= 1 && pendingPanelId_ <= 6) {
        constexpr float kOuterPad = 16.0f;
        constexpr float kColGap = 14.0f;
        constexpr float kCardGap = 12.0f;
        float colW = (clientW_dp_ - 2.0f * kOuterPad - kColGap) * 0.5f;
        float targetX = (dragTargetCol_ == 0) ? kOuterPad : (kOuterPad + colW + kColGap);
        const auto& colVec = (dragTargetCol_ == 0) ? cfg.global.panelLeftOrder : cfg.global.panelRightOrder;
        auto getRect = [&](int pid) -> D2D1_RECT_F {
            switch (pid) {
                case 1: return card1_;
                case 2: return card2_;
                case 3: return card3_;
                case 4: return card4_;
                case 5: return card5_;
                case 6: return card6_;
                default: return D2D1_RECT_F{};
            }
        };

        float lineY = kTopModeBarDp - scrollY_dp_;
        std::vector<int> visVec;
        for (int pid : colVec) {
            if (adv || (pid >= 1 && pid <= 5)) visVec.push_back(pid);
        }
        if (!visVec.empty()) {
            if (dragTargetIndex_ <= 0) {
                lineY = getRect(visVec.front()).top - 6.0f;
            } else if (dragTargetIndex_ >= static_cast<int>(visVec.size())) {
                lineY = getRect(visVec.back()).bottom + 6.0f;
            } else {
                lineY = getRect(visVec[dragTargetIndex_]).top - kCardGap * 0.5f;
            }
        }
        renderTarget_->DrawLine(
            D2D1::Point2F(targetX, lineY),
            D2D1::Point2F(targetX + colW, lineY),
            accentBrush.Get(), 3.0f);

        // Floating ghost preview of dragged header
        static const wchar_t* kTitles[7] = {
            L"",
            L"1. 交互、快捷键与动画",
            L"2. 盒子管理、形态与材质",
            L"3. 字体排版",
            L"4. 独立色彩 (RGB / HEX)",
            L"5. 边框、圆角与几何参数",
            L"6. 盒模型与微调 (CSS Box Model)"
        };
        float pw = std::min(colW, 280.0f);
        D2D1_ROUNDED_RECT previewRr = D2D1::RoundedRect(
            D2D1::RectF(dragCurX_ - pw * 0.5f, dragCurY_ - 18.0f, dragCurX_ + pw * 0.5f, dragCurY_ + 20.0f),
            10.0f, 10.0f);
        ComPtr<ID2D1SolidColorBrush> ghostBg;
        renderTarget_->CreateSolidColorBrush(D2D1::ColorF(0.14f, 0.22f, 0.36f, 0.85f), &ghostBg);
        renderTarget_->FillRoundedRectangle(previewRr, ghostBg.Get());
        renderTarget_->DrawRoundedRectangle(previewRr, accentBrush.Get(), 1.5f);
        if (hdrFmt) {
            hdrFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            hdrFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            renderTarget_->DrawTextW(kTitles[pendingPanelId_], static_cast<UINT32>(wcslen(kTitles[pendingPanelId_])),
                                     hdrFmt.Get(),
                                     D2D1::RectF(previewRr.rect.left + 14.0f, previewRr.rect.top, previewRr.rect.right - 14.0f, previewRr.rect.bottom),
                                     whiteBrush.Get());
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

int SettingsDialog::HitTestPanelHeader(float dpX, float dpY) const {
    AppConfig cfg = configManager_.GetConfigCopy();
    int maxId = cfg.global.advancedSettingsMode ? 6 : 5;
    const D2D1_RECT_F* rects[7] = {nullptr, &card1_, &card2_, &card3_, &card4_, &card5_, &card6_};
    for (int pid = 1; pid <= maxId; ++pid) {
        const D2D1_RECT_F& r = *rects[pid];
        if (dpX >= r.left && dpX <= r.right &&
            dpY >= r.top && dpY <= r.top + kPanelHeaderDp) {
            return pid;
        }
    }
    return 0;
}

void SettingsDialog::UpdateDragTarget(float dpX, float dpY) {
    dragCurX_ = dpX;
    dragCurY_ = dpY;
    dragTargetCol_ = (dpX < clientW_dp_ * 0.5f) ? 0 : 1;

    AppConfig cfg = configManager_.GetConfigCopy();
    bool adv = cfg.global.advancedSettingsMode;
    const auto& colVec = (dragTargetCol_ == 0) ? cfg.global.panelLeftOrder : cfg.global.panelRightOrder;
    const D2D1_RECT_F* rects[7] = {nullptr, &card1_, &card2_, &card3_, &card4_, &card5_, &card6_};

    std::vector<int> visVec;
    for (int pid : colVec) {
        if (adv || (pid >= 1 && pid <= 5)) visVec.push_back(pid);
    }

    int insertIdx = static_cast<int>(visVec.size());
    for (int i = 0; i < static_cast<int>(visVec.size()); ++i) {
        int pid = visVec[i];
        const D2D1_RECT_F& r = *rects[pid];
        float midY = (r.top + r.bottom) * 0.5f;
        if (dpY < midY) {
            insertIdx = i;
            break;
        }
    }
    dragTargetIndex_ = insertIdx;
}

void SettingsDialog::CommitPanelDrag(int panelId, int targetCol, int targetIndex) {
    if (panelId < 1 || panelId > 6) return;
    AppConfig cfg = configManager_.GetConfigCopy();
    auto& left = cfg.global.panelLeftOrder;
    auto& right = cfg.global.panelRightOrder;

    // Adjust target index if moving downward within the same column
    auto& targetVec = (targetCol == 0) ? left : right;
    auto itOldInTarget = std::find(targetVec.begin(), targetVec.end(), panelId);
    if (itOldInTarget != targetVec.end()) {
        int oldIdx = static_cast<int>(std::distance(targetVec.begin(), itOldInTarget));
        if (oldIdx < targetIndex) {
            --targetIndex;
        }
    }

    left.erase(std::remove(left.begin(), left.end(), panelId), left.end());
    right.erase(std::remove(right.begin(), right.end(), panelId), right.end());

    int clampedIdx = std::clamp(targetIndex, 0, static_cast<int>(targetVec.size()));
    targetVec.insert(targetVec.begin() + clampedIdx, panelId);

    configManager_.UpdateGlobalConfig(cfg.global);
    if (callbacks_.onGlobalChanged) callbacks_.onGlobalChanged(cfg.global, false);

    RecalculateLayout(clientW_dp_, clientH_dp_);
    LayoutEditControls();
    RebuildWidgets();
    Render();
}

void SettingsDialog::TogglePanelCollapse(int panelId) {
    if (panelId < 1 || panelId > 6) return;
    AppConfig cfg = configManager_.GetConfigCopy();
    auto& col = cfg.global.panelCollapsedIds;
    auto it = std::find(col.begin(), col.end(), panelId);
    if (it != col.end()) {
        col.erase(it);
    } else {
        col.push_back(panelId);
    }
    configManager_.UpdateGlobalConfig(cfg.global);
    if (callbacks_.onGlobalChanged) callbacks_.onGlobalChanged(cfg.global, false);

    RecalculateLayout(clientW_dp_, clientH_dp_);
    LayoutEditControls();
    RebuildWidgets();
    Render();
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
        case kW_SldFontSize:
            if (fontTargetIndex_ == 1) box->itemFontSize = newVal;
            else box->fontSize = newVal;
            break;
        case kW_SldBgAlpha: box->bgAlpha = static_cast<double>(newVal) / 100.0; break;
        case kW_SldBoxWidth: box->width = newVal; break;
        case kW_SldBoxHeight: box->height = newVal; break;
        case kW_SldBorderWidth: box->borderWidth = static_cast<double>(newVal) / 10.0; break;
        case kW_SldGridAlpha: box->gridBorderAlpha = static_cast<double>(newVal) / 100.0; break;
        case kW_SldBorderRadius: box->borderRadius = newVal; break;
        case kW_SldDotSize: box->dotSize = newVal; break;
        case kW_SldIconRadius: box->iconRadius = newVal; break;
        case kW_SldPadTop: box->paddingTop = std::clamp(newVal, 0, 48); break;
        case kW_SldPadBottom: box->paddingBottom = std::clamp(newVal, 0, 48); break;
        case kW_SldPadLeft: box->paddingLeft = std::clamp(newVal, 0, 48); break;
        case kW_SldPadRight: box->paddingRight = std::clamp(newVal, 0, 48); break;
        case kW_SldHeaderGap: box->headerGap = std::clamp(newVal, 0, 40); break;
        case kW_SldHeaderOffsetX: box->headerOffsetX = std::clamp(newVal, -80, 80); break;
        case kW_SldItemGap: box->itemGap = std::clamp(newVal, 0, 32); break;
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
            if (fontTargetIndex_ == 1) {
                box->itemFontFamily = PathUtils::WideToUtf8(sysFonts[cmd - 500]);
                box->itemCustomFontFile.clear();
            } else {
                box->fontFamily = PathUtils::WideToUtf8(sysFonts[cmd - 500]);
                box->customFontFile.clear();
            }
            configManager_.UpdateBoxConfig(*box);
            if (callbacks_.onBoxUpdated) callbacks_.onBoxUpdated(*box);
            RebuildWidgets();
            Render();
        }
    }
}

void SettingsDialog::ShowHistoryMenu(const D2D1_RECT_F& anchorDp) {
    auto snapshots = configManager_.ListHistorySnapshots();
    UniqueMenu menu(::CreatePopupMenu());
    if (!menu) return;

    if (snapshots.empty()) {
        ::AppendMenuW(menu.get(), MF_STRING | MF_GRAYED, 0, L"(暂无历史快照)");
    } else {
        for (size_t i = 0; i < snapshots.size(); ++i) {
            ::AppendMenuW(menu.get(), MF_STRING, 700 + static_cast<UINT>(i), snapshots[i].displayLabel.c_str());
        }
    }

    POINT pt{DpToPx(anchorDp.left), DpToPx(anchorDp.bottom)};
    ::ClientToScreen(hwnd_, &pt);
    UINT cmd = ::TrackPopupMenu(menu.get(), TPM_RETURNCMD | TPM_LEFTALIGN, pt.x, pt.y, 0, hwnd_, nullptr);
    if (cmd >= 700 && cmd < 700 + snapshots.size()) {
        std::wstring err;
        if (configManager_.ImportConfigFromFile(snapshots[cmd - 700].fullPath, err)) {
            selectedBoxId_.clear();
            if (callbacks_.onConfigReloaded) callbacks_.onConfigReloaded();
            SyncEditsFromConfig();
            RebuildWidgets();
            Render();
            ::MessageBoxW(hwnd_, L"已成功回滚到所选历史快照。", L"flex-tile", MB_OK | MB_ICONINFORMATION);
        } else {
            ::MessageBoxW(hwnd_, err.c_str(), L"flex-tile 恢复失败", MB_OK | MB_ICONWARNING);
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
        case kW_ModeSimple:
        case kW_ModeAdvanced:
            cfg.global.advancedSettingsMode = (w.id == kW_ModeAdvanced);
            configManager_.UpdateGlobalConfig(cfg.global);
            if (callbacks_.onGlobalChanged) callbacks_.onGlobalChanged(cfg.global, false);
            RecalculateLayout(clientW_dp_, clientH_dp_);
            LayoutEditControls();
            break;

        case kW_LangZh:
        case kW_LangEn:
        case kW_LangEs:
            cfg.global.language = (w.id == kW_LangEn) ? "en-US" : (w.id == kW_LangEs ? "es-ES" : "zh-CN");
            I18n::Instance().SetLanguage(cfg.global.language);
            configManager_.UpdateGlobalConfig(cfg.global);
            if (callbacks_.onGlobalChanged) callbacks_.onGlobalChanged(cfg.global, false);
            break;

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
        case kW_EaseInOut:
        case kW_EaseSpring:
        case kW_EaseLinear:
        case kW_EaseNone:
            cfg.global.animEasing = (w.id == kW_EaseInOut) ? "ease-in-out"
                                  : (w.id == kW_EaseSpring ? "out-back"
                                  : (w.id == kW_EaseLinear ? "linear"
                                  : (w.id == kW_EaseNone ? "none" : "ease-out")));
            configManager_.UpdateGlobalConfig(cfg.global);
            if (callbacks_.onGlobalChanged) callbacks_.onGlobalChanged(cfg.global, false);
            break;

        case kW_DurFast:
        case kW_DurStd:
        case kW_DurSmooth:
            cfg.global.animDurationMs = (w.id == kW_DurFast) ? 120 : (w.id == kW_DurStd ? 180 : 260);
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

        case kW_ExpGrid:
        case kW_ExpHoriz:
        case kW_ExpVert:
        case kW_ExpRadial:
        case kW_ExpHoneycomb:
            if (box != nullptr) {
                box->expandLayout = (w.id == kW_ExpHoriz) ? "horizontal"
                                  : (w.id == kW_ExpVert ? "vertical"
                                  : (w.id == kW_ExpRadial ? "radial"
                                  : (w.id == kW_ExpHoneycomb ? "honeycomb" : "grid")));
                configManager_.UpdateBoxConfig(*box);
                if (callbacks_.onBoxUpdated) callbacks_.onBoxUpdated(*box);
            }
            break;

        case kW_AlignStart:
        case kW_AlignEnd:
        case kW_AlignAuto:
            if (box != nullptr) {
                box->contentAlign = (w.id == kW_AlignEnd) ? "end"
                                  : (w.id == kW_AlignAuto ? "auto" : "start");
                configManager_.UpdateBoxConfig(*box);
                if (callbacks_.onBoxUpdated) callbacks_.onBoxUpdated(*box);
            }
            break;

        case kW_CenterBox:
            if (box != nullptr) {
                const MonitorInfo* mon = MonitorManager::Instance().FindByDeviceId(box->monitorId);
                if (!mon) {
                    mon = MonitorManager::Instance().GetPrimaryMonitor();
                }
                if (mon) {
                    const RECT& work = mon->workRectPx;
                    int workW_dp = ::MulDiv(work.right - work.left, 96, static_cast<int>(mon->dpi));
                    int workH_dp = ::MulDiv(work.bottom - work.top, 96, static_cast<int>(mon->dpi));
                    int bw = std::clamp(box->width, 60, 600);
                    int bh = std::clamp(box->height, 32, 450);
                    box->monitorId = mon->monitorDeviceId;
                    box->x = std::max(0, (workW_dp - bw) / 2);
                    box->y = std::max(0, (workH_dp - bh) / 2);
                    configManager_.UpdateBoxPlacement(box->id, box->monitorId, box->x, box->y);
                    if (callbacks_.onBoxUpdated) callbacks_.onBoxUpdated(*box);
                }
            }
            break;

        case kW_DirAuto:
        case kW_DirLeft:
        case kW_DirRight:
        case kW_DirUp:
        case kW_DirDown:
            if (box != nullptr) {
                box->expandDirection = (w.id == kW_DirLeft) ? "left"
                                     : (w.id == kW_DirRight ? "right"
                                     : (w.id == kW_DirUp ? "up"
                                     : (w.id == kW_DirDown ? "down" : "auto")));
                configManager_.UpdateBoxConfig(*box);
                if (callbacks_.onBoxUpdated) callbacks_.onBoxUpdated(*box);
            }
            break;

        case kW_SaveLayout:
        case kW_SaveLayoutBackup:
            if (callbacks_.onSaveLayoutNow) {
                callbacks_.onSaveLayoutNow();
            }
            SyncEditsFromConfig();
            ::MessageBoxW(hwnd_, L"当前布局与位置已保存。", L"flex-tile", MB_OK | MB_ICONINFORMATION);
            break;

        case kW_ExportConfig: {
            if (callbacks_.onBeforeExport) {
                callbacks_.onBeforeExport();
            }
            SYSTEMTIME st{};
            ::GetLocalTime(&st);
            wchar_t fileBuf[MAX_PATH]{};
            swprintf_s(fileBuf, L"flex-tile-backup-%04u%02u%02u.json", st.wYear, st.wMonth, st.wDay);

            OPENFILENAMEW ofn{};
            ofn.lStructSize = sizeof(ofn);
            ofn.hwndOwner = hwnd_;
            ofn.lpstrFilter = L"JSON 配置文件 (*.json)\0*.json\0";
            ofn.lpstrFile = fileBuf;
            ofn.nMaxFile = ARRAYSIZE(fileBuf);
            ofn.lpstrDefExt = L"json";
            ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
            if (::GetSaveFileNameW(&ofn)) {
                std::wstring err;
                if (configManager_.ExportConfigToFile(fileBuf, err)) {
                    ::MessageBoxW(hwnd_, L"配置已成功导出。", L"flex-tile", MB_OK | MB_ICONINFORMATION);
                } else {
                    ::MessageBoxW(hwnd_, err.c_str(), L"flex-tile 导出失败", MB_OK | MB_ICONWARNING);
                }
            }
            break;
        }

        case kW_ImportConfig: {
            wchar_t fileBuf[MAX_PATH]{};
            OPENFILENAMEW ofn{};
            ofn.lStructSize = sizeof(ofn);
            ofn.hwndOwner = hwnd_;
            ofn.lpstrFilter = L"JSON 配置文件 (*.json)\0*.json\0";
            ofn.lpstrFile = fileBuf;
            ofn.nMaxFile = ARRAYSIZE(fileBuf);
            ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
            if (::GetOpenFileNameW(&ofn)) {
                std::wstring err;
                if (configManager_.ImportConfigFromFile(fileBuf, err)) {
                    selectedBoxId_.clear();
                    if (callbacks_.onConfigReloaded) callbacks_.onConfigReloaded();
                    SyncEditsFromConfig();
                    ::MessageBoxW(hwnd_, L"配置导入成功并已实时生效。", L"flex-tile", MB_OK | MB_ICONINFORMATION);
                } else {
                    ::MessageBoxW(hwnd_, err.c_str(), L"flex-tile 导入被拒绝", MB_OK | MB_ICONWARNING);
                }
            }
            break;
        }

        case kW_RestoreHistory:
            ShowHistoryMenu(w.rect);
            return;

        case kW_FontTargetBox:
        case kW_FontTargetItem:
            fontTargetIndex_ = (w.id == kW_FontTargetItem) ? 1 : 0;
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
                        if (fontTargetIndex_ == 1) box->itemCustomFontFile = storedFilename;
                        else box->customFontFile = storedFilename;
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
                int wVal = (w.id == kW_Weight700) ? 700 : 400;
                if (fontTargetIndex_ == 1) box->itemFontWeight = wVal;
                else box->fontWeight = wVal;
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

        case WM_GETMINMAXINFO: {
            auto* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
            RECT adj{0, 0, DpToPx(kMinWinWidthDp), DpToPx(kMinWinHeightDp)};
            ::AdjustWindowRectExForDpi(&adj, kDlgStyle, FALSE, WS_EX_APPWINDOW, dpi_);
            mmi->ptMinTrackSize.x = adj.right - adj.left;
            mmi->ptMinTrackSize.y = adj.bottom - adj.top;
            return 0;
        }

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            ::BeginPaint(hwnd_, &ps);
            Render();
            ::EndPaint(hwnd_, &ps);
            return 0;
        }

        case WM_SIZE: {
            UINT wPx = std::max<UINT>(1, LOWORD(lParam));
            UINT hPx = std::max<UINT>(1, HIWORD(lParam));
            if (renderTarget_) {
                renderTarget_->Resize(D2D1::SizeU(wPx, hPx));
            }
            RecalculateLayout(PxToDp(static_cast<int>(wPx)), PxToDp(static_cast<int>(hPx)));
            LayoutEditControls();
            RebuildWidgets();
            Render();
            return 0;
        }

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
            RECT clientRc{};
            ::GetClientRect(hwnd_, &clientRc);
            RecalculateLayout(PxToDp(clientRc.right - clientRc.left), PxToDp(clientRc.bottom - clientRc.top));
            LayoutEditControls();
            RebuildWidgets();
            Render();
            return 0;
        }

        case WM_CTLCOLOREDIT: {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            ::SetTextColor(hdc, RGB(248, 250, 252));
            ::SetBkColor(hdc, RGB(11, 15, 22));
            return reinterpret_cast<LRESULT>(editBgBrush_);
        }

        case WM_MOUSEWHEEL: {
            int delta = GET_WHEEL_DELTA_WPARAM(wParam);
            float newScroll = std::clamp(scrollY_dp_ - (static_cast<float>(delta) / 120.0f) * 42.0f, 0.0f, maxScrollY_dp_);
            if (std::abs(newScroll - scrollY_dp_) > 0.1f) {
                scrollY_dp_ = newScroll;
                RecalculateLayout(clientW_dp_, clientH_dp_);
                LayoutEditControls();
                RebuildWidgets();
                Render();
            }
            return 0;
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
            if (hitId == kW_None) {
                int panelId = HitTestPanelHeader(dpX, dpY);
                if (panelId > 0) {
                    pendingPanelId_ = panelId;
                    draggingPanel_ = false;
                    panelDragStartX_ = dpX;
                    panelDragStartY_ = dpY;
                    dragCurX_ = dpX;
                    dragCurY_ = dpY;
                    ::SetCapture(hwnd_);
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
            if (pendingPanelId_ > 0) {
                if (!draggingPanel_ &&
                    (std::abs(dpX - panelDragStartX_) >= 6.0f || std::abs(dpY - panelDragStartY_) >= 6.0f)) {
                    draggingPanel_ = true;
                }
                if (draggingPanel_) {
                    UpdateDragTarget(dpX, dpY);
                    Render();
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
            if (pendingPanelId_ > 0) {
                int pid = pendingPanelId_;
                bool wasDragging = draggingPanel_;
                pendingPanelId_ = 0;
                draggingPanel_ = false;
                if (::GetCapture() == hwnd_) ::ReleaseCapture();
                if (wasDragging) {
                    CommitPanelDrag(pid, dragTargetCol_, dragTargetIndex_);
                } else {
                    TogglePanelCollapse(pid);
                }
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

        case WM_CAPTURECHANGED:
            draggingSliderId_ = kW_None;
            pendingPanelId_ = 0;
            draggingPanel_ = false;
            return 0;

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
            Logger::Info(L"Responsive Direct2D SettingsDialog destroyed and resources released");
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
