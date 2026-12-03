cmake_minimum_required(VERSION 3.20)
project(flex-tile LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

if(NOT WIN32)
    message(FATAL_ERROR "flex-tile only supports Windows.")
endif()

add_executable(flex-tile WIN32
    src/main.cpp
    src/utils/Logger.cpp
    src/utils/PathUtils.cpp
    src/utils/I18n.cpp
    src/core/ConfigSchema.cpp
    src/core/ConfigManager.cpp
    src/core/CrashHandler.cpp
    src/core/MonitorManager.cpp
    src/core/DesktopManager.cpp
    src/graphics/GraphicsContext.cpp
    src/shell/ShellHelper.cpp
    src/shell/IconCache.cpp
    src/ui/TileWindow.cpp
    src/ui/SettingsDialog.cpp
    src/ui/FontLoader.cpp
    resources/app.rc
    app.manifest
)

target_include_directories(flex-tile PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/resources
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party
)

target_compile_definitions(flex-tile PRIVATE
    UNICODE
    _UNICODE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
)

if(MSVC)
    target_compile_options(flex-tile PRIVATE
        /utf-8
        /W4
        /EHsc
        /permissive-
        $<$<CONFIG:Release>:/Zi>
    )
    target_link_options(flex-tile PRIVATE
        $<$<CONFIG:Release>:/DEBUG;/OPT:REF;/OPT:ICF>
    )
    set_target_properties(flex-tile PROPERTIES
        VS_DPI_AWARE "PerMonitor"
    )
endif()

target_link_libraries(flex-tile PRIVATE
    d3d11
    dxgi
    d2d1
    dwrite
    dcomp
    dwmapi
    dbghelp
    shell32
    shlwapi
    ole32
    user32
    gdi32
    comdlg32
    advapi32
    uuid
)
