#pragma once

#include "core/ConfigSchema.h"
#include "shell/IconCache.h"
#include "shell/ShellHelper.h"
#include "utils/RaiiWrappers.h"

#include <d2d1_1.h>
#include <dcomp.h>
#include <dwrite_3.h>
#include <dxgi1_2.h>
#include <windows.h>

#include <chrono>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace flextile {

struct TileCallbacks {
    std::function<void(const std::string& boxId, const std::string& monitorId, int dpX, int dpY)> onPlacementChanged;
    std::function<void(const std::string& boxId, int widthDp, int heightDp)> onSizeChanged;
    std::function<void(const std::string& boxId, const std::vector<TileItemConfig>& addedItems)> onAddItems;
    std::function<void(const std::string& boxId, int fromIndex, int toIndex)> onReorderItem;
    std::function<void(const std::string& boxId, const std::string& itemId, const std::string& newTitle)> onRenameItem;
    std::function<void(const std::string& boxId, const std::string& itemId)> onRemoveItem;
    std::function<void(const std::string& boxId)> onOpenSettings;
    std::function<void()> onNewBox;
    std::function<void(const std::string& boxId)> onRemoveBox;
    std::function<void(const TileBoxConfig& updatedBox)> onBoxQuickUpdate;
    std::function<void()> onSaveLayoutNow;
    std::function<std::vector<RECT>(const std::string& excludeBoxId)> getOtherTileRects;
    std::function<void(const std::wstring& title, const std::wstring& message)> onNotifyWarning;
};

class TileWindow {
public:
    static constexpr UINT kMsgIconReady = WM_APP + 201;

    TileWindow(TileBoxConfig config, GlobalConfig globalConfig, TileCallbacks callbacks);
    ~TileWindow();

    TileWindow(const TileWindow&) = delete;
    TileWindow& operator=(const TileWindow&) = delete;

    bool Create(HINSTANCE hInstance);
    void Destroy();

    void Show(bool visible);
    bool IsVisible() const { return visible_; }
    void SendToDesktopBottom();
    void RebuildRenderResources();
    void UpdateGlobalConfig(const GlobalConfig& globalConfig);
    void UpdateBoxConfig(const TileBoxConfig& boxConfig);
    void RelocateToValidMonitor();
    void CaptureLiveState(TileBoxConfig& outBox) const;

    HWND GetHwnd() const { return hwnd_; }
    const std::string& GetId() const { return config_.id; }

    static bool RegisterWindowClass(HINSTANCE hInstance);

private:
    static constexpr UINT_PTR kAnimTimerId = 1;
    static constexpr UINT_PTR kHoverExpandTimerId = 2;
    static constexpr UINT_PTR kHoverCollapseTimerId = 3;
    static constexpr int kHoverCollapseDelayMs = 250;

    struct CachedBitmap {
        uint64_t version = 0;
        int pixelW = 0;
        int pixelH = 0;
        ComPtr<ID2D1Bitmap> bitmap;
    };

    struct HitRect {
        D2D1_RECT_F rect{};
        int itemIndex = -1;
        bool isCloseButton = false;
    };

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    bool InitRenderResources();
    void ReleaseRenderResources();
    bool BindSwapChainBitmap();
    void ResizeRenderTarget(UINT widthPx, UINT heightPx);
    void Render();

    void RequestIconsForVisibleItems();
    ID2D1Bitmap* GetOrCreateItemBitmap(const std::wstring& targetPath, int desiredPx,
                                         IconStatus& outStatus, int& outBmpW, int& outBmpH);
    void DrawItemIcon(const TileItemConfig& item, const D2D1_RECT_F& iconRect, float cornerRadiusDp, int desiredPx);

    void RenderCollapsed(float w, float h);
    void RenderExpanded(float w, float h);
    void RenderExpandedGrid(float w, float h, IDWriteTextFormat* itemFmt, IDWriteFontCollection* itemFontCol);
    void RenderExpandedHorizontal(float w, float h, IDWriteTextFormat* itemFmt);
    void RenderExpandedVertical(float w, float h, IDWriteTextFormat* itemFmt);
    void RenderExpandedRadial(float w, float h, IDWriteTextFormat* itemFmt);
    void RenderExpandedHoneycomb(float w, float h, IDWriteTextFormat* itemFmt);

    void Expand(bool activateForeground);
    void Collapse();
    void StartAnimation(bool toExpanded);
    void OnAnimationTick();
    float ApplyEasing(float t) const;

    void GetCollapsedSizeDp(int& outWidthDp, int& outHeightDp) const;
    void GetExpandedSizeDp(int& outWidthDp, int& outHeightDp) const;
    void ComputeExpandedBoundsPx(const RECT& collapsedPx, RECT& outExpandedPx);
    void GetCurrentSizeDp(float& outWidthDp, float& outHeightDp) const;
    int GetMaxScrollDp() const;

