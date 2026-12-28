# Animals_Autofish
面向《Party Animals》钓鱼玩法的 Windows 桌面自动化工具。当前主线为**原生 C#/XAML 前端 + C++20 无窗口引擎**，两者通过本地回环 HTTP 通信。

- **前端**：WinUI 3 / Windows App SDK，C# + XAML，按微软官方 WinUI-Gallery 基准构建（非网页套壳）；框架依赖 .NET，运行需要 **.NET 10 Runtime (x64)**
- **引擎**：C++20，Win32 / GDI+ / ONNX Runtime OCR / 低级键盘钩子 / 分层置顶覆盖层
- **通信**：`http://127.0.0.1:5180`（可用 `AUTOFISH_ENGINE_PORT` 覆盖）

> 本仓库仅包含**源码、资源、构建/验证脚本与文档**，不含编译产物、第三方依赖二进制、OCR 模型或用户运行时数据。

---

## 界面预览

![主页总览](md_pic/Snipaste_2026-12-24_12-10-54.png)

---

## 功能

| 模块 | 说明 |
|---|---|
| 自动钓鱼 | 抛竿、咬钩判定（感叹号识别）、收线、张力区间控制、拾取、延长对话处理 |
| 中文 OCR | ONNX Runtime 加载 PaddleOCR `ch_PP-OCRv4` 检测/识别模型，识别系统提示、底部提示、延长对话等 |
| 屏幕顶部提示 | GDI+ 分层置顶卡片：站位提醒（3.2s 自动消失）、鱼桶满、鱼饵不足、脚本已停止、脚本提示（常驻，点击或按任意键关闭） |
| ROI 覆盖层 | 在游戏窗口客户区绘制 5 个识别区彩色描边框，点击穿透、跟随窗口移动/缩放 |
| 统计与日志 | 钓鱼统计、品质统计、实时概率、导出、运行日志（WARN/ERROR 分色）、历史记录 |
| 界面 | NavigationView 四页（主页/统计/控制台/设置）、Mica/Acrylic 材质、深浅主题、15 个 SettingsCard、ContentDialog 系列 |
| 控制 | 热键开始/停止、窗口检测、最小化开关、配置与偏好持久化 |

### 顶部提示场景

| 场景 | 触发 | 卡片行为 |
|---|---|---|
| 站位提醒「请正对背部」 | 脚本启动成功（HTTP `/api/control` 或热键） | 3.2s 自动消失，不装键盘钩子、不干扰游戏按键 |
| 鱼桶满了 / 鱼饵不足 | 引擎 `paused` 事件 | 常驻，点击或按任意键关闭 |
| 其它暂停 | 引擎 `paused` 事件 | 常驻 |
| 脚本已停止 | 引擎 `state == 已停止`（非 PAUSED） | 常驻，正文含「按 X 可以重新开始」 |
| 脚本提示 | 引擎 `error` 事件 | 常驻，正文为错误内容 |

暂停时 `Bot::is_alive()` 仍为 true（state=PAUSED），只有真正 STOPPED 才弹「脚本已停止」，与旧版判定一致。

---

## 架构

```
┌──────────────────────────────────────────────┐
│  Autofish.exe（原生启动器，检查 .NET 10 运行时）│
│  └─ AutofishApp.exe   C#/XAML · WinUI 3       │
│  MainWindow / Pages / Dialogs / Services      │
│  EngineClient: 启动引擎 + 1.5s 轮询 /api/state│
│  AppStore: 状态、配置、偏好、Toast             │
└───────────────────┬──────────────────────────┘
                    │ HTTP 127.0.0.1:5180（仅本地回环）
┌───────────────────▼──────────────────────────┐
│  AutofishEngine.exe   C++20 · 无窗口          │
│  Bot / Recognizer / OCR(ONNX) / InputCtl      │
│  Hotkeys / RoiOverlay / ToastOverlay / Logger │
│  ← 读取 config.json、models\*.onnx            │
└──────────────────────────────────────────────┘
```

主程序不内嵌引擎。`EngineClient.ResolveDataDir()` 按以下优先级确定数据目录，再启动 `DataDir\AutofishEngine.exe`：

