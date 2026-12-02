#include "ui/TileWindow.h"
#include "core/MonitorManager.h"
#include "graphics/GraphicsContext.h"
#include "ui/FontLoader.h"
#include "utils/Logger.h"
#include "utils/PathUtils.h"

#include <ole2.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <unordered_set>

namespace flextile {

namespace {

constexpr wchar_t kTileWindowClass[] = L"flextile_TileWindow";

constexpr float kExpandedWidthDp = 328.0f;
constexpr float kExpandedHeaderDp = 40.0f;
constexpr float kExpandedPadDp = 12.0f;
constexpr float kCellWidthDp = 70.0f;
constexpr float kCellHeightDp = 74.0f;
constexpr float kCellGapDp = 8.0f;
constexpr int kColumns = 4;
constexpr int kMaxVisibleRows = 3;
constexpr int kSnapThresholdDp = 8;

constexpr float kHexRadiusDp = 38.0f;
constexpr float kHexGapDp = 4.0f;
constexpr float kHexSqrt3 = 1.7320508f;
constexpr float kHexSizeDp = kHexRadiusDp + kHexGapDp / kHexSqrt3; // ~40.31dp
constexpr float kHexPadSideDp = 106.0f; // 1.5 rings margin around outermost hex centers

enum ItemMenuCmd : UINT {
    kCmdOpenLocation = 2001,
    kCmdRenameItem = 2002,
    kCmdRemoveFromTile = 2003,
    kCmdMoveTop = 2004,
    kCmdMoveUp = 2005,
    kCmdMoveDown = 2006,
    kCmdCustomizeBox = 2010,
    kCmdNewBox = 2011,
    kCmdRemoveBox = 2012,
    kCmdToggleExpandDir = 2013,
    kCmdToggleContentAlign = 2014,
    kCmdAddDecoHex = 2015,
    kCmdRemoveDecoHex = 2016,
    kCmdResetHoneycomb = 2017,
    kCmdCenterBox = 2018,
    kCmdSaveLayout = 2019
};

void ComputeRadialParams(int n, float sweepDeg, float itemGap, float& outInnerR, float& outOuterR,
                         bool& outDualRing, int& outInnerCount) {
    constexpr float kDegToRad = 3.14159265f / 180.0f;
    float arcSpan = std::max(0.2f, sweepDeg * kDegToRad);
    float minSpacing = 60.0f + std::max(0.0f, itemGap);
    float singleR = std::max(95.0f, (static_cast<float>(std::max(1, n)) * minSpacing) / arcSpan);
    if (singleR > 165.0f && n >= 2) {
        outDualRing = true;
        outInnerCount = std::max(1, static_cast<int>(std::floor(static_cast<float>(n) * 0.38f)));
        int nOuter = n - outInnerCount;
        outInnerR = std::max(88.0f, (static_cast<float>(outInnerCount) * (minSpacing - 4.0f)) / arcSpan);
        outOuterR = std::max(outInnerR + minSpacing, (static_cast<float>(nOuter) * minSpacing) / arcSpan);
    } else {
        outDualRing = false;
        outInnerCount = n;
        outInnerR = singleR;
        outOuterR = singleR;
    }
}

std::vector<HexCoord> GenerateHexSpiral(int countNeeded, const std::vector<HexCoord>& blocked) {
    auto isBlocked = [&](int q, int r) {
        for (const auto& b : blocked) {
            if (b.q == q && b.r == r) return true;
        }
        return false;
    };
    std::vector<HexCoord> result;
    if (countNeeded <= 0) return result;
    if (!isBlocked(0, 0)) {
        result.push_back({0, 0});
    }
    static constexpr int kDirs[6][2] = {
        {1, -1}, {1, 0}, {0, 1}, {-1, 1}, {-1, 0}, {0, -1}
    };
    for (int ring = 1; static_cast<int>(result.size()) < countNeeded && ring <= 16; ++ring) {
        int q = -ring;
        int r = ring;
        for (int side = 0; side < 6 && static_cast<int>(result.size()) < countNeeded; ++side) {
            for (int step = 0; step < ring && static_cast<int>(result.size()) < countNeeded; ++step) {
                if (!isBlocked(q, r)) {
                    result.push_back({q, r});
                }
                q += kDirs[side][0];
                r += kDirs[side][1];
            }
        }
    }
    return result;
}

struct RenameDlgState {
    std::wstring initialTitle;
    std::wstring resultTitle;
    bool accepted = false;
};

INT_PTR CALLBACK RenameDlgProc(HWND hDlg, UINT msg, WPARAM wParam, LPARAM lParam) {
    constexpr int kEditId = 101;
    switch (msg) {
        case WM_INITDIALOG: {
            auto* state = reinterpret_cast<RenameDlgState*>(lParam);
            ::SetWindowLongPtrW(hDlg, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
            ::SetDlgItemTextW(hDlg, kEditId, state->initialTitle.c_str());
            HWND hEdit = ::GetDlgItem(hDlg, kEditId);
            if (hEdit) {
                ::SendMessageW(hEdit, EM_SETSEL, 0, -1);
                ::SetFocus(hEdit);
            }
            return FALSE;
        }
        case WM_COMMAND:
            if (LOWORD(wParam) == IDOK) {
                auto* state = reinterpret_cast<RenameDlgState*>(::GetWindowLongPtrW(hDlg, GWLP_USERDATA));
                wchar_t buf[256]{};
                ::GetDlgItemTextW(hDlg, kEditId, buf, ARRAYSIZE(buf));
                if (state) {
                    state->resultTitle = buf;
                    state->accepted = !state->resultTitle.empty();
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

bool TileWindow::RegisterWindowClass(HINSTANCE hInstance) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = TileWindow::WndProc;
    wc.hInstance = hInstance;
    wc.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kTileWindowClass;
    return ::RegisterClassExW(&wc) != 0 || ::GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
}

TileWindow::TileWindow(TileBoxConfig config, GlobalConfig globalConfig, TileCallbacks callbacks)
    : config_(std::move(config)),
      globalConfig_(std::move(globalConfig)),
      callbacks_(std::move(callbacks)) {}

TileWindow::~TileWindow() {
    Destroy();
}

void TileWindow::UpdateGlobalConfig(const GlobalConfig& globalConfig) {
    globalConfig_ = globalConfig;
}

void TileWindow::UpdateBoxConfig(const TileBoxConfig& boxConfig) {
    bool sizeChanged = (config_.shape != boxConfig.shape ||
                        config_.width != boxConfig.width ||
                        config_.height != boxConfig.height);
    bool posChanged = (config_.x != boxConfig.x ||
                       config_.y != boxConfig.y ||
                       config_.monitorId != boxConfig.monitorId);
    bool boxModelChanged = (config_.paddingTop != boxConfig.paddingTop ||
                          config_.paddingRight != boxConfig.paddingRight ||
                          config_.paddingBottom != boxConfig.paddingBottom ||
                          config_.paddingLeft != boxConfig.paddingLeft ||
                          config_.headerGap != boxConfig.headerGap ||
                          config_.headerOffsetX != boxConfig.headerOffsetX ||
                          config_.itemGap != boxConfig.itemGap ||
                          config_.expandLayout != boxConfig.expandLayout);
    config_ = boxConfig;
    if (config_.expandLayout == "honeycomb") {
        EnsureHoneycombCoordsPinned();
    }
    if (hwnd_ != nullptr) {
        if (expanded_ && isInitialized_ && boxModelChanged) {
            ComputeExpandedBoundsPx(collapsedRectPx_, expandedRectPx_);
            int pw = std::max<int>(1, expandedRectPx_.right - expandedRectPx_.left);
            int ph = std::max<int>(1, expandedRectPx_.bottom - expandedRectPx_.top);
            ::SetWindowPos(hwnd_, nullptr, expandedRectPx_.left, expandedRectPx_.top, pw, ph, SWP_NOZORDER | SWP_NOACTIVATE);
            ResizeRenderTarget(static_cast<UINT>(pw), static_cast<UINT>(ph));
        } else if ((sizeChanged || posChanged) && !expanded_ && isInitialized_) {
            float w = 0.0f, h = 0.0f;
            GetCurrentSizeDp(w, h);
            int pw = DpToPx(static_cast<int>(std::round(w)));
            int ph = DpToPx(static_cast<int>(std::round(h)));
            int physX = 0, physY = 0;
            UINT targetDpi = dpi_;
            if (posChanged) {
                MonitorManager::Instance().MonitorDpToVirtualPx(
                    config_.monitorId, config_.x, config_.y, physX, physY, targetDpi);
            }
            UINT flags = SWP_NOZORDER | SWP_NOACTIVATE;
            if (!posChanged) flags |= SWP_NOMOVE;
            if (!sizeChanged) flags |= SWP_NOSIZE;
            ::SetWindowPos(hwnd_, nullptr, physX, physY, pw, ph, flags);
            if (sizeChanged) {
                ResizeRenderTarget(static_cast<UINT>(pw), static_cast<UINT>(ph));
            }
        }
        Render();
    }
}

void TileWindow::GetCollapsedSizeDp(int& outWidthDp, int& outHeightDp) const {
    outWidthDp = std::clamp(config_.width, 60, 600);
    outHeightDp = std::clamp(config_.height, 32, 450);
}

void TileWindow::GetExpandedSizeDp(int& outWidthDp, int& outHeightDp) const {
    int itemCount = static_cast<int>(config_.items.size());
    float padT = static_cast<float>(config_.paddingTop);
    float padR = static_cast<float>(config_.paddingRight);
    float padB = static_cast<float>(config_.paddingBottom);
    float padL = static_cast<float>(config_.paddingLeft);
    float hdrH = 28.0f;
    float hdrGap = static_cast<float>(config_.headerGap);
    float contentTop = padT + hdrH + hdrGap;
    float gap = static_cast<float>(config_.itemGap);

    if (config_.expandLayout == "horizontal") {
        int cols = std::max(1, itemCount);
        outWidthDp = std::max(220, static_cast<int>(std::ceil(padL + padR + cols * kCellWidthDp + (cols - 1) * gap)));
        outHeightDp = static_cast<int>(std::ceil(contentTop + kCellHeightDp + padB));
    } else if (config_.expandLayout == "vertical") {
        constexpr int kMaxVertRows = 7;
        int rows = std::max(1, std::min(itemCount, kMaxVertRows));
        float rowStep = 32.0f + gap;
        outWidthDp = std::max(240, static_cast<int>(std::ceil(padL + 244.0f + padR)));
        outHeightDp = static_cast<int>(std::ceil(contentTop + rows * rowStep + padB));
    } else if (config_.expandLayout == "radial") {
        float rIn = 95.0f, rOut = 95.0f;
        bool dual = false;
        int inCnt = 0;
        ComputeRadialParams(itemCount, radialSweepDeg_ > 1.0f ? radialSweepDeg_ : 360.0f, gap, rIn, rOut, dual, inCnt);
        float maxR = dual ? rOut : rIn;
        int side = static_cast<int>(std::ceil((maxR + 58.0f) * 2.0f));
        outWidthDp = side;
        outHeightDp = side;
    } else if (config_.expandLayout == "honeycomb") {
        float minX = 0.0f, maxX = 0.0f, minY = 0.0f, maxY = 0.0f;
        ComputeHoneycombLayoutBounds(minX, maxX, minY, maxY);
        float dragMargin = isDraggingItem_ ? 76.0f : 0.0f;
        outWidthDp = std::max(180, static_cast<int>(std::ceil((maxX - minX) + kHexRadiusDp * 2.0f + padL + padR + dragMargin * 2.0f)));
        outHeightDp = std::max(140, static_cast<int>(std::ceil((maxY - minY) + kHexRadiusDp * 2.0f + padT + padB + hdrH + hdrGap + dragMargin * 2.0f)));
    } else {
        int rows = std::max(1, (itemCount + kColumns - 1) / kColumns);
        int visibleRows = std::min(rows, kMaxVisibleRows);
        float gridH = visibleRows * kCellHeightDp + std::max(0, visibleRows - 1) * gap;
        outWidthDp = static_cast<int>(std::ceil(padL + kColumns * kCellWidthDp + (kColumns - 1) * gap + padR));
        outHeightDp = static_cast<int>(std::ceil(contentTop + gridH + padB));
    }
}

void TileWindow::ComputeExpandedBoundsPx(const RECT& collapsedPx, RECT& outExpandedPx) {
    HMONITOR hm = ::MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    RECT rcWork{0, 0, 1920, 1040};
    if (::GetMonitorInfoW(hm, &mi)) {
        rcWork = mi.rcWork;
    }
    int workW = std::max<int>(200, rcWork.right - rcWork.left);
    int workH = std::max<int>(200, rcWork.bottom - rcWork.top);

    int expW_dp = 328, expH_dp = 240;
    GetExpandedSizeDp(expW_dp, expH_dp);
    int expW_px = std::min(DpToPx(expW_dp), workW - 16);
    int expH_px = std::min(DpToPx(expH_dp), workH - 16);

    if (config_.expandLayout == "radial") {
        int itemCount = static_cast<int>(config_.items.size());
        int cx = (collapsedPx.left + collapsedPx.right) / 2;
        int cy = (collapsedPx.top + collapsedPx.bottom) / 2;
        int probeRPx = DpToPx(150);

        bool nearLeft = (cx - probeRPx < rcWork.left);
        bool nearRight = (cx + probeRPx > rcWork.right);
        bool nearTop = (cy - probeRPx < rcWork.top);
        bool nearBottom = (cy + probeRPx > rcWork.bottom);

        if (nearLeft && nearTop) { radialStartDeg_ = 0.0f; radialSweepDeg_ = 90.0f; }
        else if (nearRight && nearTop) { radialStartDeg_ = 90.0f; radialSweepDeg_ = 90.0f; }
        else if (nearRight && nearBottom) { radialStartDeg_ = 180.0f; radialSweepDeg_ = 90.0f; }
        else if (nearLeft && nearBottom) { radialStartDeg_ = 270.0f; radialSweepDeg_ = 90.0f; }
        else if (nearLeft) { radialStartDeg_ = -90.0f; radialSweepDeg_ = 180.0f; }
        else if (nearRight) { radialStartDeg_ = 90.0f; radialSweepDeg_ = 180.0f; }
        else if (nearTop) { radialStartDeg_ = 0.0f; radialSweepDeg_ = 180.0f; }
        else if (nearBottom) { radialStartDeg_ = 180.0f; radialSweepDeg_ = 180.0f; }
        else { radialStartDeg_ = -90.0f; radialSweepDeg_ = 360.0f; }

        ComputeRadialParams(itemCount, radialSweepDeg_, static_cast<float>(config_.itemGap),
                            radialRadiusDp_, radialOuterRadiusDp_, radialDualRing_, radialInnerCount_);
        float maxR = radialDualRing_ ? radialOuterRadiusDp_ : radialRadiusDp_;
        int sideDp = static_cast<int>(std::ceil((maxR + 58.0f) * 2.0f));
        expW_px = std::min(DpToPx(sideDp), workW - 16);
        expH_px = std::min(DpToPx(sideDp), workH - 16);

        int x = std::clamp<int>(cx - expW_px / 2, rcWork.left + 8, std::max<int>(rcWork.left + 8, rcWork.right - expW_px - 8));
        int y = std::clamp<int>(cy - expH_px / 2, rcWork.top + 8, std::max<int>(rcWork.top + 8, rcWork.bottom - expH_px - 8));
        outExpandedPx = RECT{x, y, x + expW_px, y + expH_px};
        radialHubDp_ = D2D1::Point2F(PxToDpFloat(cx - x), PxToDpFloat(cy - y));
        return;
    }

    if (config_.expandLayout == "honeycomb") {
        float minX = 0.0f, maxX = 0.0f, minY = 0.0f, maxY = 0.0f;
        ComputeHoneycombLayoutBounds(minX, maxX, minY, maxY);
        float dragMargin = isDraggingItem_ ? 76.0f : 0.0f;
        int dragMarginPx = DpToPx(static_cast<int>(dragMargin));

        int x = collapsedPx.left - dragMarginPx;
        if (config_.expandDirection == "left" || (config_.expandDirection == "auto" && config_.contentAlign == "end")) {
            int candX = collapsedPx.right - expW_px + dragMarginPx;
            x = (candX >= rcWork.left) ? candX : (collapsedPx.left - dragMarginPx);
        } else if (config_.expandDirection == "right") {
            x = (collapsedPx.left + expW_px - dragMarginPx <= rcWork.right)
                    ? (collapsedPx.left - dragMarginPx)
                    : (collapsedPx.right - expW_px + dragMarginPx);
        } else {
            if (x + expW_px > rcWork.right) {
                x = collapsedPx.right - expW_px + dragMarginPx;
            }
        }
        x = std::clamp<int>(x, rcWork.left + 8, std::max<int>(rcWork.left + 8, rcWork.right - expW_px - 8));

        int y = collapsedPx.top - dragMarginPx;
        if (config_.expandDirection == "up") {
            int candY = collapsedPx.bottom - expH_px + dragMarginPx;
            y = (candY >= rcWork.top) ? candY : (collapsedPx.top - dragMarginPx);
        } else if (config_.expandDirection == "down") {
            y = (collapsedPx.top + expH_px - dragMarginPx <= rcWork.bottom)
                    ? (collapsedPx.top - dragMarginPx)
                    : (collapsedPx.bottom - expH_px + dragMarginPx);
        } else {
            if (y + expH_px > rcWork.bottom) {
                y = collapsedPx.bottom - expH_px + dragMarginPx;
            }
        }
        y = std::clamp<int>(y, rcWork.top + 8, std::max<int>(rcWork.top + 8, rcWork.bottom - expH_px - 8));

        outExpandedPx = RECT{x, y, x + expW_px, y + expH_px};
        float actualW = PxToDpFloat(expW_px);
        float actualH = PxToDpFloat(expH_px);
        float padT = static_cast<float>(config_.paddingTop);
        float padB = static_cast<float>(config_.paddingBottom);
        float padL = static_cast<float>(config_.paddingLeft);
        float padR = static_cast<float>(config_.paddingRight);
        float hdrH = 28.0f;
        float hdrGap = static_cast<float>(config_.headerGap);
        honeycombOriginDp_ = D2D1::Point2F(
            padL + (actualW - padL - padR) * 0.5f - (minX + maxX) * 0.5f,
            padT + hdrH + hdrGap + (actualH - padT - hdrH - hdrGap - padB) * 0.5f - (minY + maxY) * 0.5f);
        return;
    }

    int x = collapsedPx.left;
    if (config_.expandDirection == "left") {
        int candX = collapsedPx.right - expW_px;
        x = (candX >= rcWork.left) ? candX : collapsedPx.left;
    } else if (config_.expandDirection == "right") {
        x = (collapsedPx.left + expW_px <= rcWork.right) ? collapsedPx.left : (collapsedPx.right - expW_px);
    } else {
        if (x + expW_px > rcWork.right) {
            x = collapsedPx.right - expW_px;
        }
    }
    x = std::clamp<int>(x, rcWork.left + 8, std::max<int>(rcWork.left + 8, rcWork.right - expW_px - 8));

    int y = collapsedPx.top;
    if (config_.expandDirection == "up") {
        int candY = collapsedPx.bottom - expH_px;
        y = (candY >= rcWork.top) ? candY : collapsedPx.top;
    } else if (config_.expandDirection == "down") {
        y = (collapsedPx.top + expH_px <= rcWork.bottom) ? collapsedPx.top : (collapsedPx.bottom - expH_px);
    } else {
        if (y + expH_px > rcWork.bottom) {
            // Flip upward so bottom aligns with collapsed bottom
            y = collapsedPx.bottom - expH_px;
        }
    }
    y = std::clamp<int>(y, rcWork.top + 8, std::max<int>(rcWork.top + 8, rcWork.bottom - expH_px - 8));

    outExpandedPx = RECT{x, y, x + expW_px, y + expH_px};
}

void TileWindow::GetCurrentSizeDp(float& outWidthDp, float& outHeightDp) const {
    if (animating_ || expanded_) {
        float p = std::clamp(animProgress_, 0.0f, 1.2f);
        int cwPx = std::max<int>(1, collapsedRectPx_.right - collapsedRectPx_.left);
        int chPx = std::max<int>(1, collapsedRectPx_.bottom - collapsedRectPx_.top);
        int ewPx = std::max<int>(1, expandedRectPx_.right - expandedRectPx_.left);
        int ehPx = std::max<int>(1, expandedRectPx_.bottom - expandedRectPx_.top);
        outWidthDp = PxToDpFloat(cwPx + static_cast<int>(std::round((ewPx - cwPx) * p)));
        outHeightDp = PxToDpFloat(chPx + static_cast<int>(std::round((ehPx - chPx) * p)));
        return;
    }
    int cw = 0, ch = 0;
    GetCollapsedSizeDp(cw, ch);
    outWidthDp = static_cast<float>(cw);
    outHeightDp = static_cast<float>(ch);
}

int TileWindow::GetMaxScrollDp() const {
    int itemCount = static_cast<int>(config_.items.size());
    float padT = static_cast<float>(config_.paddingTop);
    float padR = static_cast<float>(config_.paddingRight);
    float padB = static_cast<float>(config_.paddingBottom);
    float padL = static_cast<float>(config_.paddingLeft);
    float contentTop = padT + 28.0f + static_cast<float>(config_.headerGap);
    float gap = static_cast<float>(config_.itemGap);

    if (config_.expandLayout == "horizontal") {
        float totalW = padL + padR + itemCount * kCellWidthDp + std::max(0, itemCount - 1) * gap;
        float curW = PxToDpFloat(std::max<int>(1, expandedRectPx_.right - expandedRectPx_.left));
        return std::max(0, static_cast<int>(std::ceil(totalW - curW)));
    }
    if (config_.expandLayout == "vertical") {
        float rowStep = 32.0f + gap;
        float totalH = itemCount * rowStep;
        float curH = PxToDpFloat(std::max<int>(1, expandedRectPx_.bottom - expandedRectPx_.top)) - contentTop - padB;
        return std::max(0, static_cast<int>(std::ceil(totalH - curH)));
    }
    if (config_.expandLayout == "radial" || config_.expandLayout == "honeycomb") {
        return 0;
    }
    int rows = std::max(1, (itemCount + kColumns - 1) / kColumns);
    float totalGridH = rows * kCellHeightDp + std::max(0, rows - 1) * gap;
    float curH = PxToDpFloat(std::max<int>(1, expandedRectPx_.bottom - expandedRectPx_.top)) - contentTop - padB;
    return std::max(0, static_cast<int>(std::ceil(totalGridH - curH)));
}

int TileWindow::DpToPx(int dp) const {
    return ::MulDiv(dp, static_cast<int>(dpi_), 96);
}

int TileWindow::PxToDp(int px) const {
    return ::MulDiv(px, 96, static_cast<int>(dpi_));
}

float TileWindow::PxToDpFloat(int px) const {
    return static_cast<float>(px) * 96.0f / static_cast<float>(dpi_);
}

TileWindow::DockSide TileWindow::GetDockSide() const {
    if (config_.contentAlign == "start") {
        return DockSide::None;
    }
    if (config_.contentAlign == "end") {
        return DockSide::Right;
    }
    if (hwnd_ == nullptr) return DockSide::None;
    RECT winRc{};
    if (!::GetWindowRect(hwnd_, &winRc)) return DockSide::None;

    HMONITOR hm = ::MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    if (!::GetMonitorInfoW(hm, &mi)) return DockSide::None;

    const RECT& work = mi.rcWork;
    int snapPx = DpToPx(12);
    if (winRc.left - work.left <= snapPx) {
        return DockSide::Left;
    }
    if (work.right - winRc.right <= snapPx) {
        return DockSide::Right;
    }
    return DockSide::None;
}

ComPtr<ID2D1PathGeometry> TileWindow::CreateAsymmetricRoundedRectGeometry(
    const D2D1_RECT_F& rect, float rTL, float rTR, float rBR, float rBL) const {
    auto factory = GraphicsContext::Instance().GetD2DFactory();
    if (!factory) return nullptr;

    float w = rect.right - rect.left;
    float h = rect.bottom - rect.top;
    float maxR = std::min(w, h) * 0.5f;
    rTL = std::clamp(rTL, 0.0f, maxR);
    rTR = std::clamp(rTR, 0.0f, maxR);
    rBR = std::clamp(rBR, 0.0f, maxR);
    rBL = std::clamp(rBL, 0.0f, maxR);

    ComPtr<ID2D1PathGeometry> geo;
    if (FAILED(factory->CreatePathGeometry(&geo)) || !geo) return nullptr;

    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(geo->Open(&sink)) || !sink) return nullptr;

    sink->BeginFigure(D2D1::Point2F(rect.left + rTL, rect.top), D2D1_FIGURE_BEGIN_FILLED);
    sink->AddLine(D2D1::Point2F(rect.right - rTR, rect.top));
    if (rTR > 0.0f) {
        sink->AddArc(D2D1::ArcSegment(D2D1::Point2F(rect.right, rect.top + rTR),
                                      D2D1::SizeF(rTR, rTR), 0.0f,
                                      D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
    }
    sink->AddLine(D2D1::Point2F(rect.right, rect.bottom - rBR));
    if (rBR > 0.0f) {
        sink->AddArc(D2D1::ArcSegment(D2D1::Point2F(rect.right - rBR, rect.bottom),
                                      D2D1::SizeF(rBR, rBR), 0.0f,
                                      D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
    }
    sink->AddLine(D2D1::Point2F(rect.left + rBL, rect.bottom));
    if (rBL > 0.0f) {
        sink->AddArc(D2D1::ArcSegment(D2D1::Point2F(rect.left, rect.bottom - rBL),
                                      D2D1::SizeF(rBL, rBL), 0.0f,
                                      D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
    }
    sink->AddLine(D2D1::Point2F(rect.left, rect.top + rTL));
    if (rTL > 0.0f) {
        sink->AddArc(D2D1::ArcSegment(D2D1::Point2F(rect.left + rTL, rect.top),
                                      D2D1::SizeF(rTL, rTL), 0.0f,
                                      D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
    }
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    sink->Close();
    return geo;
}

bool TileWindow::Create(HINSTANCE hInstance) {
    if (hwnd_ != nullptr) {
        return true;
    }

    int widthDp = 230;
    int heightDp = 42;
    GetCollapsedSizeDp(widthDp, heightDp);

    int physX = config_.x;
    int physY = config_.y;
    UINT targetDpi = 96;
    MonitorManager::Instance().MonitorDpToVirtualPx(
        config_.monitorId, config_.x, config_.y, physX, physY, targetDpi);

    hwnd_ = ::CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_NOREDIRECTIONBITMAP,
        kTileWindowClass,
        PathUtils::Utf8ToWide(config_.name).c_str(),
        WS_POPUP,
        physX,
        physY,
        widthDp,
        heightDp,
        nullptr,
        nullptr,
        hInstance,
        this);

    if (hwnd_ == nullptr) {
        Logger::Error(L"TileWindow CreateWindowExW failed, err=" + std::to_wstring(::GetLastError()));
        return false;
    }

    dpi_ = ::GetDpiForWindow(hwnd_);
    if (dpi_ == 0) dpi_ = targetDpi;

    int physW = DpToPx(widthDp);
    int physH = DpToPx(heightDp);
    RECT intendedRc{physX, physY, physX + physW, physY + physH};
    if (::MonitorFromRect(&intendedRc, MONITOR_DEFAULTTONULL) == nullptr) {
        std::string monId = config_.monitorId;
        int clampedX = config_.x;
        int clampedY = config_.y;
        if (MonitorManager::Instance().ClampRectToValidMonitor(intendedRc, monId, clampedX, clampedY)) {
            physX = intendedRc.left;
            physY = intendedRc.top;
            config_.monitorId = monId;
            config_.x = clampedX;
            config_.y = clampedY;
        }
    }
    ::SetWindowPos(hwnd_, HWND_BOTTOM, physX, physY, physW, physH, SWP_NOACTIVATE);

    if (!InitRenderResources()) {
        Destroy();
        return false;
    }

    // Register pure OLE IDropTarget (paired with RevokeDragDrop in Destroy)
    dropTarget_.Attach(new ShellHelper::TileDropTarget(
        [this](const std::vector<std::wstring>& paths, bool truncated) {
            OnFilesDropped(paths, truncated);
        }));
    HRESULT dragHr = ::RegisterDragDrop(hwnd_, dropTarget_.Get());
    if (SUCCEEDED(dragHr)) {
        dropRegistered_ = true;
    } else {
        Logger::Warning(L"RegisterDragDrop failed for tile " + PathUtils::Utf8ToWide(config_.id));
    }

    RequestIconsForVisibleItems();
    Render();
    ::ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
    visible_ = true;
    isInitialized_ = true;
    return true;
}

void TileWindow::Destroy() {
    isInitialized_ = false;
    if (hwnd_ != nullptr) {
        ::KillTimer(hwnd_, kAnimTimerId);
        ::KillTimer(hwnd_, kHoverExpandTimerId);
        ::KillTimer(hwnd_, kHoverCollapseTimerId);
    }
    if (dropRegistered_ && hwnd_ != nullptr) {
        ::RevokeDragDrop(hwnd_);
        dropRegistered_ = false;
    }
    if (dropTarget_) {
        dropTarget_->Detach();
        dropTarget_.Reset();
    }
    ReleaseRenderResources();
    if (hwnd_ != nullptr) {
        ::DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
}

void TileWindow::Show(bool visible) {
    visible_ = visible;
    if (hwnd_ != nullptr) {
        ::ShowWindow(hwnd_, visible ? SW_SHOWNOACTIVATE : SW_HIDE);
        if (visible) {
            SendToDesktopBottom();
            Render();
        }
    }
}

void TileWindow::SendToDesktopBottom() {
    if (hwnd_ != nullptr && visible_ && !expanded_) {
        ::SetWindowPos(hwnd_, HWND_BOTTOM, 0, 0, 0, 0,
                       SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
}

void TileWindow::RebuildRenderResources() {
    ReleaseRenderResources();
    if (hwnd_ != nullptr && InitRenderResources()) {
        Render();
    }
}

void TileWindow::RelocateToValidMonitor() {
    if (hwnd_ == nullptr) return;
    RECT rc{};
    ::GetWindowRect(hwnd_, &rc);
    std::string monId = config_.monitorId;
    int newDpX = config_.x;
    int newDpY = config_.y;
    if (MonitorManager::Instance().ClampRectToValidMonitor(rc, monId, newDpX, newDpY)) {
        config_.monitorId = monId;
        config_.x = newDpX;
        config_.y = newDpY;
        ::SetWindowPos(hwnd_, nullptr, rc.left, rc.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        if (callbacks_.onPlacementChanged) {
            callbacks_.onPlacementChanged(config_.id, config_.monitorId, config_.x, config_.y);
        }
        Logger::Info(L"Relocated out-of-bounds tile [" + PathUtils::Utf8ToWide(config_.id) + L"] into valid monitor");
    }
}

void TileWindow::CaptureLiveState(TileBoxConfig& outBox) const {
    outBox = config_;
    if (hwnd_ == nullptr) {
        return;
    }
    RECT rc{};
    if (expanded_) {
        rc = collapsedRectPx_;
    } else {
        ::GetWindowRect(hwnd_, &rc);
    }
    int wPx = std::max<int>(1, rc.right - rc.left);
    int hPx = std::max<int>(1, rc.bottom - rc.top);
    MonitorManager::Instance().VirtualPxToMonitorDp(
        rc.left, rc.top, wPx, hPx, outBox.monitorId, outBox.x, outBox.y);
    if (expanded_) {
        GetCollapsedSizeDp(outBox.width, outBox.height);
    } else {
        outBox.width = std::clamp(PxToDp(wPx), 60, 600);
        outBox.height = std::clamp(PxToDp(hPx), 32, 450);
    }
}

bool TileWindow::InitRenderResources() {
    auto& gfx = GraphicsContext::Instance();
    if (!gfx.IsInitialized()) return false;

    RECT rc{};
    ::GetClientRect(hwnd_, &rc);
    UINT widthPx = static_cast<UINT>(std::max<LONG>(1, rc.right - rc.left));
    UINT heightPx = static_cast<UINT>(std::max<LONG>(1, rc.bottom - rc.top));

    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width = widthPx;
    desc.Height = heightPx;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.Stereo = FALSE;
    desc.SampleDesc.Count = 1;
    desc.SampleDesc.Quality = 0;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.Scaling = DXGI_SCALING_STRETCH;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    desc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;

    HRESULT hr = gfx.GetDXGIFactory()->CreateSwapChainForComposition(
        gfx.GetD3DDevice(), &desc, nullptr, &swapChain_);
    if (FAILED(hr)) return false;

    hr = gfx.GetD2DDevice()->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &d2dContext_);
    if (FAILED(hr)) return false;

    if (!BindSwapChainBitmap()) return false;

    hr = gfx.GetDCompDevice()->CreateTargetForHwnd(hwnd_, TRUE, &dcompTarget_);
    if (FAILED(hr)) return false;

    hr = gfx.GetDCompDevice()->CreateVisual(&dcompVisual_);
    if (FAILED(hr)) return false;

    hr = dcompVisual_->SetContent(swapChain_.Get());
    if (FAILED(hr)) return false;

    hr = dcompTarget_->SetRoot(dcompVisual_.Get());
    if (FAILED(hr)) return false;

    hr = gfx.GetDCompDevice()->Commit();
    if (FAILED(hr)) return false;

    return true;
}

void TileWindow::ReleaseRenderResources() {
    bitmapCache_.clear();
    if (d2dContext_) {
        d2dContext_->SetTarget(nullptr);
    }
    targetBitmap_.Reset();
    dcompVisual_.Reset();
    dcompTarget_.Reset();
    d2dContext_.Reset();
    swapChain_.Reset();
}

bool TileWindow::BindSwapChainBitmap() {
    if (!swapChain_ || !d2dContext_) return false;

    ComPtr<IDXGISurface> surface;
    HRESULT hr = swapChain_->GetBuffer(0, IID_PPV_ARGS(&surface));
    if (FAILED(hr)) return false;

    D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        static_cast<float>(dpi_),
        static_cast<float>(dpi_));

    targetBitmap_.Reset();
    hr = d2dContext_->CreateBitmapFromDxgiSurface(surface.Get(), &props, &targetBitmap_);
    if (FAILED(hr)) return false;

    d2dContext_->SetTarget(targetBitmap_.Get());
    d2dContext_->SetDpi(static_cast<float>(dpi_), static_cast<float>(dpi_));
    return true;
}

void TileWindow::ResizeRenderTarget(UINT widthPx, UINT heightPx) {
    if (!swapChain_ || !d2dContext_) return;
    d2dContext_->SetTarget(nullptr);
    targetBitmap_.Reset();

    HRESULT hr = swapChain_->ResizeBuffers(
        2, std::max<UINT>(1, widthPx), std::max<UINT>(1, heightPx),
        DXGI_FORMAT_B8G8R8A8_UNORM, 0);
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
        GraphicsContext::Instance().HandleDeviceLost();
        return;
    }
    if (SUCCEEDED(hr)) {
        BindSwapChainBitmap();
    }
}

void TileWindow::RequestIconsForVisibleItems() {
    int iconPx = DpToPx(40);
    for (const auto& item : config_.items) {
        IconCache::Instance().RequestIcon(
            PathUtils::Utf8ToWide(item.targetPath),
            iconPx,
            hwnd_,
            kMsgIconReady);
    }
}

ID2D1Bitmap* TileWindow::GetOrCreateItemBitmap(const std::wstring& targetPath, int desiredPx,
                                              IconStatus& outStatus, int& outBmpW, int& outBmpH) {
    outBmpW = 0;
    outBmpH = 0;
    IconPixelData data;
    outStatus = IconCache::Instance().QueryIcon(targetPath, desiredPx, data);
    if (outStatus == IconStatus::Pending && hwnd_ != nullptr) {
        IconCache::Instance().RequestIcon(targetPath, desiredPx, hwnd_, kMsgIconReady);
    }
    if (outStatus != IconStatus::Ready || data.width <= 0 || data.height <= 0) {
        return nullptr;
    }

    auto it = bitmapCache_.find(targetPath);
    if (it != bitmapCache_.end() && it->second.version == data.version && it->second.bitmap) {
        outBmpW = it->second.pixelW;
        outBmpH = it->second.pixelH;
        return it->second.bitmap.Get();
    }

    D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    ComPtr<ID2D1Bitmap> bmp;
    HRESULT hr = d2dContext_->CreateBitmap(
        D2D1::SizeU(static_cast<UINT32>(data.width), static_cast<UINT32>(data.height)),
        data.bgraPremultiplied.data(),
        static_cast<UINT32>(data.width * 4),
        props,
        &bmp);
    if (FAILED(hr) || !bmp) return nullptr;

    outBmpW = data.width;
    outBmpH = data.height;
    bitmapCache_[targetPath] = CachedBitmap{data.version, data.width, data.height, bmp};
    return bmp.Get();
}

void TileWindow::DrawItemIcon(const TileItemConfig& item, const D2D1_RECT_F& iconRect, float cornerRadiusDp, int desiredPx) {
    std::wstring wPath = PathUtils::Utf8ToWide(item.targetPath);
    IconStatus status = IconStatus::Pending;
    int bmpPxW = 0, bmpPxH = 0;
    ID2D1Bitmap* bmp = GetOrCreateItemBitmap(wPath, desiredPx, status, bmpPxW, bmpPxH);

    float opacity = (status == IconStatus::InvalidPath) ? 0.35f : 1.0f;

    ComPtr<ID2D1SolidColorBrush> plateBrush;
    d2dContext_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.06f * opacity), &plateBrush);
    if (plateBrush) {
        d2dContext_->FillRoundedRectangle(D2D1::RoundedRect(iconRect, cornerRadiusDp, cornerRadiusDp), plateBrush.Get());
    }

    if (bmp != nullptr) {
        float slotW = iconRect.right - iconRect.left;
        float slotH = iconRect.bottom - iconRect.top;
        float nativeW = PxToDpFloat(bmpPxW);
        float nativeH = PxToDpFloat(bmpPxH);
        D2D1_RECT_F drawRect = iconRect;
        if (nativeW > 0.0f && nativeH > 0.0f) {
            float drawW = slotW;
            float drawH = slotH;
            if (nativeW < slotW && nativeH < slotH) {
                // Small icon (e.g. 16x16 / 32x32): center at natural size inside slot
                drawW = nativeW;
                drawH = nativeH;
            } else {
                float scale = std::min(slotW / nativeW, slotH / nativeH);
                drawW = nativeW * scale;
                drawH = nativeH * scale;
            }
            float cx = (iconRect.left + iconRect.right) * 0.5f;
            float cy = (iconRect.top + iconRect.bottom) * 0.5f;
            drawRect = D2D1::RectF(cx - drawW * 0.5f, cy - drawH * 0.5f, cx + drawW * 0.5f, cy + drawH * 0.5f);
        }
        d2dContext_->DrawBitmap(bmp, drawRect, opacity, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    } else {
        ComPtr<ID2D1SolidColorBrush> phBrush;
        D2D1_COLOR_F phColor = (status == IconStatus::InvalidPath)
                                   ? D2D1::ColorF(0.94f, 0.27f, 0.27f, 0.35f)
                                   : ParseHexColor(config_.accentColor, 0.35f);
        d2dContext_->CreateSolidColorBrush(phColor, &phBrush);
        if (phBrush) {
            D2D1_RECT_F inner{iconRect.left + 4.0f, iconRect.top + 4.0f, iconRect.right - 4.0f, iconRect.bottom - 4.0f};
            d2dContext_->FillRoundedRectangle(
                D2D1::RoundedRect(inner, std::max(2.0f, cornerRadiusDp - 2.0f), std::max(2.0f, cornerRadiusDp - 2.0f)),
                phBrush.Get());
        }
    }
}

D2D1_COLOR_F TileWindow::ParseHexColor(const std::string& hex, float alpha) {
    if (hex.size() == 7 && hex[0] == '#') {
        unsigned long rgb = std::strtoul(hex.c_str() + 1, nullptr, 16);
        float r = static_cast<float>((rgb >> 16) & 0xFF) / 255.0f;
        float g = static_cast<float>((rgb >> 8) & 0xFF) / 255.0f;
        float b = static_cast<float>(rgb & 0xFF) / 255.0f;
        return D2D1::ColorF(r, g, b, alpha);
    }
    return D2D1::ColorF(0.11f, 0.13f, 0.16f, alpha);
}

ComPtr<ID2D1PathGeometry> TileWindow::CreateHexagonGeometry(float cx, float cy, float radiusDp) const {
    auto factory = GraphicsContext::Instance().GetD2DFactory();
    if (!factory) return nullptr;
    ComPtr<ID2D1PathGeometry> geo;
    if (FAILED(factory->CreatePathGeometry(&geo)) || !geo) return nullptr;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(geo->Open(&sink)) || !sink) return nullptr;

    constexpr float kDegToRad = 3.14159265f / 180.0f;
    D2D1_POINT_2F pts[6]{};
    for (int k = 0; k < 6; ++k) {
        float rad = (60.0f * static_cast<float>(k) - 30.0f) * kDegToRad;
        pts[k] = D2D1::Point2F(cx + radiusDp * std::cos(rad), cy + radiusDp * std::sin(rad));
    }
    sink->BeginFigure(pts[0], D2D1_FIGURE_BEGIN_FILLED);
    sink->AddLines(pts + 1, 5);
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    sink->Close();
    return geo;
}

void TileWindow::ResolveHoneycombCoords(std::vector<HexCoord>& outItemCoords) const {
    outItemCoords.resize(config_.items.size());
    std::vector<HexCoord> occupied;
    occupied.reserve(config_.items.size() + config_.decorativeHexes.size());
    for (const auto& d : config_.decorativeHexes) {
        occupied.push_back(d);
    }
    int needSpiral = 0;
    for (size_t i = 0; i < config_.items.size(); ++i) {
        if (config_.items[i].hasHexPos) {
            HexCoord c{config_.items[i].hexQ, config_.items[i].hexR};
            outItemCoords[i] = c;
            occupied.push_back(c);
        } else {
            ++needSpiral;
        }
    }
    if (needSpiral > 0) {
        std::vector<HexCoord> spiral = GenerateHexSpiral(needSpiral, occupied);
        size_t sIdx = 0;
        for (size_t i = 0; i < config_.items.size(); ++i) {
            if (!config_.items[i].hasHexPos) {
                if (sIdx < spiral.size()) {
                    outItemCoords[i] = spiral[sIdx++];
                } else {
                    outItemCoords[i] = {static_cast<int>(i), 0};
                }
            }
        }
    }
}

void TileWindow::EnsureHoneycombCoordsPinned() {
    if (config_.expandLayout != "honeycomb") return;
    bool anyUnpinned = false;
    for (const auto& item : config_.items) {
        if (!item.hasHexPos) {
            anyUnpinned = true;
            break;
        }
    }
    if (!anyUnpinned) return;

    std::vector<HexCoord> resolved;
    ResolveHoneycombCoords(resolved);
    for (size_t i = 0; i < config_.items.size() && i < resolved.size(); ++i) {
        config_.items[i].hasHexPos = true;
        config_.items[i].hexQ = resolved[i].q;
        config_.items[i].hexR = resolved[i].r;
    }
    if (isInitialized_ && callbacks_.onBoxQuickUpdate) {
        callbacks_.onBoxQuickUpdate(config_);
    }
}

void TileWindow::ComputeHoneycombLayoutBounds(float& outMinX, float& outMaxX, float& outMinY, float& outMaxY) const {
    std::vector<HexCoord> coords;
    ResolveHoneycombCoords(coords);
    for (const auto& d : config_.decorativeHexes) {
        coords.push_back(d);
    }
    if (coords.empty()) {
        outMinX = outMaxX = outMinY = outMaxY = 0.0f;
        return;
    }
    float hexSizeDp = kHexRadiusDp + static_cast<float>(config_.itemGap) / kHexSqrt3;
    outMinX = 1e6f;
    outMaxX = -1e6f;
    outMinY = 1e6f;
    outMaxY = -1e6f;
    for (const auto& c : coords) {
        float x = hexSizeDp * kHexSqrt3 * (static_cast<float>(c.q) + static_cast<float>(c.r) * 0.5f);
        float y = hexSizeDp * 1.5f * static_cast<float>(c.r);
        outMinX = std::min(outMinX, x);
        outMaxX = std::max(outMaxX, x);
        outMinY = std::min(outMinY, y);
        outMaxY = std::max(outMaxY, y);
    }
}

D2D1_POINT_2F TileWindow::HexToDp(int q, int r) const {
    float hexSizeDp = kHexRadiusDp + static_cast<float>(config_.itemGap) / kHexSqrt3;
    float x = honeycombOriginDp_.x + hexSizeDp * kHexSqrt3 * (static_cast<float>(q) + static_cast<float>(r) * 0.5f);
    float y = honeycombOriginDp_.y + hexSizeDp * 1.5f * static_cast<float>(r);
    return D2D1::Point2F(x, y);
}

HexCoord TileWindow::DpToHex(float dpX, float dpY) const {
    float hexSizeDp = kHexRadiusDp + static_cast<float>(config_.itemGap) / kHexSqrt3;
    float dx = dpX - honeycombOriginDp_.x;
    float dy = dpY - honeycombOriginDp_.y;
    float qf = ((kHexSqrt3 / 3.0f) * dx - (1.0f / 3.0f) * dy) / hexSizeDp;
    float rf = ((2.0f / 3.0f) * dy) / hexSizeDp;
    float sf = -qf - rf;

    int qi = static_cast<int>(std::round(qf));
    int ri = static_cast<int>(std::round(rf));
    int si = static_cast<int>(std::round(sf));

    float qDiff = std::abs(static_cast<float>(qi) - qf);
    float rDiff = std::abs(static_cast<float>(ri) - rf);
    float sDiff = std::abs(static_cast<float>(si) - sf);

    if (qDiff > rDiff && qDiff > sDiff) {
        qi = -ri - si;
    } else if (rDiff > sDiff) {
        ri = -qi - si;
    }
    return HexCoord{qi, ri};
}

bool TileWindow::IsDecorativeHex(int q, int r) const {
    for (const auto& d : config_.decorativeHexes) {
        if (d.q == q && d.r == r) return true;
    }
    return false;
}

void TileWindow::Render() {
    if (!d2dContext_ || !swapChain_) return;

    float w = 0.0f, h = 0.0f;
    GetCurrentSizeDp(w, h);
    hitRects_.clear();

    const float borderW = static_cast<float>(config_.borderWidth);
    const float inset = std::max(0.5f, borderW * 0.5f);
    const float targetRadius = expanded_ ? 18.0f : static_cast<float>(config_.borderRadius);
    const float maxRadius = std::min(w, h) * 0.5f - inset;
    const float radius = std::min(targetRadius, maxRadius);

    D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(
        D2D1::RectF(inset, inset, w - inset, h - inset), radius, radius);

    d2dContext_->BeginDraw();
    d2dContext_->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));

    bool isFreeformExpanded = (expanded_ || animProgress_ > 0.35f) &&
                              (config_.expandLayout == "radial" || config_.expandLayout == "honeycomb");
    if (!isFreeformExpanded) {
        float alpha = static_cast<float>(config_.bgAlpha);
        if (config_.material == "ghost") {
            alpha = expanded_ ? 0.72f : 0.06f;
        } else if (config_.material == "solid") {
            alpha = 1.0f;
        }

        DockSide dock = (!expanded_ && animProgress_ <= 0.35f) ? GetDockSide() : DockSide::None;
        float dockEdgeR = std::min(2.0f, radius);
        float rTL = (dock == DockSide::Left) ? dockEdgeR : radius;
        float rBL = (dock == DockSide::Left) ? dockEdgeR : radius;
        float rTR = (dock == DockSide::Right) ? dockEdgeR : radius;
        float rBR = (dock == DockSide::Right) ? dockEdgeR : radius;

        ComPtr<ID2D1PathGeometry> asymGeo;
        if (dock != DockSide::None) {
            asymGeo = CreateAsymmetricRoundedRectGeometry(rr.rect, rTL, rTR, rBR, rBL);
        }

        ComPtr<ID2D1SolidColorBrush> bgBrush;
        d2dContext_->CreateSolidColorBrush(ParseHexColor(config_.bgColor, alpha), &bgBrush);
        if (bgBrush) {
            if (asymGeo) d2dContext_->FillGeometry(asymGeo.Get(), bgBrush.Get());
            else d2dContext_->FillRoundedRectangle(rr, bgBrush.Get());
        }

        if (config_.material == "glass") {
            D2D1_GRADIENT_STOP stops[2]{};
            stops[0].position = 0.0f;
            stops[0].color = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.14f);
            stops[1].position = 1.0f;
            stops[1].color = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.02f);

            ComPtr<ID2D1GradientStopCollection> stopCol;
            d2dContext_->CreateGradientStopCollection(stops, 2, &stopCol);
            if (stopCol) {
                ComPtr<ID2D1LinearGradientBrush> gradBrush;
                d2dContext_->CreateLinearGradientBrush(
                    D2D1::LinearGradientBrushProperties(D2D1::Point2F(0, 0), D2D1::Point2F(0, h)),
                    stopCol.Get(), &gradBrush);
                if (gradBrush) {
                    if (asymGeo) d2dContext_->FillGeometry(asymGeo.Get(), gradBrush.Get());
                    else d2dContext_->FillRoundedRectangle(rr, gradBrush.Get());
                }
            }
        }

        if (borderW > 0.0f) {
            float borderAlpha = (config_.material == "ghost") ? 0.28f : 0.18f;
            ComPtr<ID2D1SolidColorBrush> borderBrush;
            d2dContext_->CreateSolidColorBrush(ParseHexColor(config_.borderColor, borderAlpha), &borderBrush);
            if (borderBrush) {
                if (asymGeo) d2dContext_->DrawGeometry(asymGeo.Get(), borderBrush.Get(), borderW);
                else d2dContext_->DrawRoundedRectangle(rr, borderBrush.Get(), borderW);
            }
        }
    }

    if (expanded_ || animProgress_ > 0.35f) {
        RenderExpanded(w, h);
    } else {
        RenderCollapsed(w, h);
    }

    HRESULT hr = d2dContext_->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        GraphicsContext::Instance().HandleDeviceLost();
        return;
    }

    hr = swapChain_->Present(1, 0);
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
        GraphicsContext::Instance().HandleDeviceLost();
    }
}

void TileWindow::RenderCollapsed(float w, float h) {
    auto dwrite = GraphicsContext::Instance().GetDWriteFactory();
    std::wstring fontName = PathUtils::Utf8ToWide(config_.fontFamily);
    ComPtr<IDWriteFontCollection1> customFontCol;
    if (!config_.customFontFile.empty()) {
        std::wstring customFamily;
        if (FontLoader::Instance().ResolveCustomFont(config_.customFontFile, customFamily, customFontCol)) {
            fontName = std::move(customFamily);
        }
    }
    IDWriteFontCollection* fontColPtr = customFontCol.Get();
    DWRITE_FONT_WEIGHT fontWeight = static_cast<DWRITE_FONT_WEIGHT>(config_.fontWeight);
    std::wstring title = PathUtils::Utf8ToWide(config_.name);
    float iconR = static_cast<float>(std::min(config_.iconRadius, 12));
    bool mirrorRight = (GetDockSide() == DockSide::Right);

    if (config_.shape == "1x1") {
        const float boxSize = 44.0f;
        const float boxX = (w - boxSize) * 0.5f;
        const float boxY = 10.0f;
        ComPtr<ID2D1SolidColorBrush> plateBrush;
        d2dContext_->CreateSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.22f), &plateBrush);
        if (plateBrush) {
            d2dContext_->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(boxX, boxY, boxX + boxSize, boxY + boxSize), 10.0f, 10.0f),
                plateBrush.Get());
        }

        const float cellSize = 16.0f;
        const float gap = 4.0f;
        const float startX = boxX + 4.0f;
        const float startY = boxY + 4.0f;
        for (int i = 0; i < 4 && i < static_cast<int>(config_.items.size()); ++i) {
            int col = i % 2;
            int row = i / 2;
            float cx = startX + col * (cellSize + gap);
            float cy = startY + row * (cellSize + gap);
            DrawItemIcon(config_.items[i], D2D1::RectF(cx, cy, cx + cellSize, cy + cellSize),
                         std::min(iconR, 4.0f), DpToPx(32));
        }

        if (dwrite) {
            ComPtr<IDWriteTextFormat> fmt;
            dwrite->CreateTextFormat(fontName.c_str(), fontColPtr,
                                     fontWeight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                     11.0f, L"zh-CN", &fmt);
            if (fmt) {
                fmt->SetTextAlignment(mirrorRight ? DWRITE_TEXT_ALIGNMENT_TRAILING : DWRITE_TEXT_ALIGNMENT_CENTER);
                fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
                fmt->SetTrimming(&trim, nullptr);
                ComPtr<ID2D1SolidColorBrush> textBrush;
                d2dContext_->CreateSolidColorBrush(ParseHexColor(config_.textColor, 0.95f), &textBrush);
                if (textBrush) {
                    d2dContext_->DrawTextW(title.c_str(), static_cast<UINT32>(title.size()), fmt.Get(),
                                           D2D1::RectF(6.0f, 58.0f, w - 6.0f, h - 4.0f), textBrush.Get());
                }
            }
        }
    } else if (config_.shape == "2x1") {
        ComPtr<ID2D1SolidColorBrush> barBrush;
        d2dContext_->CreateSolidColorBrush(ParseHexColor(config_.accentColor, 1.0f), &barBrush);
        if (barBrush) {
            D2D1_RECT_F barRect = mirrorRight
                                      ? D2D1::RectF(w - 15.0f, 18.0f, w - 12.0f, h - 18.0f)
                                      : D2D1::RectF(12.0f, 18.0f, 15.0f, h - 18.0f);
            d2dContext_->FillRoundedRectangle(D2D1::RoundedRect(barRect, 1.5f, 1.5f), barBrush.Get());
        }

        const float qSize = 34.0f;
        const float qY = (h - qSize) * 0.5f;
        float textLeft = mirrorRight ? (12.0f + 2.0f * qSize + 14.0f) : 22.0f;
        float textRight = mirrorRight ? (w - 22.0f) : (w - 12.0f - 2.0f * qSize - 14.0f);
        DWRITE_TEXT_ALIGNMENT txtAlign = mirrorRight ? DWRITE_TEXT_ALIGNMENT_TRAILING : DWRITE_TEXT_ALIGNMENT_LEADING;

        if (dwrite) {
            ComPtr<IDWriteTextFormat> fmt;
            dwrite->CreateTextFormat(fontName.c_str(), fontColPtr,
                                     fontWeight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                     12.0f, L"zh-CN", &fmt);
            if (fmt) {
                fmt->SetTextAlignment(txtAlign);
                fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
                fmt->SetTrimming(&trim, nullptr);
                ComPtr<ID2D1SolidColorBrush> textBrush;
                d2dContext_->CreateSolidColorBrush(ParseHexColor(config_.textColor, 0.95f), &textBrush);
                if (textBrush) {
                    d2dContext_->DrawTextW(title.c_str(), static_cast<UINT32>(title.size()), fmt.Get(),
                                           D2D1::RectF(textLeft, 18.0f, textRight, 38.0f), textBrush.Get());
                }
            }

            std::wstring sub = std::to_wstring(config_.items.size()) + L" 项";
            ComPtr<IDWriteTextFormat> subFmt;
            dwrite->CreateTextFormat(fontName.c_str(), nullptr,
                                     DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                     10.5f, L"zh-CN", &subFmt);
            if (subFmt) {
                subFmt->SetTextAlignment(txtAlign);
                ComPtr<ID2D1SolidColorBrush> subBrush;
                d2dContext_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.55f), &subBrush);
                if (subBrush) {
                    d2dContext_->DrawTextW(sub.c_str(), static_cast<UINT32>(sub.size()), subFmt.Get(),
                                           D2D1::RectF(textLeft, 40.0f, textRight, 58.0f), subBrush.Get());
                }
            }
        }