    enum class DockSide {
        None,
        Left,
        Right
    };

    enum class ResizeEdge {
        None,
        Right,
        Bottom,
        BottomRight
    };

    int DpToPx(int dp) const;
    int PxToDp(int px) const;
    float PxToDpFloat(int px) const;
    DockSide GetDockSide() const;
    ComPtr<ID2D1PathGeometry> CreateAsymmetricRoundedRectGeometry(
        const D2D1_RECT_F& rect, float rTL, float rTR, float rBR, float rBL) const;
    ComPtr<ID2D1PathGeometry> CreateHexagonGeometry(float cx, float cy, float radiusDp) const;
    void ResolveHoneycombCoords(std::vector<HexCoord>& outItemCoords) const;
    void EnsureHoneycombCoordsPinned();
    void ComputeHoneycombLayoutBounds(float& outMinX, float& outMaxX, float& outMinY, float& outMaxY) const;
    D2D1_POINT_2F HexToDp(int q, int r) const;
    HexCoord DpToHex(float dpX, float dpY) const;
    bool IsDecorativeHex(int q, int r) const;
    void ShowHoneycombContextMenu(POINT screenPt, int clientPxX, int clientPxY);
    ResizeEdge HitTestResizeEdge(int pxX, int pxY) const;
    int HitTestItem(int pxX, int pxY, bool& outIsCloseBtn) const;
    int HitTestDecorativeHex(float dpX, float dpY) const;
    int ComputeInsertIndex(POINT pt) const;
    std::vector<HexCoord> GetHoneycombDragCandidates(int excludeItemIdx, int excludeDecoIdx) const;
    void ShowItemContextMenu(int itemIndex, POINT screenPt);
    void ShowBoxContextMenu(POINT screenPt);
    void CenterOnCurrentMonitor();
    void LaunchItemAt(int itemIndex);
    void OnFilesDropped(const std::vector<std::wstring>& paths, bool truncated);

    static bool PromptRenameDialog(HWND owner, const std::wstring& currentTitle, std::wstring& outTitle);
    static D2D1_COLOR_F ParseHexColor(const std::string& hex, float alpha);

    TileBoxConfig config_;
    GlobalConfig globalConfig_;
    TileCallbacks callbacks_;

    HWND hwnd_ = nullptr;
    UINT dpi_ = 96;
    bool isInitialized_ = false;
    bool visible_ = true;
    bool dropRegistered_ = false;
    ComPtr<ShellHelper::TileDropTarget> dropTarget_;

    bool expanded_ = false;
    bool animating_ = false;
    float animProgress_ = 0.0f;
    float animFrom_ = 0.0f;
    float animTo_ = 0.0f;
    RECT collapsedRectPx_{};
    RECT expandedRectPx_{};
    float radialRadiusDp_ = 95.0f;
    float radialOuterRadiusDp_ = 135.0f;
    bool radialDualRing_ = false;
    int radialInnerCount_ = 0;
    float radialStartDeg_ = 0.0f;
    float radialSweepDeg_ = 360.0f;
    D2D1_POINT_2F radialHubDp_{};
    D2D1_POINT_2F honeycombOriginDp_{};
    int dragTargetHexQ_ = 0;
    int dragTargetHexR_ = 0;
    bool hasDragTargetHex_ = false;
    std::chrono::steady_clock::time_point animStartTime_;

    bool pointerDown_ = false;
    bool dragging_ = false;
    bool resizing_ = false;
    ResizeEdge resizeEdge_ = ResizeEdge::None;
    int resizeStartW_ = 0;
    int resizeStartH_ = 0;
    bool isDraggingItem_ = false;
    int pressedItemIdx_ = -1;
    int pressedDecoHexIdx_ = -1;
    POINT pressedPointPx_{};
    POINT dragCurrentPx_{};
    int dragInsertIndex_ = -1;
    int dragInsertRowHint_ = -1;
    bool hoverTracking_ = false;
    bool inContextMenu_ = false;
    POINT dragStartScreen_{};
    POINT dragStartWin_{};
    int hoveredItemIndex_ = -1;
    bool hoveredCloseBtn_ = false;
    int scrollOffsetDp_ = 0;

    std::vector<HitRect> hitRects_;
    std::unordered_map<std::wstring, CachedBitmap> bitmapCache_;

    ComPtr<IDXGISwapChain1> swapChain_;
    ComPtr<ID2D1DeviceContext> d2dContext_;
    ComPtr<ID2D1Bitmap1> targetBitmap_;
    ComPtr<IDCompositionTarget> dcompTarget_;
    ComPtr<IDCompositionVisual> dcompVisual_;
};

} // namespace flextile
