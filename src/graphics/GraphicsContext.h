#pragma once

#include "utils/RaiiWrappers.h"

#include <d2d1_1.h>
#include <d3d11.h>
#include <dcomp.h>
#include <dwrite_3.h>
#include <dxgi1_2.h>

#include <functional>
#include <vector>

namespace flextile {

class GraphicsContext {
public:
    static GraphicsContext& Instance();

    bool Initialize();
    void Shutdown();

    bool HandleDeviceLost();
    void RegisterDeviceLostCallback(std::function<void()> cb);

    bool IsInitialized() const { return initialized_; }
    ID3D11Device* GetD3DDevice() const { return d3dDevice_.Get(); }
    IDXGIDevice* GetDXGIDevice() const { return dxgiDevice_.Get(); }
    IDXGIFactory2* GetDXGIFactory() const { return dxgiFactory_.Get(); }
    ID2D1Factory1* GetD2DFactory() const { return d2dFactory_.Get(); }
    ID2D1Device* GetD2DDevice() const { return d2dDevice_.Get(); }
    IDWriteFactory5* GetDWriteFactory() const { return dwriteFactory_.Get(); }
    IDCompositionDevice* GetDCompDevice() const { return dcompDevice_.Get(); }

private:
    GraphicsContext() = default;
    ~GraphicsContext() = default;

    GraphicsContext(const GraphicsContext&) = delete;
    GraphicsContext& operator=(const GraphicsContext&) = delete;

    bool CreateDevices();

    bool initialized_ = false;
    ComPtr<ID3D11Device> d3dDevice_;
    ComPtr<ID3D11DeviceContext> d3dContext_;
    ComPtr<IDXGIDevice> dxgiDevice_;
    ComPtr<IDXGIFactory2> dxgiFactory_;
    ComPtr<ID2D1Factory1> d2dFactory_;
    ComPtr<ID2D1Device> d2dDevice_;
    ComPtr<IDWriteFactory5> dwriteFactory_;
    ComPtr<IDCompositionDevice> dcompDevice_;

    std::vector<std::function<void()>> deviceLostCallbacks_;
};

} // namespace flextile
