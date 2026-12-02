#include "core/MonitorManager.h"
#include "utils/PathUtils.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace flextile {

namespace {

using GetDpiForMonitorFn = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);

UINT GetMonitorDpiViaShcore(HMONITOR hMonitor) {
    static HMODULE shcore = ::LoadLibraryW(L"shcore.dll");
    static auto fn = shcore
                         ? reinterpret_cast<GetDpiForMonitorFn>(::GetProcAddress(shcore, "GetDpiForMonitor"))
                         : nullptr;
    if (fn != nullptr) {
        UINT dpiX = 96, dpiY = 96;
        // MDT_EFFECTIVE_DPI == 0
        if (SUCCEEDED(fn(hMonitor, 0, &dpiX, &dpiY)) && dpiX > 0) {
            return dpiX;
        }
    }
    return 96;
}

BOOL CALLBACK EnumMonitorsProc(HMONITOR hMonitor, HDC /*hdc*/, LPRECT /*lprc*/, LPARAM dwData) {
    auto* list = reinterpret_cast<std::vector<MonitorInfo>*>(dwData);
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof(mi);
    if (::GetMonitorInfoW(hMonitor, &mi)) {
        MonitorInfo info;
        info.hMonitor = hMonitor;
        info.deviceName = mi.szDevice;
        info.workRectPx = mi.rcWork;
        info.monitorRectPx = mi.rcMonitor;
        info.isPrimary = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;
        list->push_back(std::move(info));
    }
    return TRUE;
}

} // namespace

MonitorManager& MonitorManager::Instance() {
    static MonitorManager inst;
    return inst;
}

UINT MonitorManager::QueryMonitorDpi(HMONITOR hMonitor) {
    return GetMonitorDpiViaShcore(hMonitor);
}

std::string MonitorManager::QueryStableDeviceId(const wchar_t* gdiDeviceName) {
    DISPLAY_DEVICEW dd{};
    dd.cb = sizeof(dd);
    // EDD_GET_DEVICE_INTERFACE_NAME = 0x00000001
    if (::EnumDisplayDevicesW(gdiDeviceName, 0, &dd, 0x00000001)) {
        if (dd.DeviceID[0] != L'\0') {
            return PathUtils::WideToUtf8(dd.DeviceID);
        }
    }
    if (::EnumDisplayDevicesW(gdiDeviceName, 0, &dd, 0)) {
        if (dd.DeviceID[0] != L'\0') {
            return PathUtils::WideToUtf8(dd.DeviceID);
        }
    }
    return PathUtils::WideToUtf8(gdiDeviceName);
}

void MonitorManager::Refresh() {
    std::vector<MonitorInfo> enumerated;
    ::EnumDisplayMonitors(nullptr, nullptr, EnumMonitorsProc, reinterpret_cast<LPARAM>(&enumerated));
    for (auto& m : enumerated) {
        m.dpi = QueryMonitorDpi(m.hMonitor);
        m.monitorDeviceId = QueryStableDeviceId(m.deviceName.c_str());
    }
    monitors_ = std::move(enumerated);
}

const MonitorInfo* MonitorManager::FindByDeviceId(const std::string& deviceId) const {
    if (deviceId.empty()) return nullptr;
    for (const auto& m : monitors_) {
        if (m.monitorDeviceId == deviceId || PathUtils::WideToUtf8(m.deviceName) == deviceId) {
            return &m;
        }
    }
    return nullptr;
}

const MonitorInfo* MonitorManager::FindByPointPx(POINT ptPx) const {
    HMONITOR hm = ::MonitorFromPoint(ptPx, MONITOR_DEFAULTTONEAREST);
    for (const auto& m : monitors_) {
        if (m.hMonitor == hm) {
            return &m;
        }
    }
    return GetPrimaryMonitor();
}

const MonitorInfo* MonitorManager::GetPrimaryMonitor() const {
    for (const auto& m : monitors_) {
        if (m.isPrimary) return &m;
    }
    return monitors_.empty() ? nullptr : &monitors_.front();
}

void MonitorManager::MonitorDpToVirtualPx(const std::string& monitorDeviceId,
                                          int dpX, int dpY,
                                          int& outPxX, int& outPxY,
                                          UINT& outDpi) const {
    const MonitorInfo* mon = FindByDeviceId(monitorDeviceId);
    if (!mon) {
        mon = GetPrimaryMonitor();
    }
    if (!mon) {
        outPxX = dpX;
        outPxY = dpY;
        outDpi = 96;
        return;
    }
    outDpi = mon->dpi;
    outPxX = mon->workRectPx.left + ::MulDiv(dpX, static_cast<int>(mon->dpi), 96);
    outPxY = mon->workRectPx.top + ::MulDiv(dpY, static_cast<int>(mon->dpi), 96);
}

