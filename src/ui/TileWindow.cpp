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

enum ItemMenuCmd : UINT {
    kCmdOpenLocation = 2001,
    kCmdRenameItem = 2002,
    kCmdRemoveFromTile = 2003,
    kCmdCustomizeBox = 2010,
    kCmdNewBox = 2011,
    kCmdRemoveBox = 2012
};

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
    config_ = boxConfig;
    if (hwnd_ != nullptr) {
        if (sizeChanged && !expanded_) {
            float w = 0.0f, h = 0.0f;
            GetCurrentSizeDp(w, h);
            int pw = DpToPx(static_cast<int>(std::round(w)));
            int ph = DpToPx(static_cast<int>(std::round(h)));
            ::SetWindowPos(hwnd_, nullptr, 0, 0, pw, ph, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
            ResizeRenderTarget(static_cast<UINT>(pw), static_cast<UINT>(ph));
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
    return true;
}

void TileWindow::Destroy() {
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
    if (FAILED(hr) || !bmp) return nullptr;

    bitmapCache_[targetPath] = CachedBitmap{data.version, bmp};
    return bmp.Get();
}

void TileWindow::DrawItemIcon(const TileItemConfig& item, const D2D1_RECT_F& iconRect, float cornerRadiusDp, int desiredPx) {
    std::wstring wPath = PathUtils::Utf8ToWide(item.targetPath);
    IconStatus status = IconStatus::Pending;
    ID2D1Bitmap* bmp = GetOrCreateItemBitmap(wPath, desiredPx, status);

    float opacity = (status == IconStatus::InvalidPath) ? 0.35f : 1.0f;

    ComPtr<ID2D1SolidColorBrush> plateBrush;
    d2dContext_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.06f * opacity), &plateBrush);
    if (plateBrush) {
        d2dContext_->FillRoundedRectangle(D2D1::RoundedRect(iconRect, cornerRadiusDp, cornerRadiusDp), plateBrush.Get());
    }

    if (bmp != nullptr) {
        d2dContext_->DrawBitmap(bmp, iconRect, opacity, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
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
        ComPtr<ID2D1SolidColorBrush> barBrush;
        d2dContext_->CreateSolidColorBrush(ParseHexColor(config_.accentColor, 1.0f), &barBrush);
        if (barBrush) {
            d2dContext_->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(12.0f, 18.0f, 15.0f, h - 18.0f), 1.5f, 1.5f),
                barBrush.Get());
        }

        if (dwrite) {
            ComPtr<IDWriteTextFormat> fmt;
            dwrite->CreateTextFormat(fontName.c_str(), fontColPtr,
                                     fontWeight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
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
        ComPtr<ID2D1SolidColorBrush> dotBrush;
        d2dContext_->CreateSolidColorBrush(ParseHexColor(config_.accentColor, 1.0f), &dotBrush);
        if (dotBrush) {
            d2dContext_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(16.0f, 20.0f), 3.5f, 3.5f), dotBrush.Get());
        }
        if (dwrite) {
            ComPtr<IDWriteTextFormat> fmt;
            dwrite->CreateTextFormat(fontName.c_str(), fontColPtr,
                                     fontWeight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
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
            dwrite->CreateTextFormat(fontName.c_str(), fontColPtr,
                                     fontWeight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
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

    ComPtr<ID2D1SolidColorBrush> dotBrush;
    d2dContext_->CreateSolidColorBrush(ParseHexColor(config_.accentColor, 1.0f), &dotBrush);
    if (dotBrush) {
        d2dContext_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(18.0f, 20.0f), 4.0f, 4.0f), dotBrush.Get());
    }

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
        dwrite->CreateTextFormat(fontName.c_str(), fontColPtr,
                                 fontWeight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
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

    D2D1_RECT_F clipRect{kExpandedPadDp, kExpandedHeaderDp, w - kExpandedPadDp, h - kExpandedPadDp};
    d2dContext_->PushAxisAlignedClip(clipRect, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    float iconR = static_cast<float>(config_.iconRadius);
    int iconPx = DpToPx(40);

    ComPtr<IDWriteTextFormat> itemFmt;
    if (dwrite) {
        dwrite->CreateTextFormat(fontName.c_str(), fontColPtr,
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

        bool isDraggedSrc = (draggingItem_ && dragItemIndex_ == i);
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
                d2dContext_->DrawTextW(itemTitle.c_str(), static_cast<UINT32>(itemTitle.size()), itemFmt.Get(),
                                       D2D1::RectF(x + 2.0f, y + 50.0f, x + kCellWidthDp - 2.0f, y + kCellHeightDp - 2.0f),
                                       labelBrush.Get());
            }
        }
    }

    // Draw insertion indicator line when dragging to reorder
    if (draggingItem_ && dragInsertIndex_ >= 0 && dragInsertIndex_ <= static_cast<int>(config_.items.size())) {
        int slotIdx = dragInsertIndex_;
        int col = slotIdx % kColumns;
        int row = slotIdx / kColumns;
        float lineX = kExpandedPadDp + col * (kCellWidthDp + kCellGapDp) - kCellGapDp * 0.5f;
        float lineY = kExpandedHeaderDp + row * (kCellHeightDp + kCellGapDp) - static_cast<float>(scrollOffsetDp_);
        ComPtr<ID2D1SolidColorBrush> lineBrush;
        d2dContext_->CreateSolidColorBrush(ParseHexColor(config_.accentColor, 0.95f), &lineBrush);
        if (lineBrush) {
            d2dContext_->DrawLine(D2D1::Point2F(lineX, lineY + 4.0f),
                                  D2D1::Point2F(lineX, lineY + kCellHeightDp - 4.0f),
                                  lineBrush.Get(), 2.5f);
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
    draggingItem_ = false;
    dragItemIndex_ = -1;
    dragInsertIndex_ = -1;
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
        const float c1 = 1.2f;
        const float c3 = c1 + 1.0f;
        float u = t - 1.0f;
        return 1.0f + c3 * u * u * u + c1 * u * u;
    }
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
        ::KillTimer(hwnd_, kAnimTimerId);
        if (!expanded_) {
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

int TileWindow::ComputeInsertIndex(int pxX, int pxY) const {
    float dpX = PxToDpFloat(pxX) - kExpandedPadDp;
    float dpY = PxToDpFloat(pxY) - kExpandedHeaderDp + static_cast<float>(scrollOffsetDp_);
    int col = std::clamp(static_cast<int>(std::floor((dpX + (kCellWidthDp + kCellGapDp) * 0.5f) / (kCellWidthDp + kCellGapDp))),
                         0, kColumns);
    int row = std::max(0, static_cast<int>(std::floor(dpY / (kCellHeightDp + kCellGapDp))));
    int idx = row * kColumns + col;
    return std::clamp(idx, 0, static_cast<int>(config_.items.size()));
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

void TileWindow::ShowBoxContextMenu(POINT screenPt) {
    UniqueMenu menu(::CreatePopupMenu());
    if (!menu) return;

    ::AppendMenuW(menu.get(), MF_STRING, kCmdCustomizeBox, L"自定义此盒子外观与设置");
    ::AppendMenuW(menu.get(), MF_STRING, kCmdNewBox, L"新建磁贴盒子");
    ::AppendMenuW(menu.get(), MF_SEPARATOR, 0, nullptr);
    ::AppendMenuW(menu.get(), MF_STRING, kCmdRemoveBox, L"移除此磁贴盒子");

    inContextMenu_ = true;
    UINT cmd = ::TrackPopupMenu(menu.get(), TPM_RETURNCMD | TPM_RIGHTBUTTON,
                                screenPt.x, screenPt.y, 0, hwnd_, nullptr);
    inContextMenu_ = false;

    if (cmd == kCmdCustomizeBox && callbacks_.onOpenSettings) {
        callbacks_.onOpenSettings(config_.id);
    } else if (cmd == kCmdNewBox && callbacks_.onNewBox) {
        callbacks_.onNewBox();
    } else if (cmd == kCmdRemoveBox && callbacks_.onRemoveBox) {
        callbacks_.onRemoveBox(config_.id);
    }
}

void TileWindow::ShowItemContextMenu(int itemIndex, POINT screenPt) {
    if (itemIndex < 0 || itemIndex >= static_cast<int>(config_.items.size())) return;

    UniqueMenu menu(::CreatePopupMenu());
    if (!menu) return;

    ::AppendMenuW(menu.get(), MF_STRING, kCmdOpenLocation, L"打开文件所在位置");
    ::AppendMenuW(menu.get(), MF_STRING, kCmdRenameItem, L"重命名显示名称");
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
            draggingItem_ = false;
            dragItemIndex_ = -1;
            dragInsertIndex_ = -1;
            ::GetCursorPos(&dragStartScreen_);
            RECT rc{};
            ::GetWindowRect(hwnd_, &rc);
            dragStartWin_.x = rc.left;
            dragStartWin_.y = rc.top;
            if (expanded_) {
                bool isClose = false;
                dragItemIndex_ = HitTestItem(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam), isClose);
            } else {
                ResizeEdge edge = HitTestResizeEdge(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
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

                if (expanded_ && dragItemIndex_ >= 0) {
                    if (!draggingItem_) {
                        if (std::abs(dx) >= ::GetSystemMetrics(SM_CXDRAG) ||
                            std::abs(dy) >= ::GetSystemMetrics(SM_CYDRAG)) {
                            draggingItem_ = true;
                        }
                    }
                    if (resizing_) {
                resizing_ = false;
                resizeEdge_ = ResizeEdge::None;
                if (callbacks_.onSizeChanged) {
                    callbacks_.onSizeChanged(config_.id, config_.width, config_.height);
                }
                return 0;
            }

            if (draggingItem_) {
                        int newInsert = ComputeInsertIndex(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
                        if (newInsert != dragInsertIndex_) {
                            dragInsertIndex_ = newInsert;
                            Render();
                        }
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

            if (resizing_) {
                resizing_ = false;
                resizeEdge_ = ResizeEdge::None;
                if (callbacks_.onSizeChanged) {
                    callbacks_.onSizeChanged(config_.id, config_.width, config_.height);
                }
                return 0;
            }

            if (draggingItem_) {
                int fromIdx = dragItemIndex_;
                int toIdx = dragInsertIndex_;
                draggingItem_ = false;
                dragItemIndex_ = -1;
                dragInsertIndex_ = -1;
                int n = static_cast<int>(config_.items.size());
                if (fromIdx >= 0 && fromIdx < n && toIdx >= 0 && toIdx <= n) {
                    int targetIdx = (toIdx > fromIdx) ? (toIdx - 1) : toIdx;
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
                Render();
                return 0;
            }

            if (dragging_) {
                dragging_ = false;
                RECT rc{};
                ::GetWindowRect(hwnd_, &rc);
                MonitorManager::Instance().VirtualPxToMonitorDp(
                    rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top,
                    config_.monitorId, config_.x, config_.y);
                if (callbacks_.onPlacementChanged) {
                    callbacks_.onPlacementChanged(config_.id, config_.monitorId, config_.x, config_.y);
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
            POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            ::ClientToScreen(hwnd_, &pt);
            if (expanded_) {
                bool isClose = false;
                int hitIdx = HitTestItem(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam), isClose);
                if (hitIdx >= 0) {
                    ShowItemContextMenu(hitIdx, pt);
                } else {
                    ShowBoxContextMenu(pt);
                }
            } else {
                ShowBoxContextMenu(pt);
            }
            return 0;
        }

        case WM_CAPTURECHANGED:
            pointerDown_ = false;
            dragging_ = false;
            resizing_ = false;
            resizeEdge_ = ResizeEdge::None;
            draggingItem_ = false;
            dragItemIndex_ = -1;
            dragInsertIndex_ = -1;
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