1. 环境变量 `AUTOFISH_DATA_DIR`
2. 主程序同目录（存在 `AutofishEngine.exe` + `config.json`，或 `config.json` + `models\`）
3. 从 exe 目录逐级向上查找 `WinUI\dist`（开发态）
4. exe 目录可写则用之，否则 `%APPDATA%\PartyAnimalsFishingBot`

引擎 HTTP 接口（节选）：`GET /api/state`、`/api/ping`、`/api/toast`、`/api/roi/overlay`；`POST /api/config`、`/api/prefs`、`/api/control`（`start`/`stop`）、`/api/toast/test`、`/api/toast/hide`、`/api/refresh`、`/api/stats/export`、`/api/stats/clear`、`/api/logs/clear`、`/api/open-logs`。

---

## 目录结构

```
Animals_Autofish/
├─ README.md                    本文件
├─ LICENSE                      Apache-2.0
├─ .gitignore                   排除构建产物/二进制/运行时数据
├─ config.json                  默认配置模板（抛竿 900ms、热键 1/2、张力 0~21）
├─ Autofish/                    C#/XAML 前端
│  ├─ Autofish.csproj / app.manifest / build_native.ps1 / README.md
│  ├─ launcher/                launcher.cpp / build_launcher.ps1（检查 .NET 并拉起主程序）
│  ├─ App.xaml(.cs)            XamlControlsResources + 主题字典
│  ├─ MainWindow.xaml(.cs)     标题栏 + NavigationView + InfoBar
│  ├─ Pages/                   Home / Stats / Console / Settings（各 .xaml + .xaml.cs）
│  ├─ Dialogs/                 Tension / Roi / Hotkey / History（各 .xaml + .xaml.cs）
│  ├─ Models/StateModels.cs    默认值、ROI 定义、配色、AppPaths
│  ├─ Services/                EngineClient.cs / AppStore.cs
│  └─ Assets/                  icon.ico / extend_dialog.jpg / tension_bg.jpg
├─ WinUI/                       C++ 引擎
│  ├─ src/                     12 个 .cpp + 13 个 .h（Bot、Recognizer、OCR、输入、热键、
│  │                          ROI/Toast 覆盖层、配置、日志、JSON、Win32 工具）
│  ├─ engine/engine_main.cpp   引擎入口：HTTP 服务、事件分发、do_start/do_stop
│  └─ build_engine.ps1         引擎构建脚本
├─ installer/AutofishSetup.nsi  NSIS 安装包脚本（MUI2，当前用户安装，卸载保留用户数据）
└─ md_pic/                      README 界面截图
```

---

## 环境与依赖

| 依赖 | 版本 / 说明 |
|---|---|
| 操作系统 | Windows 10/11 x64 |
| MSVC | Visual Studio 2022，MSVC 14.44.35207，C++20，`/MT` |
| Windows SDK | 10.0.26100.0 |
| .NET | 构建：.NET 10 SDK，`net10.0-windows10.0.26100.0`，`RuntimeIdentifier=win-x64`，**框架依赖发布**（不打包运行时）；运行：目标机需安装 **.NET 10 Runtime (x64)** |
| NuGet（前端） | `Microsoft.WindowsAppSDK 2.7.2`、`Microsoft.Windows.CsWinRT 2.2.0`、`Microsoft.Windows.SDK.BuildTools 10.0.26100.4948`、`CommunityToolkit.WinUI.Controls.SettingsControls 8.3.261208` |
| ONNX Runtime | win-x64 原生包：需 `build\native\include\onnxruntime_cxx_api.h`、`runtimes\win-x64\native\onnxruntime.lib` 与 `onnxruntime.dll` |
| OCR 模型 | PaddleOCR `ch_PP-OCRv4_det_infer.onnx` + `ch_PP-OCRv4_rec_infer.onnx`（放到数据目录 `models\`） |
| VC 运行库 | `concrt140.dll`、`msvcp140*.dll`、`vcruntime140*.dll`（随 VC++ 运行库分发） |
| NSIS | 3.10，含 `MUI2.nsh` / `LogicLib.nsh` / `nsDialogs.nsh` / `FileFunc.nsh` |

> `WinUI/build_engine.ps1` 顶部 `MSVC`/`SDK`/`sdkVer` 为本机绝对路径，`$deps` 取 `../_deps`。换机器时按需修改这三个变量，并把 ONNX Runtime 原生包解到 `_deps/onnxruntime`。

---

## 构建

在仓库根目录执行（Windows PowerShell）：

```powershell
# 1) 编译 C++ 引擎 -> WinUI\dist\AutofishEngine.exe
powershell -ExecutionPolicy Bypass -File WinUI\build_engine.ps1

