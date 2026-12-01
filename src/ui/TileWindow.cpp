#include "ui/TileWindow.h"
#include "graphics/GraphicsContext.h"
#include "utils/Logger.h"
#include "utils/PathUtils.h"

#include <dwmapi.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace flextile {

namespace {

constexpr wchar_t kTileWindowClass[] = L"flextile_TileWindow";

#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif
#ifndef DWMWA_SYSTEMBACKDROP_TYPE
#define DWMWA_SYSTEMBACKDROP_TYPE 38
#endif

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

TileWindow::TileWindow(TileBoxConfig config, PositionChangedCallback onPositionChanged)
    : config_(std::move(config)), onPositionChanged_(std::move(onPositionChanged)) {}

TileWindow::~TileWindow() {
    Destroy();
}

void TileWindow::GetLogicalSizeDp(int& outWidthDp, int& outHeightDp) const {
    if (config_.shape == "1x1") {
        outWidthDp = 76;
        outHeightDp = 76;
    } else {
        // Default M1 "line" pill shape
        outWidthDp = 210;
        outHeightDp = 36;
    }
}

int TileWindow::DpToPx(int dp) const {
    return ::MulDiv(dp, static_cast<int>(dpi_), 96);
}

int TileWindow::PxToDp(int px) const {
    return ::MulDiv(px, 96, static_cast<int>(dpi_));
}

bool TileWindow::Create(HINSTANCE hInstance) {
    if (hwnd_ != nullptr) {
        return true;
    }

    int widthDp = 210;
    int heightDp = 36;
    GetLogicalSizeDp(widthDp, heightDp);

    // Create at logical coordinates first, then adjust for actual monitor DPI
    hwnd_ = ::CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_NOREDIRECTIONBITMAP,
        kTileWindowClass,
        PathUtils::Utf8ToWide(config_.name).c_str(),
        WS_POPUP,
        config_.x,
        config_.y,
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
    if (dpi_ == 0) {
        dpi_ = 96;
    }

    int physX = DpToPx(config_.x);
    int physY = DpToPx(config_.y);
    int physW = DpToPx(widthDp);
    int physH = DpToPx(heightDp);
    ::SetWindowPos(hwnd_, HWND_BOTTOM, physX, physY, physW, physH, SWP_NOACTIVATE);

    // M1 glass verification:
    // Windows 11 DWMWA_SYSTEMBACKDROP_TYPE (DWMSBT_TRANSIENTWINDOW) applies a rectangular/8px-rounded
    // DWM backdrop behind the HWND, which leaks outside custom 99dp pill / 18dp card rounded corners.
    // Therefore, when glass material is requested with custom rounded corners, we explicitly keep
    // DWM backdrop disabled and use pure Direct2D frosted translucent rendering for artifact-free edges.
    if (config_.material == "glass") {
        useD2DFrostedFallback_ = true;
        Logger::Info(L"TileWindow [" + PathUtils::Utf8ToWide(config_.id) +
                     L"] borderRadius=" + std::to_wstring(config_.borderRadius) +
                     L"dp: using Direct2D frosted translucent rendering to prevent DWM rectangular backdrop bleed");
    } else {
        useD2DFrostedFallback_ = false;
    }

    if (!InitRenderResources()) {
        Destroy();
        return false;
    }

    Render();
    ::ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
    visible_ = true;
    return true;
}

void TileWindow::Destroy() {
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
    if (hwnd_ != nullptr && visible_) {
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

bool TileWindow::InitRenderResources() {
    auto& gfx = GraphicsContext::Instance();
    if (!gfx.IsInitialized()) {
        return false;
    }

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
        gfx.GetD3DDevice(),
        &desc,
        nullptr,
        &swapChain_);
    if (FAILED(hr)) {
        Logger::Error(L"CreateSwapChainForComposition failed");
        return false;
    }

    hr = gfx.GetD2DDevice()->CreateDeviceContext(
        D2D1_DEVICE_CONTEXT_OPTIONS_NONE,
        &d2dContext_);
    if (FAILED(hr)) {
        Logger::Error(L"CreateDeviceContext failed");
        return false;
    }

    if (!BindSwapChainBitmap()) {
        return false;
    }

    hr = gfx.GetDCompDevice()->CreateTargetForHwnd(hwnd_, TRUE, &dcompTarget_);
    if (FAILED(hr)) {
        Logger::Error(L"DComp CreateTargetForHwnd failed");
        return false;
    }

    hr = gfx.GetDCompDevice()->CreateVisual(&dcompVisual_);
    if (FAILED(hr)) {
        Logger::Error(L"DComp CreateVisual failed");
        return false;
    }

    hr = dcompVisual_->SetContent(swapChain_.Get());
    if (FAILED(hr)) {
        Logger::Error(L"DComp SetContent failed");
        return false;
    }

    hr = dcompTarget_->SetRoot(dcompVisual_.Get());
    if (FAILED(hr)) {
        Logger::Error(L"DComp SetRoot failed");
        return false;
    }

    hr = gfx.GetDCompDevice()->Commit();
    if (FAILED(hr)) {
        Logger::Error(L"DComp Commit failed");
        return false;
    }

    return true;
}

void TileWindow::ReleaseRenderResources() {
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
    if (!swapChain_ || !d2dContext_) {
        return false;
    }

    ComPtr<IDXGISurface> surface;
    HRESULT hr = swapChain_->GetBuffer(0, IID_PPV_ARGS(&surface));
    if (FAILED(hr)) {
        return false;
    }

    D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        static_cast<float>(dpi_),
        static_cast<float>(dpi_));

    targetBitmap_.Reset();
    hr = d2dContext_->CreateBitmapFromDxgiSurface(surface.Get(), &props, &targetBitmap_);
    if (FAILED(hr)) {
        return false;
    }

    d2dContext_->SetTarget(targetBitmap_.Get());
    d2dContext_->SetDpi(static_cast<float>(dpi_), static_cast<float>(dpi_));
    return true;
}

void TileWindow::ResizeRenderTarget(UINT widthPx, UINT heightPx) {
    if (!swapChain_ || !d2dContext_) {
        return;
    }
    d2dContext_->SetTarget(nullptr);
    targetBitmap_.Reset();

    HRESULT hr = swapChain_->ResizeBuffers(
        2,
        std::max<UINT>(1, widthPx),
        std::max<UINT>(1, heightPx),
        DXGI_FORMAT_B8G8R8A8_UNORM,
        0);
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
        GraphicsContext::Instance().HandleDeviceLost();
        return;
    }
    if (SUCCEEDED(hr)) {
        BindSwapChainBitmap();
        Render();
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

void TileWindow::Render() {
    if (!d2dContext_ || !swapChain_) {
        return;
    }

    int widthDp = 210;
    int heightDp = 36;
    GetLogicalSizeDp(widthDp, heightDp);

    const float w = static_cast<float>(widthDp);
    const float h = static_cast<float>(heightDp);
    const float borderW = static_cast<float>(config_.borderWidth);
    const float inset = std::max(0.5f, borderW * 0.5f);
    const float maxRadius = std::min(w, h) * 0.5f - inset;
    const float radius = std::min(static_cast<float>(config_.borderRadius), maxRadius);

    D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(
        D2D1::RectF(inset, inset, w - inset, h - inset),
        radius,
        radius);

    d2dContext_->BeginDraw();
    // Clear with 0 alpha so pixels outside rounded corners are 100% transparent
    d2dContext_->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));

