# flex-tile

**flex-tile** 是一款基于 **Windows 11 原生 C++17 + Direct2D / DirectComposition** 构建的轻量级桌面磁贴收纳与快速启动器。

它坚持 **零进程注入、零全局钩子、零物理文件破坏、100% 离线运行** 的架构原则，在桌面提供丝滑的 60fps 展开/收起动画与高度自由的外观定制体验。

---

## 核心特性

- **4 种收起形态 × 3 种视觉材质 × 5 种展开布局**：
  - 收起形态支持 `line`（细长横线）、`1x1`（迷你方盒）、`2x1`（横向快捷双格）与 `2x2`（标准方盒），搭配 `glass`（磨砂半透明）、`ghost`（极简线框）、`solid`（纯色卡片）。
  - 展开布局支持 `grid`（多列网格）、`horizontal`（横向队列）、`vertical`（纵向列表）、`radial`（动态双环轮盘 + 悬停 1.18× 弹出避让）与 `honeycomb`（稀疏坐标锁定蜂窝阵列，支持装饰空六边形、就近锚定展开与 2 圈幽灵吸附拖拽）。
- **纯 OLE 拖放纳管与非激活交互**：直接从资源管理器拖入文件、文件夹、`.exe` 或 `.lnk` 快捷方式（单次上限 200 项，自动路径规范化与去重）；收起态 `MA_NOACTIVATE` 绝不抢占前台应用/游戏焦点。
- **所见即所得内部排序与排版微调**：展开态支持 6dp 防误触阈值拖拽重排，在 `grid` / `horizontal` / `vertical` / `radial` 中绘制间隙插入线，在 `honeycomb` 中实现点对点精准移动、交换与空洞保留；支持 `contentAlign`（`start` / `end` / `auto`）与右键快速切换卡片左右排版。
- **Blender 风格模块化设置面板（按需创建，关闭即销毁）**：平时不常驻内存，右键磁贴或点击托盘图标按需打开，关闭即 `DestroyWindow` 释放全部资源；支持 **精简模式 / 进阶模式** 切换、6 大模块面板折叠与跨列拖拽重排（`⋮⋮`），涵盖四对象独立调色、**类 CSS 盒模型**（四向 `padding`、`headerGap`、`headerOffsetX`、`itemGap`）、5 档中文缓动曲线（`渐慢刹车` / `两头柔和` / `微弹果冻` / `线性匀速` / `关闭动画`）与 3 档动画时长（`120ms` / `180ms` / `260ms`）。
- **三语外置词典实时切换（`zh-CN` / `en-US` / `es-ES`）**：词典存放于 `data/lang/` 目录，启动仅加载当前选中语言，设置面板顶部一键切换中/英/西三语并立即重绘刷新，配合 DirectWrite 省略号裁剪防止长词溢出。
- **自由缩放、8dp 磁吸与多屏位置救回**：支持拖动磁贴边缘/右下角自由拉伸高宽并自动吸附屏幕及相邻磁贴；拖拽或缩放后立即 `SaveNow()` 落盘，并提供 **「保存当前布局」**、导出/导入位置同步及 **「居中到当前屏幕 / 重置所有盒子到屏幕中央」** 防丢救回。
- **免安装外部字体导入与便携自愈**：通过 DirectWrite `IDWriteFactory5` 校验并离线加载 `.ttf` / `.otf` 字体至 `data/fonts/`；优先使用可执行文件同级 `data/` 目录（位于桌面或无写权限时自动回退 `%LOCALAPPDATA%\flex-tile\data\`），500ms 防抖原子写盘并自动维护 `config.json.bak` 备份恢复。

---

## 目录结构

```text
flex-tile/
├── CMakeLists.txt
├── app.manifest                    # Per-Monitor DPI V2 清单
├── AGENTS.md                       # 架构与安全规范
├── data/
│   └── lang/                       # 外置三语词典 (zh-CN.json, en-US.json, es-ES.json)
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
    └── utils/                      # RaiiWrappers, PathUtils, Logger, I18n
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
