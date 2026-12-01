#pragma once

#include "core/ConfigSchema.h"
#include "utils/RaiiWrappers.h"

#include <d2d1_1.h>
#include <dcomp.h>
#include <dwrite_3.h>
#include <dxgi1_2.h>
#include <windows.h>

#include <functional>
#include <string>

namespace flextile {

class TileWindow {
public:
    using PositionChangedCallback = std::function<void(const std::string& boxId, int dpX, int dpY)>;

    explicit TileWindow(TileBoxConfig config, PositionChangedCallback onPositionChanged = nullptr);
    ~TileWindow();

    TileWindow(const TileWindow&) = delete;
    TileWindow& operator=(const TileWindow&) = delete;

    bool Create(HINSTANCE hInstance);
    void Destroy();

    void Show(bool visible);
    bool IsVisible() const { return visible_; }
    void SendToDesktopBottom();
    void RebuildRenderResources();

    HWND GetHwnd() const { return hwnd_; }
    const std::string& GetId() const { return config_.id; }

    static bool RegisterWindowClass(HINSTANCE hInstance);

private:
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    bool InitRenderResources();
    void ReleaseRenderResources();
    bool BindSwapChainBitmap();
    void ResizeRenderTarget(UINT widthPx, UINT heightPx);
    void Render();

    void GetLogicalSizeDp(int& outWidthDp, int& outHeightDp) const;
    int DpToPx(int dp) const;
    int PxToDp(int px) const;

    static D2D1_COLOR_F ParseHexColor(const std::string& hex, float alpha);

    TileBoxConfig config_;
    PositionChangedCallback onPositionChanged_;
    HWND hwnd_ = nullptr;
    UINT dpi_ = 96;
    bool visible_ = true;
    bool useD2DFrostedFallback_ = true;

    bool pointerDown_ = false;
    bool dragging_ = false;
    POINT dragStartScreen_{};
    POINT dragStartWin_{};

    ComPtr<IDXGISwapChain1> swapChain_;
    ComPtr<ID2D1DeviceContext> d2dContext_;
    ComPtr<ID2D1Bitmap1> targetBitmap_;
    ComPtr<IDCompositionTarget> dcompTarget_;
    ComPtr<IDCompositionVisual> dcompVisual_;
};

} // namespace flextile
