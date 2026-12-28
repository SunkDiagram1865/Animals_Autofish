# Autofish · 原生 WinUI 3 版（按 WinUI-Gallery 官方基准重构）

对照微软官方 `WinUI-Gallery`（C#/XAML + WinUI 3 + Windows App SDK + CommunityToolkit）重写的原生桌面端，**不再使用网页套壳**（Vue/WebView2/Node 已弃用，仅归档在 `../WebUI`）。

## 环境（对齐官方基准）

| 项 | 值 |
|---|---|
| 目标框架 | `net10.0-windows10.0.26100.0`（本机 Windows SDK 26100；Gallery 用 22621） |
| UI | WinUI 3（C# + XAML，`UseWinUI=true`，`App.xaml` 加载 `XamlControlsResources`） |
| Windows App SDK | `2.7.2`（自包含，`WindowsPackageType=None`、`WindowsAppSDKSelfContained=true`） |
| .NET 运行时 | 框架依赖发布（`SelfContained=false`、非单文件）；目标机需安装 **.NET 10 Runtime (x64)** |
| 投影 / 构建工具 | `Microsoft.Windows.CsWinRT 2.2.0`、`Microsoft.Windows.SDK.BuildTools 10.0.26100.4948` |
| 社区工具包 | `CommunityToolkit.WinUI.Controls.SettingsControls 8.3.261208`（`SettingsCard` / `SettingsExpander`） |

## 控件（全部官方原生）

- 窗口：`MicaBackdrop` / `DesktopAcrylicBackdrop`（材质下拉实时切换）、`TitleBar`（图标/标题/副标题/运行状态胶囊/系统窗口按钮，`ExtendsContentIntoTitleBar + SetTitleBar`）
- 导航：`NavigationView`（主页 / 钓鱼统计 / 控制台 / 设置）+ `Frame` + 页面栈
- 页面：`ScrollViewer`、`StackPanel`、`Grid`、`Border` 卡片、`Button`（含 `AccentButtonStyle`）、`TextBlock`（`Inlines`）、`ListView` + `DataTemplate`（`x:Bind`）、`Image`
- 设置：`SettingsCard` × 15、`NumberBox`（Inline 步进、可键入）、`ComboBox`（窗口材质 / 外观主题）、`ToggleSwitch`、`Slider`、提示截图直接内联预览（`SettingsCard` + `Border` + `Image`，无折叠区）
- 反馈 / 弹窗：`ContentDialog`、`InfoBar`（Toast）、`ToolTip`；「指针范围」对话框在游戏截图（`Assets\tension_bg.jpg`）上用 `Canvas` 叠加青色高亮弧段与两个可拖动圆点（交互移植自旧版 v4.1 `ui/tension_editor`）

## 目录

```
Autofish/
├─ Autofish.csproj / app.manifest / build_native.ps1
├─ launcher/                    launcher.cpp / build_launcher.ps1（检查 .NET 10 运行时并拉起主程序）
├─ App.xaml(.cs)                XamlControlsResources + 品质/状态色 ThemeDictionaries
├─ MainWindow.xaml(.cs)         标题栏 + NavigationView + Frame + InfoBar + 窗口初始化
├─ Pages/
│  ├─ HomePage.xaml(.cs)        开始/停止、检测窗口、识别框、游戏窗口、最近钓到+概率、KPI、品质统计
│  ├─ StatsPage.xaml(.cs)       摘要/实时概率/表格/导出/打开日志文件夹
│  ├─ ConsolePage.xaml(.cs)     运行日志（WARN/ERROR 分色、自动滚底）/打开文件夹/清空
│  └─ SettingsPage.xaml(.cs)    6 组设置（参数/张力/窗口行为/快捷键/时间延续/识别区域；材质与主题均为 ComboBox，提示截图内联预览）
├─ Dialogs/                     TensionDialog / RoiDialog / HotkeyDialog（ContentDialog）
│                               RoiDialog 打开时在游戏窗口上显示彩色描边识别框，改数值实时刷新，关闭收起
├─ Models/StateModels.cs        默认值、ROI 定义、JSON 读取、配色、AppPaths
├─ Services/
│  ├─ EngineClient.cs           与 AutofishEngine.exe（127.0.0.1:5180）通信 / 自动启停引擎
│  └─ AppStore.cs               1.5s 轮询 /api/state，保存配置与偏好，Toast/最小化事件
├─ Assets/                      icon.ico、extend_dialog.jpg
├─ screenshots/                 界面核验截图
└─ publish/                     发布输出：Autofish.exe（原生启动器）+ AutofishApp.exe（主程序）+ 依赖/Assets/XBF/PRI
```

## 运行与数据

- 运行 `publish\Autofish.exe`：这是原生启动器，**每次启动**都会检查本机是否安装 .NET 10 Runtime (x64)，缺少时自动打开微软下载页；存在时启动同目录 `AutofishApp.exe` 并等待其退出。
- 数据目录解析：`AUTOFISH_DATA_DIR` → exe 同目录（含引擎）→ 从 exe 目录逐级向上找 `WinUI\dist`（存在 `config.json` 或 `AutofishEngine.exe`）。
- 自动拉起/复用 `WinUI\dist\AutofishEngine.exe`（真实 Bot / OCR / 热键 / 统计后端），退出时结束自己启动的引擎。
- 与旧桌面版共用 `WinUI\dist` 下的 `config.json`、`prefs.json`、`logs\`、`models\`、`onnxruntime.dll`。

## 重新构建

```powershell
powershell -ExecutionPolicy Bypass -File build_native.ps1
```

脚本会以框架依赖（`--self-contained false`、非单文件）方式发布 Release 输出，编译 `launcher\launcher.cpp` 为 `publish\Autofish.exe`，并把全部输出文件（含 `Assets\`、XAML `.xbf`/`.pri`）同步到 `publish\`。

## 验收入口（隐藏桌面可用）

- `--selftest=1`：依次访问四页、滚动设置页、打开关闭三个对话框、验证提示截图加载、配置写回、主题切换、Toast，写入 `autofish_selftest.log`（exe 同目录）后退出。
- `--goto=home|stats|console|settings`：启动后切到指定页面。
- `--theme=light|dark`：强制指定主题（仅显示，不写盘）。
- `--dialog=tension|roi|hotkey`：启动后在设置页打开对应对话框（配 `--goto=settings`）。
