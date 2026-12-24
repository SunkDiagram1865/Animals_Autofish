# Animals_Autofish
面向《Party Animals》钓鱼玩法的 Windows 桌面自动化工具。当前主线为**原生 C#/XAML 前端 + C++20 无窗口引擎**，两者通过本地回环 HTTP 通信。

- **前端**：WinUI 3 / Windows App SDK，C# + XAML，按微软官方 WinUI-Gallery 基准构建（非网页套壳）
- **引擎**：C++20，Win32 / GDI+ / ONNX Runtime OCR / 低级键盘钩子 / 分层置顶覆盖层
- **通信**：`http://127.0.0.1:5180`（可用 `AUTOFISH_ENGINE_PORT` 覆盖）
- **版本**：1.1.2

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
│  Autofish.exe   C#/XAML · WinUI 3             │
│  MainWindow / Pages / Dialogs / Services      │
│  EngineClient: 启动引擎 + 1.5s 轮询 /api/state│
│  AppStore: 状态、配置、偏好、Toast             │
└───────────────────┬──────────────────────────┘
                    │ HTTP 127.0.0.1:5180（仅本地回环）
┌───────────────────▼──────────────────────────┐
│  AutofishEngine.exe   C++20 · 无窗口          │
│  Bot / Recognizer / OCR(ONNX) / InputCtl      │
│  Hotkeys / RoiOverlay / ToastOverlay / Logger │
│  ← 读取 config.json、models\*.onnx、assets    │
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
│  ├─ App.xaml(.cs)            XamlControlsResources + 主题字典
│  ├─ MainWindow.xaml(.cs)     标题栏 + NavigationView + InfoBar
│  ├─ Pages/                   Home / Stats / Console / Settings（各 .xaml + .xaml.cs）
│  ├─ Dialogs/                 Tension / Roi / Hotkey / History（各 .xaml + .xaml.cs）
│  ├─ Models/StateModels.cs    默认值、ROI 定义、配色、AppPaths
│  ├─ Services/                EngineClient.cs / AppStore.cs
│  └─ Assets/                  icon.ico / extend_dialog.jpg / tension_bg.jpg
├─ WinUI/                       C++ 引擎
│  ├─ src/                     13 个 .cpp + 13 个 .h（Bot、Recognizer、OCR、输入、热键、
│  │                          ROI/Toast 覆盖层、配置、日志、JSON、Win32 工具）
│  │                          main.cpp 为旧单进程 WinUI 版，当前不参与引擎构建
│  ├─ engine/engine_main.cpp   引擎入口：HTTP 服务、事件分发、do_start/do_stop
│  ├─ assets/                  图标、站位示意图、自检样本图
│  ├─ app.manifest / app.rc    历史单进程版资源
│  ├─ build_engine.ps1         当前引擎构建脚本
│  └─ build.ps1                历史单进程版构建脚本
├─ installer/AutofishSetup.nsi  NSIS 安装包脚本（MUI2，当前用户安装，卸载保留用户数据）
├─ tools/
│  ├─ hidden_run.py             隐藏桌面运行器（不打扰当前桌面）
│  └─ probe/                    7 个隐藏桌面验证探针（toast / ROI / 端到端链路）
└─ md_pic/                      README 界面截图
```

---

## 环境与依赖

| 依赖 | 版本 / 说明 |
|---|---|
| 操作系统 | Windows 10/11 x64 |
| MSVC | Visual Studio 2022，MSVC 14.44.35207，C++20，`/MT` |
| Windows SDK | 10.0.26100.0 |
| .NET | .NET 10 SDK，`net10.0-windows10.0.26100.0`，`RuntimeIdentifier=win-x64`，自包含单文件发布 |
| NuGet（前端） | `Microsoft.WindowsAppSDK 2.7.2`、`Microsoft.Windows.CsWinRT 2.2.0`、`Microsoft.Windows.SDK.BuildTools 10.0.26100.4948`、`CommunityToolkit.WinUI.Controls.SettingsControls 8.3.261208` |
| ONNX Runtime | win-x64 原生包：需 `build\native\include\onnxruntime_cxx_api.h`、`runtimes\win-x64\native\onnxruntime.lib` 与 `onnxruntime.dll` |
| OCR 模型 | PaddleOCR `ch_PP-OCRv4_det_infer.onnx` + `ch_PP-OCRv4_rec_infer.onnx`（放到数据目录 `models\`） |
| VC 运行库 | `concrt140.dll`、`msvcp140*.dll`、`vcruntime140*.dll`（随 VC++ 运行库分发） |
| NSIS | 3.10，含 `MUI2.nsh` / `LogicLib.nsh` |
| Python 3 | 仅用于 `tools/` 下的验证脚本 |

> `WinUI/build_engine.ps1` 顶部 `MSVC`/`SDK`/`sdkVer` 为本机绝对路径，`$deps` 取 `../_deps`。换机器时按需修改这三个变量，并把 ONNX Runtime 原生包解到 `_deps/onnxruntime`。

---

## 构建

在仓库根目录执行（Windows PowerShell）：

```powershell
# 1) 编译 C++ 引擎 -> WinUI\dist\AutofishEngine.exe
powershell -ExecutionPolicy Bypass -File WinUI\build_engine.ps1