        for (int i = 0; i < 2 && i < static_cast<int>(config_.items.size()); ++i) {
            float qX = mirrorRight
                           ? (12.0f + static_cast<float>(i) * (qSize + 6.0f))
                           : (w - 12.0f - (2 - i) * qSize - (1 - i) * 6.0f);
            D2D1_RECT_F qRect{qX, qY, qX + qSize, qY + qSize};
            if (hoveredItemIndex_ == i) {
                ComPtr<ID2D1SolidColorBrush> hoverBrush;
                d2dContext_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.14f), &hoverBrush);
                if (hoverBrush) {
                    d2dContext_->FillRoundedRectangle(D2D1::RoundedRect(qRect, iconR, iconR), hoverBrush.Get());
                }
            }
            DrawItemIcon(config_.items[i], qRect, iconR, DpToPx(36));
            hitRects_.push_back(HitRect{qRect, i, false});
        }
    } else if (config_.shape == "2x2") {
        ComPtr<ID2D1SolidColorBrush> dotBrush;
        d2dContext_->CreateSolidColorBrush(ParseHexColor(config_.accentColor, 1.0f), &dotBrush);
        if (dotBrush) {
            float dotX = mirrorRight ? (w - 16.0f) : 16.0f;
            d2dContext_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(dotX, 20.0f), 3.5f, 3.5f), dotBrush.Get());
        }
        if (dwrite) {
            ComPtr<IDWriteTextFormat> fmt;
            dwrite->CreateTextFormat(fontName.c_str(), fontColPtr,
                                     fontWeight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                     12.0f, L"zh-CN", &fmt);
            if (fmt) {
                fmt->SetTextAlignment(mirrorRight ? DWRITE_TEXT_ALIGNMENT_TRAILING : DWRITE_TEXT_ALIGNMENT_LEADING);
                fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
                fmt->SetTrimming(&trim, nullptr);
                ComPtr<ID2D1SolidColorBrush> textBrush;
                d2dContext_->CreateSolidColorBrush(ParseHexColor(config_.textColor, 0.95f), &textBrush);
                if (textBrush) {
                    D2D1_RECT_F titleRect = mirrorRight
                                                ? D2D1::RectF(12.0f, 10.0f, w - 26.0f, 30.0f)
                                                : D2D1::RectF(26.0f, 10.0f, w - 12.0f, 30.0f);
                    d2dContext_->DrawTextW(title.c_str(), static_cast<UINT32>(title.size()), fmt.Get(),
                                           titleRect, textBrush.Get());
                }
            }
        }

        const float cellSize = 52.0f;
        const float gap = 10.0f;
        const float startX = (w - (cellSize * 2 + gap)) * 0.5f;
        const float startY = 38.0f;
        for (int i = 0; i < 4 && i < static_cast<int>(config_.items.size()); ++i) {
            int col = i % 2;
            int row = i / 2;
            float cx = startX + col * (cellSize + gap);
            float cy = startY + row * (cellSize + gap);
            D2D1_RECT_F cellRect{cx, cy, cx + cellSize, cy + cellSize};
            ComPtr<ID2D1SolidColorBrush> borderBrush;
            d2dContext_->CreateSolidColorBrush(
                D2D1::ColorF(1.0f, 1.0f, 1.0f, static_cast<float>(config_.gridBorderAlpha)), &borderBrush);
            if (borderBrush) {
                d2dContext_->DrawRoundedRectangle(D2D1::RoundedRect(cellRect, iconR, iconR), borderBrush.Get(), 1.0f);
            }
            D2D1_RECT_F iconRect{cx + 8.0f, cy + 8.0f, cx + cellSize - 8.0f, cy + cellSize - 8.0f};
            DrawItemIcon(config_.items[i], iconRect, iconR, DpToPx(40));
        }
    } else {
        float dotR = static_cast<float>(config_.dotSize) * 0.5f;
        float dotCx = mirrorRight ? (w - 16.0f - dotR) : (16.0f + dotR);
        float dotCy = h * 0.5f;
        ComPtr<ID2D1SolidColorBrush> dotBrush;
        d2dContext_->CreateSolidColorBrush(ParseHexColor(config_.accentColor, 1.0f), &dotBrush);
        if (dotBrush) {
            d2dContext_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(dotCx, dotCy), dotR, dotR), dotBrush.Get());
        }

        std::wstring countText = std::to_wstring(config_.items.size());
        float badgeW = 24.0f, badgeH = 18.0f;
        float badgeX = mirrorRight ? 14.0f : (w - 14.0f - badgeW);
        float badgeY = (h - badgeH) * 0.5f;
        ComPtr<ID2D1SolidColorBrush> badgeBg;
        d2dContext_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.10f), &badgeBg);
        if (badgeBg) {
            d2dContext_->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(badgeX, badgeY, badgeX + badgeW, badgeY + badgeH), 9.0f, 9.0f),
                badgeBg.Get());
        }

        if (dwrite) {
            ComPtr<IDWriteTextFormat> fmt;
            dwrite->CreateTextFormat(fontName.c_str(), fontColPtr,
                                     fontWeight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                     static_cast<float>(config_.fontSize), L"zh-CN", &fmt);
            if (fmt) {
                fmt->SetTextAlignment(mirrorRight ? DWRITE_TEXT_ALIGNMENT_TRAILING : DWRITE_TEXT_ALIGNMENT_LEADING);
                fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
                fmt->SetTrimming(&trim, nullptr);
                ComPtr<ID2D1SolidColorBrush> textBrush;
                d2dContext_->CreateSolidColorBrush(ParseHexColor(config_.textColor, 0.96f), &textBrush);
                if (textBrush) {
                    D2D1_RECT_F titleRect = mirrorRight
                                                ? D2D1::RectF(badgeX + badgeW + 6.0f, 0.0f, dotCx - dotR - 8.0f, h)
                                                : D2D1::RectF(dotCx + dotR + 8.0f, 0.0f, badgeX - 6.0f, h);
                    d2dContext_->DrawTextW(title.c_str(), static_cast<UINT32>(title.size()), fmt.Get(),
                                           titleRect, textBrush.Get());
                }
            }
            ComPtr<IDWriteTextFormat> countFmt;
            dwrite->CreateTextFormat(fontName.c_str(), nullptr,
                                     DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                     11.0f, L"zh-CN", &countFmt);
            if (countFmt) {
                countFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                countFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                ComPtr<ID2D1SolidColorBrush> countBrush;
                d2dContext_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.65f), &countBrush);
                if (countBrush) {
                    d2dContext_->DrawTextW(countText.c_str(), static_cast<UINT32>(countText.size()), countFmt.Get(),
                                           D2D1::RectF(badgeX, badgeY, badgeX + badgeW, badgeY + badgeH), countBrush.Get());
                }
            }
        }
    }
}

