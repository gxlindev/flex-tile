#include "ui/TileWindow.h"
#include "graphics/GraphicsContext.h"
#include "shell/ShellHelper.h"
#include "utils/Logger.h"
#include "utils/PathUtils.h"

#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>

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

enum ItemMenuCmd : UINT {
    kCmdOpenLocation = 2001,
    kCmdRemoveFromTile = 2002
};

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

TileWindow::TileWindow(TileBoxConfig config,
                       GlobalConfig globalConfig,
                       PositionChangedCallback onPositionChanged,
                       RemoveItemCallback onRemoveItem)
    : config_(std::move(config)),
      globalConfig_(std::move(globalConfig)),
      onPositionChanged_(std::move(onPositionChanged)),
      onRemoveItem_(std::move(onRemoveItem)) {}

TileWindow::~TileWindow() {
    Destroy();
}

void TileWindow::UpdateGlobalConfig(const GlobalConfig& globalConfig) {
    globalConfig_ = globalConfig;
}

void TileWindow::GetCollapsedSizeDp(int& outWidthDp, int& outHeightDp) const {
    if (config_.shape == "1x1") {
        outWidthDp = 84;
        outHeightDp = 84;
    } else if (config_.shape == "2x1") {
        outWidthDp = 186;
        outHeightDp = 78;
    } else if (config_.shape == "2x2") {
        outWidthDp = 164;
        outHeightDp = 164;
    } else {
        outWidthDp = 230;
        outHeightDp = 42;
    }
}

void TileWindow::GetExpandedSizeDp(int& outWidthDp, int& outHeightDp) const {
    int itemCount = static_cast<int>(config_.items.size());
    int rows = std::max(1, (itemCount + kColumns - 1) / kColumns);
    int visibleRows = std::min(rows, kMaxVisibleRows);
    float gridH = visibleRows * kCellHeightDp + std::max(0, visibleRows - 1) * kCellGapDp;
    outWidthDp = static_cast<int>(kExpandedWidthDp);
    outHeightDp = static_cast<int>(kExpandedHeaderDp + gridH + kExpandedPadDp);
}

void TileWindow::GetCurrentSizeDp(float& outWidthDp, float& outHeightDp) const {
    int cw = 0, ch = 0, ew = 0, eh = 0;
    GetCollapsedSizeDp(cw, ch);
    GetExpandedSizeDp(ew, eh);
    float p = std::clamp(animProgress_, 0.0f, 1.2f);
    outWidthDp = std::max(static_cast<float>(cw), cw + (ew - cw) * p);
    outHeightDp = std::max(static_cast<float>(ch), ch + (eh - ch) * p);
}

