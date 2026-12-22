# v1.1.1
猛兽派对自动钓鱼 · 补丁版（v1.1 的缺陷修复）。当前主线为**原生 C#/XAML 前端（WinUI 3）+ C++20 无窗口引擎**，二者通过本地回环 HTTP 通信。安装包版本号为 `1.1.1`。

## 🩹 本版修复
1. **收竿偶发失效**：识别到感叹号并点击后，约 10%~20% 的情况不收鱼竿、游戏仍停在「按住收线」提示。
   - 真实日志 `bot_20261222.log` 共 66 次「检测到感叹号」，其中 **14 次（21%）**在 1.5 秒后走到「没看到张力条，判定没有真的上钩」被放弃。
   - 根因：`input_ctl.cpp` 的鼠标注入（`SendInput`）发一次且忽略返回值，丢一次输入就没有补救；`do_reel()` 在 1.5 秒未看到张力条时直接松开回到抛竿，没有补发机会。
   - 修复：注入检查返回值并有限次重试；收竿 1.5 秒未生效时**补发一次长按收竿再观察**，不再直接判死，并写下可观测日志「补发一次长按收竿再观察」。
2. **控制台默认停在最底部**：进入控制台或产生新日志时要手动往下翻。
   - 根因：`ConsolePage.xaml.cs` 在布局更新**之前**读取 `ScrollableHeight`，拿到的是旧值（首次为 0），`ChangeView` 滚不到底。
   - 修复：把滚动高度的求值移进 `DispatcherQueue` 回调、布局更新后再滚；查看历史记录仍回到顶部。
3. **恢复「钓到了什么鱼」的控制台输出**：v1.1 去掉鱼名里的 `★` 星标时把整条捕获日志也删了。
   - 修复：恢复 `bot.cpp` 的 `钓到了 <品质> <鱼名>（<重量> 千克）！` 日志行；星号剔除仍在 `recognizer.cpp` 中保留，统计写入与 `emit_stats` 不变。

> 其余识别、抛竿、张力控制、ROI 覆盖层、统计、小鱼干统计页与设置逻辑未改动。

## ✨ 功能
- **自动钓鱼**：抛竿、咬钩判定（感叹号识别）、收线、张力区间控制、拾取、延长对话处理
- **中文 OCR**：ONNX Runtime 加载 PaddleOCR `ch_PP-OCRv4` 检测/识别模型
- **屏幕顶部提示**：GDI+ 分层置顶卡片，覆盖站位提醒（3.2s 自动消失）、鱼桶满、鱼饵不足、脚本已停止、脚本提示
- **ROI 覆盖层**：游戏窗口上绘制 5 个识别区彩色描边框，点击穿透、跟随窗口移动/缩放
- **统计与日志**：钓鱼统计、品质统计、实时概率、导出、运行日志（WARN/ERROR 分色）、历史记录
- **小鱼干统计**：今日剩余额度、初始+卖出后 / 本次卖出所得两种互斥录入、整桶卖出横幅、卖完提示、一键清空、整桶卖出阈值（默认 20）
- **界面**：NavigationView 五页、Mica/Acrylic 材质、深浅主题、SettingsCard 与 ContentDialog 系列
- **控制**：热键开始/停止、窗口检测、最小化开关、配置与偏好持久化

## 🚀 安装
1. 下载 `Animals_Autofish_v1.1.1.exe`（自包含，无需管理员权限，装到 `%LOCALAPPDATA%\Autofish`）。
2. 运行后进入游戏钓鱼地图，游戏需使用**无边框窗口**或**窗口化**模式（不能独占全屏）。
3. 默认热键 `1` 开始 / `2` 停止、抛竿 900ms；设置里「整桶卖出阈值」默认 `20`。
> 首次运行会自动生成 `config.json` / `prefs.json` / `logs\`。卸载只删除程序文件、快捷方式与卸载注册表项，**用户数据保留**；装到只读目录时配置与日志自动落 `%APPDATA%\PartyAnimalsFishingBot`。
> 覆盖安装 v1.1 即可，配置、偏好与历史日志不受影响。

## 📦 产物校验
| 文件 | 大小（字节） | SHA-256 |
|---|---:|---|
| 安装包 `Animals_Autofish_v1.1.1.exe` | 110,262,105 | `d28eb1f7dffd6f887b3187d35e6d565cc3c0c62c49007de8717f1fd29eda32a2` |
| 主程序 `Autofish.exe`（含于安装包） | 97,064,854 | `455f6c72f73c7425b9ca829878ffbcf87e72f3c657ebaf95f846029070442f22` |
| 引擎 `AutofishEngine.exe`（含于安装包） | 641,536 | `3241c8bcacb917c5e13fd5f0d04423cdf862c2c5fff56ec911bdebc60dd25cc5` |
> 安装包内含 17 个运行必需文件（主程序、引擎、`onnxruntime.dll`、VC143 CRT 9 个 DLL、OCR 模型、Assets 3 个资源），**不含** `config.json`、`prefs.json`、`logs\`。完整记录见仓库 `docs/修改记录与交接文档.md` §15.43。
> 注：本版只升级打包层版本号——安装界面与卸载注册表 `DisplayVersion` 为 `1.1.1`，主程序文件 `ProductVersion` 与窗口标题栏仍为 `1.1.0 / V1.1`。

## ✅ 验证
- 静默安装 `/S /D=<目录>` → 18 个文件、无配置/日志、注册表 `DisplayVersion=1.1.1`、models 2 个齐全。
- 安装后 `--selftest=1`（隔离端口 + 隐藏桌面）→ `exit_code=0`、`SELFTEST_OK`、`toast_open=True`、`stats_no_flicker rebuilds=0`，默认 `900 / 热键 1、2`，无残留进程。
- 静默卸载 `/S` → 程序文件、快捷方式、卸载注册表项全清，6 个用户数据文件保留。
- 修复验证：新引擎产物含「补发一次长按收竿再观察」与「钓到了…！」日志行（旧引擎缺失）；旧/新主程序灌入多行日志对比，旧版停顶部、新版停在最后一行且滚动条靠底。

## 🛠 从源码构建
依赖 MSVC 14.44 / Windows SDK 10.0.26100 / .NET 10 / ONNX Runtime（win-x64 开发包）/ NSIS 3.10，详见 [README](README.md)。
```powershell
powershell -ExecutionPolicy Bypass -File WinUI\build_engine.ps1
powershell -ExecutionPolicy Bypass -File Autofish\build_native.ps1
makensis /DPAYLOAD="<payload 路径>" /DOUTFILE="<输出 exe>" installer\AutofishSetup.nsi
```
> 本仓库使用 sha256 object format，直接跑 `build_native.ps1` 会被 MSBuild Git 任务以 `Unsupported repository extension 'objectformat'` 拒绝；改用 `dotnet publish -c Release -p:Platform=x64 -r win-x64 --self-contained true -p:EnableSourceControlManagerQueries=false` 绕过即可，无需修改仓库配置。

## 相关提交（均为英文 message）
`56a3163` 控制台滚动到底 · `461e943` 引擎注入重试/收竿补发/恢复捕获日志 · `a74f0ba` 安装包版本 1.1.1 · `597b4ad` 交接文档 §15.43