void TileWindow::RenderExpanded(float w, float h) {
    auto dwrite = GraphicsContext::Instance().GetDWriteFactory();
    std::wstring fontName = PathUtils::Utf8ToWide(config_.fontFamily);
    ComPtr<IDWriteFontCollection1> customFontCol;
    if (!config_.customFontFile.empty()) {
        std::wstring customFamily;
        if (FontLoader::Instance().ResolveCustomFont(config_.customFontFile, customFamily, customFontCol)) {
            fontName = std::move(customFamily);
        }
    }
    IDWriteFontCollection* fontColPtr = customFontCol.Get();
    DWRITE_FONT_WEIGHT fontWeight = static_cast<DWRITE_FONT_WEIGHT>(config_.fontWeight);
    std::wstring title = PathUtils::Utf8ToWide(config_.name);

    // Resolve independent item app-name font
    std::wstring itemFontName = PathUtils::Utf8ToWide(config_.itemFontFamily);
    ComPtr<IDWriteFontCollection1> itemFontCol;
    if (!config_.itemCustomFontFile.empty()) {
        std::wstring customItemFam;
        if (FontLoader::Instance().ResolveCustomFont(config_.itemCustomFontFile, customItemFam, itemFontCol)) {
            itemFontName = std::move(customItemFam);
        }
    }

    ComPtr<IDWriteTextFormat> itemFmt;
    if (dwrite) {
        dwrite->CreateTextFormat(itemFontName.c_str(), itemFontCol.Get(),
                                 static_cast<DWRITE_FONT_WEIGHT>(config_.itemFontWeight),
                                 DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                 static_cast<float>(config_.itemFontSize), L"zh-CN", &itemFmt);
        if (itemFmt) {
            itemFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            itemFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
            itemFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            itemFmt->SetTrimming(&trim, nullptr);
        }
    }

    if (config_.expandLayout == "radial") {
        RenderExpandedRadial(w, h, itemFmt.Get());
        return;
    }
    if (config_.expandLayout == "honeycomb") {
        RenderExpandedHoneycomb(w, h, itemFmt.Get());
        return;
    }

    // Header for grid / horizontal / vertical
    float padT = static_cast<float>(config_.paddingTop);
    float padL = static_cast<float>(config_.paddingLeft);
    float padR = static_cast<float>(config_.paddingRight);
    float hdrOffX = static_cast<float>(config_.headerOffsetX);
    float hdrCy = padT + 14.0f;

    float dotX = std::clamp(padL + 6.0f + hdrOffX, 8.0f, w - padR - 42.0f);
    ComPtr<ID2D1SolidColorBrush> dotBrush;
    d2dContext_->CreateSolidColorBrush(ParseHexColor(config_.accentColor, 1.0f), &dotBrush);
    if (dotBrush) {
        d2dContext_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(dotX, hdrCy), 4.0f, 4.0f), dotBrush.Get());
    }

    D2D1_RECT_F closeRect{w - padR - 24.0f, padT + 2.0f, w - padR, padT + 26.0f};
    hitRects_.push_back(HitRect{closeRect, -1, true});
    if (hoveredCloseBtn_) {
        ComPtr<ID2D1SolidColorBrush> closeHover;
        d2dContext_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.14f), &closeHover);
        if (closeHover) {
            d2dContext_->FillRoundedRectangle(D2D1::RoundedRect(closeRect, 6.0f, 6.0f), closeHover.Get());
        }
    }
    ComPtr<ID2D1SolidColorBrush> closeBrush;
    d2dContext_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, hoveredCloseBtn_ ? 0.95f : 0.65f), &closeBrush);
    if (closeBrush) {
        d2dContext_->DrawLine(D2D1::Point2F(closeRect.left + 7.0f, closeRect.top + 7.0f),
                              D2D1::Point2F(closeRect.right - 7.0f, closeRect.bottom - 7.0f), closeBrush.Get(), 1.5f);
        d2dContext_->DrawLine(D2D1::Point2F(closeRect.right - 7.0f, closeRect.top + 7.0f),
                              D2D1::Point2F(closeRect.left + 7.0f, closeRect.bottom - 7.0f), closeBrush.Get(), 1.5f);
    }

    if (dwrite) {
        ComPtr<IDWriteTextFormat> hdrFmt;
        dwrite->CreateTextFormat(fontName.c_str(), fontColPtr,
                                 fontWeight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                 static_cast<float>(config_.fontSize), L"zh-CN", &hdrFmt);
        if (hdrFmt) {
            hdrFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            hdrFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            hdrFmt->SetTrimming(&trim, nullptr);
            ComPtr<ID2D1SolidColorBrush> textBrush;
            d2dContext_->CreateSolidColorBrush(ParseHexColor(config_.textColor, 0.96f), &textBrush);
            if (textBrush) {
                float textLeft = std::clamp(dotX + 10.0f, 18.0f, closeRect.left - 8.0f);
                d2dContext_->DrawTextW(title.c_str(), static_cast<UINT32>(title.size()), hdrFmt.Get(),
                                       D2D1::RectF(textLeft, padT, closeRect.left - 4.0f, padT + 28.0f), textBrush.Get());
            }
        }
    }

    if (config_.expandLayout == "horizontal") {
        RenderExpandedHorizontal(w, h, itemFmt.Get());
    } else if (config_.expandLayout == "vertical") {
        RenderExpandedVertical(w, h, itemFmt.Get());
    } else {
        RenderExpandedGrid(w, h, itemFmt.Get(), itemFontCol.Get());
    }

    if (isDraggingItem_ && pressedItemIdx_ >= 0 && pressedItemIdx_ < static_cast<int>(config_.items.size())) {
        float fx = PxToDpFloat(dragCurrentPx_.x);
        float fy = PxToDpFloat(dragCurrentPx_.y);
        D2D1_RECT_F ghostBg{fx - 22.0f, fy - 22.0f, fx + 22.0f, fy + 22.0f};
        ComPtr<ID2D1SolidColorBrush> bgBr;
        d2dContext_->CreateSolidColorBrush(ParseHexColor(config_.accentColor, 0.28f), &bgBr);
        if (bgBr) {
            d2dContext_->FillRoundedRectangle(D2D1::RoundedRect(ghostBg, 10.0f, 10.0f), bgBr.Get());
        }
        D2D1_RECT_F ghostIcon{fx - 16.0f, fy - 16.0f, fx + 16.0f, fy + 16.0f};
        DrawItemIcon(config_.items[pressedItemIdx_], ghostIcon, static_cast<float>(config_.iconRadius), DpToPx(32));
    }
}

