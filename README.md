# flex-tile

[![Windows 11](https://img.shields.io/badge/Platform-Windows%2011%20x64-0078D4?style=flat-square)](https://www.microsoft.com/windows)
[![C++17](https://img.shields.io/badge/Standard-C%2B%2B17%20Native-00599C?style=flat-square)](https://isocpp.org/)
[![License: MIT](https://img.shields.io/badge/License-MIT-green.svg?style=flat-square)](LICENSE)

**flex-tile** 是一款基于 **Windows 11 原生 C++17 + Direct2D / DirectComposition** 构建的轻量级桌面磁贴收纳与快速启动器。

它坚持 **零进程注入、零全局钩子、零物理文件破坏、100% 离线运行** 的架构原则，静态链接 MSVC 运行库（`/MT`），在桌面提供丝滑的展开/收起动画与高度自由的外观定制体验。

![Preview](docs/preview.png)

---

## 核心硬核指标

| 指标 | 说明 |
| :--- | :--- |
| **图形栈** | 纯原生 **C++17 + Direct3D 11 / Direct2D / DirectWrite 5 / DirectComposition**，无 WebView / Electron 冗余开销 |
| **分发体积** | Release 单文件仅 **~0.8 MB**（静态链接 `/MT`），无需额外安装 `VCRUNTIME140.dll` |
| **内存与功耗** | 设置窗口按需创建、关闭即 `DestroyWindow` 释放；静止状态零主动轮询刷新 |
| **安全红线** | 普通用户权限（`asInvoker`）运行；无 `SetParent` 桌面树挂载、无 `explorer.exe` 注入、无全局钩子 |

---

## 核心特性

- **4 种收起形态**：支持 `line`（细长横线）、`1x1`（迷你方盒）、`2x1`（横向快捷双格）与 `2x2`（标准方盒），收起态 `MA_NOACTIVATE` 绝不抢占当前前台窗口或游戏焦点。
- **5 种展开布局**：
  - `grid`（多列网格）、`horizontal`（横向队列）、`vertical`（纵向列表）。
  - `radial`（双环自适应圆形轮盘 + 悬停 `1.18×` 弹出与邻近节点避让）。
  - `honeycomb`（稀疏坐标锁定蜂窝阵列：支持任意空洞保留、右键添加/移除**装饰空蜂窝**拼接不规则自定义形状、2 圈幽灵吸附拖拽及就近锚定展开）。
- **3 种视觉材质与独立调色**：支持 `glass`（磨砂半透明）、`ghost`（极简线框）与 `solid`（纯色卡片），以及盒子底色、字体颜色、强调圆点、边框颜色四对象独立调节。
- **类 CSS 盒模型边距微调**：支持展开面板四向内边距（`paddingTop` / `paddingRight` / `paddingBottom` / `paddingLeft`）、`headerGap`、`headerOffsetX`、`itemGap` 及卡片内部左右对齐（`contentAlign`）。
- **精简 / 进阶双模式与 Blender 风格设置面板**：6 大模块化卡片支持折叠（`▼`/`▶`）与跨列拖拽重排（`⋮⋮`）；内置 5 档纯数学中文缓动曲线（`渐慢刹车` / `两头柔和` / `微弹果冻` / `线性匀速` / `关闭动画`）与 3 档时长（`120ms` / `180ms` / `260ms`）。
- **三语界面 & 免安装字体**：内置简体中文 / English / Español 实时切换（DirectWrite 省略号防溢出裁剪）与 `IDWriteFactory5` 离线 `.ttf` / `.otf` 字体加载。
- **绿色便携与原子写盘自愈**：优先使用可执行文件同级 `data/` 目录（位于桌面或无写权限时自动回退 `%LOCALAPPDATA%\flex-tile\data\`），500ms 防抖原子写盘并自动维护 `config.json.bak` 备份恢复。

---

## 快速使用（普通用户）

1. 前往 [GitHub Releases](https://github.com/gxlindev/flex-tile/releases) 下载最新分发包 `flex-tile-v1.0.0-win64.zip`。
2. 解压至任意目录，直接双击 `flex-tile.exe` 即可运行（零外部运行库依赖，无需安装）。
3. 从资源管理器拖入文件、文件夹、`.exe` 或 `.lnk` 快捷方式到磁贴即可收纳；右键磁贴或托盘图标打开设置面板。

---

## 本地编译（开发者）

- **运行环境**：Windows 11（x64）
- **编译环境**：Visual Studio 2022（MSVC v143+，C++17）、Windows 11 SDK（10.0.22621.0+）、CMake 3.20+

`CMakeLists.txt` 已配置 `CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"`，Release 构建自动静态链接运行库：

```powershell
git clone https://github.com/gxlindev/flex-tile.git
cd flex-tile
cmake -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release --clean-first
```

编译产物位于 `build\Release\flex-tile.exe`。

---

## 目录结构

```text
flex-tile/
├── CMakeLists.txt                  # MSVC /MT 静态运行库与 Win32 构建配置
├── app.manifest                    # Per-Monitor DPI V2 清单
├── LICENSE                         # MIT License
├── AGENTS.md                       # 架构与安全规范
├── resources/
│   ├── app.ico                     # 专属多分辨率应用图标
│   └── app.rc / resource.h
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
    └── utils/                      # RaiiWrappers, PathUtils, Logger, I18n
```

---

## 文档与交互预览

- **产品落地页与交互预览**：直接在浏览器打开 [docs/index.html](docs/index.html)（纯本地零外部依赖）。
- **详细中文使用手册**：请阅读 [docs/USER_GUIDE.md](docs/USER_GUIDE.md)。