int TileWindow::GetMaxScrollDp() const {
    int itemCount = static_cast<int>(config_.items.size());
    int rows = std::max(1, (itemCount + kColumns - 1) / kColumns);
    if (rows <= kMaxVisibleRows) {
        return 0;
    }
    float totalGridH = rows * kCellHeightDp + (rows - 1) * kCellGapDp;
    float visibleGridH = kMaxVisibleRows * kCellHeightDp + (kMaxVisibleRows - 1) * kCellGapDp;
    return static_cast<int>(std::ceil(totalGridH - visibleGridH));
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

bool TileWindow::Create(HINSTANCE hInstance) {
    if (hwnd_ != nullptr) {
        return true;
    }

    int widthDp = 230;
    int heightDp = 42;
    GetCollapsedSizeDp(widthDp, heightDp);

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
    if (dpi_ == 0) dpi_ = 96;

    int physX = DpToPx(config_.x);
    int physY = DpToPx(config_.y);
    int physW = DpToPx(widthDp);
    int physH = DpToPx(heightDp);
    ::SetWindowPos(hwnd_, HWND_BOTTOM, physX, physY, physW, physH, SWP_NOACTIVATE);

    if (!InitRenderResources()) {
        Destroy();
        return false;
    }

    RequestIconsForVisibleItems();
    Render();
    ::ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
    visible_ = true;
    return true;
}

void TileWindow::Destroy() {
    if (hwnd_ != nullptr) {
        ::KillTimer(hwnd_, kAnimTimerId);
        ::KillTimer(hwnd_, kHoverExpandTimerId);
        ::KillTimer(hwnd_, kHoverCollapseTimerId);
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

ID2D1Bitmap* TileWindow::GetOrCreateItemBitmap(const std::wstring& targetPath, int desiredPx, IconStatus& outStatus) {
    IconPixelData data;
    outStatus = IconCache::Instance().QueryIcon(targetPath, desiredPx, data);
    if (outStatus != IconStatus::Ready || data.width <= 0 || data.height <= 0) {
        return nullptr;
    }

    auto it = bitmapCache_.find(targetPath);
    if (it != bitmapCache_.end() && it->second.version == data.version && it->second.bitmap) {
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
    if (FAILED(hr) || !bmp) {
        return nullptr;
    }

    bitmapCache_[targetPath] = CachedBitmap{data.version, bmp};
    return bmp.Get();
}

void TileWindow::DrawItemIcon(const TileItemConfig& item, const D2D1_RECT_F& iconRect, float cornerRadiusDp, int desiredPx) {
    std::wstring wPath = PathUtils::Utf8ToWide(item.targetPath);
    IconStatus status = IconStatus::Pending;
    ID2D1Bitmap* bmp = GetOrCreateItemBitmap(wPath, desiredPx, status);

    float opacity = (status == IconStatus::InvalidPath) ? 0.35f : 1.0f;

    // Subtle backing rounded plate with iconRadius
    ComPtr<ID2D1SolidColorBrush> plateBrush;
    d2dContext_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.06f * opacity), &plateBrush);
    if (plateBrush) {
        d2dContext_->FillRoundedRectangle(D2D1::RoundedRect(iconRect, cornerRadiusDp, cornerRadiusDp), plateBrush.Get());
    }

    if (bmp != nullptr) {
        d2dContext_->DrawBitmap(bmp, iconRect, opacity, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    } else {
        // Placeholder or invalid-path glyph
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

    // Material background
    float alpha = static_cast<float>(config_.bgAlpha);
    if (config_.material == "ghost") {
        alpha = expanded_ ? 0.72f : 0.06f;
    } else if (config_.material == "solid") {
        alpha = 1.0f;
    }

    ComPtr<ID2D1SolidColorBrush> bgBrush;
    d2dContext_->CreateSolidColorBrush(ParseHexColor(config_.bgColor, alpha), &bgBrush);
    if (bgBrush) {
        d2dContext_->FillRoundedRectangle(rr, bgBrush.Get());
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
                d2dContext_->FillRoundedRectangle(rr, gradBrush.Get());
            }
        }
    }

    if (borderW > 0.0f) {
        float borderAlpha = (config_.material == "ghost") ? 0.28f : 0.18f;
        ComPtr<ID2D1SolidColorBrush> borderBrush;
        d2dContext_->CreateSolidColorBrush(ParseHexColor(config_.borderColor, borderAlpha), &borderBrush);
        if (borderBrush) {
            d2dContext_->DrawRoundedRectangle(rr, borderBrush.Get(), borderW);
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
    std::wstring title = PathUtils::Utf8ToWide(config_.name);
    float iconR = static_cast<float>(std::min(config_.iconRadius, 12));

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
            dwrite->CreateTextFormat(fontName.c_str(), nullptr,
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
                    d2dContext_->DrawTextW(title.c_str(), static_cast<UINT32>(title.size()), fmt.Get(),
                                           D2D1::RectF(6.0f, 58.0f, w - 6.0f, h - 4.0f), textBrush.Get());
                }
            }
        }
    } else if (config_.shape == "2x1") {
        // Left: accent bar + title + item count; Right: 2 quick-launch icon buttons
        ComPtr<ID2D1SolidColorBrush> barBrush;
        d2dContext_->CreateSolidColorBrush(ParseHexColor(config_.accentColor, 1.0f), &barBrush);
        if (barBrush) {
            d2dContext_->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(12.0f, 18.0f, 15.0f, h - 18.0f), 1.5f, 1.5f),
                barBrush.Get());
        }

        if (dwrite) {
            ComPtr<IDWriteTextFormat> fmt;
            dwrite->CreateTextFormat(fontName.c_str(), nullptr,
                                     DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                     12.0f, L"zh-CN", &fmt);
            if (fmt) {
                fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
                fmt->SetTrimming(&trim, nullptr);
                ComPtr<ID2D1SolidColorBrush> textBrush;
                d2dContext_->CreateSolidColorBrush(ParseHexColor(config_.textColor, 0.95f), &textBrush);
                if (textBrush) {
                    d2dContext_->DrawTextW(title.c_str(), static_cast<UINT32>(title.size()), fmt.Get(),
                                           D2D1::RectF(22.0f, 18.0f, 94.0f, 38.0f), textBrush.Get());
                }
            }

            std::wstring sub = std::to_wstring(config_.items.size()) + L" 项";
            ComPtr<IDWriteTextFormat> subFmt;
            dwrite->CreateTextFormat(fontName.c_str(), nullptr,
                                     DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                     10.5f, L"zh-CN", &subFmt);
            if (subFmt) {
                ComPtr<ID2D1SolidColorBrush> subBrush;
                d2dContext_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.55f), &subBrush);
                if (subBrush) {
                    d2dContext_->DrawTextW(sub.c_str(), static_cast<UINT32>(sub.size()), subFmt.Get(),
                                           D2D1::RectF(22.0f, 40.0f, 94.0f, 58.0f), subBrush.Get());
                }
            }
        }

        // Right quick-launch icons (up to 2)
        const float qSize = 34.0f;
        const float qY = (h - qSize) * 0.5f;
        for (int i = 0; i < 2 && i < static_cast<int>(config_.items.size()); ++i) {
            float qX = w - 12.0f - (2 - i) * qSize - (1 - i) * 6.0f;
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
        // Header + 2x2 grid
        ComPtr<ID2D1SolidColorBrush> dotBrush;
        d2dContext_->CreateSolidColorBrush(ParseHexColor(config_.accentColor, 1.0f), &dotBrush);
        if (dotBrush) {
            d2dContext_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(16.0f, 20.0f), 3.5f, 3.5f), dotBrush.Get());
        }
        if (dwrite) {
            ComPtr<IDWriteTextFormat> fmt;
            dwrite->CreateTextFormat(fontName.c_str(), nullptr,
                                     DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                     12.0f, L"zh-CN", &fmt);
            if (fmt) {
                fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
                fmt->SetTrimming(&trim, nullptr);
                ComPtr<ID2D1SolidColorBrush> textBrush;
                d2dContext_->CreateSolidColorBrush(ParseHexColor(config_.textColor, 0.95f), &textBrush);
                if (textBrush) {
                    d2dContext_->DrawTextW(title.c_str(), static_cast<UINT32>(title.size()), fmt.Get(),
                                           D2D1::RectF(26.0f, 10.0f, w - 12.0f, 30.0f), textBrush.Get());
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
        // "line" pill (230x42dp)
        float dotR = static_cast<float>(config_.dotSize) * 0.5f;
        float dotCx = 16.0f + dotR;
        float dotCy = h * 0.5f;
        ComPtr<ID2D1SolidColorBrush> dotBrush;
        d2dContext_->CreateSolidColorBrush(ParseHexColor(config_.accentColor, 1.0f), &dotBrush);
        if (dotBrush) {
            d2dContext_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(dotCx, dotCy), dotR, dotR), dotBrush.Get());
        }

        std::wstring countText = std::to_wstring(config_.items.size());
        float badgeW = 24.0f, badgeH = 18.0f;
        float badgeX = w - 14.0f - badgeW;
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
            dwrite->CreateTextFormat(fontName.c_str(), nullptr,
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
                    d2dContext_->DrawTextW(title.c_str(), static_cast<UINT32>(title.size()), fmt.Get(),
                                           D2D1::RectF(dotCx + dotR + 8.0f, 0.0f, badgeX - 6.0f, h), textBrush.Get());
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
    std::wstring title = PathUtils::Utf8ToWide(config_.name);

    // Header
    ComPtr<ID2D1SolidColorBrush> dotBrush;
    d2dContext_->CreateSolidColorBrush(ParseHexColor(config_.accentColor, 1.0f), &dotBrush);
    if (dotBrush) {
        d2dContext_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(18.0f, 20.0f), 4.0f, 4.0f), dotBrush.Get());
    }

    // Explicit close button '×' at top-right
    D2D1_RECT_F closeRect{w - 34.0f, 8.0f, w - 10.0f, 32.0f};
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
        dwrite->CreateTextFormat(fontName.c_str(), nullptr,
                                 DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                 13.0f, L"zh-CN", &hdrFmt);
        if (hdrFmt) {
            hdrFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            hdrFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            hdrFmt->SetTrimming(&trim, nullptr);
            ComPtr<ID2D1SolidColorBrush> textBrush;
            d2dContext_->CreateSolidColorBrush(ParseHexColor(config_.textColor, 0.96f), &textBrush);
            if (textBrush) {
                d2dContext_->DrawTextW(title.c_str(), static_cast<UINT32>(title.size()), hdrFmt.Get(),
                                       D2D1::RectF(28.0f, 6.0f, w - 40.0f, 34.0f), textBrush.Get());
            }
        }
    }

    // Clip grid area for scrolling
    D2D1_RECT_F clipRect{kExpandedPadDp, kExpandedHeaderDp, w - kExpandedPadDp, h - kExpandedPadDp};
    d2dContext_->PushAxisAlignedClip(clipRect, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    float iconR = static_cast<float>(config_.iconRadius);
    int iconPx = DpToPx(40);

    ComPtr<IDWriteTextFormat> itemFmt;
    if (dwrite) {
        dwrite->CreateTextFormat(fontName.c_str(), nullptr,
                                 DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                 11.0f, L"zh-CN", &itemFmt);
        if (itemFmt) {
            itemFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            itemFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
            itemFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            itemFmt->SetTrimming(&trim, nullptr);
        }
    }

    for (int i = 0; i < static_cast<int>(config_.items.size()); ++i) {
        int col = i % kColumns;
        int row = i / kColumns;
        float x = kExpandedPadDp + col * (kCellWidthDp + kCellGapDp);
        float y = kExpandedHeaderDp + row * (kCellHeightDp + kCellGapDp) - static_cast<float>(scrollOffsetDp_);

        if (y + kCellHeightDp < clipRect.top || y > clipRect.bottom) {
            continue;
        }

        D2D1_RECT_F cellRect{x, y, x + kCellWidthDp, y + kCellHeightDp};
        hitRects_.push_back(HitRect{cellRect, i, false});

        if (hoveredItemIndex_ == i) {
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
                d2dContext_->DrawTextW(itemTitle.c_str(), static_cast<UINT32>(itemTitle.size()), itemFmt.Get(),
                                       D2D1::RectF(x + 2.0f, y + 50.0f, x + kCellWidthDp - 2.0f, y + kCellHeightDp - 2.0f),
                                       labelBrush.Get());
            }
        }
    }

    d2dContext_->PopAxisAlignedClip();
}

