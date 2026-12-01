#include "graphics/GraphicsContext.h"
#include "utils/Logger.h"

#include <sstream>

namespace flextile {

namespace {

std::wstring FormatHr(HRESULT hr) {
    wchar_t buf[32]{};
    swprintf_s(buf, L"0x%08X", static_cast<unsigned int>(hr));
    return buf;
}

} // namespace

GraphicsContext& GraphicsContext::Instance() {
    static GraphicsContext inst;
    return inst;
}

bool GraphicsContext::Initialize() {
    if (initialized_) {
        return true;
    }
    initialized_ = CreateDevices();
    if (initialized_) {
        Logger::Info(L"GraphicsContext initialized successfully (D3D11 + D2D1 + DWrite5 + DComp)");
    }
    return initialized_;
}

void GraphicsContext::Shutdown() {
    dcompDevice_.Reset();
    dwriteFactory_.Reset();
    d2dDevice_.Reset();
    d2dFactory_.Reset();
    dxgiFactory_.Reset();
    dxgiDevice_.Reset();
    d3dContext_.Reset();
    d3dDevice_.Reset();
    initialized_ = false;
}

bool GraphicsContext::CreateDevices() {
    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
#ifdef _DEBUG
    flags |= D3D11_CREATE_DEVICE_DEBUG;
#endif

    D3D_FEATURE_LEVEL featureLevels[] = {
        D3D_FEATURE_LEVEL_11_1,
        D3D_FEATURE_LEVEL_11_0,
        D3D_FEATURE_LEVEL_10_1,
        D3D_FEATURE_LEVEL_10_0
    };
    D3D_FEATURE_LEVEL obtainedLevel = D3D_FEATURE_LEVEL_11_0;

    HRESULT hr = ::D3D11CreateDevice(
        nullptr,
        D3D_DRIVER_TYPE_HARDWARE,
        nullptr,
        flags,
        featureLevels,
        ARRAYSIZE(featureLevels),
        D3D11_SDK_VERSION,
        &d3dDevice_,
        &obtainedLevel,
        &d3dContext_);

    if (FAILED(hr)) {
        // Retry without debug layer or fallback to WARP if hardware fails
        flags &= ~D3D11_CREATE_DEVICE_DEBUG;
        hr = ::D3D11CreateDevice(
            nullptr,
            D3D_DRIVER_TYPE_HARDWARE,
            nullptr,
            flags,
            featureLevels,
            ARRAYSIZE(featureLevels),
            D3D11_SDK_VERSION,
            &d3dDevice_,
            &obtainedLevel,
            &d3dContext_);
        if (FAILED(hr)) {
            Logger::Warning(L"Hardware D3D11CreateDevice failed (" + FormatHr(hr) + L"), trying WARP");
            hr = ::D3D11CreateDevice(
                nullptr,
                D3D_DRIVER_TYPE_WARP,
                nullptr,
                flags,
                featureLevels,
                ARRAYSIZE(featureLevels),
                D3D11_SDK_VERSION,
                &d3dDevice_,
                &obtainedLevel,
                &d3dContext_);
            if (FAILED(hr)) {
                Logger::Error(L"D3D11CreateDevice failed: " + FormatHr(hr));
                return false;
            }
        }
    }

    hr = d3dDevice_.As(&dxgiDevice_);
    if (FAILED(hr)) {
        Logger::Error(L"QueryInterface IDXGIDevice failed: " + FormatHr(hr));
        return false;
    }

    ComPtr<IDXGIAdapter> adapter;
    hr = dxgiDevice_->GetAdapter(&adapter);
    if (FAILED(hr)) {
        Logger::Error(L"GetAdapter failed: " + FormatHr(hr));
        return false;
    }

    hr = adapter->GetParent(IID_PPV_ARGS(&dxgiFactory_));
    if (FAILED(hr)) {
        Logger::Error(L"GetParent IDXGIFactory2 failed: " + FormatHr(hr));
        return false;
    }

    D2D1_FACTORY_OPTIONS d2dOptions{};
#ifdef _DEBUG
    d2dOptions.debugLevel = D2D1_DEBUG_LEVEL_INFORMATION;
#endif
    hr = ::D2D1CreateFactory(
        D2D1_FACTORY_TYPE_SINGLE_THREADED,
        __uuidof(ID2D1Factory1),
        &d2dOptions,
        &d2dFactory_);
    if (FAILED(hr)) {
        Logger::Error(L"D2D1CreateFactory failed: " + FormatHr(hr));
        return false;
    }

    hr = d2dFactory_->CreateDevice(dxgiDevice_.Get(), &d2dDevice_);
    if (FAILED(hr)) {
        Logger::Error(L"ID2D1Factory1::CreateDevice failed: " + FormatHr(hr));
        return false;
    }

    hr = ::DWriteCreateFactory(
        DWRITE_FACTORY_TYPE_SHARED,
        __uuidof(IDWriteFactory5),
        reinterpret_cast<IUnknown**>(dwriteFactory_.GetAddressOf()));
    if (FAILED(hr)) {
        Logger::Error(L"DWriteCreateFactory(IDWriteFactory5) failed: " + FormatHr(hr));
        return false;
    }

    hr = ::DCompositionCreateDevice(
        dxgiDevice_.Get(),
        __uuidof(IDCompositionDevice),
        &dcompDevice_);
    if (FAILED(hr)) {
        Logger::Error(L"DCompositionCreateDevice failed: " + FormatHr(hr));
        return false;
    }

    return true;
}

bool GraphicsContext::HandleDeviceLost() {
    Logger::Warning(L"GPU device lost detected; rebuilding shared GraphicsContext...");
    Shutdown();
    if (!CreateDevices()) {
        Logger::Error(L"Failed to rebuild GraphicsContext after device loss");
        return false;
    }
    initialized_ = true;
    for (auto& cb : deviceLostCallbacks_) {
        if (cb) {
            cb();
        }
    }
    Logger::Info(L"GraphicsContext rebuilt successfully after device loss");
    return true;
}

void GraphicsContext::RegisterDeviceLostCallback(std::function<void()> cb) {
    deviceLostCallbacks_.push_back(std::move(cb));
}

} // namespace flextile
