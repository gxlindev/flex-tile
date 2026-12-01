#include "ui/SettingsDialog.h"
#include "ui/FontLoader.h"
#include "utils/Logger.h"
#include "utils/PathUtils.h"

#include <commctrl.h>
#include <commdlg.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <vector>

#pragma comment(lib, "comctl32.lib")

namespace flextile {

namespace {

constexpr wchar_t kSettingsWindowClass[] = L"flextile_SettingsWindow";
constexpr wchar_t kRunRegPath[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kRunValueName[] = L"FlexTile";

enum ControlId : int {
    kIdChkEnableHotkey = 101,
    kIdEdtHotkey = 102,
    kIdBtnApplyHotkey = 103,
    kIdCmbTriggerMode = 104,
    kIdSldHoverDelay = 105,
    kIdSldAnimDur = 106,
    kIdCmbEasing = 107,
    kIdChkLockPos = 108,
    kIdChkAutoStart = 109,

    kIdCmbBoxSelect = 201,
    kIdBtnNewBox = 202,
    kIdBtnRenameBox = 203,
    kIdBtnDeleteBox = 204,
    kIdCmbShape = 205,
    kIdCmbMaterial = 206,
    kIdBtnApplyAll = 207,

    kIdCmbFontFamily = 301,
    kIdSldFontSize = 302,
    kIdCmbFontWeight = 303,
    kIdBtnImportFont = 304,

    kIdCmbColorTarget = 401,
    kIdEdtHex = 402,
    kIdBtnChooseColor = 403,
    kIdStcSwatch = 404,
    kIdSldR = 405,
    kIdEdtR = 406,
    kIdSldG = 407,
    kIdEdtG = 408,
    kIdSldB = 409,
    kIdEdtB = 410,

    kIdSldBgAlpha = 501,
    kIdSldBorderWidth = 502,
    kIdSldGridAlpha = 503,
    kIdSldBorderRadius = 504,
    kIdSldDotSize = 505,
    kIdSldIconRadius = 506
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
    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_BAR_CLASSES | ICC_STANDARD_CLASSES};
    ::InitCommonControlsEx(&icc);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = SettingsDialog::WndProc;
    wc.hInstance = hInstance;
    wc.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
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
    PopulateFromConfig(boxId);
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
        if (res == ERROR_FILE_NOT_FOUND) {
            res = ERROR_SUCCESS;
        }
    }
    ::RegCloseKey(hKey);
    if (res != ERROR_SUCCESS) {
        Logger::Error(L"Failed to update HKCU Run value FlexTile, err=" + std::to_wstring(res));
        return false;
    }
    Logger::Info(enable ? L"Enabled FlexTile auto-start in HKCU Run" : L"Disabled FlexTile auto-start in HKCU Run");
    return true;
}

bool SettingsDialog::Create(HINSTANCE hInstance, const std::string& initialBoxId) {
    if (IsOpen()) {
        if (!initialBoxId.empty()) {
            SelectBox(initialBoxId);
        }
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
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        CW_USEDEFAULT, CW_USEDEFAULT,
        780, 620,
        nullptr,
        nullptr,
        hInstance_,
        this);

    if (hwnd_ == nullptr) {
        Logger::Error(L"SettingsDialog CreateWindowExW failed, err=" + std::to_wstring(::GetLastError()));
        return false;
    }

    ::ShowWindow(hwnd_, SW_SHOWNORMAL);
    ::UpdateWindow(hwnd_);
    Logger::Info(L"SettingsDialog created on demand");
    return true;
}

void SettingsDialog::Destroy() {
    if (hwnd_ != nullptr && ::IsWindow(hwnd_)) {
        ::DestroyWindow(hwnd_);
    }
    hwnd_ = nullptr;
    if (uiFont_ != nullptr) {
        ::DeleteObject(uiFont_);
        uiFont_ = nullptr;
    }
    if (swatchBrush_ != nullptr) {
        ::DeleteObject(swatchBrush_);
        swatchBrush_ = nullptr;
    }
}

void SettingsDialog::CreateControls() {
    uiFont_ = ::CreateFontW(
        -13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");

    auto makeCtrl = [&](const wchar_t* cls, const wchar_t* text, DWORD style,
                        int x, int y, int w, int h, int id) -> HWND {
        HWND ctrl = ::CreateWindowExW(
            0, cls, text, WS_CHILD | WS_VISIBLE | style,
            x, y, w, h, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), hInstance_, nullptr);
        if (ctrl && uiFont_) {
            ::SendMessageW(ctrl, WM_SETFONT, reinterpret_cast<WPARAM>(uiFont_), TRUE);
        }
        return ctrl;
    };

    auto makeLabel = [&](const wchar_t* text, int x, int y, int w, int h) -> HWND {
        return makeCtrl(L"STATIC", text, SS_LEFT, x, y, w, h, 0);
    };

    auto makeSlider = [&](int x, int y, int w, int h, int id, int minV, int maxV) -> HWND {
        HWND s = makeCtrl(TRACKBAR_CLASSW, L"", TBS_HORZ | TBS_AUTOTICKS | WS_TABSTOP, x, y, w, h, id);
        ::SendMessageW(s, TBM_SETRANGE, TRUE, MAKELPARAM(minV, maxV));
        return s;
    };

    // ==================== Left Column: Global & Multi-Box ====================
    makeCtrl(L"BUTTON", L"全局与动画设置", BS_GROUPBOX, 14, 10, 355, 295, 0);

    chkEnableHotkey_ = makeCtrl(L"BUTTON", L"启用全局显示/隐藏快捷键", BS_AUTOCHECKBOX | WS_TABSTOP, 28, 34, 220, 20, kIdChkEnableHotkey);
    makeLabel(L"快捷键:", 28, 62, 60, 20);
    edtHotkey_ = makeCtrl(L"EDIT", L"", WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL, 92, 59, 150, 22, kIdEdtHotkey);
    btnApplyHotkey_ = makeCtrl(L"BUTTON", L"应用", WS_TABSTOP, 250, 58, 60, 24, kIdBtnApplyHotkey);

    makeLabel(L"展开方式:", 28, 92, 70, 20);
    cmbTriggerMode_ = makeCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_TABSTOP, 102, 89, 140, 120, kIdCmbTriggerMode);
    ::SendMessageW(cmbTriggerMode_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"点击展开 (click)"));
    ::SendMessageW(cmbTriggerMode_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"悬停展开 (hover)"));

    makeLabel(L"悬停延迟:", 28, 124, 70, 20);
    sldHoverDelay_ = makeSlider(100, 120, 185, 26, kIdSldHoverDelay, 50, 600);
    lblHoverDelay_ = makeLabel(L"220ms", 292, 124, 65, 20);

    makeLabel(L"动画时长:", 28, 156, 70, 20);
    sldAnimDur_ = makeSlider(100, 152, 185, 26, kIdSldAnimDur, 80, 600);
    lblAnimDur_ = makeLabel(L"260ms", 292, 156, 65, 20);

    makeLabel(L"缓动曲线:", 28, 188, 70, 20);
    cmbEasing_ = makeCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_TABSTOP, 102, 185, 160, 120, kIdCmbEasing);
    ::SendMessageW(cmbEasing_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"平滑减速 (easeOut)"));
    ::SendMessageW(cmbEasing_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"微弹回弹 (spring)"));
    ::SendMessageW(cmbEasing_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"线性匀速 (linear)"));

    chkLockPos_ = makeCtrl(L"BUTTON", L"全局锁定磁贴位置", BS_AUTOCHECKBOX | WS_TABSTOP, 28, 224, 180, 20, kIdChkLockPos);
    chkAutoStart_ = makeCtrl(L"BUTTON", L"开机自动启动 (当前用户)", BS_AUTOCHECKBOX | WS_TABSTOP, 28, 252, 220, 20, kIdChkAutoStart);

    // Multi-box section
    makeCtrl(L"BUTTON", L"多盒子管理与形态材质", BS_GROUPBOX, 14, 315, 355, 250, 0);

    makeLabel(L"编辑盒子:", 28, 342, 85, 20);
    cmbBoxSelect_ = makeCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_TABSTOP, 114, 339, 237, 180, kIdCmbBoxSelect);

    btnNewBox_ = makeCtrl(L"BUTTON", L"新建盒子", WS_TABSTOP, 28, 372, 95, 26, kIdBtnNewBox);
    btnRenameBox_ = makeCtrl(L"BUTTON", L"重命名", WS_TABSTOP, 132, 372, 95, 26, kIdBtnRenameBox);
    btnDeleteBox_ = makeCtrl(L"BUTTON", L"删除盒子", WS_TABSTOP, 236, 372, 115, 26, kIdBtnDeleteBox);

    makeLabel(L"收起形态:", 28, 412, 70, 20);
    cmbShape_ = makeCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_TABSTOP, 102, 409, 160, 150, kIdCmbShape);
    ::SendMessageW(cmbShape_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"细长横线 (line)"));
    ::SendMessageW(cmbShape_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"1x1 迷你 (1x1)"));
    ::SendMessageW(cmbShape_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"2x1 快捷 (2x1)"));
    ::SendMessageW(cmbShape_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"2x2 方盒 (2x2)"));

    makeLabel(L"卡片材质:", 28, 446, 70, 20);
    cmbMaterial_ = makeCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_TABSTOP, 102, 443, 160, 150, kIdCmbMaterial);
    ::SendMessageW(cmbMaterial_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"磨砂玻璃 (glass)"));
    ::SendMessageW(cmbMaterial_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"极简线框 (ghost)"));
    ::SendMessageW(cmbMaterial_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"纯色卡片 (solid)"));

    btnApplyAll_ = makeCtrl(L"BUTTON", L"将当前外观样式应用到全部盒子", WS_TABSTOP, 28, 490, 323, 30, kIdBtnApplyAll);

    // ==================== Right Column: Font, Color & Geometry ====================
    makeCtrl(L"BUTTON", L"基础字体排版 (系统字体 / 自定义导入)", BS_GROUPBOX, 384, 10, 370, 142, 0);

    makeLabel(L"系统字体:", 398, 34, 72, 20);
    cmbFontFamily_ = makeCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_TABSTOP, 474, 31, 155, 180, kIdCmbFontFamily);
    const wchar_t* sysFonts[] = {L"Segoe UI", L"Microsoft YaHei", L"Consolas", L"KaiTi", L"SimSun", L"Arial"};
    for (const auto* f : sysFonts) {
        ::SendMessageW(cmbFontFamily_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(f));
    }
    btnImportFont_ = makeCtrl(L"BUTTON", L"导入 .ttf/.otf...", WS_TABSTOP, 635, 30, 106, 24, kIdBtnImportFont);

    makeLabel(L"当前外部字体:", 398, 62, 92, 20);
    lblCustomFont_ = makeLabel(L"(使用系统字体)", 494, 62, 245, 20);

    makeLabel(L"字体大小:", 398, 90, 72, 20);
    sldFontSize_ = makeSlider(474, 86, 195, 26, kIdSldFontSize, 10, 24);
    lblFontSize_ = makeLabel(L"13dp", 674, 90, 65, 20);

    makeLabel(L"字体粗细:", 398, 120, 72, 20);
    cmbFontWeight_ = makeCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_TABSTOP, 474, 117, 150, 120, kIdCmbFontWeight);
    ::SendMessageW(cmbFontWeight_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"400 常规"));
    ::SendMessageW(cmbFontWeight_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"700 加粗"));

    // Color & Geometry
    makeCtrl(L"BUTTON", L"独立色彩与几何参数", BS_GROUPBOX, 384, 158, 370, 407, 0);

    makeLabel(L"调色对象:", 398, 182, 72, 20);
    cmbColorTarget_ = makeCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_TABSTOP, 474, 179, 175, 140, kIdCmbColorTarget);
    ::SendMessageW(cmbColorTarget_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"盒子底色 (bgColor)"));
    ::SendMessageW(cmbColorTarget_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"字体颜色 (textColor)"));
    ::SendMessageW(cmbColorTarget_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"圆点强调色 (accentColor)"));
    ::SendMessageW(cmbColorTarget_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"边框颜色 (borderColor)"));
    ::SendMessageW(cmbColorTarget_, CB_SETCURSEL, 0, 0);

    makeLabel(L"HEX 色值:", 398, 212, 72, 20);
    edtHex_ = makeCtrl(L"EDIT", L"", WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL, 474, 209, 95, 22, kIdEdtHex);
    stcColorSwatch_ = makeCtrl(L"STATIC", L"", SS_SUNKEN, 576, 209, 28, 22, kIdStcSwatch);
    btnChooseColor_ = makeCtrl(L"BUTTON", L"取色器...", WS_TABSTOP, 612, 208, 82, 24, kIdBtnChooseColor);

    makeLabel(L"R:", 398, 242, 20, 20);
    sldR_ = makeSlider(422, 238, 225, 26, kIdSldR, 0, 255);
    edtR_ = makeCtrl(L"EDIT", L"0", WS_BORDER | WS_TABSTOP | ES_NUMBER, 655, 240, 48, 22, kIdEdtR);

    makeLabel(L"G:", 398, 272, 20, 20);
    sldG_ = makeSlider(422, 268, 225, 26, kIdSldG, 0, 255);
    edtG_ = makeCtrl(L"EDIT", L"0", WS_BORDER | WS_TABSTOP | ES_NUMBER, 655, 270, 48, 22, kIdEdtG);

    makeLabel(L"B:", 398, 302, 20, 20);
    sldB_ = makeSlider(422, 298, 225, 26, kIdSldB, 0, 255);
    edtB_ = makeCtrl(L"EDIT", L"0", WS_BORDER | WS_TABSTOP | ES_NUMBER, 655, 300, 48, 22, kIdEdtB);

    makeLabel(L"背景透明度:", 398, 340, 100, 20);
    sldBgAlpha_ = makeSlider(500, 336, 175, 26, kIdSldBgAlpha, 10, 100);
    lblBgAlpha_ = makeLabel(L"78%", 682, 340, 60, 20);

    makeLabel(L"外边框粗细:", 398, 372, 100, 20);
    sldBorderWidth_ = makeSlider(500, 368, 175, 26, kIdSldBorderWidth, 0, 30);
    lblBorderWidth_ = makeLabel(L"1.0dp", 682, 372, 60, 20);

    makeLabel(L"格框透明度:", 398, 404, 100, 20);
    sldGridAlpha_ = makeSlider(500, 400, 175, 26, kIdSldGridAlpha, 0, 50);
    lblGridAlpha_ = makeLabel(L"8%", 682, 404, 60, 20);

    makeLabel(L"卡片圆角:", 398, 436, 100, 20);
    sldBorderRadius_ = makeSlider(500, 432, 175, 26, kIdSldBorderRadius, 0, 99);
    lblBorderRadius_ = makeLabel(L"99dp", 682, 436, 60, 20);

    makeLabel(L"圆点直径:", 398, 468, 100, 20);
    sldDotSize_ = makeSlider(500, 464, 175, 26, kIdSldDotSize, 4, 16);
    lblDotSize_ = makeLabel(L"8dp", 682, 468, 60, 20);

    makeLabel(L"图标圆角:", 398, 500, 100, 20);
    sldIconRadius_ = makeSlider(500, 496, 175, 26, kIdSldIconRadius, 2, 20);
    lblIconRadius_ = makeLabel(L"10dp", 682, 500, 60, 20);
}

