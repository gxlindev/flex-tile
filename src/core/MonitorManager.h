#pragma once

#include <windows.h>

#include <string>
#include <vector>

namespace flextile {

struct MonitorInfo {
    HMONITOR hMonitor = nullptr;
    std::wstring deviceName;
    std::string monitorDeviceId;
    RECT workRectPx{};
    RECT monitorRectPx{};
    UINT dpi = 96;
    bool isPrimary = false;
};

class MonitorManager {
public:
    static MonitorManager& Instance();

    void Refresh();

    const std::vector<MonitorInfo>& GetMonitors() const { return monitors_; }
    const MonitorInfo* FindByDeviceId(const std::string& deviceId) const;
    const MonitorInfo* FindByPointPx(POINT ptPx) const;
    const MonitorInfo* GetPrimaryMonitor() const;

    void MonitorDpToVirtualPx(const std::string& monitorDeviceId,
                              int dpX, int dpY,
                              int& outPxX, int& outPxY,
                              UINT& outDpi) const;

    void VirtualPxToMonitorDp(int pxX, int pxY, int widthPx, int heightPx,
                              std::string& outMonitorDeviceId,
                              int& outDpX, int& outDpY) const;

    bool ClampRectToValidMonitor(RECT& inOutRectPx,
                                 std::string& inOutMonitorDeviceId,
                                 int& outDpX, int& outDpY) const;

    static RECT SnapRectToEdges(const RECT& movingRectPx,
                                const RECT& workAreaPx,
                                const std::vector<RECT>& otherRectsPx,
                                int snapThresholdPx);

private:
    MonitorManager() = default;
    static UINT QueryMonitorDpi(HMONITOR hMonitor);
    static std::string QueryStableDeviceId(const wchar_t* gdiDeviceName);

    std::vector<MonitorInfo> monitors_;
};

} // namespace flextile