void TileWindow::RenderExpandedGrid(float w, float h, IDWriteTextFormat* itemFmt, IDWriteFontCollection* /*itemFontCol*/) {
    float padL = static_cast<float>(config_.paddingLeft);
    float padR = static_cast<float>(config_.paddingRight);
    float padB = static_cast<float>(config_.paddingBottom);
    float contentTop = static_cast<float>(config_.paddingTop) + 28.0f + static_cast<float>(config_.headerGap);
    float gap = static_cast<float>(config_.itemGap);

    D2D1_RECT_F clipRect{padL, contentTop, w - padR, h - padB};
    d2dContext_->PushAxisAlignedClip(clipRect, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    float iconR = static_cast<float>(config_.iconRadius);
    int iconPx = DpToPx(40);

    for (int i = 0; i < static_cast<int>(config_.items.size()); ++i) {
        int col = i % kColumns;
        int row = i / kColumns;
        float x = padL + col * (kCellWidthDp + gap);
        float y = contentTop + row * (kCellHeightDp + gap) - static_cast<float>(scrollOffsetDp_);

        if (y + kCellHeightDp < clipRect.top || y > clipRect.bottom) {
            continue;
        }

        D2D1_RECT_F cellRect{x, y, x + kCellWidthDp, y + kCellHeightDp};
        hitRects_.push_back(HitRect{cellRect, i, false});

        bool isDraggedSrc = (isDraggingItem_ && pressedItemIdx_ == i);
        if (isDraggedSrc) {
            ComPtr<ID2D1SolidColorBrush> srcBrush;
            d2dContext_->CreateSolidColorBrush(ParseHexColor(config_.accentColor, 0.20f), &srcBrush);
            if (srcBrush) {
                d2dContext_->FillRoundedRectangle(D2D1::RoundedRect(cellRect, 10.0f, 10.0f), srcBrush.Get());
            }
        } else if (hoveredItemIndex_ == i) {
            ComPtr<ID2D1SolidColorBrush> hoverBrush;
            d2dContext_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.12f), &hoverBrush);
            if (hoverBrush) {
                d2dContext_->FillRoundedRectangle(D2D1::RoundedRect(cellRect, 10.0f, 10.0f), hoverBrush.Get());
            }
        } else if (config_.gridBorderAlpha > 0.0) {
            ComPtr<ID2D1SolidColorBrush> cellBorder;
            d2dContext_->CreateSolidColorBrush(
                D2D1::ColorF(1.0f, 1.0f, 1.0f, static_cast<float>(config_.gridBorderAlpha)), &cellBorder);
            if (cellBorder) {
                d2dContext_->DrawRoundedRectangle(D2D1::RoundedRect(cellRect, 10.0f, 10.0f), cellBorder.Get(), 1.0f);
            }
        }

        D2D1_RECT_F iconRect{x + (kCellWidthDp - 40.0f) * 0.5f, y + 6.0f,
                             x + (kCellWidthDp + 40.0f) * 0.5f, y + 46.0f};
        DrawItemIcon(config_.items[i], iconRect, iconR, iconPx);

        if (itemFmt) {
            std::wstring itemTitle = PathUtils::Utf8ToWide(config_.items[i].title);
            ComPtr<ID2D1SolidColorBrush> labelBrush;
            d2dContext_->CreateSolidColorBrush(ParseHexColor(config_.textColor, 0.90f), &labelBrush);
            if (labelBrush) {
                d2dContext_->DrawTextW(itemTitle.c_str(), static_cast<UINT32>(itemTitle.size()), itemFmt,
                                       D2D1::RectF(x + 2.0f, y + 50.0f, x + kCellWidthDp - 2.0f, y + kCellHeightDp - 2.0f),
                                       labelBrush.Get());
            }
        }
    }

    // Draw insertion indicator line when dragging to reorder
    if (isDraggingItem_ && dragInsertIndex_ >= 0 && dragInsertIndex_ <= static_cast<int>(config_.items.size())) {
        int slotIdx = dragInsertIndex_;
        int col = slotIdx % kColumns;
        int row = slotIdx / kColumns;
        if (slotIdx > 0 && col == 0 && dragInsertRowHint_ == row - 1) {
            col = kColumns;
            row = dragInsertRowHint_;
        }
        float lineX = padL + col * (kCellWidthDp + gap) - gap * 0.5f;
        float lineY = contentTop + row * (kCellHeightDp + gap) - static_cast<float>(scrollOffsetDp_);
        ComPtr<ID2D1SolidColorBrush> lineBrush;
        d2dContext_->CreateSolidColorBrush(D2D1::ColorF(0.22f, 0.74f, 0.97f, 0.98f), &lineBrush);
        if (lineBrush) {
            d2dContext_->DrawLine(D2D1::Point2F(lineX, lineY + 4.0f),
                                  D2D1::Point2F(lineX, lineY + kCellHeightDp - 4.0f),
                                  lineBrush.Get(), 3.0f);
        }
    }

    d2dContext_->PopAxisAlignedClip();
}

void TileWindow::RenderExpandedHorizontal(float w, float h, IDWriteTextFormat* itemFmt) {
    float padL = static_cast<float>(config_.paddingLeft);
    float padR = static_cast<float>(config_.paddingRight);
    float padB = static_cast<float>(config_.paddingBottom);
    float contentTop = static_cast<float>(config_.paddingTop) + 28.0f + static_cast<float>(config_.headerGap);
    float gap = static_cast<float>(config_.itemGap);

    D2D1_RECT_F clipRect{padL, contentTop, w - padR, h - padB};
    d2dContext_->PushAxisAlignedClip(clipRect, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    float iconR = static_cast<float>(config_.iconRadius);
    int iconPx = DpToPx(40);
    for (int i = 0; i < static_cast<int>(config_.items.size()); ++i) {
        float x = padL + i * (kCellWidthDp + gap) - static_cast<float>(scrollOffsetDp_);
        float y = contentTop;
        if (x + kCellWidthDp < clipRect.left || x > clipRect.right) continue;

        D2D1_RECT_F cellRect{x, y, x + kCellWidthDp, y + kCellHeightDp};
        hitRects_.push_back(HitRect{cellRect, i, false});

        if (isDraggingItem_ && pressedItemIdx_ == i) {
            ComPtr<ID2D1SolidColorBrush> srcBrush;
            d2dContext_->CreateSolidColorBrush(ParseHexColor(config_.accentColor, 0.22f), &srcBrush);
            if (srcBrush) d2dContext_->FillRoundedRectangle(D2D1::RoundedRect(cellRect, 10.0f, 10.0f), srcBrush.Get());
        } else if (hoveredItemIndex_ == i) {
            ComPtr<ID2D1SolidColorBrush> hoverBrush;
            d2dContext_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.12f), &hoverBrush);
            if (hoverBrush) d2dContext_->FillRoundedRectangle(D2D1::RoundedRect(cellRect, 10.0f, 10.0f), hoverBrush.Get());
        } else if (config_.gridBorderAlpha > 0.0) {
            ComPtr<ID2D1SolidColorBrush> cellBorder;
            d2dContext_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, static_cast<float>(config_.gridBorderAlpha)), &cellBorder);
            if (cellBorder) d2dContext_->DrawRoundedRectangle(D2D1::RoundedRect(cellRect, 10.0f, 10.0f), cellBorder.Get(), 1.0f);
        }

        D2D1_RECT_F iconRect{x + (kCellWidthDp - 40.0f) * 0.5f, y + 6.0f,
                             x + (kCellWidthDp + 40.0f) * 0.5f, y + 46.0f};
        DrawItemIcon(config_.items[i], iconRect, iconR, iconPx);

        if (itemFmt) {
            itemFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            std::wstring itemTitle = PathUtils::Utf8ToWide(config_.items[i].title);
            ComPtr<ID2D1SolidColorBrush> labelBrush;
            d2dContext_->CreateSolidColorBrush(ParseHexColor(config_.textColor, 0.90f), &labelBrush);
            if (labelBrush) {
                d2dContext_->DrawTextW(itemTitle.c_str(), static_cast<UINT32>(itemTitle.size()), itemFmt,
                                       D2D1::RectF(x + 2.0f, y + 50.0f, x + kCellWidthDp - 2.0f, y + kCellHeightDp - 2.0f),
                                       labelBrush.Get());
            }
        }
    }

    if (isDraggingItem_ && dragInsertIndex_ >= 0 && dragInsertIndex_ <= static_cast<int>(config_.items.size())) {
        float lineX = padL + dragInsertIndex_ * (kCellWidthDp + gap) - gap * 0.5f - static_cast<float>(scrollOffsetDp_);
        ComPtr<ID2D1SolidColorBrush> lineBrush;
        d2dContext_->CreateSolidColorBrush(D2D1::ColorF(0.22f, 0.74f, 0.97f, 0.98f), &lineBrush);
        if (lineBrush) {
            d2dContext_->DrawLine(D2D1::Point2F(lineX, contentTop + 4.0f),
                                  D2D1::Point2F(lineX, contentTop + kCellHeightDp - 4.0f),
                                  lineBrush.Get(), 3.0f);
        }
    }
    d2dContext_->PopAxisAlignedClip();
}

