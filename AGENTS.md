# AGENTS.md — Windows 11 原生 C++17 桌面磁贴管理工具架构与安全宪法 (v2.2 冻结版)

## 0. 最高级开发纪律（Agent 强制执行）

1. **诚实汇报，严禁越线作弊**：
   - 如果某项验收标准无法在当前公开 Windows API 与既定安全红线下实现，**必须如实报告失败、底层技术原因与可选替代方案**。
   - **绝对禁止**为了通过验收而偷偷采用已明确禁止的技术，特别包括：`SetParent` 挂载 `WorkerW`/`Progman`、Explorer DLL 注入、`SetWindowsHookEx(WH_KEYBOARD_LL / WH_MOUSE_LL)`、未经许可的全局输入拦截、`SetWindowCompositionAttribute` 等未公开内部接口、或删除/修改用户原始文件。
   - **不得伪造测试结果**、不得把未执行或未验证的行为标记为通过、不得用模拟数据冒充 Windows 11 实机运行与编译验证。
2. **文档分层与权限**：
   - 第 0、1、2 章（开发纪律、安全红线、架构锁定）为**不可修改的最高约束**。
   - 第 3 章（产品功能规格）为**可迭代需求**；任何主动舍弃或变更必须显式说明，禁止静默删减。
3. **单一里程碑推进与冻结原则**：
   - 每次只执行当前指定的单一里程碑（M1 → M5），严禁跨阶段偷跑编写后续里程碑代码。
   - 遇到 API 行为不明确或存在方案争议时，**先提问确认**，禁止自行脑补架构。
   - 每个里程碑交付时必须实际执行 CMake 配置与编译，列出本次新增/修改的文件清单，并逐条汇报实机验收结果。

---

## 1. 强制安全红线（最高优先级，零容忍）

### 红线 1：零物理文件破坏与受控删除白名单
- **用户原始文件、文件夹、EXE、LNK（严格只读引用）**：
  - 磁贴仅保存目标路径字符串。删除磁贴盒子、移出内部图标或卸载本程序时，**绝对禁止**对用户原始路径调用任何删除、移动或重命名 API（禁止 `DeleteFileW`、`DeleteFileA`、`RemoveDirectoryW`、`SHFileOperationW`、`IFileOperation::DeleteItem`、`std::filesystem::remove`、`std::filesystem::remove_all`、`std::filesystem::rename`），且禁止通过 `ShellExecuteW` / PowerShell / CMD 间接执行删除或修改。