# 2) 发布 C# 前端 -> Autofish\publish\Autofish.exe（自包含单文件，约 94.5 MB）
powershell -ExecutionPolicy Bypass -File Autofish\build_native.ps1
```

`build_native.ps1` 会清理 `bin/obj` 的 Release 输出、发布到临时 `publish_stage_*`、校验哈希后再替换 `publish\Autofish.exe`；若旧 exe 正在运行会改名为 `Autofish.old.exe` 而不是强行覆盖。

**组装 `installer/payload/`**（17 个文件，不入库）：

```
Autofish.exe                     ← Autofish\publish\
AutofishEngine.exe               ← WinUI\dist\
onnxruntime.dll                  ← ONNX Runtime 原生包
concrt140.dll / msvcp140.dll / msvcp140_1.dll / msvcp140_2.dll /
msvcp140_atomic_wait.dll / msvcp140_codecvt_ids.dll /
vcruntime140.dll / vcruntime140_1.dll / vcruntime140_threads.dll
Assets\icon.ico / Assets\tension_bg.jpg / Assets\extend_dialog.jpg
models\ch_PP-OCRv4_det_infer.onnx / models\ch_PP-OCRv4_rec_infer.onnx
```

**打包**：脚本内 `PAYLOAD` / `OUTFILE` 已改为可由命令行覆盖的宏（原工作目录脚本用的是绝对路径），因此任意机器都可构建：

```powershell
makensis /DPAYLOAD="<payload 绝对路径>" /DOUTFILE="<输出 exe 路径>" installer\AutofishSetup.nsi
```

安装包装到 `$LOCALAPPDATA\Autofish`、无需管理员权限；安装后生成 `uninstall.exe`（共 18 个文件）。卸载只删除程序文件，**保留** `config.json` / `prefs.json` / `logs\` / `Screenshots\`（传奇品质截图，仅在触发截图时创建）。

---

## 运行

1. 启动游戏并进入钓鱼地图；游戏需使用**无边框窗口**或**窗口化**模式，不能独占全屏。
2. 运行 `Autofish.exe`；主程序自动拉起引擎并等待 `/api/ping` 就绪。
3. 按热键或点击主页「开始」启动脚本，默认 `1` 开始 / `2` 停止、抛竿 900ms。

首次运行会在数据目录自动生成 `config.json` / `prefs.json` / `logs\`；仓库根目录的 `config.json` 只是默认模板，运行时不会写回它。

环境变量：

| 变量 | 用途 |
|---|---|
| `AUTOFISH_DATA_DIR` | 覆盖数据目录（配置/日志/模型所在处） |
| `AUTOFISH_ENGINE_PORT` | 覆盖本地 HTTP 端口（默认 5180） |
| `AUTOFISH_TEST_PAUSE` / `AUTOFISH_TEST_EMIT` / `AUTOFISH_TEST_FISH` | 仅测试钩子，模拟引擎事件用于自检 |

---

## 验证

所有 GUI 验证走**隐藏桌面**（`CreateDesktopW` + `SetThreadDesktop` + `lpDesktop` 启动进程 + 隔离端口），不打扰当前桌面；脚本位于 `tools/`：

```powershell
# 全场景顶部提示（6 场景：自动消失/常驻/点击与接口关闭）
python tools\probe\toast_all_verify.py "<AutofishEngine.exe 路径>" "<截图路径>"

# 真实事件链路（bot emit -> 回调 -> 卡片）
python tools\probe\toast_emit_verify.py "<AutofishEngine.exe 路径>" stop
python tools\probe\toast_emit_verify.py "<AutofishEngine.exe 路径>" error

# 主程序端到端：启动 Autofish.exe，确认它拉起新引擎且提示生效
python tools\probe\e2e_main_toast_verify.py "<Autofish.exe 路径>"

# 其余：toast_verify.py / roi_overlay_verify.py / roi_button_e2e.py / dialog_pos.py
```

前端自检：`Autofish.exe --selftest=1`（配合隔离端口与 `AUTOFISH_DATA_DIR`，成功输出 `SELFTEST_OK`、exit 0）。

---

## 版本演进

| 阶段 | 文档章节 | 技术 | 状态 |
|---|---|---|---|
| Python 补丁版 | §1–9 | 改写 v4.1 exe 内 PYZ 字节码 + 重封 CArchive | 历史 |
| C++/WinRT 重写 | §10–13 | WinUI 3 单进程原生（`WinUI/src/main.cpp`） | 历史参考，源码保留 |
| Vue 网页套壳 | §14 | WebView2 + Node 桥接 | 弃用归档，不在本仓库 |
| C#/XAML 原生版 | §15 | WinUI-Gallery 基准 + 复用 C++ 引擎 | **当前主线** |

最近一轮（§15.39）补齐了「开始 / 结束 / 错误」三类顶部提示，与 §15.38 已恢复的鱼桶满/鱼饵不足共同覆盖旧版全部产品场景。

---

## 许可与声明

- 代码按 [Apache License 2.0](LICENSE) 开源。
- 本项目为 Windows 桌面自动化与 OCR / WinUI 技术的学习实践。游戏辅助工具可能违反游戏服务条款，请自行评估使用风险；作者不对账号或数据后果负责。
- 第三方组件（Windows App SDK、ONNX Runtime、PaddleOCR 模型、NSIS、VC++ 运行库）各自遵循其原始许可，本仓库不重新分发它们的二进制文件。