void TileWindow::RenderExpandedVertical(float w, float h, IDWriteTextFormat* itemFmt) {
    float padL = static_cast<float>(config_.paddingLeft);
    float padR = static_cast<float>(config_.paddingRight);
    float padB = static_cast<float>(config_.paddingBottom);
    float contentTop = static_cast<float>(config_.paddingTop) + 28.0f + static_cast<float>(config_.headerGap);
    float gap = static_cast<float>(config_.itemGap);

    D2D1_RECT_F clipRect{padL, contentTop, w - padR, h - padB};
    d2dContext_->PushAxisAlignedClip(clipRect, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    float iconR = std::min(static_cast<float>(config_.iconRadius), 7.0f);
    int iconPx = DpToPx(26);
    float kRowH = 32.0f + gap;

    for (int i = 0; i < static_cast<int>(config_.items.size()); ++i) {
        float y = contentTop + i * kRowH - static_cast<float>(scrollOffsetDp_);
        if (y + kRowH < clipRect.top || y > clipRect.bottom) continue;

        D2D1_RECT_F rowRect{padL, y + 2.0f, w - padR, y + kRowH - 2.0f};
        hitRects_.push_back(HitRect{rowRect, i, false});

        if (isDraggingItem_ && pressedItemIdx_ == i) {
            ComPtr<ID2D1SolidColorBrush> srcBrush;
            d2dContext_->CreateSolidColorBrush(ParseHexColor(config_.accentColor, 0.22f), &srcBrush);
            if (srcBrush) d2dContext_->FillRoundedRectangle(D2D1::RoundedRect(rowRect, 8.0f, 8.0f), srcBrush.Get());
        } else if (hoveredItemIndex_ == i) {
            ComPtr<ID2D1SolidColorBrush> hoverBrush;
            d2dContext_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.12f), &hoverBrush);
            if (hoverBrush) d2dContext_->FillRoundedRectangle(D2D1::RoundedRect(rowRect, 8.0f, 8.0f), hoverBrush.Get());
        } else if (config_.gridBorderAlpha > 0.0) {
            ComPtr<ID2D1SolidColorBrush> cellBorder;
            d2dContext_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, static_cast<float>(config_.gridBorderAlpha)), &cellBorder);
            if (cellBorder) d2dContext_->DrawRoundedRectangle(D2D1::RoundedRect(rowRect, 8.0f, 8.0f), cellBorder.Get(), 1.0f);
        }

        D2D1_RECT_F iconRect{rowRect.left + 8.0f, y + (kRowH - 26.0f) * 0.5f,
                             rowRect.left + 34.0f, y + (kRowH + 26.0f) * 0.5f};
        DrawItemIcon(config_.items[i], iconRect, iconR, iconPx);

        if (itemFmt) {
            itemFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            itemFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            std::wstring itemTitle = PathUtils::Utf8ToWide(config_.items[i].title);
            ComPtr<ID2D1SolidColorBrush> labelBrush;
            d2dContext_->CreateSolidColorBrush(ParseHexColor(config_.textColor, 0.94f), &labelBrush);
            if (labelBrush) {
                d2dContext_->DrawTextW(itemTitle.c_str(), static_cast<UINT32>(itemTitle.size()), itemFmt,
                                       D2D1::RectF(iconRect.right + 10.0f, rowRect.top, rowRect.right - 8.0f, rowRect.bottom),
                                       labelBrush.Get());
            }
            itemFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            itemFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        }
    }

    if (isDraggingItem_ && dragInsertIndex_ >= 0 && dragInsertIndex_ <= static_cast<int>(config_.items.size())) {
        float lineY = contentTop + dragInsertIndex_ * kRowH - static_cast<float>(scrollOffsetDp_);
        ComPtr<ID2D1SolidColorBrush> lineBrush;
        d2dContext_->CreateSolidColorBrush(D2D1::ColorF(0.22f, 0.74f, 0.97f, 0.98f), &lineBrush);
        if (lineBrush) {
            d2dContext_->DrawLine(D2D1::Point2F(padL + 4.0f, lineY),
                                  D2D1::Point2F(w - padR - 4.0f, lineY),
                                  lineBrush.Get(), 3.0f);
        }
    }
    d2dContext_->PopAxisAlignedClip();
}

void TileWindow::RenderExpandedRadial(float w, float h, IDWriteTextFormat* itemFmt) {
    float cx = std::clamp(radialHubDp_.x, 28.0f, std::max(28.0f, w - 28.0f));
    float cy = std::clamp(radialHubDp_.y, 28.0f, std::max(28.0f, h - 28.0f));
    float maxR = radialDualRing_ ? radialOuterRadiusDp_ : radialRadiusDp_;
    float diskR = maxR + 46.0f;

    // Translucent circular disk centered at hub
    float alpha = (config_.material == "solid") ? 0.96f : 0.82f;
    ComPtr<ID2D1SolidColorBrush> diskBg, diskBorder;
    d2dContext_->CreateSolidColorBrush(ParseHexColor(config_.bgColor, alpha), &diskBg);
    d2dContext_->CreateSolidColorBrush(ParseHexColor(config_.borderColor, 0.22f), &diskBorder);
    D2D1_ELLIPSE diskEllipse = D2D1::Ellipse(D2D1::Point2F(cx, cy), diskR, diskR);
    if (diskBg) d2dContext_->FillEllipse(diskEllipse, diskBg.Get());
    if (diskBorder) d2dContext_->DrawEllipse(diskEllipse, diskBorder.Get(), 1.0f);

    // Center hub + close button
    D2D1_RECT_F closeRect{cx - 14.0f, cy - 14.0f, cx + 14.0f, cy + 14.0f};
    hitRects_.push_back(HitRect{closeRect, -1, true});
    ComPtr<ID2D1SolidColorBrush> hubBrush, xBrush;
    d2dContext_->CreateSolidColorBrush(ParseHexColor(config_.accentColor, hoveredCloseBtn_ ? 0.45f : 0.25f), &hubBrush);
    d2dContext_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.90f), &xBrush);
    if (hubBrush) d2dContext_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 16.0f, 16.0f), hubBrush.Get());
    if (xBrush) {
        d2dContext_->DrawLine(D2D1::Point2F(cx - 5.0f, cy - 5.0f), D2D1::Point2F(cx + 5.0f, cy + 5.0f), xBrush.Get(), 1.6f);
        d2dContext_->DrawLine(D2D1::Point2F(cx + 5.0f, cy - 5.0f), D2D1::Point2F(cx - 5.0f, cy + 5.0f), xBrush.Get(), 1.6f);
    }

    int n = static_cast<int>(config_.items.size());
    if (n <= 0) return;

    float iconR = static_cast<float>(config_.iconRadius);
    int iconPx = DpToPx(44);
    constexpr float kDegToRad = 3.14159265f / 180.0f;

    int hoveredIdx = (!isDraggingItem_ && hoveredItemIndex_ >= 0 && hoveredItemIndex_ < n) ? hoveredItemIndex_ : -1;
    int hoveredRing = -1;
    int hoveredRingPos = -1;
    int hoveredRingLen = 0;
    if (hoveredIdx >= 0) {
        if (radialDualRing_ && hoveredIdx >= radialInnerCount_) {
            hoveredRing = 1;
            hoveredRingPos = hoveredIdx - radialInnerCount_;
            hoveredRingLen = n - radialInnerCount_;
        } else {
            hoveredRing = 0;
            hoveredRingPos = hoveredIdx;
            hoveredRingLen = radialDualRing_ ? radialInnerCount_ : n;
        }
    }

    auto drawRadialItem = [&](int i) {
        int ring = (radialDualRing_ && i >= radialInnerCount_) ? 1 : 0;
        int ringPos = (ring == 1) ? (i - radialInnerCount_) : i;
        int ringLen = (ring == 1) ? (n - radialInnerCount_) : (radialDualRing_ ? radialInnerCount_ : n);
        float orbitR = (ring == 1) ? radialOuterRadiusDp_ : radialRadiusDp_;

        float angleDeg = 0.0f;
        if (radialSweepDeg_ >= 359.0f) {
            angleDeg = radialStartDeg_ + (360.0f * ringPos) / static_cast<float>(std::max(1, ringLen));
        } else {
            angleDeg = (ringLen <= 1) ? (radialStartDeg_ + radialSweepDeg_ * 0.5f)
                                      : (radialStartDeg_ + (radialSweepDeg_ * ringPos) / static_cast<float>(ringLen - 1));
        }

        // Neighbor avoidance (+/-4 deg) when an item in the same ring is hovered
        if (hoveredIdx >= 0 && hoveredIdx != i && hoveredRing == ring && hoveredRingLen >= 2) {
            bool isPrev = (ringPos == hoveredRingPos - 1) ||
                          (radialSweepDeg_ >= 359.0f && hoveredRingLen >= 3 && hoveredRingPos == 0 && ringPos == hoveredRingLen - 1);
            bool isNext = (ringPos == hoveredRingPos + 1) ||
                          (radialSweepDeg_ >= 359.0f && hoveredRingLen >= 3 && hoveredRingPos == hoveredRingLen - 1 && ringPos == 0);
            if (isPrev) angleDeg -= 4.0f;
            else if (isNext) angleDeg += 4.0f;
        }

        bool isHovered = (i == hoveredIdx);
        float popOutDp = isHovered ? 10.0f : 0.0f;
        float rad = angleDeg * kDegToRad;
        float ix = cx + (orbitR + popOutDp) * std::cos(rad);
        float iy = cy + (orbitR + popOutDp) * std::sin(rad);

        D2D1_RECT_F cellRect{ix - 28.0f, iy - 28.0f, ix + 28.0f, iy + 28.0f};
        hitRects_.push_back(HitRect{cellRect, i, false});

        float scale = isHovered ? 1.18f : 1.0f;
        float halfIcon = 18.0f * scale;

        if (isDraggingItem_ && pressedItemIdx_ == i) {
            ComPtr<ID2D1SolidColorBrush> srcBrush;
            d2dContext_->CreateSolidColorBrush(ParseHexColor(config_.accentColor, 0.25f), &srcBrush);
            if (srcBrush) d2dContext_->FillRoundedRectangle(D2D1::RoundedRect(cellRect, 10.0f, 10.0f), srcBrush.Get());
        } else if (isHovered) {
            ComPtr<ID2D1SolidColorBrush> hoverBrush;
            d2dContext_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.18f), &hoverBrush);
            if (hoverBrush) {
                D2D1_RECT_F popCard{ix - 32.0f, iy - 30.0f, ix + 32.0f, iy + 32.0f};
                d2dContext_->FillRoundedRectangle(D2D1::RoundedRect(popCard, 12.0f, 12.0f), hoverBrush.Get());
            }
        }

        D2D1_RECT_F iconRect{ix - halfIcon, iy - 4.0f - halfIcon, ix + halfIcon, iy - 4.0f + halfIcon};
        DrawItemIcon(config_.items[i], iconRect, iconR, iconPx);

        if (itemFmt) {
            std::wstring itemTitle = PathUtils::Utf8ToWide(config_.items[i].title);
            D2D1_RECT_F labelRect{ix - 34.0f, iy + halfIcon - 2.0f, ix + 34.0f, iy + halfIcon + 14.0f};
            if (isHovered) {
                ComPtr<ID2D1SolidColorBrush> pillBg;
                d2dContext_->CreateSolidColorBrush(D2D1::ColorF(0.05f, 0.07f, 0.11f, 0.85f), &pillBg);
                if (pillBg) {
                    d2dContext_->FillRoundedRectangle(D2D1::RoundedRect(labelRect, 6.0f, 6.0f), pillBg.Get());
                }
            }
            ComPtr<ID2D1SolidColorBrush> labelBrush;
            d2dContext_->CreateSolidColorBrush(ParseHexColor(config_.textColor, isHovered ? 1.0f : 0.92f), &labelBrush);
            if (labelBrush) {
                d2dContext_->DrawTextW(itemTitle.c_str(), static_cast<UINT32>(itemTitle.size()), itemFmt,
                                       labelRect, labelBrush.Get());
            }
        }
    };

    for (int i = 0; i < n; ++i) {
        if (i != hoveredIdx) {
            drawRadialItem(i);
        }
    }
    if (hoveredIdx >= 0) {
        drawRadialItem(hoveredIdx);
    }

    // Radial insertion indicator tick between items
    if (isDraggingItem_ && dragInsertIndex_ >= 0 && dragInsertIndex_ <= n) {
        int ring = (radialDualRing_ && dragInsertIndex_ > radialInnerCount_) ? 1 : 0;
        if (radialDualRing_ && dragInsertIndex_ == radialInnerCount_ && dragInsertRowHint_ == 1) {
            ring = 1;
        }
        int ringStart = (ring == 1) ? radialInnerCount_ : 0;
        int ringLen = (ring == 1) ? (n - radialInnerCount_) : (radialDualRing_ ? radialInnerCount_ : n);
        float orbitR = (ring == 1) ? radialOuterRadiusDp_ : radialRadiusDp_;
        int slotInRing = std::clamp(dragInsertIndex_ - ringStart, 0, ringLen);

        float insAngleDeg = 0.0f;
        if (radialSweepDeg_ >= 359.0f) {
            float step = 360.0f / static_cast<float>(std::max(1, ringLen));
            insAngleDeg = radialStartDeg_ + (static_cast<float>(slotInRing) - 0.5f) * step;
        } else {
            float step = (ringLen <= 1) ? radialSweepDeg_ : (radialSweepDeg_ / static_cast<float>(ringLen - 1));
            insAngleDeg = radialStartDeg_ + (static_cast<float>(slotInRing) - 0.5f) * step;
        }
        float rad = insAngleDeg * kDegToRad;
        float x1 = cx + (orbitR - 22.0f) * std::cos(rad);
        float y1 = cy + (orbitR - 22.0f) * std::sin(rad);
        float x2 = cx + (orbitR + 22.0f) * std::cos(rad);
        float y2 = cy + (orbitR + 22.0f) * std::sin(rad);
        ComPtr<ID2D1SolidColorBrush> lineBrush;
        d2dContext_->CreateSolidColorBrush(D2D1::ColorF(0.22f, 0.74f, 0.97f, 0.98f), &lineBrush);
        if (lineBrush) {
            d2dContext_->DrawLine(D2D1::Point2F(x1, y1), D2D1::Point2F(x2, y2), lineBrush.Get(), 3.0f);
        }
    }

    if (isDraggingItem_ && pressedItemIdx_ >= 0 && pressedItemIdx_ < n) {
        float fx = PxToDpFloat(dragCurrentPx_.x);
        float fy = PxToDpFloat(dragCurrentPx_.y);
        D2D1_RECT_F ghostIcon{fx - 18.0f, fy - 18.0f, fx + 18.0f, fy + 18.0f};
        DrawItemIcon(config_.items[pressedItemIdx_], ghostIcon, iconR, DpToPx(36));
    }
}