void SettingsDialog::PopulateFromConfig(const std::string& selectBoxId) {
    updatingControls_ = true;
    AppConfig cfg = configManager_.GetConfigCopy();

    ::SendMessageW(chkEnableHotkey_, BM_SETCHECK, cfg.global.enableGlobalHotkey ? BST_CHECKED : BST_UNCHECKED, 0);
    ::SetWindowTextW(edtHotkey_, PathUtils::Utf8ToWide(cfg.global.hotkey).c_str());
    ::SendMessageW(cmbTriggerMode_, CB_SETCURSEL, (cfg.global.triggerMode == "hover") ? 1 : 0, 0);
    ::SendMessageW(sldHoverDelay_, TBM_SETPOS, TRUE, std::clamp(cfg.global.hoverDelayMs, 50, 600));
    ::SendMessageW(sldAnimDur_, TBM_SETPOS, TRUE, std::clamp(cfg.global.animDurationMs, 80, 600));

    int easingIdx = 0;
    if (cfg.global.animEasing == "spring") easingIdx = 1;
    else if (cfg.global.animEasing == "linear") easingIdx = 2;
    ::SendMessageW(cmbEasing_, CB_SETCURSEL, easingIdx, 0);

    ::SendMessageW(chkLockPos_, BM_SETCHECK, cfg.global.lockPosition ? BST_CHECKED : BST_UNCHECKED, 0);
    ::SendMessageW(chkAutoStart_, BM_SETCHECK, IsAutoStartEnabled() ? BST_CHECKED : BST_UNCHECKED, 0);

    ::SendMessageW(cmbBoxSelect_, CB_RESETCONTENT, 0, 0);
    int selIdx = 0;
    if (!selectBoxId.empty()) {
        selectedBoxId_ = selectBoxId;
    }
    for (int i = 0; i < static_cast<int>(cfg.boxes.size()); ++i) {
        std::wstring label = PathUtils::Utf8ToWide(cfg.boxes[i].name + " (" + cfg.boxes[i].id + ")");
        ::SendMessageW(cmbBoxSelect_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
        if (cfg.boxes[i].id == selectedBoxId_) {
            selIdx = i;
        }
    }
    if (!cfg.boxes.empty()) {
        ::SendMessageW(cmbBoxSelect_, CB_SETCURSEL, selIdx, 0);
        selectedBoxId_ = cfg.boxes[selIdx].id;
    } else {
        selectedBoxId_.clear();
    }

    updatingControls_ = false;
    PopulateBoxControls();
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

void SettingsDialog::PopulateBoxControls() {
    updatingControls_ = true;
    AppConfig cfg = configManager_.GetConfigCopy();
    TileBoxConfig* box = GetSelectedBox(cfg);
    if (box == nullptr) {
        updatingControls_ = false;
        return;
    }

    int shapeIdx = 0;
    if (box->shape == "1x1") shapeIdx = 1;
    else if (box->shape == "2x1") shapeIdx = 2;
    else if (box->shape == "2x2") shapeIdx = 3;
    ::SendMessageW(cmbShape_, CB_SETCURSEL, shapeIdx, 0);

    int matIdx = 0;
    if (box->material == "ghost") matIdx = 1;
    else if (box->material == "solid") matIdx = 2;
    ::SendMessageW(cmbMaterial_, CB_SETCURSEL, matIdx, 0);

    std::wstring wFont = PathUtils::Utf8ToWide(box->fontFamily);
    LRESULT fontIdx = ::SendMessageW(cmbFontFamily_, CB_FINDSTRINGEXACT, static_cast<WPARAM>(-1),
                                     reinterpret_cast<LPARAM>(wFont.c_str()));
    ::SendMessageW(cmbFontFamily_, CB_SETCURSEL, fontIdx != CB_ERR ? fontIdx : 0, 0);

    if (box->customFontFile.empty()) {
        ::SetWindowTextW(lblCustomFont_, L"(使用系统字体)");
    } else {
        ::SetWindowTextW(lblCustomFont_, PathUtils::Utf8ToWide(box->customFontFile).c_str());
    }

    ::SendMessageW(sldFontSize_, TBM_SETPOS, TRUE, std::clamp(box->fontSize, 10, 24));
    ::SendMessageW(cmbFontWeight_, CB_SETCURSEL, box->fontWeight >= 600 ? 1 : 0, 0);

    ::SendMessageW(sldBgAlpha_, TBM_SETPOS, TRUE, std::clamp(static_cast<int>(box->bgAlpha * 100.0 + 0.5), 10, 100));
    ::SendMessageW(sldBorderWidth_, TBM_SETPOS, TRUE, std::clamp(static_cast<int>(box->borderWidth * 10.0 + 0.5), 0, 30));
    ::SendMessageW(sldGridAlpha_, TBM_SETPOS, TRUE, std::clamp(static_cast<int>(box->gridBorderAlpha * 100.0 + 0.5), 0, 50));
    ::SendMessageW(sldBorderRadius_, TBM_SETPOS, TRUE, std::clamp(box->borderRadius, 0, 99));
    ::SendMessageW(sldDotSize_, TBM_SETPOS, TRUE, std::clamp(box->dotSize, 4, 16));
    ::SendMessageW(sldIconRadius_, TBM_SETPOS, TRUE, std::clamp(box->iconRadius, 2, 20));

    updatingControls_ = false;
    PopulateColorControls();
    UpdateValueLabels();
}

void SettingsDialog::PopulateColorControls() {
    updatingControls_ = true;
    AppConfig cfg = configManager_.GetConfigCopy();
    TileBoxConfig* box = GetSelectedBox(cfg);
    if (box != nullptr) {
        std::string hex = GetActiveColorField(*box);
        int r = 28, g = 32, b = 40;
        ParseHexRgb(hex, r, g, b);
        ::SetWindowTextW(edtHex_, PathUtils::Utf8ToWide(hex).c_str());
        ::SendMessageW(sldR_, TBM_SETPOS, TRUE, r);
        ::SendMessageW(sldG_, TBM_SETPOS, TRUE, g);
        ::SendMessageW(sldB_, TBM_SETPOS, TRUE, b);
        ::SetWindowTextW(edtR_, std::to_wstring(r).c_str());
        ::SetWindowTextW(edtG_, std::to_wstring(g).c_str());
        ::SetWindowTextW(edtB_, std::to_wstring(b).c_str());

        swatchColor_ = RGB(r, g, b);
        if (swatchBrush_ != nullptr) ::DeleteObject(swatchBrush_);
        swatchBrush_ = ::CreateSolidBrush(swatchColor_);
        ::InvalidateRect(stcColorSwatch_, nullptr, TRUE);
    }
    updatingControls_ = false;
}

void SettingsDialog::UpdateValueLabels() {
    int hoverMs = static_cast<int>(::SendMessageW(sldHoverDelay_, TBM_GETPOS, 0, 0));
    int animMs = static_cast<int>(::SendMessageW(sldAnimDur_, TBM_GETPOS, 0, 0));
    int fontSize = static_cast<int>(::SendMessageW(sldFontSize_, TBM_GETPOS, 0, 0));
    int bgAlpha = static_cast<int>(::SendMessageW(sldBgAlpha_, TBM_GETPOS, 0, 0));
    int bw10 = static_cast<int>(::SendMessageW(sldBorderWidth_, TBM_GETPOS, 0, 0));
    int gridAlpha = static_cast<int>(::SendMessageW(sldGridAlpha_, TBM_GETPOS, 0, 0));
    int br = static_cast<int>(::SendMessageW(sldBorderRadius_, TBM_GETPOS, 0, 0));
    int ds = static_cast<int>(::SendMessageW(sldDotSize_, TBM_GETPOS, 0, 0));
    int ir = static_cast<int>(::SendMessageW(sldIconRadius_, TBM_GETPOS, 0, 0));

    ::SetWindowTextW(lblHoverDelay_, (std::to_wstring(hoverMs) + L"ms").c_str());
    ::SetWindowTextW(lblAnimDur_, (std::to_wstring(animMs) + L"ms").c_str());
    ::SetWindowTextW(lblFontSize_, (std::to_wstring(fontSize) + L"dp").c_str());
    ::SetWindowTextW(lblBgAlpha_, (std::to_wstring(bgAlpha) + L"%").c_str());

    wchar_t bwBuf[32]{};
    swprintf_s(bwBuf, L"%.1fdp", bw10 / 10.0);
    ::SetWindowTextW(lblBorderWidth_, bwBuf);

    ::SetWindowTextW(lblGridAlpha_, (std::to_wstring(gridAlpha) + L"%").c_str());
    ::SetWindowTextW(lblBorderRadius_, (std::to_wstring(br) + L"dp").c_str());
    ::SetWindowTextW(lblDotSize_, (std::to_wstring(ds) + L"dp").c_str());
    ::SetWindowTextW(lblIconRadius_, (std::to_wstring(ir) + L"dp").c_str());
}

void SettingsDialog::ApplyColorChange(const std::string& newHex) {
    AppConfig cfg = configManager_.GetConfigCopy();
    TileBoxConfig* box = GetSelectedBox(cfg);
    if (box == nullptr) return;
    GetActiveColorField(*box) = newHex;
    configManager_.UpdateBoxConfig(*box);
    if (callbacks_.onBoxUpdated) {
        callbacks_.onBoxUpdated(*box);
    }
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
            CreateControls();
            PopulateFromConfig(selectedBoxId_);
            return 0;

        case WM_CTLCOLORSTATIC: {
            HWND stc = reinterpret_cast<HWND>(lParam);
            if (stc == stcColorSwatch_ && swatchBrush_ != nullptr) {
                return reinterpret_cast<LRESULT>(swatchBrush_);
            }
            break;
        }

        case WM_HSCROLL: {
            if (updatingControls_) return 0;
            HWND src = reinterpret_cast<HWND>(lParam);
            UpdateValueLabels();

            if (src == sldHoverDelay_ || src == sldAnimDur_) {
                AppConfig cfg = configManager_.GetConfigCopy();
                cfg.global.hoverDelayMs = static_cast<int>(::SendMessageW(sldHoverDelay_, TBM_GETPOS, 0, 0));
                cfg.global.animDurationMs = static_cast<int>(::SendMessageW(sldAnimDur_, TBM_GETPOS, 0, 0));
                configManager_.UpdateGlobalConfig(cfg.global);
                if (callbacks_.onGlobalChanged) callbacks_.onGlobalChanged(cfg.global, false);
                return 0;
            }

            if (src == sldR_ || src == sldG_ || src == sldB_) {
                int r = static_cast<int>(::SendMessageW(sldR_, TBM_GETPOS, 0, 0));
                int g = static_cast<int>(::SendMessageW(sldG_, TBM_GETPOS, 0, 0));
                int b = static_cast<int>(::SendMessageW(sldB_, TBM_GETPOS, 0, 0));
                std::string hex = FormatHexRgb(r, g, b);
                updatingControls_ = true;
                ::SetWindowTextW(edtHex_, PathUtils::Utf8ToWide(hex).c_str());
                ::SetWindowTextW(edtR_, std::to_wstring(r).c_str());
                ::SetWindowTextW(edtG_, std::to_wstring(g).c_str());
                ::SetWindowTextW(edtB_, std::to_wstring(b).c_str());
                swatchColor_ = RGB(r, g, b);
                if (swatchBrush_) ::DeleteObject(swatchBrush_);
                swatchBrush_ = ::CreateSolidBrush(swatchColor_);
                ::InvalidateRect(stcColorSwatch_, nullptr, TRUE);
                updatingControls_ = false;
                ApplyColorChange(hex);
                return 0;
            }

            AppConfig cfg = configManager_.GetConfigCopy();
            TileBoxConfig* box = GetSelectedBox(cfg);
            if (box != nullptr) {
                box->fontSize = static_cast<int>(::SendMessageW(sldFontSize_, TBM_GETPOS, 0, 0));
                box->bgAlpha = static_cast<double>(::SendMessageW(sldBgAlpha_, TBM_GETPOS, 0, 0)) / 100.0;
                box->borderWidth = static_cast<double>(::SendMessageW(sldBorderWidth_, TBM_GETPOS, 0, 0)) / 10.0;
                box->gridBorderAlpha = static_cast<double>(::SendMessageW(sldGridAlpha_, TBM_GETPOS, 0, 0)) / 100.0;
                box->borderRadius = static_cast<int>(::SendMessageW(sldBorderRadius_, TBM_GETPOS, 0, 0));
                box->dotSize = static_cast<int>(::SendMessageW(sldDotSize_, TBM_GETPOS, 0, 0));
                box->iconRadius = static_cast<int>(::SendMessageW(sldIconRadius_, TBM_GETPOS, 0, 0));
                configManager_.UpdateBoxConfig(*box);
                if (callbacks_.onBoxUpdated) callbacks_.onBoxUpdated(*box);
            }
            return 0;
        }

        case WM_COMMAND: {
            if (updatingControls_) return 0;
            int id = LOWORD(wParam);
            int code = HIWORD(wParam);

            if (id == kIdChkEnableHotkey && code == BN_CLICKED) {
                AppConfig cfg = configManager_.GetConfigCopy();
                cfg.global.enableGlobalHotkey = (::SendMessageW(chkEnableHotkey_, BM_GETCHECK, 0, 0) == BST_CHECKED);
                configManager_.UpdateGlobalConfig(cfg.global);
                if (callbacks_.onGlobalChanged) callbacks_.onGlobalChanged(cfg.global, true);
                return 0;
            }
            if (id == kIdBtnApplyHotkey && code == BN_CLICKED) {
                wchar_t buf[64]{};
                ::GetWindowTextW(edtHotkey_, buf, ARRAYSIZE(buf));
                std::string hk = PathUtils::WideToUtf8(buf);
                if (!ConfigSchema::ParseHotkeyString(hk).valid) {
                    ::MessageBoxW(hwnd_, L"快捷键格式无效，请使用如 Ctrl+Alt+T 的组合。", L"flex-tile", MB_OK | MB_ICONWARNING);
                    return 0;
                }
                AppConfig cfg = configManager_.GetConfigCopy();
                cfg.global.hotkey = hk;
                configManager_.UpdateGlobalConfig(cfg.global);
                if (callbacks_.onGlobalChanged) callbacks_.onGlobalChanged(cfg.global, true);
                return 0;
            }
            if ((id == kIdCmbTriggerMode || id == kIdCmbEasing) && code == CBN_SELCHANGE) {
                AppConfig cfg = configManager_.GetConfigCopy();
                int trigIdx = static_cast<int>(::SendMessageW(cmbTriggerMode_, CB_GETCURSEL, 0, 0));
                cfg.global.triggerMode = (trigIdx == 1) ? "hover" : "click";
                int easeIdx = static_cast<int>(::SendMessageW(cmbEasing_, CB_GETCURSEL, 0, 0));
                cfg.global.animEasing = (easeIdx == 1) ? "spring" : (easeIdx == 2 ? "linear" : "easeOut");
                configManager_.UpdateGlobalConfig(cfg.global);
                if (callbacks_.onGlobalChanged) callbacks_.onGlobalChanged(cfg.global, false);
                return 0;
            }
            if (id == kIdChkLockPos && code == BN_CLICKED) {
                AppConfig cfg = configManager_.GetConfigCopy();
                cfg.global.lockPosition = (::SendMessageW(chkLockPos_, BM_GETCHECK, 0, 0) == BST_CHECKED);
                configManager_.UpdateGlobalConfig(cfg.global);
                if (callbacks_.onGlobalChanged) callbacks_.onGlobalChanged(cfg.global, false);
                return 0;
            }
            if (id == kIdChkAutoStart && code == BN_CLICKED) {
                bool enable = (::SendMessageW(chkAutoStart_, BM_GETCHECK, 0, 0) == BST_CHECKED);
                SetAutoStartEnabled(enable);
                return 0;
            }
            if (id == kIdCmbBoxSelect && code == CBN_SELCHANGE) {
                int idx = static_cast<int>(::SendMessageW(cmbBoxSelect_, CB_GETCURSEL, 0, 0));
                AppConfig cfg = configManager_.GetConfigCopy();
                if (idx >= 0 && idx < static_cast<int>(cfg.boxes.size())) {
                    selectedBoxId_ = cfg.boxes[idx].id;
                    PopulateBoxControls();
                }
                return 0;
            }
            if (id == kIdBtnNewBox && code == BN_CLICKED) {
                std::wstring newName;
                if (PromptBoxName(hwnd_, L"新建磁贴盒子", L"新磁贴盒子", newName)) {
                    TileBoxConfig nb;
                    nb.id = "box_" + std::to_string(::GetTickCount64());
                    nb.name = PathUtils::WideToUtf8(newName);
                    nb.x = 120;
                    nb.y = 120;
                    configManager_.AddBox(nb);
                    if (callbacks_.onBoxCreated) callbacks_.onBoxCreated(nb);
                    PopulateFromConfig(nb.id);
                }
                return 0;
            }
            if (id == kIdBtnRenameBox && code == BN_CLICKED) {
                AppConfig cfg = configManager_.GetConfigCopy();
                TileBoxConfig* box = GetSelectedBox(cfg);
                if (box != nullptr) {
                    std::wstring newName;
                    if (PromptBoxName(hwnd_, L"重命名磁贴盒子", PathUtils::Utf8ToWide(box->name), newName)) {
                        box->name = PathUtils::WideToUtf8(newName);
                        configManager_.UpdateBoxConfig(*box);
                        if (callbacks_.onBoxUpdated) callbacks_.onBoxUpdated(*box);
                        PopulateFromConfig(box->id);
                    }
                }
                return 0;
            }
            if (id == kIdBtnDeleteBox && code == BN_CLICKED) {
                AppConfig cfg = configManager_.GetConfigCopy();
                if (cfg.boxes.size() <= 1) {
                    ::MessageBoxW(hwnd_, L"至少需要保留一个磁贴盒子。", L"flex-tile", MB_OK | MB_ICONINFORMATION);
                    return 0;
                }
                std::string delId = selectedBoxId_;
                configManager_.RemoveBox(delId);
                if (callbacks_.onBoxRemoved) callbacks_.onBoxRemoved(delId);
                PopulateFromConfig("");
                return 0;
            }
            if ((id == kIdCmbShape || id == kIdCmbMaterial || id == kIdCmbFontFamily || id == kIdCmbFontWeight) &&
                code == CBN_SELCHANGE) {
                AppConfig cfg = configManager_.GetConfigCopy();
                TileBoxConfig* box = GetSelectedBox(cfg);
                if (box != nullptr) {
                    int sIdx = static_cast<int>(::SendMessageW(cmbShape_, CB_GETCURSEL, 0, 0));
                    const char* shapes[] = {"line", "1x1", "2x1", "2x2"};
                    if (sIdx >= 0 && sIdx < 4) box->shape = shapes[sIdx];

                    int mIdx = static_cast<int>(::SendMessageW(cmbMaterial_, CB_GETCURSEL, 0, 0));
                    const char* mats[] = {"glass", "ghost", "solid"};
                    if (mIdx >= 0 && mIdx < 3) box->material = mats[mIdx];

                    int fIdx = static_cast<int>(::SendMessageW(cmbFontFamily_, CB_GETCURSEL, 0, 0));
                    if (fIdx >= 0) {
                        wchar_t fBuf[64]{};
                        ::SendMessageW(cmbFontFamily_, CB_GETLBTEXT, fIdx, reinterpret_cast<LPARAM>(fBuf));
                        box->fontFamily = PathUtils::WideToUtf8(fBuf);
                    }
                    if (id == kIdCmbFontFamily) {
                        box->customFontFile.clear();
                        ::SetWindowTextW(lblCustomFont_, L"(使用系统字体)");
                    }

                    int wIdx = static_cast<int>(::SendMessageW(cmbFontWeight_, CB_GETCURSEL, 0, 0));
                    box->fontWeight = (wIdx == 1) ? 700 : 400;

                    configManager_.UpdateBoxConfig(*box);
                    if (callbacks_.onBoxUpdated) callbacks_.onBoxUpdated(*box);
                }
                return 0;
            }
            if (id == kIdBtnImportFont && code == BN_CLICKED) {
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
                        AppConfig cfg = configManager_.GetConfigCopy();
                        TileBoxConfig* box = GetSelectedBox(cfg);
                        if (box != nullptr) {
                            box->customFontFile = storedFilename;
                            configManager_.UpdateBoxConfig(*box);
                            if (callbacks_.onBoxUpdated) callbacks_.onBoxUpdated(*box);
                            ::SetWindowTextW(lblCustomFont_, PathUtils::Utf8ToWide(storedFilename).c_str());
                        }
                    } else {
                        ::MessageBoxW(hwnd_, err.c_str(), L"flex-tile 字体导入失败", MB_OK | MB_ICONWARNING);
                    }
                }
                return 0;
            }
            if (id == kIdBtnApplyAll && code == BN_CLICKED) {
                AppConfig cfg = configManager_.GetConfigCopy();
                TileBoxConfig* box = GetSelectedBox(cfg);
                if (box != nullptr) {
                    configManager_.ApplyStyleToAllBoxes(*box);
                    if (callbacks_.onApplyStyleToAll) callbacks_.onApplyStyleToAll(*box);
                    ::MessageBoxW(hwnd_, L"已将当前盒子的材质、颜色、字体与几何样式同步到全部盒子。", L"flex-tile", MB_OK | MB_ICONINFORMATION);
                }
                return 0;
            }
            if (id == kIdCmbColorTarget && code == CBN_SELCHANGE) {
                colorTargetIndex_ = static_cast<int>(::SendMessageW(cmbColorTarget_, CB_GETCURSEL, 0, 0));
                PopulateColorControls();
                return 0;
            }
            if (id == kIdBtnChooseColor && code == BN_CLICKED) {
                static COLORREF customColors[16]{};
                CHOOSECOLORW cc{};
                cc.lStructSize = sizeof(cc);
                cc.hwndOwner = hwnd_;
                cc.rgbResult = swatchColor_;
                cc.lpCustColors = customColors;
                cc.Flags = CC_FULLOPEN | CC_RGBINIT;
                if (::ChooseColorW(&cc)) {
                    int r = GetRValue(cc.rgbResult);
                    int g = GetGValue(cc.rgbResult);
                    int b = GetBValue(cc.rgbResult);
                    std::string hex = FormatHexRgb(r, g, b);
                    ApplyColorChange(hex);
                    PopulateColorControls();
                }
                return 0;
            }
            if (id == kIdEdtHex && code == EN_CHANGE) {
                wchar_t buf[16]{};
                ::GetWindowTextW(edtHex_, buf, ARRAYSIZE(buf));
                std::string hex = PathUtils::WideToUtf8(buf);
                int r = 0, g = 0, b = 0;
                if (ParseHexRgb(hex, r, g, b)) {
                    updatingControls_ = true;
                    ::SendMessageW(sldR_, TBM_SETPOS, TRUE, r);
                    ::SendMessageW(sldG_, TBM_SETPOS, TRUE, g);
                    ::SendMessageW(sldB_, TBM_SETPOS, TRUE, b);
                    ::SetWindowTextW(edtR_, std::to_wstring(r).c_str());
                    ::SetWindowTextW(edtG_, std::to_wstring(g).c_str());
                    ::SetWindowTextW(edtB_, std::to_wstring(b).c_str());
                    swatchColor_ = RGB(r, g, b);
                    if (swatchBrush_) ::DeleteObject(swatchBrush_);
                    swatchBrush_ = ::CreateSolidBrush(swatchColor_);
                    ::InvalidateRect(stcColorSwatch_, nullptr, TRUE);
                    updatingControls_ = false;
                    ApplyColorChange(FormatHexRgb(r, g, b));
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
                ::SendMessageW(sldR_, TBM_SETPOS, TRUE, r);
                ::SendMessageW(sldG_, TBM_SETPOS, TRUE, g);
                ::SendMessageW(sldB_, TBM_SETPOS, TRUE, b);
                ::SetWindowTextW(edtHex_, PathUtils::Utf8ToWide(hex).c_str());
                swatchColor_ = RGB(r, g, b);
                if (swatchBrush_) ::DeleteObject(swatchBrush_);
                swatchBrush_ = ::CreateSolidBrush(swatchColor_);
                ::InvalidateRect(stcColorSwatch_, nullptr, TRUE);
                updatingControls_ = false;
                ApplyColorChange(hex);
                return 0;
            }
            break;
        }

        case WM_CLOSE:
            configManager_.FlushPendingSave();
            ::DestroyWindow(hwnd_);
            return 0;

        case WM_DESTROY:
            hwnd_ = nullptr;
            if (uiFont_ != nullptr) {
                ::DeleteObject(uiFont_);
                uiFont_ = nullptr;
            }
            if (swatchBrush_ != nullptr) {
                ::DeleteObject(swatchBrush_);
                swatchBrush_ = nullptr;
            }
            Logger::Info(L"SettingsDialog destroyed and resources released");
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