- **应用自有数据目录（唯一允许的写入与白名单删除区）**：
  - 数据目录判定逻辑：优先使用可执行文件同级 `data/` 目录（绿色便携模式）；启动时通过独占创建并立即删除临时权限探测文件（`.write_probe_<pid>.tmp`）检测写权限，若无写权限（如位于 `C:\Program Files\`），自动回退至 `%LOCALAPPDATA%\flex-tile\data\` 并写入 `INFO` 日志。
  - **允许写入对象**：`config.json`、`config.json.tmp`、`config.json.bak`、`config.json.corrupt`、`app.log`、`app.log.1`、`.write_probe_<pid>.tmp`、`fonts/*.ttf` / `fonts/*.otf` 副本。
  - **文件删除白名单**：仅允许删除本程序在自有数据目录内创建的以下文件：
    1. 启动目录写权限探测文件（`.write_probe_<pid>.tmp`）。
    2. 配置原子写入临时文件（`config.json.tmp`）及超限的旧轮转备份文件（`config.json.bak`）。
    3. 日志轮转文件（`app.log.1`）。
  - **删除前强制路径安全校验（严禁仅做字符串前缀比较）**：
    1. **完整路径规范化**：若目标已存在，通过 `GetFinalPathNameByHandleW` 获取真实规范路径；若检查尚不存在的目标路径，先解析其父目录的规范真实路径，再严格校验末尾文件名不含路径分隔符与 `..`。
    2. **目录分隔符边界强制检查**：规范化后的应用数据目录路径必须以反斜杠 `\` 结尾后再进行前缀匹配（防止 `C:\app\data_evil\x` 绕过 `C:\app\data` 校验）。
    3. **重解析点、符号链接与目录联接拦截**：检查路径组件属性，若目标本身为 `FILE_ATTRIBUTE_REPARSE_POINT`（符号链接、目录联接 Junction 或挂载点）或解析后的真实物理路径跳出数据目录边界，**立即拒绝删除并记录 `ERROR` 日志**。
- **注册表操作白名单**：
  - 仅允许在用户主动开启/关闭“开机自启”时，读写或删除本程序自身在 `HKCU\Software\Microsoft\Windows\CurrentVersion\Run` 下创建的唯一键值（键名 `flex-tile`），绝对禁止触碰其他程序的注册表项。

### 红线 2：零进程注入、零 `SetParent` 与零全局钩子
- 严禁向 `explorer.exe` 或其他系统进程注入 DLL。
- 严禁调用 `SetParent` 将磁贴强行挂载为 `WorkerW` / `Progman` 子窗口（防止 Windows 11 24H2/25H2 及后续更新重构桌面窗口树导致崩溃或消失）。
- 严禁使用 `SetWindowsHookEx(WH_KEYBOARD_LL / WH_MOUSE_LL)` 安装全局键盘或鼠标钩子，避免触发安全软件误报。
- 严禁调用 `SetWindowCompositionAttribute` 等未公开 Windows 内部 API。

### 红线 3：严格 RAII、线程安全与异步图标超时语义
- **UI 线程零阻塞**：UI 线程**绝不同步等待** Shell 图标提取（`SHGetFileInfoW` / `IImageList`）。图标请求投递至后台工作队列后，UI 立即渲染占位/默认图标。
- **任务版本号与过期丢弃**：每次图标提取请求绑定单调递增的 `taskId`（版本号）；若后台任务超过超时阈值（如网络/离线路径 `1500ms`），UI 保持默认/失效占位图标；当慢速后台任务最终返回时，对比 `taskId` 与当前期望版本，**过期结果直接丢弃**（并由 RAII 立即释放其持有的 `HICON`）。
- **严禁强制终止线程**：**绝对禁止**调用 `TerminateThread` 或强杀可能阻塞在 Windows Shell API 中的后台线程（防止破坏进程堆锁、Loader Lock 或 COM 状态）。如未来确有硬超时进程隔离需求，需另行架构评估，**严禁在 M2 擅自引入辅助子进程**。
- **零文件句柄锁与 RAII**：图标提取不得长期持有目标文件句柄，不得以独占方式打开用户文件；自有 `HICON` 转换为 `ID2D1Bitmap` 后必须立即调用 `DestroyIcon`，并与系统共享图像列表句柄严格区分。所有 COM/D3D11/DXGI/D2D1/DWrite/DComp 接口必须由 `Microsoft::WRL::ComPtr` 托管；Win32 `HANDLE`、`HICON`、`HWINEVENTHOOK`、`HMENU` 必须由 RAII 包装器成对释放。
- **COM 线程模型隔离**：UI 线程使用 `OleInitialize(nullptr)`（STA）初始化并配套 `OleUninitialize()`；后台工作线程独立调用 `CoInitializeEx(nullptr, COINIT_MULTITHREADED)` 并配套 `CoUninitialize()`，严禁跨线程裸传未封送 COM 指针。

### 红线 4：配置原子写入、防抖与损坏自愈
- 设置面板修改参数时**立即在内存中生效**，磁盘写入采用 **500ms 防抖（Debounce）** 并经由 `ConfigManager` 互斥锁串行化；程序正常退出前必须 Flush 所有待保存变更。
- **分场景原子写盘流程**：
  1. 在数据目录独占创建临时文件 `config.json.tmp` → 完整写入所有字节并校验写入长度 → 调用 `FlushFileBuffers` 落盘 → 重新解析验证 JSON 语法与 `ConfigSchema` 合法性。
  2. **分支 A（目标 `config.json` 已存在）**：调用 `ReplaceFileW(L"config.json", L"config.json.tmp", L"config.json.bak", REPLACEFILE_IGNORE_MERGE_ERRORS, nullptr, nullptr)` 完成原子替换并自动生成 `.bak` 备份。
  3. **分支 B（首次创建，`config.json` 不存在）**：调用 `MoveFileExW(L"config.json.tmp", L"config.json", MOVEFILE_WRITE_THROUGH)`（不带 `MOVEFILE_REPLACE_EXISTING` 防止覆盖并发写入）原子创建目标文件。
  4. **故障保护**：上述任意步骤失败，必须保留已有 `config.json` 完好无损、清理 `.tmp` 并记录包含 `GetLastError()` 的 `ERROR` 日志。
- **损坏自愈与日志**：启动时清理残留 `.tmp`；若 `config.json` 损坏或解析失败，自动重命名为 `config.json.corrupt` 并记录 `ERROR` 日志，优先尝试从 `config.json.bak` 恢复（记录 `WARNING`），若仍失败则生成默认配置（记录 `INFO`）并通过托盘提示用户，绝不崩溃。

### 红线 5：普通权限、完全离线与隐私保护
- 程序始终以普通用户权限（`asInvoker`）运行，不请求 UAC 提权（受 Windows UIPI 安全边界限制，管理员权限窗口无法向普通权限磁贴拖放文件，属预期系统边界）。
- 100% 离线运行，严禁任何网络请求、自动联网更新或遥测上报；本地日志严禁记录用户文件内容、密码或敏感路径以外的隐私数据。

---

## 2. 技术栈与核心架构锁定

### 2.1 编译环境与构建约束
- **工具链锁定**：**MSVC 2022 (`Visual Studio 17 2022`)**，**x64** 架构，**C++17** 标准，**Windows 11 SDK 10.0.22621.0 或更高版本**，CMake 构建（MinGW-w64 不作为阻塞性支持目标）。
- **编译标志强制要求**：启用 `UNICODE`、`_UNICODE`、`/utf-8`，连接为 `WIN32` GUI 子系统（无控制台黑框）。
- **明确链接库清单**（通过 `target_link_libraries` 组织）：
  `d3d11`, `dxgi`, `d2d1`, `dwrite`, `dcomp`, `dwmapi`, `shell32`, `shlwapi`, `ole32`, `user32`, `gdi32`, `comdlg32`, `advapi32`, `uuid`。
- **唯一第三方头文件依赖**：`third_party/nlohmann/json.hpp`。
- **DPI 感知**：`app.manifest` 声明 **Per-Monitor DPI Awareness V2**；所有配置坐标与控件尺寸以 **96 DPI 基准逻辑像素（dp）** 存储与计算，响应 `WM_DPICHANGED` 动态调整窗口尺寸并按目标 DPI 重新布局。

### 2.2 窗口架构与 `WM_MOUSEACTIVATE` 焦点状态机（一盒子一独立窗口）
- **窗口拓扑**：每个磁贴盒子对应一个独立的顶层无边框窗口（`TileWindow`）；空白桌面区域无遮挡窗口。
- **固定窗口样式**：`WS_POPUP` + 扩展样式 `WS_EX_TOOLWINDOW | WS_EX_NOREDIRECTIONBITMAP`（不出现在任务栏与 `Alt+Tab`，**不使用 `WS_EX_LAYERED`**，**不使用 `HWND_TOPMOST`**，**不设置 `WS_EX_NOACTIVATE`**）。
- **确定性焦点与收起状态机（拒绝全局钩子、持续轮询与跨应用 `SetCapture`）**：
  1. **收起态（Collapsed，含 Click 与 Hover 模式）**：
     - `WM_MOUSEACTIVATE` **一律返回 `MA_NOACTIVATE`**。保证拖动磁贴位置（仅在鼠标左键按下拖动期间临时局部捕获，抬起立即 `ReleaseCapture`）、鼠标悬停或直接点击 `2x1` 快捷图标启动程序时，**绝不抢占**当前前台应用/游戏焦点。
  2. **Click 模式首次点击展开（合法前景激活路径）**：
     - 当用户左键点击收起态磁贴（移动距离小于系统拖拽阈值 `SM_CXDRAG` 且非 `2x1` 直接启动区）时，在 `WM_LBUTTONUP` 中将状态切换为 `Expanded`。
     - 因该窗口线程刚接收到真实用户鼠标输入，Windows 允许其合法获取前台权限；状态切换后立即调用 `SetForegroundWindow(hwnd)` 与 `SetFocus(hwnd)`（若极端情况下 `GetForegroundWindow() != hwnd` 激活失败，记录 `WARNING` 日志，用户仍可通过显式 `×` 按钮收起）。
  3. **Click 模式展开态（Expanded）**：
     - 窗口内部点击：`WM_MOUSEACTIVATE` 返回 `MA_ACTIVATE`，保持焦点。
     - 点击外部普通窗口或桌面：Windows 投递 `WM_ACTIVATE`（`LOWORD(wParam) == WA_INACTIVE`），窗口立即收起（`Expanded -> Collapsed`）。
     - 键盘 `ESC`：在 `WM_KEYDOWN (VK_ESCAPE)` 中立即收起。
  4. **Hover 模式展开态（Expanded）**：
     - 悬停触发展开时**不调用 `SetForegroundWindow`**，且 `WM_MOUSEACTIVATE` **始终返回 `MA_NOACTIVATE`**，完全不抢占前台焦点。
     - 面板内部点击交互：由于 `MA_NOACTIVATE` 不吞噬鼠标点击消息，用户点击内部图标启动程序、滚动列表或点击 `×` 按钮均可正常响应。
     - 收起触发：完全由 `TrackMouseEvent (TME_LEAVE)` + `250ms` 延迟定时器驱动（或点击标题栏 `×` 按钮）。
  5. **显式兜底与已知系统边界**：
     - 展开态面板标题栏右上角始终绘制显式关闭按钮 `×`。
     - 已知边界：Click 展开模式下若点击外部同样不激活的第三方浮窗（`WS_EX_NOACTIVATE`），不会触发 `WA_INACTIVE`；Hover 模式下因未抢占键盘焦点，不响应全局 `ESC`。此为公开 Win32 API 下的已知边界，绝不为此引入全局钩子或外部 `SetCapture`。

### 2.3 唯一图形合成主路径与共享设备架构
- **全局共享图形上下文（`GraphicsContext` 单例）**：
  - 统一创建并全局共享 1 套：`ID3D11Device` / `ID3D11DeviceContext`、`IDXGIDevice`、`ID2D1Factory1`、`ID2D1Device`、`IDWriteFactory5`、`IDCompositionDevice`。
  - 统一处理 GPU 设备丢失（捕获 `DXGI_ERROR_DEVICE_REMOVED` / `DXGI_ERROR_DEVICE_RESET`），触发后按顺序释放并重建共享设备及所有 `TileWindow` 的私有渲染资源与图标位图缓存。
- **窗口私有渲染资源（每个 `TileWindow` 独立持有）**：
  - 1 个 `IDXGISwapChain1`（通过 `IDXGIFactory2::CreateSwapChainForComposition` 创建，格式 `DXGI_FORMAT_B8G8R8A8_UNORM`，Alpha 模式 `DXGI_ALPHA_MODE_PREMULTIPLIED`）。
  - 1 个 `ID2D1DeviceContext`（从全局 `ID2D1Device` 创建，渲染目标绑定 SwapChain BackBuffer，指定 `D2D1_ALPHA_MODE_PREMULTIPLIED`）。
  - 1 个 `IDCompositionTarget`（绑定 HWND）与 1 个 `IDCompositionVisual`（绑定 SwapChain，提交 `Commit()`）。
- **透明圆角与 `glass` 毛玻璃降级规则**：
  - 每帧开始必须用 `D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f)` 清除背景，确保圆角外部区域真正透明无黑边。
  - `glass` 材质：在 Windows 11 Build 22621+ 上可尝试官方 `DwmSetWindowAttribute(DWMWA_SYSTEMBACKDROP_TYPE, DWMSBT_TRANSIENTWINDOW)` + `DWMWA_WINDOW_CORNER_PREFERENCE`；**M1 必须实机验证自定义圆角（如 `99dp` 胶囊与 `18dp` 卡片）外部是否存在矩形毛玻璃残留**。若 DWM 系统材质与自定义圆角透明区域不兼容（出现圆角外矩形残留）或系统不支持，**优先保证任意圆角与透明边缘纯净**，自动降级为 **Direct2D 自绘磨砂半透明效果**（半透明底色 + 顶部微高光渐变 + 1dp 内高光描边）。未经实机验证的兼容性不得写成已保证行为。

### 2.4 桌面层级管理、单实例与日志系统
- **三层职责分离**：
  - `TileWindow`：自身渲染、动画、输入与非激活交互。
  - `DesktopManager`：单实例通信、`RegisterHotKey` 全局热键、系统托盘、`TaskbarCreated` 恢复、`WinEventHook` 桌面状态辅助监控。
  - `ShellHelper` / `IconCache`：OLE 拖放、后台异步图标提取与缓存、`ShellExecuteW` 启动与定位。
- **桌面层级与 `Win+D` 策略（尽力而为，实测记录）**：
  - 通过 `WM_WINDOWPOSCHANGING` 维持独立窗口的底层非置顶 Z-Order；使用进程外 `SetWinEventHook` 监听 `EVENT_SYSTEM_FOREGROUND` 与 `EVENT_SYSTEM_MINIMIZESTART` 作为辅助桌面状态信号（辅以前台窗口类名 `Progman`/`WorkerW` 判断，明确其并非 `Win+D` 专属接口）。
  - 绝不把 `Win+M` 误判为 `Win+D`，绝不反复强抢 Z-Order，绝不抢占全屏游戏焦点。
  - 虚拟桌面策略：MVP 阶段仅在程序启动所在的当前虚拟桌面显示。
  - Explorer 崩溃恢复：监听 `RegisterWindowMessageW(L"TaskbarCreated")`，收到后自动重建系统托盘图标并重新校正磁贴可见性与 Z-Order。
- **单实例启动完整流程**：
  - 首个实例创建命名互斥锁（`Local\flex-tile_SingleInstance_Mutex`）并注册自定义窗口消息（`RegisterWindowMessageW(L"flex-tile_ActivateInstance")`）。
  - 二次启动检测到 `ERROR_ALREADY_EXISTS` 时，不创建第二套 UI 与托盘图标，向已有实例消息窗口发送该自定义消息后立即正常退出。
  - 已有实例收到消息后恢复/显示所有磁贴（若 `SettingsDialog` 已打开则将其带至前台）。
- **本地日志系统（`src/utils/Logger.h/.cpp`）**：
  - 写入当前有效数据目录下的 `app.log`，单文件上限 `1MB`，超限自动轮转为 `app.log.1`（覆盖旧轮转文件）。
  - 支持 `INFO`、`WARNING`、`ERROR` 级别；关键 Win32 / HRESULT / COM API 失败必须记录错误码；日志模块自身异常绝不得导致主程序崩溃。

### 2.5 OLE 拖放统一规范（仅使用 `IDropTarget`）
- 正式产品**仅使用 OLE `IDropTarget`**（不再实现或混用 `WM_DROPFILES`）。
- 窗口创建后调用 `RegisterDragDrop`，窗口销毁前必须成对调用 `RevokeDragDrop` 并释放 COM 对象。
- 拖放限制与规范：单次拖入上限 **200 个项目**（超限时仅处理前 200 项并通过托盘/提示告知用户）；统一解析文件、文件夹、`.exe`、`.lnk`；拖入路径先规范化（去除冗余斜杠、统一盘符大小写用于去重），同一磁贴内重复目标路径自动去重。

### 2.6 完整工程目录规划（按里程碑渐进创建）
```text
flex-tile/
├── CMakeLists.txt
├── AGENTS.md
├── app.manifest                    # 声明 Per-Monitor DPI V2
├── docs/                           # HTML 视觉原型 (complete_desktop_tile_prototype.html)
├── third_party/
│   └── nlohmann/json.hpp
└── src/
    ├── main.cpp                    # [M1] 单实例互斥与 IPC、OleInitialize、消息循环
    ├── core/
    │   ├── ConfigSchema.h/.cpp     # [M1] schemaVersion=1 校验、默认值与迁移
    │   ├── ConfigManager.h/.cpp    # [M1] 权限探测与回退、500ms 防抖、分场景原子写入、.bak 恢复
    │   ├── DesktopManager.h/.cpp   # [M1] 托盘、RegisterHotKey、TaskbarCreated、桌面状态监控
    │   └── MonitorManager.h/.cpp   # [M1基础 / M3多屏DPI] 显示器稳定标识、工作区、越界归位
    ├── graphics/
    │   └── GraphicsContext.h/.cpp  # [M1] 全局共享 D3D11/DXGI/D2D1/DWrite/DComp 及设备丢失恢复
    ├── ui/
    │   ├── TileWindow.h/.cpp       # [M1静态合成原型 / M2完整形态动画 / M3拖拽磁吸] 独立磁贴窗口
    │   ├── SettingsDialog.h/.cpp   # [M4] 按需创建的独立后台设置窗口（关闭即 DestroyWindow）
    │   └── FontLoader.h/.cpp       # [M5] IDWriteFactory5 自定义字体集验证与离线加载
    ├── shell/
    │   ├── ShellHelper.h/.cpp      # [M2启动定位 / M3 OLE IDropTarget] Shell 交互
    │   └── IconCache.h/.cpp        # [M2] 后台异步图标提取（taskId 版本控制与超时）、D2D 位图缓存
    └── utils/
        ├── RaiiWrappers.h          # [M1] HANDLE / HICON / WinEventHook / ComPtr 托管
        ├── PathUtils.h/.cpp        # [M1] Unicode 规范化、重解析点拦截、白名单目录防穿越校验
        └── Logger.h/.cpp           # [M1] 本地 app.log 1MB 轮转日志