void TileWindow::Expand(bool activateForeground) {
    if (expanded_) return;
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
    StartAnimation(false);
}

void TileWindow::StartAnimation(bool toExpanded) {
    animFrom_ = animProgress_;
    animTo_ = toExpanded ? 1.0f : 0.0f;
    animStartTime_ = std::chrono::steady_clock::now();

    if (globalConfig_.animDurationMs <= 0) {
        animProgress_ = animTo_;
        animating_ = false;
        ::KillTimer(hwnd_, kAnimTimerId);
        float w = 0.0f, h = 0.0f;
        GetCurrentSizeDp(w, h);
        int pw = DpToPx(static_cast<int>(std::round(w)));
        int ph = DpToPx(static_cast<int>(std::round(h)));
        ::SetWindowPos(hwnd_, nullptr, 0, 0, pw, ph, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        ResizeRenderTarget(static_cast<UINT>(pw), static_cast<UINT>(ph));
        Render();
        return;
    }

    animating_ = true;
    ::SetTimer(hwnd_, kAnimTimerId, 16, nullptr);
}

float TileWindow::ApplyEasing(float t) const {
    t = std::clamp(t, 0.0f, 1.0f);
    if (globalConfig_.animEasing == "linear") {
        return t;
    }
    if (globalConfig_.animEasing == "spring") {
        // Subtle overshoot spring curve (c1 = 1.2)
        const float c1 = 1.2f;
        const float c3 = c1 + 1.0f;
        float u = t - 1.0f;
        return 1.0f + c3 * u * u * u + c1 * u * u;
    }
    // Default easeOut cubic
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

    float w = 0.0f, h = 0.0f;
    GetCurrentSizeDp(w, h);
    int pw = DpToPx(static_cast<int>(std::round(w)));
    int ph = DpToPx(static_cast<int>(std::round(h)));
    ::SetWindowPos(hwnd_, nullptr, 0, 0, pw, ph, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    ResizeRenderTarget(static_cast<UINT>(pw), static_cast<UINT>(ph));
    Render();

    if (rawT >= 1.0f) {
        animProgress_ = animTo_;
        animating_ = false;
        // Stop timer immediately when animation finishes -> 0% idle CPU/GPU refresh
        ::KillTimer(hwnd_, kAnimTimerId);
        if (!expanded_) {
            SendToDesktopBottom();
        }
    }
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

void TileWindow::LaunchItemAt(int itemIndex) {
    if (itemIndex < 0 || itemIndex >= static_cast<int>(config_.items.size())) {
        return;
    }
    std::wstring err;
    if (!ShellHelper::LaunchItem(config_.items[itemIndex], hwnd_, err)) {
        ::MessageBoxW(hwnd_, err.c_str(), L"flex-tile 提示", MB_OK | MB_ICONWARNING);
    }
}

void TileWindow::ShowItemContextMenu(int itemIndex, POINT screenPt) {
    if (itemIndex < 0 || itemIndex >= static_cast<int>(config_.items.size())) {
        return;
    }

    UniqueMenu menu(::CreatePopupMenu());
    if (!menu) return;

    ::AppendMenuW(menu.get(), MF_STRING, kCmdOpenLocation, L"打开文件所在位置");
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
    } else if (cmd == kCmdRemoveFromTile) {
        std::string itemId = config_.items[itemIndex].id;
        config_.items.erase(config_.items.begin() + itemIndex);
        hoveredItemIndex_ = -1;
        scrollOffsetDp_ = std::min(scrollOffsetDp_, GetMaxScrollDp());
        if (onRemoveItem_) {
            onRemoveItem_(config_.id, itemId);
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
        case WM_MOUSEACTIVATE:
            // Collapsed (both modes) & Hover Expanded: always MA_NOACTIVATE.
            // Click Expanded: MA_ACTIVATE.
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
            ::GetCursorPos(&dragStartScreen_);
            RECT rc{};
            ::GetWindowRect(hwnd_, &rc);
            dragStartWin_.x = rc.left;
            dragStartWin_.y = rc.top;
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
                if (!dragging_ && !globalConfig_.lockPosition && !expanded_) {
                    if (std::abs(dx) >= ::GetSystemMetrics(SM_CXDRAG) ||
                        std::abs(dy) >= ::GetSystemMetrics(SM_CYDRAG)) {
                        dragging_ = true;
                        ::KillTimer(hwnd_, kHoverExpandTimerId);
                    }
                }
                if (dragging_) {
                    ::SetWindowPos(hwnd_, nullptr, dragStartWin_.x + dx, dragStartWin_.y + dy,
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
                return 0;
            }

            bool isClose = false;
            int hitIdx = HitTestItem(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam), isClose);
            if (isClose) {
                Collapse();
            } else if (hitIdx >= 0) {
                LaunchItemAt(hitIdx);
            } else if (!expanded_ && globalConfig_.triggerMode != "hover") {
                Expand(true);
            }
            return 0;
        }

        case WM_RBUTTONUP: {
            if (expanded_) {
                bool isClose = false;
                int hitIdx = HitTestItem(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam), isClose);
                if (hitIdx >= 0) {
                    POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
                    ::ClientToScreen(hwnd_, &pt);
                    ShowItemContextMenu(hitIdx, pt);
                }
            }
            return 0;
        }

        case WM_CAPTURECHANGED:
            pointerDown_ = false;
            dragging_ = false;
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
            Render();
            return 0;
        }

        default:
            break;
    }
    return ::DefWindowProcW(hwnd_, msg, wParam, lParam);
}

} // namespace flextile