void TileWindow::RenderExpandedHoneycomb(float w, float h, IDWriteTextFormat* itemFmt) {
    auto dwrite = GraphicsContext::Instance().GetDWriteFactory();
    std::wstring fontName = PathUtils::Utf8ToWide(config_.fontFamily);
    ComPtr<IDWriteFontCollection1> customFontCol;
    if (!config_.customFontFile.empty()) {
        std::wstring customFamily;
        if (FontLoader::Instance().ResolveCustomFont(config_.customFontFile, customFamily, customFontCol)) {
            fontName = std::move(customFamily);
        }
    }

    float minX = 0.0f, maxX = 0.0f, minY = 0.0f, maxY = 0.0f;
    ComputeHoneycombLayoutBounds(minX, maxX, minY, maxY);
    float hexBoundsTop = honeycombOriginDp_.y + minY - kHexRadiusDp;
    float hdrGap = static_cast<float>(config_.headerGap);
    float hdrOffX = static_cast<float>(config_.headerOffsetX);
    float hdrH = 28.0f;

    // Compact floating header capsule pill positioned tightly above hexBounds.top
    std::wstring title = PathUtils::Utf8ToWide(config_.name);
    float pillW = std::clamp(88.0f + static_cast<float>(title.size()) * 13.0f, 148.0f, std::max(148.0f, w - 24.0f));
    float clusterCenterX = honeycombOriginDp_.x + (minX + maxX) * 0.5f;
    float pillX = std::clamp(clusterCenterX - pillW * 0.5f + hdrOffX, 4.0f, std::max(4.0f, w - pillW - 4.0f));
    float pillTop = std::clamp(hexBoundsTop - hdrGap - hdrH, 4.0f, std::max(4.0f, h - hdrH - 4.0f));
    D2D1_RECT_F hdrRect{pillX, pillTop, pillX + pillW, pillTop + hdrH};
    ComPtr<ID2D1SolidColorBrush> hdrBg, hdrBorder, dotBrush;
    d2dContext_->CreateSolidColorBrush(ParseHexColor(config_.bgColor, 0.84f), &hdrBg);
    d2dContext_->CreateSolidColorBrush(ParseHexColor(config_.borderColor, 0.22f), &hdrBorder);
    d2dContext_->CreateSolidColorBrush(ParseHexColor(config_.accentColor, 1.0f), &dotBrush);
    if (hdrBg) d2dContext_->FillRoundedRectangle(D2D1::RoundedRect(hdrRect, 14.0f, 14.0f), hdrBg.Get());
    if (hdrBorder) d2dContext_->DrawRoundedRectangle(D2D1::RoundedRect(hdrRect, 14.0f, 14.0f), hdrBorder.Get(), 1.0f);
    if (dotBrush) d2dContext_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(hdrRect.left + 14.0f, pillTop + hdrH * 0.5f), 3.5f, 3.5f), dotBrush.Get());

    D2D1_RECT_F closeRect{hdrRect.right - 28.0f, pillTop + 2.0f, hdrRect.right - 4.0f, pillTop + hdrH - 2.0f};
    hitRects_.push_back(HitRect{closeRect, -1, true});
    if (hoveredCloseBtn_) {
        ComPtr<ID2D1SolidColorBrush> closeHover;
        d2dContext_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.14f), &closeHover);
        if (closeHover) d2dContext_->FillRoundedRectangle(D2D1::RoundedRect(closeRect, 6.0f, 6.0f), closeHover.Get());
    }
    ComPtr<ID2D1SolidColorBrush> closeBrush;
    d2dContext_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, hoveredCloseBtn_ ? 0.95f : 0.65f), &closeBrush);
    if (closeBrush) {
        d2dContext_->DrawLine(D2D1::Point2F(closeRect.left + 6.0f, closeRect.top + 6.0f),
                              D2D1::Point2F(closeRect.right - 6.0f, closeRect.bottom - 6.0f), closeBrush.Get(), 1.5f);
        d2dContext_->DrawLine(D2D1::Point2F(closeRect.right - 6.0f, closeRect.top + 6.0f),
                              D2D1::Point2F(closeRect.left + 6.0f, closeRect.bottom - 6.0f), closeBrush.Get(), 1.5f);
    }

    if (dwrite) {
        ComPtr<IDWriteTextFormat> hdrFmt;
        dwrite->CreateTextFormat(fontName.c_str(), customFontCol.Get(),
                                 static_cast<DWRITE_FONT_WEIGHT>(config_.fontWeight),
                                 DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                 static_cast<float>(config_.fontSize), L"zh-CN", &hdrFmt);
        if (hdrFmt) {
            hdrFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            hdrFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            hdrFmt->SetTrimming(&trim, nullptr);
            ComPtr<ID2D1SolidColorBrush> textBrush;
            d2dContext_->CreateSolidColorBrush(ParseHexColor(config_.textColor, 0.96f), &textBrush);
            if (textBrush) {
                d2dContext_->DrawTextW(title.c_str(), static_cast<UINT32>(title.size()), hdrFmt.Get(),
                                       D2D1::RectF(hdrRect.left + 24.0f, pillTop, hdrRect.right - 32.0f, pillTop + hdrH), textBrush.Get());
            }
        }
    }

    std::vector<HexCoord> itemCoords;
    ResolveHoneycombCoords(itemCoords);
    int n = static_cast<int>(config_.items.size());

    // Drag ghost candidate slots (2 rings around all occupied cells + internal holes, including upward negative r/q)
    if (isDraggingItem_) {
        std::vector<HexCoord> candidates = GetHoneycombDragCandidates(pressedItemIdx_, pressedDecoHexIdx_);
        for (const auto& cand : candidates) {
            D2D1_POINT_2F pt = HexToDp(cand.q, cand.r);
            if (pt.x < kHexRadiusDp || pt.x > w - kHexRadiusDp ||
                pt.y < kHexRadiusDp || pt.y > h - kHexRadiusDp) {
                continue;
            }
            bool isTarget = hasDragTargetHex_ && cand.q == dragTargetHexQ_ && cand.r == dragTargetHexR_;
            ComPtr<ID2D1PathGeometry> ghostGeo = CreateHexagonGeometry(pt.x, pt.y, kHexRadiusDp - 2.0f);
            if (ghostGeo) {
                ComPtr<ID2D1SolidColorBrush> ghostFill, ghostStroke;
                d2dContext_->CreateSolidColorBrush(
                    isTarget ? D2D1::ColorF(0.22f, 0.74f, 0.97f, 0.30f) : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.05f),
                    &ghostFill);
                d2dContext_->CreateSolidColorBrush(
                    isTarget ? D2D1::ColorF(0.22f, 0.74f, 0.97f, 0.98f) : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.22f),
                    &ghostStroke);
                if (ghostFill) d2dContext_->FillGeometry(ghostGeo.Get(), ghostFill.Get());
                if (ghostStroke) d2dContext_->DrawGeometry(ghostGeo.Get(), ghostStroke.Get(), isTarget ? 2.5f : 1.0f);
            }
        }
    }

    // Decorative empty hexes
    for (int di = 0; di < static_cast<int>(config_.decorativeHexes.size()); ++di) {
        const auto& deco = config_.decorativeHexes[di];
        D2D1_POINT_2F pt = HexToDp(deco.q, deco.r);
        bool isDraggedDeco = (isDraggingItem_ && pressedDecoHexIdx_ == di);
        ComPtr<ID2D1PathGeometry> hexGeo = CreateHexagonGeometry(pt.x, pt.y, kHexRadiusDp);
        if (hexGeo) {
            ComPtr<ID2D1SolidColorBrush> fillBrush, borderBrush;
            d2dContext_->CreateSolidColorBrush(ParseHexColor(config_.bgColor, isDraggedDeco ? 0.12f : 0.24f), &fillBrush);
            d2dContext_->CreateSolidColorBrush(ParseHexColor(config_.accentColor, isDraggedDeco ? 0.55f : 0.28f), &borderBrush);
            if (fillBrush) d2dContext_->FillGeometry(hexGeo.Get(), fillBrush.Get());
            if (borderBrush) d2dContext_->DrawGeometry(hexGeo.Get(), borderBrush.Get(), 1.0f);
        }
    }

    float iconR = static_cast<float>(config_.iconRadius);
    int iconPx = DpToPx(32);
    int hoveredIdx = (!isDraggingItem_ && hoveredItemIndex_ >= 0 && hoveredItemIndex_ < n) ? hoveredItemIndex_ : -1;

    auto drawAppHex = [&](int i) {
        D2D1_POINT_2F pt = HexToDp(itemCoords[i].q, itemCoords[i].r);
        bool isHovered = (i == hoveredIdx);
        bool isDraggedSrc = (isDraggingItem_ && pressedItemIdx_ == i);
        float drawY = isHovered ? (pt.y - 4.0f) : pt.y;

        D2D1_RECT_F hitBox{pt.x - 35.0f, pt.y - 35.0f, pt.x + 35.0f, pt.y + 35.0f};
        hitRects_.push_back(HitRect{hitBox, i, false});

        ComPtr<ID2D1PathGeometry> hexGeo = CreateHexagonGeometry(pt.x, drawY, isHovered ? (kHexRadiusDp + 1.5f) : kHexRadiusDp);
        if (hexGeo) {
            float fillAlpha = isDraggedSrc ? 0.28f : (isHovered ? 0.90f : std::max(0.72f, static_cast<float>(config_.bgAlpha)));
            ComPtr<ID2D1SolidColorBrush> fillBrush, borderBrush;
            d2dContext_->CreateSolidColorBrush(ParseHexColor(config_.bgColor, fillAlpha), &fillBrush);
            d2dContext_->CreateSolidColorBrush(
                ParseHexColor(config_.accentColor, isHovered ? 0.95f : 0.48f), &borderBrush);
            if (fillBrush) d2dContext_->FillGeometry(hexGeo.Get(), fillBrush.Get());
            if (borderBrush) d2dContext_->DrawGeometry(hexGeo.Get(), borderBrush.Get(), isHovered ? 2.0f : 1.2f);
        }

        D2D1_RECT_F iconRect{pt.x - 16.0f, drawY - 21.0f, pt.x + 16.0f, drawY + 11.0f};
        DrawItemIcon(config_.items[i], iconRect, iconR, iconPx);

        if (itemFmt) {
            std::wstring itemTitle = PathUtils::Utf8ToWide(config_.items[i].title);
            ComPtr<ID2D1SolidColorBrush> labelBrush;
            d2dContext_->CreateSolidColorBrush(ParseHexColor(config_.textColor, isHovered ? 1.0f : 0.92f), &labelBrush);
            if (labelBrush) {
                d2dContext_->DrawTextW(itemTitle.c_str(), static_cast<UINT32>(itemTitle.size()), itemFmt,
                                       D2D1::RectF(pt.x - 27.0f, drawY + 13.0f, pt.x + 27.0f, drawY + 28.0f),
                                       labelBrush.Get());
            }
        }
    };

    for (int i = 0; i < n; ++i) {
        if (i != hoveredIdx) {
            drawAppHex(i);
        }
    }
    if (hoveredIdx >= 0) {
        drawAppHex(hoveredIdx);
    }

    if (isDraggingItem_) {
        float fx = PxToDpFloat(dragCurrentPx_.x);
        float fy = PxToDpFloat(dragCurrentPx_.y);
        if (pressedItemIdx_ >= 0 && pressedItemIdx_ < n) {
            D2D1_RECT_F ghostIcon{fx - 16.0f, fy - 16.0f, fx + 16.0f, fy + 16.0f};
            DrawItemIcon(config_.items[pressedItemIdx_], ghostIcon, iconR, iconPx);
        } else if (pressedDecoHexIdx_ >= 0 && pressedDecoHexIdx_ < static_cast<int>(config_.decorativeHexes.size())) {
            ComPtr<ID2D1PathGeometry> ghostGeo = CreateHexagonGeometry(fx, fy, kHexRadiusDp * 0.85f);
            if (ghostGeo) {
                ComPtr<ID2D1SolidColorBrush> fillBr, strokeBr;
                d2dContext_->CreateSolidColorBrush(ParseHexColor(config_.bgColor, 0.35f), &fillBr);
                d2dContext_->CreateSolidColorBrush(D2D1::ColorF(0.22f, 0.74f, 0.97f, 0.85f), &strokeBr);
                if (fillBr) d2dContext_->FillGeometry(ghostGeo.Get(), fillBr.Get());
                if (strokeBr) d2dContext_->DrawGeometry(ghostGeo.Get(), strokeBr.Get(), 1.5f);
            }
        }
    }
}

void TileWindow::Expand(bool activateForeground) {
    if (expanded_) return;
    if (config_.expandLayout == "honeycomb") {
        EnsureHoneycombCoordsPinned();
    }
    if (hwnd_ != nullptr) {
        ::GetWindowRect(hwnd_, &collapsedRectPx_);
        ComputeExpandedBoundsPx(collapsedRectPx_, expandedRectPx_);
    }
    expanded_ = true;
    scrollOffsetDp_ = 0;
    RequestIconsForVisibleItems();
    StartAnimation(true);

    if (activateForeground && hwnd_ != nullptr) {
        ::SetForegroundWindow(hwnd_);
        ::SetFocus(hwnd_);
        if (::GetForegroundWindow() != hwnd_) {
            Logger::Warning(L"Click-expand SetForegroundWindow did not acquire foreground focus");
        }
    }
}

void TileWindow::Collapse() {
    if (!expanded_) return;
    expanded_ = false;
    hoveredItemIndex_ = -1;
    hoveredCloseBtn_ = false;
    isDraggingItem_ = false;
    pressedItemIdx_ = -1;
    pressedDecoHexIdx_ = -1;
    dragInsertIndex_ = -1;
    dragInsertRowHint_ = -1;
    hasDragTargetHex_ = false;
    StartAnimation(false);
}

void TileWindow::StartAnimation(bool toExpanded) {
    animFrom_ = animProgress_;
    animTo_ = toExpanded ? 1.0f : 0.0f;
    animStartTime_ = std::chrono::steady_clock::now();

    if (globalConfig_.animDurationMs <= 0 || globalConfig_.animEasing == "none") {
        animProgress_ = animTo_;
        animating_ = false;
        ::KillTimer(hwnd_, kAnimTimerId);
        const RECT& target = toExpanded ? expandedRectPx_ : collapsedRectPx_;
        int pw = std::max<int>(1, target.right - target.left);
        int ph = std::max<int>(1, target.bottom - target.top);
        ::SetWindowPos(hwnd_, nullptr, target.left, target.top, pw, ph, SWP_NOZORDER | SWP_NOACTIVATE);
        ResizeRenderTarget(static_cast<UINT>(pw), static_cast<UINT>(ph));
        Render();
        return;
    }

    animating_ = true;
    ::SetTimer(hwnd_, kAnimTimerId, 16, nullptr);
}

float TileWindow::ApplyEasing(float t) const {
    t = std::clamp(t, 0.0f, 1.0f);
    if (globalConfig_.animEasing == "none") {
        return 1.0f;
    }
    if (globalConfig_.animEasing == "linear") {
        return t;
    }
    if (globalConfig_.animEasing == "ease-in-out") {
        if (t < 0.5f) {
            return 4.0f * t * t * t;
        }
        float u = -2.0f * t + 2.0f;
        return 1.0f - (u * u * u) * 0.5f;
    }
    if (globalConfig_.animEasing == "out-back" || globalConfig_.animEasing == "spring") {
        constexpr float c1 = 1.35f;
        constexpr float c3 = c1 + 1.0f;
        float u = t - 1.0f;
        return 1.0f + c3 * u * u * u + c1 * u * u;
    }
    // Default: "ease-out" (渐慢刹车)
    float inv = 1.0f - t;
    return 1.0f - inv * inv * inv;
}

void TileWindow::OnAnimationTick() {
    auto now = std::chrono::steady_clock::now();
    float elapsedMs = std::chrono::duration<float, std::milli>(now - animStartTime_).count();
    float duration = static_cast<float>(std::max(1, globalConfig_.animDurationMs));
    float rawT = std::clamp(elapsedMs / duration, 0.0f, 1.0f);
    float eased = ApplyEasing(rawT);

    animProgress_ = animFrom_ + (animTo_ - animFrom_) * eased;

    float p = std::clamp(animProgress_, 0.0f, 1.2f);
    int cx = collapsedRectPx_.left + static_cast<int>(std::round((expandedRectPx_.left - collapsedRectPx_.left) * p));
    int cy = collapsedRectPx_.top + static_cast<int>(std::round((expandedRectPx_.top - collapsedRectPx_.top) * p));
    int cw = collapsedRectPx_.right - collapsedRectPx_.left;
    int ch = collapsedRectPx_.bottom - collapsedRectPx_.top;
    int ew = expandedRectPx_.right - expandedRectPx_.left;
    int eh = expandedRectPx_.bottom - expandedRectPx_.top;
    int pw = std::max<int>(1, cw + static_cast<int>(std::round((ew - cw) * p)));
    int ph = std::max<int>(1, ch + static_cast<int>(std::round((eh - ch) * p)));

    ::SetWindowPos(hwnd_, nullptr, cx, cy, pw, ph, SWP_NOZORDER | SWP_NOACTIVATE);
    ResizeRenderTarget(static_cast<UINT>(pw), static_cast<UINT>(ph));
    Render();

    if (rawT >= 1.0f) {
        animProgress_ = animTo_;
        animating_ = false;
        ::KillTimer(hwnd_, kAnimTimerId);
        if (!expanded_) {
            int cwFinal = std::max<int>(1, collapsedRectPx_.right - collapsedRectPx_.left);
            int chFinal = std::max<int>(1, collapsedRectPx_.bottom - collapsedRectPx_.top);
            ::SetWindowPos(hwnd_, nullptr, collapsedRectPx_.left, collapsedRectPx_.top,
                           cwFinal, chFinal, SWP_NOZORDER | SWP_NOACTIVATE);
            ResizeRenderTarget(static_cast<UINT>(cwFinal), static_cast<UINT>(chFinal));
            Render();
            SendToDesktopBottom();
        }
    }
}

TileWindow::ResizeEdge TileWindow::HitTestResizeEdge(int pxX, int pxY) const {
    if (expanded_ || globalConfig_.lockPosition) {
        return ResizeEdge::None;
    }
    int wDp = 0, hDp = 0;
    GetCollapsedSizeDp(wDp, hDp);
    float dpX = PxToDpFloat(pxX);
    float dpY = PxToDpFloat(pxY);
    constexpr float kEdgeZoneDp = 8.0f;
    bool onRight = (dpX >= static_cast<float>(wDp) - kEdgeZoneDp && dpX <= static_cast<float>(wDp) + 2.0f);
    bool onBottom = (dpY >= static_cast<float>(hDp) - kEdgeZoneDp && dpY <= static_cast<float>(hDp) + 2.0f);
    if (onRight && onBottom) return ResizeEdge::BottomRight;
    if (onRight) return ResizeEdge::Right;
    if (onBottom) return ResizeEdge::Bottom;
    return ResizeEdge::None;
}

int TileWindow::HitTestItem(int pxX, int pxY, bool& outIsCloseBtn) const {
    outIsCloseBtn = false;
    float dpX = PxToDpFloat(pxX);
    float dpY = PxToDpFloat(pxY);
    for (auto it = hitRects_.rbegin(); it != hitRects_.rend(); ++it) {
        if (dpX >= it->rect.left && dpX <= it->rect.right &&
            dpY >= it->rect.top && dpY <= it->rect.bottom) {
            if (it->isCloseButton) {
                outIsCloseBtn = true;
                return -1;
            }
            return it->itemIndex;
        }
    }
    return -1;
}

int TileWindow::HitTestDecorativeHex(float dpX, float dpY) const {
    if (config_.expandLayout != "honeycomb") return -1;
    for (int i = static_cast<int>(config_.decorativeHexes.size()) - 1; i >= 0; --i) {
        D2D1_POINT_2F pt = HexToDp(config_.decorativeHexes[i].q, config_.decorativeHexes[i].r);
        float dx = dpX - pt.x;
        float dy = dpY - pt.y;
        if (dx * dx + dy * dy <= (kHexRadiusDp * 0.9f) * (kHexRadiusDp * 0.9f)) {
            return i;
        }
    }
    return -1;
}

std::vector<HexCoord> TileWindow::GetHoneycombDragCandidates(int excludeItemIdx, int excludeDecoIdx) const {
    static constexpr int kDirs[6][2] = {
        {1, -1}, {1, 0}, {0, 1}, {-1, 1}, {-1, 0}, {0, -1}
    };
    std::vector<HexCoord> itemCoords;
    ResolveHoneycombCoords(itemCoords);

    std::vector<HexCoord> seeds;
    seeds.push_back({0, 0});
    for (int i = 0; i < static_cast<int>(itemCoords.size()); ++i) {
        if (i != excludeItemIdx) seeds.push_back(itemCoords[i]);
    }
    for (int i = 0; i < static_cast<int>(config_.decorativeHexes.size()); ++i) {
        if (i != excludeDecoIdx) seeds.push_back(config_.decorativeHexes[i]);
    }

    std::vector<HexCoord> candidates;
    auto addUnique = [&](int q, int r) {
        for (const auto& c : candidates) {
            if (c.q == q && c.r == r) return;
        }
        candidates.push_back({q, r});
    };

    for (const auto& s : seeds) {
        addUnique(s.q, s.r);
        for (const auto& d1 : kDirs) {
            int q1 = s.q + d1[0];
            int r1 = s.r + d1[1];
            addUnique(q1, r1);
            for (const auto& d2 : kDirs) {
                addUnique(q1 + d2[0], r1 + d2[1]);
            }
        }
    }
    return candidates;
}

int TileWindow::ComputeInsertIndex(POINT pt) const {
    int n = static_cast<int>(config_.items.size());
    if (n <= 0) return 0;

    float dpX = PxToDpFloat(pt.x);
    float dpY = PxToDpFloat(pt.y);
    float padL = static_cast<float>(config_.paddingLeft);
    float contentTop = static_cast<float>(config_.paddingTop) + 28.0f + static_cast<float>(config_.headerGap);
    float gap = static_cast<float>(config_.itemGap);

    if (config_.expandLayout == "horizontal") {
        int idx = 0;
        for (int i = 0; i < n; ++i) {
            float centerX = padL + i * (kCellWidthDp + gap) + kCellWidthDp * 0.5f - static_cast<float>(scrollOffsetDp_);
            if (dpX > centerX) {
                idx = i + 1;
            } else {
                break;
            }
        }
        return std::clamp(idx, 0, n);
    }

    if (config_.expandLayout == "vertical") {
        float kRowH = 32.0f + gap;
        int idx = 0;
        for (int i = 0; i < n; ++i) {
            float centerY = contentTop + i * kRowH + kRowH * 0.5f - static_cast<float>(scrollOffsetDp_);
            if (dpY > centerY) {
                idx = i + 1;
            } else {
                break;
            }
        }
        return std::clamp(idx, 0, n);
    }

    if (config_.expandLayout == "radial") {
        float cx = radialHubDp_.x;
        float cy = radialHubDp_.y;
        float dx = dpX - cx;
        float dy = dpY - cy;
        float dist = std::hypot(dx, dy);

        int ring = 0;
        if (radialDualRing_ && dist >= (radialRadiusDp_ + radialOuterRadiusDp_) * 0.5f) {
            ring = 1;
        }
        int ringStart = (ring == 1) ? radialInnerCount_ : 0;
        int ringLen = (ring == 1) ? (n - radialInnerCount_) : (radialDualRing_ ? radialInnerCount_ : n);
        if (ringLen <= 0) return 0;

        constexpr float kRadToDeg = 180.0f / 3.14159265f;
        float ang = std::atan2(dy, dx) * kRadToDeg;
        // Normalize angle relative to radialStartDeg_ into [0, 360)
        float rel = std::fmod(ang - radialStartDeg_, 360.0f);
        if (rel < 0.0f) rel += 360.0f;
        // Handle slight negative wrap near start
        if (rel > radialSweepDeg_ + (360.0f - radialSweepDeg_) * 0.5f) {
            rel -= 360.0f;
        }

        int bestSlot = 0;
        float bestDiff = 1e9f;
        for (int s = 0; s <= ringLen; ++s) {
            float slotAng = 0.0f;
            if (radialSweepDeg_ >= 359.0f) {
                float step = 360.0f / static_cast<float>(std::max(1, ringLen));
                slotAng = (static_cast<float>(s) - 0.5f) * step;
            } else {
                float step = (ringLen <= 1) ? radialSweepDeg_ : (radialSweepDeg_ / static_cast<float>(ringLen - 1));
                slotAng = (static_cast<float>(s) - 0.5f) * step;
            }
            float diff = std::abs(rel - slotAng);
            if (diff < bestDiff) {
                bestDiff = diff;
                bestSlot = s;
            }
        }
        return std::clamp(ringStart + bestSlot, 0, n);
    }

    // Grid layout: match closest row by Y center, then count items whose X center < dpX
    int numRows = std::max(1, (n + kColumns - 1) / kColumns);
    float scrollY = dpY + static_cast<float>(scrollOffsetDp_);
    int bestRow = 0;
    float bestRowDist = 1e9f;
    for (int r = 0; r < numRows; ++r) {
        float rowCenterY = contentTop + r * (kCellHeightDp + gap) + kCellHeightDp * 0.5f;
        float d = std::abs(scrollY - rowCenterY);
        if (d < bestRowDist) {
            bestRowDist = d;
            bestRow = r;
        }
    }
    int rowStart = bestRow * kColumns;
    int rowEnd = std::min(n, rowStart + kColumns);
    int idx = rowStart;
    for (int i = rowStart; i < rowEnd; ++i) {
        int col = i % kColumns;
        float centerX = padL + col * (kCellWidthDp + gap) + kCellWidthDp * 0.5f;
        if (dpX > centerX) {
            idx = i + 1;
        } else {
            break;
        }
    }
    return std::clamp(idx, 0, n);
}