void MonitorManager::VirtualPxToMonitorDp(int pxX, int pxY, int widthPx, int heightPx,
                                          std::string& outMonitorDeviceId,
                                          int& outDpX, int& outDpY) const {
    POINT center{pxX + widthPx / 2, pxY + heightPx / 2};
    const MonitorInfo* mon = FindByPointPx(center);
    if (!mon) {
        outMonitorDeviceId = "DISPLAY1";
        outDpX = pxX;
        outDpY = pxY;
        return;
    }
    outMonitorDeviceId = mon->monitorDeviceId;
    outDpX = ::MulDiv(pxX - mon->workRectPx.left, 96, static_cast<int>(mon->dpi));
    outDpY = ::MulDiv(pxY - mon->workRectPx.top, 96, static_cast<int>(mon->dpi));
}

bool MonitorManager::ClampRectToValidMonitor(RECT& inOutRectPx,
                                             std::string& inOutMonitorDeviceId,
                                             int& outDpX, int& outDpY) const {
    const MonitorInfo* mon = FindByDeviceId(inOutMonitorDeviceId);
    bool relocated = false;
    if (!mon) {
        mon = GetPrimaryMonitor();
        relocated = true;
    }
    if (!mon) return false;

    int w = inOutRectPx.right - inOutRectPx.left;
    int h = inOutRectPx.bottom - inOutRectPx.top;
    const RECT& work = mon->workRectPx;

    int newX = inOutRectPx.left;
    int newY = inOutRectPx.top;
    if (newX + w <= work.left + 16 || newX >= work.right - 16 ||
        newY + h <= work.top + 16 || newY >= work.bottom - 16 || relocated) {
        newX = std::clamp<int>(newX, work.left, std::max<int>(work.left, work.right - w));
        newY = std::clamp<int>(newY, work.top, std::max<int>(work.top, work.bottom - h));
        relocated = true;
    }

    if (relocated) {
        inOutRectPx = RECT{newX, newY, newX + w, newY + h};
        inOutMonitorDeviceId = mon->monitorDeviceId;
        outDpX = ::MulDiv(newX - work.left, 96, static_cast<int>(mon->dpi));
        outDpY = ::MulDiv(newY - work.top, 96, static_cast<int>(mon->dpi));
    }
    return relocated;
}

RECT MonitorManager::SnapRectToEdges(const RECT& movingRectPx,
                                     const RECT& workAreaPx,
                                     const std::vector<RECT>& otherRectsPx,
                                     int snapThresholdPx) {
    RECT out = movingRectPx;
    int w = out.right - out.left;
    int h = out.bottom - out.top;

    int bestDx = snapThresholdPx + 1;
    int bestDy = snapThresholdPx + 1;
    int snapDx = 0;
    int snapDy = 0;

    auto tryX = [&](int targetX) {
        int d = targetX - out.left;
        if (std::abs(d) < std::abs(bestDx) && std::abs(d) <= snapThresholdPx) {
            bestDx = std::abs(d);
            snapDx = d;
        }
    };
    auto tryY = [&](int targetY) {
        int d = targetY - out.top;
        if (std::abs(d) < std::abs(bestDy) && std::abs(d) <= snapThresholdPx) {
            bestDy = std::abs(d);
            snapDy = d;
        }
    };

    // Snap to monitor work-area 4 edges
    tryX(workAreaPx.left);
    tryX(workAreaPx.right - w);
    tryY(workAreaPx.top);
    tryY(workAreaPx.bottom - h);

    // Snap to other tile windows' outer edges
    for (const auto& r : otherRectsPx) {
        tryX(r.left);
        tryX(r.right);
        tryX(r.left - w);
        tryX(r.right - w);

        tryY(r.top);
        tryY(r.bottom);
        tryY(r.top - h);
        tryY(r.bottom - h);
    }

    if (bestDx <= snapThresholdPx) {
        out.left += snapDx;
        out.right += snapDx;
    }
    if (bestDy <= snapThresholdPx) {
        out.top += snapDy;
        out.bottom += snapDy;
    }
    return out;
}

} // namespace flextile