    // Base fill
    float alpha = static_cast<float>(config_.bgAlpha);
    if (config_.material == "ghost") {
        alpha = 0.08f;
    } else if (config_.material == "solid") {
        alpha = 1.0f;
    }

    ComPtr<ID2D1SolidColorBrush> bgBrush;
    d2dContext_->CreateSolidColorBrush(ParseHexColor(config_.bgColor, alpha), &bgBrush);
    if (bgBrush) {
        d2dContext_->FillRoundedRectangle(rr, bgBrush.Get());
    }

    // Direct2D frosted highlight gradient for glass material
    if (useD2DFrostedFallback_ && config_.material == "glass") {
        D2D1_GRADIENT_STOP stops[2]{};
        stops[0].position = 0.0f;
        stops[0].color = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.14f);
        stops[1].position = 1.0f;
        stops[1].color = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.02f);

        ComPtr<ID2D1GradientStopCollection> stopCollection;
        d2dContext_->CreateGradientStopCollection(stops, 2, &stopCollection);
        if (stopCollection) {
            ComPtr<ID2D1LinearGradientBrush> gradBrush;
            d2dContext_->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(D2D1::Point2F(0, 0), D2D1::Point2F(0, h)),
                stopCollection.Get(),
                &gradBrush);
            if (gradBrush) {
                d2dContext_->FillRoundedRectangle(rr, gradBrush.Get());
            }
        }
    }

    // 1dp inner highlight border
    if (borderW > 0.0f) {
        ComPtr<ID2D1SolidColorBrush> borderBrush;
        d2dContext_->CreateSolidColorBrush(ParseHexColor(config_.borderColor, 0.18f), &borderBrush);
        if (borderBrush) {
            d2dContext_->DrawRoundedRectangle(rr, borderBrush.Get(), borderW);
        }
    }

    auto dwrite = GraphicsContext::Instance().GetDWriteFactory();
    std::wstring fontName = PathUtils::Utf8ToWide(config_.fontFamily);
    std::wstring title = PathUtils::Utf8ToWide(config_.name);

    if (config_.shape == "1x1") {
        // Mini 2x2 placeholder grid inside 1x1 card
        const float boxSize = 40.0f;
        const float boxX = (w - boxSize) * 0.5f;
        const float boxY = 10.0f;
        ComPtr<ID2D1SolidColorBrush> plateBrush;
        d2dContext_->CreateSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.25f), &plateBrush);
        if (plateBrush) {
            d2dContext_->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(boxX, boxY, boxX + boxSize, boxY + boxSize), 9.0f, 9.0f),
                plateBrush.Get());
        }

        const D2D1_COLOR_F cellColors[4] = {
            ParseHexColor(config_.accentColor, 0.90f),
            D2D1::ColorF(0.22f, 0.74f, 0.97f, 0.85f),
            D2D1::ColorF(0.65f, 0.55f, 0.98f, 0.85f),
            D2D1::ColorF(0.98f, 0.65f, 0.24f, 0.85f)
        };
        const float cellSize = 14.0f;
        const float gap = 4.0f;
        const float startX = boxX + 4.0f;
        const float startY = boxY + 4.0f;
        for (int i = 0; i < 4; ++i) {
            int col = i % 2;
            int row = i / 2;
            float cx = startX + col * (cellSize + gap);
            float cy = startY + row * (cellSize + gap);
            ComPtr<ID2D1SolidColorBrush> cellBrush;
            d2dContext_->CreateSolidColorBrush(cellColors[i], &cellBrush);
            if (cellBrush) {
                d2dContext_->FillRoundedRectangle(
                    D2D1::RoundedRect(D2D1::RectF(cx, cy, cx + cellSize, cy + cellSize), 3.0f, 3.0f),
                    cellBrush.Get());
            }
        }

        if (dwrite) {
            ComPtr<IDWriteTextFormat> fmt;
            dwrite->CreateTextFormat(
                fontName.c_str(), nullptr,
                DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                11.0f, L"zh-CN", &fmt);
            if (fmt) {
                fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
                fmt->SetTrimming(&trim, nullptr);

                ComPtr<ID2D1SolidColorBrush> textBrush;
                d2dContext_->CreateSolidColorBrush(ParseHexColor(config_.textColor, 0.95f), &textBrush);
                if (textBrush) {
                    d2dContext_->DrawTextW(
                        title.c_str(),
                        static_cast<UINT32>(title.size()),
                        fmt.Get(),
                        D2D1::RectF(6.0f, 52.0f, w - 6.0f, h - 4.0f),
                        textBrush.Get());
                }
            }
        }
    } else {
        // "line" pill shape: accent dot + title + item count badge
        float dotR = static_cast<float>(config_.dotSize) * 0.5f;
        float dotCx = 14.0f + dotR;
        float dotCy = h * 0.5f;
        ComPtr<ID2D1SolidColorBrush> dotBrush;
        d2dContext_->CreateSolidColorBrush(ParseHexColor(config_.accentColor, 1.0f), &dotBrush);
        if (dotBrush) {
            d2dContext_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(dotCx, dotCy), dotR, dotR), dotBrush.Get());
        }

        // Count pill on right
        std::wstring countText = std::to_wstring(config_.items.size());
        float badgeW = 24.0f;
        float badgeH = 18.0f;
        float badgeX = w - 12.0f - badgeW;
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
            dwrite->CreateTextFormat(
                fontName.c_str(), nullptr,
                DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                static_cast<float>(config_.fontSize), L"zh-CN", &fmt);
            if (fmt) {
                fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
                fmt->SetTrimming(&trim, nullptr);

                ComPtr<ID2D1SolidColorBrush> textBrush;
                d2dContext_->CreateSolidColorBrush(ParseHexColor(config_.textColor, 0.96f), &textBrush);
                if (textBrush) {
                    d2dContext_->DrawTextW(
                        title.c_str(),
                        static_cast<UINT32>(title.size()),
                        fmt.Get(),
                        D2D1::RectF(dotCx + dotR + 8.0f, 0.0f, badgeX - 6.0f, h),
                        textBrush.Get());
                }
            }

            ComPtr<IDWriteTextFormat> countFmt;
            dwrite->CreateTextFormat(
                fontName.c_str(), nullptr,
                DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                11.0f, L"zh-CN", &countFmt);
            if (countFmt) {
                countFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                countFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                ComPtr<ID2D1SolidColorBrush> countBrush;
                d2dContext_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.65f), &countBrush);
                if (countBrush) {
                    d2dContext_->DrawTextW(
                        countText.c_str(),
                        static_cast<UINT32>(countText.size()),
                        countFmt.Get(),
                        D2D1::RectF(badgeX, badgeY, badgeX + badgeW, badgeY + badgeH),
                        countBrush.Get());
                }
            }
        }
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
        case WM_MOUSEACTIVATE:
            // Collapsed static prototype: never steal foreground focus
            return MA_NOACTIVATE;

        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            ::BeginPaint(hwnd_, &ps);
            Render();
            ::EndPaint(hwnd_, &ps);
            return 0;
        }

        case WM_LBUTTONDOWN: {
            pointerDown_ = true;
            dragging_ = false;
            ::GetCursorPos(&dragStartScreen_);
            RECT rc{};
            ::GetWindowRect(hwnd_, &rc);
            dragStartWin_.x = rc.left;
            dragStartWin_.y = rc.top;
            ::SetCapture(hwnd_);
            return 0;
        }

        case WM_MOUSEMOVE: {
            if (pointerDown_) {
                POINT cur{};
                ::GetCursorPos(&cur);
                int dx = cur.x - dragStartScreen_.x;
                int dy = cur.y - dragStartScreen_.y;
                if (!dragging_) {
                    int dragThresholdX = ::GetSystemMetrics(SM_CXDRAG);
                    int dragThresholdY = ::GetSystemMetrics(SM_CYDRAG);
                    if (std::abs(dx) >= dragThresholdX || std::abs(dy) >= dragThresholdY) {
                        dragging_ = true;
                    }
                }
                if (dragging_) {
                    ::SetWindowPos(
                        hwnd_,
                        nullptr,
                        dragStartWin_.x + dx,
                        dragStartWin_.y + dy,
                        0,
                        0,
                        SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
                }
            }
            return 0;
        }

        case WM_LBUTTONUP: {
            if (pointerDown_) {
                pointerDown_ = false;
                if (::GetCapture() == hwnd_) {
                    ::ReleaseCapture();
                }
                if (dragging_) {
                    dragging_ = false;
                    RECT rc{};
                    ::GetWindowRect(hwnd_, &rc);
                    config_.x = PxToDp(rc.left);
                    config_.y = PxToDp(rc.top);
                    if (onPositionChanged_) {
                        onPositionChanged_(config_.id, config_.x, config_.y);
                    }
                }
            }
            return 0;
        }

        case WM_CAPTURECHANGED: {
            pointerDown_ = false;
            dragging_ = false;
            return 0;
        }

        case WM_DPICHANGED: {
            dpi_ = HIWORD(wParam);
            if (dpi_ == 0) dpi_ = 96;
            const RECT* suggested = reinterpret_cast<const RECT*>(lParam);
            int widthDp = 210;
            int heightDp = 36;
            GetLogicalSizeDp(widthDp, heightDp);
            int physW = DpToPx(widthDp);
            int physH = DpToPx(heightDp);
            ::SetWindowPos(
                hwnd_,
                nullptr,
                suggested->left,
                suggested->top,
                physW,
                physH,
                SWP_NOZORDER | SWP_NOACTIVATE);
            ResizeRenderTarget(static_cast<UINT>(physW), static_cast<UINT>(physH));
            return 0;
        }

        default:
            break;
    }
    return ::DefWindowProcW(hwnd_, msg, wParam, lParam);
}

} // namespace flextile