# 2) 发布 C# 前端（框架依赖 + 原生启动器）-> Autofish\publish\Autofish.exe + AutofishApp.exe 等
powershell -ExecutionPolicy Bypass -File Autofish\build_native.ps1
```

`build_native.ps1` 会清理 `bin/obj` 的 Release 输出、以 `--self-contained false` 发布到临时 `publish_stage_*`、调用 `launcher\build_launcher.ps1` 编译原生启动器 `Autofish.exe`、校验哈希后同步全部输出到 `publish\`（保留用户数据）；若旧文件被占用会改名为 `*.old` 而不是强行覆盖。发布输出是完整文件夹（含 XAML 的 `.xbf` / `.pri`、Windows App SDK 文件与原生启动器），不会再往 `%TEMP%\.net\` 解压运行时。

**组装 `installer/payload/`**（不入库）：把 `Autofish\publish\` 里的全部程序文件复制进 payload，**排除 `*.pdb`**，并确保不带入 `config.json` / `prefs.json` / `logs\` / `Screenshots\` / 自检日志；再并入：

```
AutofishEngine.exe               ← WinUI\dist\
onnxruntime.dll                  ← ONNX Runtime 原生包
concrt140.dll / msvcp140.dll / msvcp140_1.dll / msvcp140_2.dll /
msvcp140_atomic_wait.dll / msvcp140_codecvt_ids.dll /
vcruntime140.dll / vcruntime140_1.dll / vcruntime140_threads.dll
models\ch_PP-OCRv4_det_infer.onnx / models\ch_PP-OCRv4_rec_infer.onnx
```

（`Autofish.exe` 启动器、`AutofishApp.exe` 主程序、`Assets\`、XAML 资源与依赖 DLL 均已随 `publish\` 输出。）

**打包**：脚本内 `PAYLOAD` / `OUTFILE` 已改为可由命令行覆盖的宏（原工作目录脚本用的是绝对路径），因此任意机器都可构建：

```powershell
makensis /DPAYLOAD="<payload 绝对路径>" /DOUTFILE="<输出 exe 路径>" installer\AutofishSetup.nsi
```

安装包装到 `$LOCALAPPDATA\Autofish`、无需管理员权限；安装前会显示「快捷方式」页面，**创建桌面快捷方式**与**在开始菜单中显示**两项默认都不勾选，由用户手动选择。静默安装默认不创建快捷方式，可用 `/DESKTOPSHORTCUT` / `/STARTMENUSHORTCUT` 显式启用。卸载时显示「卸载选项」页面，**「保留用户数据（config.json、prefs.json、logs、Screenshots）」默认勾选**；取消勾选则卸载时一并删除（静默卸载可用 `/DELETEUSERDATA` 改为删除），默认保留 `config.json` / `prefs.json` / `logs\` / `Screenshots\`（传奇品质截图，仅在触发截图时创建）。

---

## 运行

1. 启动游戏并进入钓鱼地图；游戏需使用**无边框窗口**或**窗口化**模式，不能独占全屏。
2. 运行 `Autofish.exe`：这是原生启动器，**每次启动**都会检查本机是否安装 **.NET 10 Runtime (x64)**；没有则自动用默认浏览器打开 `https://dotnet.microsoft.com/download/dotnet/10.0` 供下载安装，已安装则拉起同目录 `AutofishApp.exe`（主程序自动拉起引擎并等待 `/api/ping` 就绪）。
3. 按热键或点击主页「开始」启动脚本，默认 `1` 开始 / `2` 停止、抛竿 900ms。

首次运行会在数据目录自动生成 `config.json` / `prefs.json` / `logs\`；仓库根目录的 `config.json` 只是默认模板，运行时不会写回它。

环境变量：

| 变量 | 用途 |
|---|---|
| `AUTOFISH_DATA_DIR` | 覆盖数据目录（配置/日志/模型所在处） |
| `AUTOFISH_ENGINE_PORT` | 覆盖本地 HTTP 端口（默认 5180） |
| `AUTOFISH_TEST_PAUSE` / `AUTOFISH_TEST_EMIT` / `AUTOFISH_TEST_FISH` | 仅测试钩子，模拟引擎事件用于自检 |
| `AUTOFISH_LAUNCHER_FORCE_MISSING` / `AUTOFISH_LAUNCHER_NO_BROWSER` | 仅启动器测试钩子：模拟缺少运行库 / 不打开浏览器（缺少时返回 42） |

---

## 验证

前端自检：`Autofish.exe --selftest=1`（配合隔离端口与 `AUTOFISH_DATA_DIR`，成功输出 `SELFTEST_OK`、exit 0）。

---

## 版本演进

| 阶段 | 文档章节 | 技术 | 状态 |
|---|---|---|---|
| Python 补丁版 | §1–9 | 改写 v4.1 exe 内 PYZ 字节码 + 重封 CArchive | 历史 |
| C++/WinRT 重写 | §10–13 | WinUI 3 单进程原生 | 历史（已清理） |
| Vue 网页套壳 | §14 | WebView2 + Node 桥接 | 弃用归档，不在本仓库 |
| C#/XAML 原生版 | §15 | WinUI-Gallery 基准 + 复用 C++ 引擎 | **当前主线** |

---

## 许可与声明

- 代码按 [Apache License 2.0](LICENSE) 开源。
- 本项目为 Windows 桌面自动化与 OCR / WinUI 技术的学习实践。游戏辅助工具可能违反游戏服务条款，请自行评估使用风险；作者不对账号或数据后果负责。
- 第三方组件（Windows App SDK、ONNX Runtime、PaddleOCR 模型、NSIS、VC++ 运行库）各自遵循其原始许可，本仓库不重新分发它们的二进制文件。
