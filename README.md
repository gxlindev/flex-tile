# flex-tile

**flex-tile** 是一款基于 **Windows 11 原生 C++17 + Direct2D / DirectComposition** 构建的轻量级桌面磁贴收纳与快速启动器。

它坚持 **零进程注入、零全局钩子、零物理文件破坏、100% 离线运行** 的架构原则，在桌面提供丝滑的 60fps 展开/收起动画与高度自由的外观定制体验。

---

## 核心特性

- **4 种收起形态 × 3 种视觉材质**：支持 `line`（细长横线）、`1x1`（迷你方盒）、`2x1`（横向快捷双格）与 `2x2`（标准方盒），搭配 `glass`（磨砂半透明）、`ghost`（极简线框）、`solid`（纯色卡片）。
- **纯 OLE 拖放纳管与非激活交互**：直接从资源管理器拖入文件、文件夹、`.exe` 或 `.lnk` 快捷方式（单次上限 200 项，自动路径规范化与去重）；收起态 `MA_NOACTIVATE` 绝不抢占前台应用/游戏焦点。
- **自由缩放与 8dp 磁吸对齐**：支持拖动磁贴右边缘/下边缘/右下角自由拉伸高宽，移动时自动吸附工作区边缘及其他磁贴。
- **按需创建的深色 Direct2D 设置面板**：平时不常驻内存，右键磁贴或点击托盘图标按需打开，关闭即 `DestroyWindow` 释放全部资源；支持四对象独立 RGB/HEX 调色、动画曲线及全几何参数实时调节。
- **免安装外部字体导入**：通过 DirectWrite `IDWriteFactory5` 校验并离线加载 `.ttf` / `.otf` 字体至 `data/fonts/`，不污染系统字体库，缺失时平滑回退。
- **绿色便携与原子写盘自愈**：优先使用同级 `data/` 目录（无写权限自动回退 `%LOCALAPPDATA%\flex-tile\data\`），500ms 防抖原子写盘并自动维护 `config.json.bak` 备份恢复。

---

## 目录结构

```text
flex-tile/
├── CMakeLists.txt
├── app.manifest                    # Per-Monitor DPI V2 清单
├── AGENTS.md                       # 架构与安全规范
├── resources/
│   ├── app.ico                     # 专属多分辨率应用图标
│   ├── app.rc / resource.h
├── docs/
│   ├── index.html                  # 纯本地离线产品落地页（含交互演示）
│   └── USER_GUIDE.md               # 详细中文使用手册
├── third_party/
│   └── nlohmann/json.hpp
└── src/
    ├── main.cpp                    # 单实例互斥与 IPC 入口
    ├── core/                       # ConfigSchema, ConfigManager, MonitorManager, DesktopManager
    ├── graphics/                   # GraphicsContext (D3D11/D2D1/DWrite5/DComp)
    ├── shell/                      # ShellHelper (OLE IDropTarget/启动), IconCache (异步图标缓存)
    ├── ui/                         # TileWindow, SettingsDialog, FontLoader
    └── utils/                      # RaiiWrappers, PathUtils, Logger
```

---

## 环境要求与构建

- **运行环境**：Windows 11（x64）
- **编译环境**：Visual Studio 2022（MSVC v143+，C++17）、Windows 11 SDK（10.0.22621.0+）、CMake 3.20+

在 Visual Studio 2022 x64 开发者命令行中执行一行配置与构建：

```powershell
cmake -B build -G "Visual Studio 17 2022" -A x64 && cmake --build build --config Release
```

编译产物位于 `build\Release\flex-tile.exe`。

---

## 文档与交互预览

- **产品落地页与交互预览**：直接在浏览器打开 [docs/index.html](docs/index.html)（纯本地零外部依赖）。
- **详细中文使用手册**：请阅读 [docs/USER_GUIDE.md](docs/USER_GUIDE.md)。
