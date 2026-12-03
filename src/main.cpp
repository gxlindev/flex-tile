#include "core/ConfigManager.h"
#include "core/CrashHandler.h"
#include "core/DesktopManager.h"
#include "graphics/GraphicsContext.h"
#include "utils/Logger.h"
#include "utils/RaiiWrappers.h"

#include <ole2.h>
#include <windows.h>

namespace {

constexpr wchar_t kSingleInstanceMutex[] = L"Local\\FlexTile_SingleInstance_Mutex";
constexpr wchar_t kActivateInstanceMsg[] = L"FlexTile_ActivateInstance";
constexpr wchar_t kMsgWindowClass[] = L"flextile_MessageWindow";

} // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE /*hPrevInstance*/, PWSTR /*pCmdLine*/, int /*nCmdShow*/) {
    flextile::CrashHandler::Install();

    UINT activateMsg = ::RegisterWindowMessageW(kActivateInstanceMsg);

    flextile::UniqueHandle instanceMutex(::CreateMutexW(nullptr, FALSE, kSingleInstanceMutex));
    if (!instanceMutex.isValid()) {
        return 1;
    }

    if (::GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND existing = ::FindWindowW(kMsgWindowClass, nullptr);
        if (existing != nullptr && activateMsg != 0) {
            ::PostMessageW(existing, activateMsg, 0, 0);
        }
        return 0;
    }

    HRESULT oleHr = ::OleInitialize(nullptr);
    if (FAILED(oleHr)) {
        return 1;
    }

    int exitCode = 0;
    {
        flextile::ConfigManager configManager;
        flextile::ConfigLoadStatus loadStatus = flextile::ConfigLoadStatus::LoadedExisting;
        if (!configManager.Initialize(loadStatus)) {
            ::OleUninitialize();
            return 1;
        }
        flextile::CrashHandler::SetDataDirectory(configManager.GetDataDir());

        flextile::Logger::Info(L"flex-tile M1 starting...");

        if (!flextile::GraphicsContext::Instance().Initialize()) {
            flextile::Logger::Error(L"GraphicsContext initialization failed; exiting");
            ::OleUninitialize();
            return 1;
        }

        flextile::DesktopManager desktopManager(hInstance, configManager, activateMsg);
        if (!desktopManager.Initialize(loadStatus)) {
            flextile::Logger::Error(L"DesktopManager initialization failed; exiting");
            flextile::GraphicsContext::Instance().Shutdown();
            ::OleUninitialize();
            return 1;
        }

        MSG msg{};
        while (::GetMessageW(&msg, nullptr, 0, 0) > 0) {
            ::TranslateMessage(&msg);
            ::DispatchMessageW(&msg);
        }
        exitCode = static_cast<int>(msg.wParam);

        desktopManager.Shutdown();
        flextile::GraphicsContext::Instance().Shutdown();
        flextile::Logger::Info(L"flex-tile M1 exited cleanly");
    }

    ::OleUninitialize();
    return exitCode;
}