void TileWindow::LaunchItemAt(int itemIndex) {
    if (itemIndex < 0 || itemIndex >= static_cast<int>(config_.items.size())) return;
    std::wstring err;
    if (!ShellHelper::LaunchItem(config_.items[itemIndex], hwnd_, err)) {
        ::MessageBoxW(hwnd_, err.c_str(), L"flex-tile 提示", MB_OK | MB_ICONWARNING);
    }
}

void TileWindow::OnFilesDropped(const std::vector<std::wstring>& paths, bool truncated) {
    std::unordered_set<std::wstring> existingKeys;
    for (const auto& existing : config_.items) {
        existingKeys.insert(ShellHelper::NormalizePathForDedup(PathUtils::Utf8ToWide(existing.targetPath)));
    }

    std::vector<TileItemConfig> added;
    uint64_t seq = ::GetTickCount64();
    for (const auto& rawPath : paths) {
        std::wstring dedupKey = ShellHelper::NormalizePathForDedup(rawPath);
        if (dedupKey.empty() || existingKeys.count(dedupKey) > 0) {
            continue;
        }
        existingKeys.insert(dedupKey);

        TileItemConfig item;
        item.id = "item_" + std::to_string(seq++) + "_" + std::to_string(config_.items.size() + added.size());
        item.title = PathUtils::WideToUtf8(ShellHelper::ExtractDisplayTitleFromPath(rawPath));
        item.targetPath = PathUtils::WideToUtf8(rawPath);
        config_.items.push_back(item);
        added.push_back(std::move(item));
    }

    if (!added.empty()) {
        if (config_.expandLayout == "honeycomb") {
            EnsureHoneycombCoordsPinned();
        }
        if (callbacks_.onAddItems) {
            callbacks_.onAddItems(config_.id, added);
        }
        RequestIconsForVisibleItems();
        if (expanded_) {
            float w = 0.0f, h = 0.0f;
            GetCurrentSizeDp(w, h);
            int pw = DpToPx(static_cast<int>(std::round(w)));
            int ph = DpToPx(static_cast<int>(std::round(h)));
            ::SetWindowPos(hwnd_, nullptr, 0, 0, pw, ph, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
            ResizeRenderTarget(static_cast<UINT>(pw), static_cast<UINT>(ph));
        }
        Render();
    }

    if (truncated && callbacks_.onNotifyWarning) {
        callbacks_.onNotifyWarning(
            L"flex-tile 拖放上限提示",
            L"单次最多拖入 200 个项目，超出部分已自动忽略。");
    }
}

bool TileWindow::PromptRenameDialog(HWND owner, const std::wstring& currentTitle, std::wstring& outTitle) {
    // Build compact in-memory DLGTEMPLATE (header + EDIT + OK + CANCEL)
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
    dlg->x = 0; dlg->y = 0; dlg->cx = 190; dlg->cy = 68;
    p += sizeof(DLGTEMPLATE);
    writeWord(0); // menu
    writeWord(0); // class
    writeStr(L"重命名显示名称");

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

    RenameDlgState state;
    state.initialTitle = currentTitle;
    ::DialogBoxIndirectParamW(
        reinterpret_cast<HINSTANCE>(::GetWindowLongPtrW(owner, GWLP_HINSTANCE)),
        reinterpret_cast<LPCDLGTEMPLATEW>(buf),
        owner,
        RenameDlgProc,
        reinterpret_cast<LPARAM>(&state));

    if (state.accepted) {
        outTitle = state.resultTitle;
        return true;
    }
    return false;
}

void TileWindow::CenterOnCurrentMonitor() {
    if (hwnd_ == nullptr) return;
    if (expanded_) {
        Collapse();
    }
    HMONITOR hm = ::MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    RECT work{0, 0, 1920, 1040};
    if (::GetMonitorInfoW(hm, &mi)) {
        work = mi.rcWork;
    }
    int wDp = 230, hDp = 42;
    GetCollapsedSizeDp(wDp, hDp);
    int pw = DpToPx(wDp);
    int ph = DpToPx(hDp);
    int pxX = work.left + std::max<int>(0, (work.right - work.left - pw) / 2);
    int pxY = work.top + std::max<int>(0, (work.bottom - work.top - ph) / 2);
    ::SetWindowPos(hwnd_, nullptr, pxX, pxY, pw, ph, SWP_NOZORDER | SWP_NOACTIVATE);
    MonitorManager::Instance().VirtualPxToMonitorDp(
        pxX, pxY, pw, ph, config_.monitorId, config_.x, config_.y);
    if (callbacks_.onPlacementChanged) {
        callbacks_.onPlacementChanged(config_.id, config_.monitorId, config_.x, config_.y);
    }
    Render();
}

void TileWindow::ShowBoxContextMenu(POINT screenPt) {
    UniqueMenu menu(::CreatePopupMenu());
    if (!menu) return;

    ::AppendMenuW(menu.get(), MF_STRING, kCmdCustomizeBox, L"自定义此盒子外观与设置");
    std::wstring dirLabel = (config_.expandDirection == "left")
                                ? L"切换左右展开方向 (当前: 向左 → 改为向右)"
                                : L"切换左右展开方向 (当前: 向右/自动 → 改为向左)";
    ::AppendMenuW(menu.get(), MF_STRING, kCmdToggleExpandDir, dirLabel.c_str());
    std::wstring alignLabel = (config_.contentAlign == "end")
                                  ? L"切换卡片内部排版 (左/右) [当前: 靠右]"
                                  : L"切换卡片内部排版 (左/右) [当前: 靠左]";
    ::AppendMenuW(menu.get(), MF_STRING, kCmdToggleContentAlign, alignLabel.c_str());
    ::AppendMenuW(menu.get(), MF_STRING, kCmdCenterBox, L"居中到当前屏幕");
    ::AppendMenuW(menu.get(), MF_STRING, kCmdSaveLayout, L"保存当前布局");
    ::AppendMenuW(menu.get(), MF_STRING, kCmdNewBox, L"新建磁贴盒子");
    ::AppendMenuW(menu.get(), MF_SEPARATOR, 0, nullptr);
    ::AppendMenuW(menu.get(), MF_STRING, kCmdRemoveBox, L"移除此磁贴盒子");

    inContextMenu_ = true;
    UINT cmd = ::TrackPopupMenu(menu.get(), TPM_RETURNCMD | TPM_RIGHTBUTTON,
                                screenPt.x, screenPt.y, 0, hwnd_, nullptr);
    inContextMenu_ = false;

    if (cmd == kCmdCustomizeBox && callbacks_.onOpenSettings) {
        callbacks_.onOpenSettings(config_.id);
    } else if (cmd == kCmdToggleExpandDir) {
        config_.expandDirection = (config_.expandDirection == "left") ? "right" : "left";
        if (callbacks_.onBoxQuickUpdate) {
            callbacks_.onBoxQuickUpdate(config_);
        }
    } else if (cmd == kCmdToggleContentAlign) {
        config_.contentAlign = (config_.contentAlign == "end") ? "start" : "end";
        if (callbacks_.onBoxQuickUpdate) {
            callbacks_.onBoxQuickUpdate(config_);
        }
        Render();
    } else if (cmd == kCmdCenterBox) {
        CenterOnCurrentMonitor();
    } else if (cmd == kCmdSaveLayout && callbacks_.onSaveLayoutNow) {
        callbacks_.onSaveLayoutNow();
    } else if (cmd == kCmdNewBox && callbacks_.onNewBox) {
        callbacks_.onNewBox();
    } else if (cmd == kCmdRemoveBox && callbacks_.onRemoveBox) {
        callbacks_.onRemoveBox(config_.id);
    }
}

void TileWindow::ShowHoneycombContextMenu(POINT screenPt, int clientPxX, int clientPxY) {
    HexCoord targetHex = DpToHex(PxToDpFloat(clientPxX), PxToDpFloat(clientPxY));
    bool isDeco = IsDecorativeHex(targetHex.q, targetHex.r);

    UniqueMenu menu(::CreatePopupMenu());
    if (!menu) return;

    if (isDeco) {
        ::AppendMenuW(menu.get(), MF_STRING, kCmdRemoveDecoHex, L"移除此空蜂窝");
    } else {
        ::AppendMenuW(menu.get(), MF_STRING, kCmdAddDecoHex, L"在此添加装饰空蜂窝");
    }
    ::AppendMenuW(menu.get(), MF_STRING, kCmdResetHoneycomb, L"重置为紧凑蜂窝簇");
    ::AppendMenuW(menu.get(), MF_SEPARATOR, 0, nullptr);
    ::AppendMenuW(menu.get(), MF_STRING, kCmdCustomizeBox, L"自定义此盒子外观与设置");
    ::AppendMenuW(menu.get(), MF_STRING, kCmdCenterBox, L"居中到当前屏幕");
    ::AppendMenuW(menu.get(), MF_STRING, kCmdSaveLayout, L"保存当前布局");
    ::AppendMenuW(menu.get(), MF_STRING, kCmdNewBox, L"新建磁贴盒子");
    ::AppendMenuW(menu.get(), MF_SEPARATOR, 0, nullptr);
    ::AppendMenuW(menu.get(), MF_STRING, kCmdRemoveBox, L"移除此磁贴盒子");

    inContextMenu_ = true;
    UINT cmd = ::TrackPopupMenu(menu.get(), TPM_RETURNCMD | TPM_RIGHTBUTTON,
                                screenPt.x, screenPt.y, 0, hwnd_, nullptr);
    inContextMenu_ = false;

    if (cmd == kCmdAddDecoHex) {
        if (!IsDecorativeHex(targetHex.q, targetHex.r)) {
            config_.decorativeHexes.push_back(targetHex);
            if (callbacks_.onBoxQuickUpdate) {
                callbacks_.onBoxQuickUpdate(config_);
            }
            ComputeExpandedBoundsPx(collapsedRectPx_, expandedRectPx_);
            int pw = std::max<int>(1, expandedRectPx_.right - expandedRectPx_.left);
            int ph = std::max<int>(1, expandedRectPx_.bottom - expandedRectPx_.top);
            ::SetWindowPos(hwnd_, nullptr, expandedRectPx_.left, expandedRectPx_.top, pw, ph, SWP_NOZORDER | SWP_NOACTIVATE);
            ResizeRenderTarget(static_cast<UINT>(pw), static_cast<UINT>(ph));
            Render();
        }
    } else if (cmd == kCmdRemoveDecoHex) {
        auto it = std::remove(config_.decorativeHexes.begin(), config_.decorativeHexes.end(), targetHex);
        if (it != config_.decorativeHexes.end()) {
            config_.decorativeHexes.erase(it, config_.decorativeHexes.end());
            if (callbacks_.onBoxQuickUpdate) {
                callbacks_.onBoxQuickUpdate(config_);
            }
            Render();
        }
    } else if (cmd == kCmdResetHoneycomb) {
        for (auto& item : config_.items) {
            item.hasHexPos = false;
            item.hexQ = 0;
            item.hexR = 0;
        }
        config_.decorativeHexes.clear();
        if (callbacks_.onBoxQuickUpdate) {
            callbacks_.onBoxQuickUpdate(config_);
        }
        ComputeExpandedBoundsPx(collapsedRectPx_, expandedRectPx_);
        int pw = std::max<int>(1, expandedRectPx_.right - expandedRectPx_.left);
        int ph = std::max<int>(1, expandedRectPx_.bottom - expandedRectPx_.top);
        ::SetWindowPos(hwnd_, nullptr, expandedRectPx_.left, expandedRectPx_.top, pw, ph, SWP_NOZORDER | SWP_NOACTIVATE);
        ResizeRenderTarget(static_cast<UINT>(pw), static_cast<UINT>(ph));
        Render();
    } else if (cmd == kCmdCustomizeBox && callbacks_.onOpenSettings) {
        callbacks_.onOpenSettings(config_.id);
    } else if (cmd == kCmdCenterBox) {
        CenterOnCurrentMonitor();
    } else if (cmd == kCmdSaveLayout && callbacks_.onSaveLayoutNow) {
        callbacks_.onSaveLayoutNow();
    } else if (cmd == kCmdNewBox && callbacks_.onNewBox) {
        callbacks_.onNewBox();
    } else if (cmd == kCmdRemoveBox && callbacks_.onRemoveBox) {
        callbacks_.onRemoveBox(config_.id);
    }
}

void TileWindow::ShowItemContextMenu(int itemIndex, POINT screenPt) {
    int n = static_cast<int>(config_.items.size());
    if (itemIndex < 0 || itemIndex >= n) return;

    UniqueMenu menu(::CreatePopupMenu());
    if (!menu) return;

    ::AppendMenuW(menu.get(), MF_STRING, kCmdOpenLocation, L"打开文件所在位置");
    ::AppendMenuW(menu.get(), MF_STRING, kCmdRenameItem, L"重命名显示名称");
    ::AppendMenuW(menu.get(), MF_SEPARATOR, 0, nullptr);
    ::AppendMenuW(menu.get(), MF_STRING | (itemIndex == 0 ? MF_GRAYED : 0), kCmdMoveTop, L"置顶（移至首位）");
    ::AppendMenuW(menu.get(), MF_STRING | (itemIndex == 0 ? MF_GRAYED : 0), kCmdMoveUp, L"前移一位");
    ::AppendMenuW(menu.get(), MF_STRING | (itemIndex >= n - 1 ? MF_GRAYED : 0), kCmdMoveDown, L"后移一位");
    ::AppendMenuW(menu.get(), MF_SEPARATOR, 0, nullptr);
    ::AppendMenuW(menu.get(), MF_STRING, kCmdRemoveFromTile, L"从磁贴中移除");

    inContextMenu_ = true;
    UINT cmd = ::TrackPopupMenu(menu.get(), TPM_RETURNCMD | TPM_RIGHTBUTTON,
                                screenPt.x, screenPt.y, 0, hwnd_, nullptr);
    inContextMenu_ = false;

    if (cmd == kCmdOpenLocation) {
        std::wstring err;
        std::wstring target = PathUtils::Utf8ToWide(config_.items[itemIndex].targetPath);
        if (!ShellHelper::OpenItemLocation(target, err)) {
            ::MessageBoxW(hwnd_, err.c_str(), L"flex-tile 提示", MB_OK | MB_ICONWARNING);
        }
    } else if (cmd == kCmdRenameItem) {
        inContextMenu_ = true;
        std::wstring newTitle;
        bool ok = PromptRenameDialog(hwnd_, PathUtils::Utf8ToWide(config_.items[itemIndex].title), newTitle);
        inContextMenu_ = false;
        if (ok && !newTitle.empty()) {
            std::string utf8Title = PathUtils::WideToUtf8(newTitle);
            config_.items[itemIndex].title = utf8Title;
            if (callbacks_.onRenameItem) {
                callbacks_.onRenameItem(config_.id, config_.items[itemIndex].id, utf8Title);
            }
            Render();
        }
    } else if (cmd == kCmdMoveTop || cmd == kCmdMoveUp || cmd == kCmdMoveDown) {
        int targetIdx = itemIndex;
        if (cmd == kCmdMoveTop) targetIdx = 0;
        else if (cmd == kCmdMoveUp) targetIdx = itemIndex - 1;
        else if (cmd == kCmdMoveDown) targetIdx = itemIndex + 1;
        targetIdx = std::clamp(targetIdx, 0, n - 1);
        if (targetIdx != itemIndex) {
            TileItemConfig moved = std::move(config_.items[itemIndex]);
            config_.items.erase(config_.items.begin() + itemIndex);
            config_.items.insert(config_.items.begin() + targetIdx, std::move(moved));
            if (callbacks_.onReorderItem) {
                callbacks_.onReorderItem(config_.id, itemIndex, targetIdx);
            }
            Render();
        }
    } else if (cmd == kCmdRemoveFromTile) {
        std::string itemId = config_.items[itemIndex].id;
        config_.items.erase(config_.items.begin() + itemIndex);
        hoveredItemIndex_ = -1;
        scrollOffsetDp_ = std::min(scrollOffsetDp_, GetMaxScrollDp());
        if (callbacks_.onRemoveItem) {
            callbacks_.onRemoveItem(config_.id, itemId);
        }
        float w = 0.0f, h = 0.0f;
        GetCurrentSizeDp(w, h);
        int pw = DpToPx(static_cast<int>(std::round(w)));
        int ph = DpToPx(static_cast<int>(std::round(h)));
        ::SetWindowPos(hwnd_, nullptr, 0, 0, pw, ph, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        ResizeRenderTarget(static_cast<UINT>(pw), static_cast<UINT>(ph));
        Render();
    }
}

LRESULT CALLBACK TileWindow::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    TileWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<TileWindow*>(cs->lpCreateParams);
        ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = hwnd;
    } else {
        self = reinterpret_cast<TileWindow*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }

    if (self != nullptr) {
        return self->HandleMessage(msg, wParam, lParam);
    }
    return ::DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT TileWindow::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_NCHITTEST:
            if (expanded_) {
                return HTCLIENT;
            }
            break;

        case WM_MOUSEACTIVATE:
            if (expanded_ && globalConfig_.triggerMode != "hover") {
                return MA_ACTIVATE;
            }
            return MA_NOACTIVATE;

        case WM_ACTIVATE:
            if (LOWORD(wParam) == WA_INACTIVE && expanded_ &&
                globalConfig_.triggerMode != "hover" && !inContextMenu_) {
                Collapse();
            }
            return 0;

        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE && expanded_ && globalConfig_.triggerMode != "hover") {
                Collapse();
                return 0;
            }
            break;

        case kMsgIconReady:
            Render();
            return 0;

        case WM_ERASEBKGND:
            return 1;

        case WM_SETCURSOR: {
            if (LOWORD(lParam) == HTCLIENT && !expanded_ && !globalConfig_.lockPosition) {
                POINT pt{};
                ::GetCursorPos(&pt);
                ::ScreenToClient(hwnd_, &pt);
                ResizeEdge edge = resizing_ ? resizeEdge_ : HitTestResizeEdge(pt.x, pt.y);
                if (edge == ResizeEdge::BottomRight) {
                    ::SetCursor(::LoadCursorW(nullptr, IDC_SIZENWSE));
                    return TRUE;
                }
                if (edge == ResizeEdge::Right) {
                    ::SetCursor(::LoadCursorW(nullptr, IDC_SIZEWE));
                    return TRUE;
                }
                if (edge == ResizeEdge::Bottom) {
                    ::SetCursor(::LoadCursorW(nullptr, IDC_SIZENS));
                    return TRUE;
                }
            }
            break;
        }

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            ::BeginPaint(hwnd_, &ps);
            Render();
            ::EndPaint(hwnd_, &ps);
            return 0;
        }

        case WM_TIMER:
            if (wParam == kAnimTimerId) {
                OnAnimationTick();
                return 0;
            }
            if (wParam == kHoverExpandTimerId) {
                ::KillTimer(hwnd_, kHoverExpandTimerId);
                if (globalConfig_.triggerMode == "hover" && !expanded_) {
                    Expand(false);
                }
                return 0;
            }
            if (wParam == kHoverCollapseTimerId) {
                ::KillTimer(hwnd_, kHoverCollapseTimerId);
                if (globalConfig_.triggerMode == "hover" && expanded_ && !inContextMenu_) {
                    Collapse();
                }
                return 0;
            }
            break;

        case WM_MOUSEWHEEL:
            if (expanded_) {
                int delta = GET_WHEEL_DELTA_WPARAM(wParam);
                int maxScroll = GetMaxScrollDp();
                if (maxScroll > 0) {
                    scrollOffsetDp_ = std::clamp(scrollOffsetDp_ - (delta / 120) * 32, 0, maxScroll);
                    Render();
                }
                return 0;
            }
            break;

        case WM_LBUTTONDOWN: {
            pointerDown_ = true;
            dragging_ = false;
            resizing_ = false;
            resizeEdge_ = ResizeEdge::None;
            isDraggingItem_ = false;
            pressedItemIdx_ = -1;
            pressedDecoHexIdx_ = -1;
            dragInsertIndex_ = -1;
            dragInsertRowHint_ = -1;
            hasDragTargetHex_ = false;
            pressedPointPx_ = POINT{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            dragCurrentPx_ = pressedPointPx_;
            ::GetCursorPos(&dragStartScreen_);
            RECT rc{};
            ::GetWindowRect(hwnd_, &rc);
            dragStartWin_.x = rc.left;
            dragStartWin_.y = rc.top;
            if (expanded_) {
                bool isClose = false;
                pressedItemIdx_ = HitTestItem(pressedPointPx_.x, pressedPointPx_.y, isClose);
                if (pressedItemIdx_ < 0 && !isClose && config_.expandLayout == "honeycomb") {
                    pressedDecoHexIdx_ = HitTestDecorativeHex(
                        PxToDpFloat(pressedPointPx_.x), PxToDpFloat(pressedPointPx_.y));
                }
            } else {
                ResizeEdge edge = HitTestResizeEdge(pressedPointPx_.x, pressedPointPx_.y);
                if (edge != ResizeEdge::None) {
                    resizing_ = true;
                    resizeEdge_ = edge;
                    GetCollapsedSizeDp(resizeStartW_, resizeStartH_);
                    ::KillTimer(hwnd_, kHoverExpandTimerId);
                }
            }
            ::SetCapture(hwnd_);
            return 0;
        }

        case WM_MOUSEMOVE: {
            if (!hoverTracking_) {
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd_, 0};
                ::TrackMouseEvent(&tme);
                hoverTracking_ = true;
            }

            if (globalConfig_.triggerMode == "hover") {
                ::KillTimer(hwnd_, kHoverCollapseTimerId);
                if (!expanded_ && !dragging_) {
                    ::SetTimer(hwnd_, kHoverExpandTimerId,
                               static_cast<UINT>(std::max(10, globalConfig_.hoverDelayMs)), nullptr);
                }
            }

            if (pointerDown_) {
                POINT cur{};
                ::GetCursorPos(&cur);
                int dx = cur.x - dragStartScreen_.x;
                int dy = cur.y - dragStartScreen_.y;

                if (expanded_ && (pressedItemIdx_ >= 0 || pressedDecoHexIdx_ >= 0)) {
                    int clientX = GET_X_LPARAM(lParam);
                    int clientY = GET_Y_LPARAM(lParam);
                    dragCurrentPx_ = POINT{clientX, clientY};
                    if (!isDraggingItem_) {
                        float distDp = std::hypot(
                            PxToDpFloat(clientX - pressedPointPx_.x),
                            PxToDpFloat(clientY - pressedPointPx_.y));
                        float dragThreshDp = std::max(
                            6.0f,
                            PxToDpFloat(std::max(::GetSystemMetrics(SM_CXDRAG), ::GetSystemMetrics(SM_CYDRAG))));
                        if (distDp >= dragThreshDp) {
                            isDraggingItem_ = true;
                            if (config_.expandLayout == "honeycomb") {
                                RECT prevExp = expandedRectPx_;
                                ComputeExpandedBoundsPx(collapsedRectPx_, expandedRectPx_);
                                int pw = std::max<int>(1, expandedRectPx_.right - expandedRectPx_.left);
                                int ph = std::max<int>(1, expandedRectPx_.bottom - expandedRectPx_.top);
                                int shiftX = prevExp.left - expandedRectPx_.left;
                                int shiftY = prevExp.top - expandedRectPx_.top;
                                pressedPointPx_.x += shiftX;
                                pressedPointPx_.y += shiftY;
                                clientX += shiftX;
                                clientY += shiftY;
                                dragCurrentPx_ = POINT{clientX, clientY};
                                ::SetWindowPos(hwnd_, nullptr, expandedRectPx_.left, expandedRectPx_.top, pw, ph, SWP_NOZORDER | SWP_NOACTIVATE);
                                ResizeRenderTarget(static_cast<UINT>(pw), static_cast<UINT>(ph));
                            }
                        }
                    }
                    if (isDraggingItem_) {
                        float dpX = PxToDpFloat(clientX);
                        float dpY = PxToDpFloat(clientY);
                        if (config_.expandLayout == "honeycomb") {
                            std::vector<HexCoord> candidates = GetHoneycombDragCandidates(pressedItemIdx_, pressedDecoHexIdx_);
                            float maxSnapDist = 1.3f * kHexRadiusDp;
                            float bestDist = maxSnapDist;
                            bool found = false;
                            HexCoord bestHex{};
                            for (const auto& c : candidates) {
                                D2D1_POINT_2F cpt = HexToDp(c.q, c.r);
                                float d = std::hypot(dpX - cpt.x, dpY - cpt.y);
                                if (d <= bestDist) {
                                    bestDist = d;
                                    bestHex = c;
                                    found = true;
                                }
                            }
                            hasDragTargetHex_ = found;
                            if (found) {
                                dragTargetHexQ_ = bestHex.q;
                                dragTargetHexR_ = bestHex.r;
                            }
                        } else {
                            dragInsertIndex_ = ComputeInsertIndex(POINT{clientX, clientY});
                            if (config_.expandLayout == "grid" && !config_.items.empty()) {
                                int n = static_cast<int>(config_.items.size());
                                int numRows = std::max(1, (n + kColumns - 1) / kColumns);
                                float scrollY = dpY + static_cast<float>(scrollOffsetDp_);
                                int bestRow = 0;
                                float bestRowDist = 1e9f;
                                float contentTop = static_cast<float>(config_.paddingTop) + 28.0f + static_cast<float>(config_.headerGap);
                                float gap = static_cast<float>(config_.itemGap);
                                for (int r = 0; r < numRows; ++r) {
                                    float rcY = contentTop + r * (kCellHeightDp + gap) + kCellHeightDp * 0.5f;
                                    float d = std::abs(scrollY - rcY);
                                    if (d < bestRowDist) {
                                        bestRowDist = d;
                                        bestRow = r;
                                    }
                                }
                                dragInsertRowHint_ = bestRow;
                            } else if (config_.expandLayout == "radial" && radialDualRing_) {
                                float distFromHub = std::hypot(dpX - radialHubDp_.x, dpY - radialHubDp_.y);
                                dragInsertRowHint_ = (distFromHub >= (radialRadiusDp_ + radialOuterRadiusDp_) * 0.5f) ? 1 : 0;
                            } else {
                                dragInsertRowHint_ = -1;
                            }
                        }
                        Render();
                    }
                    return 0;
                }

                if (resizing_) {
                    int newW = resizeStartW_;
                    int newH = resizeStartH_;
                    if (resizeEdge_ == ResizeEdge::Right || resizeEdge_ == ResizeEdge::BottomRight) {
                        newW = std::clamp(resizeStartW_ + PxToDp(dx), 60, 600);
                    }
                    if (resizeEdge_ == ResizeEdge::Bottom || resizeEdge_ == ResizeEdge::BottomRight) {
                        newH = std::clamp(resizeStartH_ + PxToDp(dy), 32, 450);
                    }
                    if (newW != config_.width || newH != config_.height) {
                        config_.width = newW;
                        config_.height = newH;
                        int pw = DpToPx(newW);
                        int ph = DpToPx(newH);
                        ::SetWindowPos(hwnd_, nullptr, 0, 0, pw, ph, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
                        ResizeRenderTarget(static_cast<UINT>(pw), static_cast<UINT>(ph));
                        Render();
                    }
                    return 0;
                }

                if (!dragging_ && !globalConfig_.lockPosition && !expanded_) {
                    if (std::abs(dx) >= ::GetSystemMetrics(SM_CXDRAG) ||
                        std::abs(dy) >= ::GetSystemMetrics(SM_CYDRAG)) {
                        dragging_ = true;
                        ::KillTimer(hwnd_, kHoverExpandTimerId);
                    }
                }
                if (dragging_) {
                    RECT rc{};
                    ::GetWindowRect(hwnd_, &rc);
                    int w = rc.right - rc.left;
                    int h = rc.bottom - rc.top;
                    RECT proposed{dragStartWin_.x + dx, dragStartWin_.y + dy,
                                  dragStartWin_.x + dx + w, dragStartWin_.y + dy + h};

                    const MonitorInfo* mon = MonitorManager::Instance().FindByPointPx(cur);
                    if (mon) {
                        std::vector<RECT> others;
                        if (callbacks_.getOtherTileRects) {
                            others = callbacks_.getOtherTileRects(config_.id);
                        }
                        proposed = MonitorManager::SnapRectToEdges(
                            proposed, mon->workRectPx, others, DpToPx(kSnapThresholdDp));
                    }

                    ::SetWindowPos(hwnd_, nullptr, proposed.left, proposed.top,
                                   0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
                }
                return 0;
            }

            bool isClose = false;
            int hitIdx = HitTestItem(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam), isClose);
            if (hitIdx != hoveredItemIndex_ || isClose != hoveredCloseBtn_) {
                hoveredItemIndex_ = hitIdx;
                hoveredCloseBtn_ = isClose;
                Render();
            }
            return 0;
        }

        case WM_MOUSELEAVE: {
            hoverTracking_ = false;
            ::KillTimer(hwnd_, kHoverExpandTimerId);
            if (pointerDown_ || pressedItemIdx_ >= 0 || pressedDecoHexIdx_ >= 0 || isDraggingItem_) {
                return 0;
            }
            if (hoveredItemIndex_ != -1 || hoveredCloseBtn_) {
                hoveredItemIndex_ = -1;
                hoveredCloseBtn_ = false;
                Render();
            }
            if (globalConfig_.triggerMode == "hover" && expanded_ && !inContextMenu_) {
                ::SetTimer(hwnd_, kHoverCollapseTimerId, kHoverCollapseDelayMs, nullptr);
            }
            return 0;
        }

        case WM_LBUTTONUP: {
            if (!pointerDown_) return 0;

            bool wasResizing = resizing_;
            bool wasDraggingItem = isDraggingItem_;
            bool wasDraggingWin = dragging_;
            int fromIdx = pressedItemIdx_;
            int fromDecoIdx = pressedDecoHexIdx_;
            int insertIdx = dragInsertIndex_;
            bool hadHexTarget = hasDragTargetHex_;
            int targetHexQ = dragTargetHexQ_;
            int targetHexR = dragTargetHexR_;

            pointerDown_ = false;
            resizing_ = false;
            resizeEdge_ = ResizeEdge::None;
            isDraggingItem_ = false;
            dragging_ = false;
            pressedItemIdx_ = -1;
            pressedDecoHexIdx_ = -1;
            dragInsertIndex_ = -1;
            dragInsertRowHint_ = -1;
            hasDragTargetHex_ = false;

            if (::GetCapture() == hwnd_) {
                ::ReleaseCapture();
            }

            if (wasResizing) {
                if (callbacks_.onSizeChanged) {
                    callbacks_.onSizeChanged(config_.id, config_.width, config_.height);
                }
                return 0;
            }

            if (wasDraggingItem) {
                int n = static_cast<int>(config_.items.size());

                if (config_.expandLayout == "honeycomb" && hadHexTarget) {
                    if (fromIdx >= 0 && fromIdx < n) {
                        std::vector<HexCoord> resolved;
                        ResolveHoneycombCoords(resolved);
                        for (int i = 0; i < n; ++i) {
                            config_.items[i].hasHexPos = true;
                            config_.items[i].hexQ = resolved[i].q;
                            config_.items[i].hexR = resolved[i].r;
                        }
                        HexCoord oldPos = resolved[fromIdx];
                        if (targetHexQ != oldPos.q || targetHexR != oldPos.r) {
                            int occupantIdx = -1;
                            for (int i = 0; i < n; ++i) {
                                if (i != fromIdx && config_.items[i].hexQ == targetHexQ && config_.items[i].hexR == targetHexR) {
                                    occupantIdx = i;
                                    break;
                                }
                            }
                            if (occupantIdx >= 0) {
                                config_.items[occupantIdx].hexQ = oldPos.q;
                                config_.items[occupantIdx].hexR = oldPos.r;
                            }
                            config_.items[fromIdx].hexQ = targetHexQ;
                            config_.items[fromIdx].hexR = targetHexR;
                            auto decoIt = std::remove(config_.decorativeHexes.begin(), config_.decorativeHexes.end(),
                                                      HexCoord{targetHexQ, targetHexR});
                            config_.decorativeHexes.erase(decoIt, config_.decorativeHexes.end());
                            if (callbacks_.onBoxQuickUpdate) {
                                callbacks_.onBoxQuickUpdate(config_);
                            }
                        }
                    } else if (fromDecoIdx >= 0 && fromDecoIdx < static_cast<int>(config_.decorativeHexes.size())) {
                        std::vector<HexCoord> resolved;
                        ResolveHoneycombCoords(resolved);
                        bool occupiedByApp = false;
                        for (const auto& c : resolved) {
                            if (c.q == targetHexQ && c.r == targetHexR) {
                                occupiedByApp = true;
                                break;
                            }
                        }
                        bool occupiedByOtherDeco = false;
                        for (int di = 0; di < static_cast<int>(config_.decorativeHexes.size()); ++di) {
                            if (di != fromDecoIdx && config_.decorativeHexes[di].q == targetHexQ && config_.decorativeHexes[di].r == targetHexR) {
                                occupiedByOtherDeco = true;
                                break;
                            }
                        }
                        if (!occupiedByApp && !occupiedByOtherDeco) {
                            config_.decorativeHexes[fromDecoIdx] = HexCoord{targetHexQ, targetHexR};
                            if (callbacks_.onBoxQuickUpdate) {
                                callbacks_.onBoxQuickUpdate(config_);
                            }
                        }
                    }
                    ComputeExpandedBoundsPx(collapsedRectPx_, expandedRectPx_);
                    int pw = std::max<int>(1, expandedRectPx_.right - expandedRectPx_.left);
                    int ph = std::max<int>(1, expandedRectPx_.bottom - expandedRectPx_.top);
                    ::SetWindowPos(hwnd_, nullptr, expandedRectPx_.left, expandedRectPx_.top, pw, ph, SWP_NOZORDER | SWP_NOACTIVATE);
                    ResizeRenderTarget(static_cast<UINT>(pw), static_cast<UINT>(ph));
                    Render();
                    return 0;
                }
                if (config_.expandLayout == "honeycomb") {
                    ComputeExpandedBoundsPx(collapsedRectPx_, expandedRectPx_);
                    int pw = std::max<int>(1, expandedRectPx_.right - expandedRectPx_.left);
                    int ph = std::max<int>(1, expandedRectPx_.bottom - expandedRectPx_.top);
                    ::SetWindowPos(hwnd_, nullptr, expandedRectPx_.left, expandedRectPx_.top, pw, ph, SWP_NOZORDER | SWP_NOACTIVATE);
                    ResizeRenderTarget(static_cast<UINT>(pw), static_cast<UINT>(ph));
                    Render();
                    return 0;
                }

                if (fromIdx >= 0 && fromIdx < n && insertIdx >= 0 && insertIdx <= n) {
                    if (insertIdx != fromIdx && insertIdx != fromIdx + 1) {
                        int targetIdx = (insertIdx > fromIdx) ? (insertIdx - 1) : insertIdx;
                        targetIdx = std::clamp(targetIdx, 0, n - 1);
                        if (targetIdx != fromIdx) {
                            TileItemConfig moved = std::move(config_.items[fromIdx]);
                            config_.items.erase(config_.items.begin() + fromIdx);
                            config_.items.insert(config_.items.begin() + targetIdx, std::move(moved));
                            if (callbacks_.onReorderItem) {
                                callbacks_.onReorderItem(config_.id, fromIdx, targetIdx);
                            }
                        }
                    }
                }
                Render();
                return 0;
            }

            if (wasDraggingWin) {
                RECT rc{};
                ::GetWindowRect(hwnd_, &rc);
                MonitorManager::Instance().VirtualPxToMonitorDp(
                    rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top,
                    config_.monitorId, config_.x, config_.y);
                if (callbacks_.onPlacementChanged) {
                    callbacks_.onPlacementChanged(config_.id, config_.monitorId, config_.x, config_.y);
                }
                Render();
                return 0;
            }

            bool isClose = false;
            int hitIdx = HitTestItem(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam), isClose);
            if (isClose) {
                Collapse();
            } else if (expanded_) {
                if (fromIdx >= 0 && hitIdx == fromIdx) {
                    LaunchItemAt(fromIdx);
                }
            } else if (hitIdx >= 0) {
                LaunchItemAt(hitIdx);
            } else if (globalConfig_.triggerMode != "hover") {
                Expand(true);
            }
            return 0;
        }

        case WM_RBUTTONUP: {
            POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            ::ClientToScreen(hwnd_, &pt);
            if (expanded_) {
                bool isClose = false;
                int hitIdx = HitTestItem(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam), isClose);
                if (hitIdx >= 0) {
                    ShowItemContextMenu(hitIdx, pt);
                } else if (config_.expandLayout == "honeycomb") {
                    ShowHoneycombContextMenu(pt, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
                } else {
                    ShowBoxContextMenu(pt);
                }
            } else {
                ShowBoxContextMenu(pt);
            }
            return 0;
        }

        case WM_CAPTURECHANGED:
            if (reinterpret_cast<HWND>(lParam) == hwnd_) {
                return 0;
            }
            pointerDown_ = false;
            dragging_ = false;
            resizing_ = false;
            resizeEdge_ = ResizeEdge::None;
            isDraggingItem_ = false;
            pressedItemIdx_ = -1;
            pressedDecoHexIdx_ = -1;
            dragInsertIndex_ = -1;
            dragInsertRowHint_ = -1;
            hasDragTargetHex_ = false;
            return 0;

        case WM_MOVE:
        case WM_WINDOWPOSCHANGED:
            if (!isInitialized_) {
                return ::DefWindowProcW(hwnd_, msg, wParam, lParam);
            }
            break;

        case WM_EXITSIZEMOVE:
            if (isInitialized_ && !expanded_) {
                RECT rc{};
                ::GetWindowRect(hwnd_, &rc);
                MonitorManager::Instance().VirtualPxToMonitorDp(
                    rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top,
                    config_.monitorId, config_.x, config_.y);
                if (callbacks_.onPlacementChanged) {
                    callbacks_.onPlacementChanged(config_.id, config_.monitorId, config_.x, config_.y);
                }
            }
            return 0;

        case WM_DPICHANGED: {
            dpi_ = HIWORD(wParam);
            if (dpi_ == 0) dpi_ = 96;
            const RECT* suggested = reinterpret_cast<const RECT*>(lParam);
            float w = 0.0f, h = 0.0f;
            GetCurrentSizeDp(w, h);
            int physW = DpToPx(static_cast<int>(std::round(w)));
            int physH = DpToPx(static_cast<int>(std::round(h)));
            ::SetWindowPos(hwnd_, nullptr, suggested->left, suggested->top, physW, physH,
                           SWP_NOZORDER | SWP_NOACTIVATE);
            ResizeRenderTarget(static_cast<UINT>(physW), static_cast<UINT>(physH));
            bitmapCache_.clear();
            RequestIconsForVisibleItems();
            Render();
            return 0;
        }

        default:
            break;
    }
    return ::DefWindowProcW(hwnd_, msg, wParam, lParam);
}

} // namespace flextile
