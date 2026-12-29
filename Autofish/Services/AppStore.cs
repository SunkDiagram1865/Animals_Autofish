using System;
using System.Collections.Generic;
using System.Collections.ObjectModel;
using System.IO;
using System.Text;
using System.Text.Json.Nodes;
using System.Threading;
using System.Threading.Tasks;
using Autofish.Models;
using Microsoft.UI.Dispatching;

namespace Autofish.Services;

/// <summary>全局状态：轮询引擎 /api/state，供各页面刷新；封装所有对引擎的操作。</summary>
public sealed class AppStore
{
    public static AppStore Instance { get; } = new();

    public EngineClient Engine { get; } = new();

    public JsonObject Config { get; private set; } = new();
    public JsonObject Prefs { get; private set; } = new();

    public ObservableCollection<FishRow> FishRows { get; } = new();
    public int[] Counts { get; private set; } = new int[5];
    public int Total { get; private set; }
    public int Casts { get; private set; }
    public int Bites { get; private set; }
    public int Caught { get; private set; }
    public int Escaped { get; private set; }
    public int Extended { get; private set; }

    private List<string> _logLines = new();
    public IReadOnlyList<string> LogLines => _logLines;

    public bool Running { get; private set; }
    public bool RoiOverlayActive { get; private set; }
    public string StateText { get; private set; } = "未运行";
    public string GameWindow { get; private set; } = "未检测";
    public string DataDir => Engine.DataDir;
    public bool Offline { get; private set; } = true;
    public bool Initialized { get; private set; }

    public string ThemePref => JsonHelpers.GetString(Prefs, "theme", "");
    public string BackdropPref => JsonHelpers.GetString(Prefs, "backdrop", "mica");

    public event Action? Changed;
    public event Action<string, ToastKind>? ToastRequested;
    public event Action? MinimizeRequested;

    /// <summary>最小化请求次数（自检用，验证热键启动也会触发且只触发一次）。</summary>
    public int MinimizeRequestCount { get; private set; }

    private DispatcherQueue? _dq;
    private CancellationTokenSource? _cts;
    private int _polling;
    private readonly SemaphoreSlim _configSaveGate = new(1, 1);   // 配置保存按调用顺序串行提交

    // 热键启动检测：引擎热键只改 bot 状态，C# 靠轮询 running 的 false→true 边沿识别「启动」
    private bool _runningSampled;
    private bool _prevRunning;
    private bool _minimizeHandledThisRun;

    private AppStore()
    {
    }

    public void Attach(DispatcherQueue dq) => _dq = dq;

    public async Task InitializeAsync()
    {
        if (Initialized) return;
        Initialized = true;
        _cts = new CancellationTokenSource();

        var (ok, err) = await Engine.EnsureEngineAsync().ConfigureAwait(true);
        if (!ok)
        {
            Offline = true;
            ShowToast(err, ToastKind.Error, 5000);
            Notify();
            return;
        }

        Offline = false;
        await RefreshAsync().ConfigureAwait(true);
        _ = Task.Run(() => PollLoopAsync(_cts.Token));
    }

    private async Task PollLoopAsync(CancellationToken token)
    {
        while (!token.IsCancellationRequested)
        {
            try { await Task.Delay(1500, token).ConfigureAwait(false); }
            catch { break; }
            if (token.IsCancellationRequested) break;
            await RefreshAsync().ConfigureAwait(false);
        }
    }

    public async Task RefreshAsync()
    {
        if (Interlocked.Exchange(ref _polling, 1) == 1) return;
        try
        {
            var (ok, json, _) = await Engine.GetJsonAsync("/api/state").ConfigureAwait(false);
            if (!ok || json is not JsonObject root)
            {
                Offline = true;
                return;
            }
            ApplyState(root);
            Offline = false;
            Notify();
        }
        finally
        {
            Interlocked.Exchange(ref _polling, 0);
        }
    }

    private void ApplyState(JsonObject root)
    {
        if (root["config"] is JsonObject cfg) Config = (JsonObject)cfg.DeepClone();
        if (root["prefs"] is JsonObject prefs) Prefs = (JsonObject)prefs.DeepClone();

        if (root["stats"] is JsonObject st)
        {
            var rows = new List<FishRow>();
            if (st["rows"] is JsonArray arr)
            {
                foreach (var item in arr)
                {
                    if (item is JsonObject ro)
                    {
                        rows.Add(new FishRow
                        {
                            Time = JsonHelpers.GetString(ro, "time"),
                            Quality = JsonHelpers.GetString(ro, "quality"),
                            Name = JsonHelpers.GetString(ro, "name"),
                            Weight = JsonHelpers.GetDouble(ro, "weight")
                        });
                    }
                }
            }

            // 内容未变化就不重建集合，避免每 1.5s 列表闪烁
            bool same = rows.Count == FishRows.Count;
            if (same)
            {
                for (int i = 0; i < rows.Count; i++)
                {
                    var a = rows[i];
                    var b = FishRows[i];
                    if (a.Time != b.Time || a.Quality != b.Quality || a.Name != b.Name || Math.Abs(a.Weight - b.Weight) > 1e-9)
                    {
                        same = false;
                        break;
                    }
                }
            }
            if (!same)
            {
                FishRows.Clear();
                foreach (var r in rows) FishRows.Add(r);
            }

            Total = JsonHelpers.GetInt(st, "total", rows.Count);
            var counts = new int[5];
            if (st["counts"] is JsonArray ca)
            {
                for (int i = 0; i < 5 && i < ca.Count; i++) counts[i] = NodeToInt(ca[i]);
            }
            Counts = counts;
        }

        if (root["kpi"] is JsonObject kpi)
        {
            Casts = JsonHelpers.GetInt(kpi, "casts");
            Bites = JsonHelpers.GetInt(kpi, "bites");
            Caught = JsonHelpers.GetInt(kpi, "caught");
            Escaped = JsonHelpers.GetInt(kpi, "escaped");
            Extended = JsonHelpers.GetInt(kpi, "extended");
        }

        var lines = new List<string>();
        if (root["logLines"] is JsonArray la)
        {
            foreach (var l in la) lines.Add(l?.ToString() ?? "");
        }
        _logLines = lines;

        Running = JsonHelpers.GetBool(root, "running");
        RoiOverlayActive = JsonHelpers.GetBool(root, "roiOverlay");
        StateText = JsonHelpers.GetString(root, "state", "");
        GameWindow = JsonHelpers.GetString(root, "gameWindow", GameWindow);
        HandleRunningChange(Running);
    }

    /// <summary>
    /// 处理 running 状态：false→true 边沿（含按热键启动，引擎侧改状态、这里轮询发现）时，
    /// 若开启「开始时最小化窗口」则请求最小化。首次采样只记录不触发，避免程序刚启动就最小化。
    /// </summary>
    private void HandleRunningChange(bool nowRunning)
    {
        if (!_runningSampled)
        {
            _runningSampled = true;
            _prevRunning = nowRunning;
            return;
        }
        if (nowRunning && !_prevRunning && !_minimizeHandledThisRun &&
            JsonHelpers.GetBool(Prefs, "minimize_on_start"))
        {
            _minimizeHandledThisRun = true;
            RequestMinimize();
        }
        if (!nowRunning) _minimizeHandledThisRun = false;
        _prevRunning = nowRunning;
    }

    private void RequestMinimize()
    {
        MinimizeRequestCount++;
        MinimizeRequested?.Invoke();
    }

    /// <summary>自检辅助：模拟一次轮询得到的 running 值。</summary>
    public void TestHandleRunningChange(bool running) => HandleRunningChange(running);

    /// <summary>自检辅助：重置边沿采样状态。</summary>
    public void TestResetRunningEdge()
    {
        _runningSampled = false;
        _prevRunning = false;
        _minimizeHandledThisRun = false;
    }

    private static int NodeToInt(JsonNode? node)
    {
        if (node is JsonValue jv)
        {
            if (jv.TryGetValue<int>(out var i)) return i;
            if (jv.TryGetValue<double>(out var d)) return (int)Math.Round(d);
        }
        return 0;
    }

    // ============================ 操作 ============================

    public async Task SaveConfigAsync(JsonObject patch, bool toast = true)
    {
        if (Offline)
        {
            ShowToast("未连接到钓鱼引擎", ToastKind.Error, 2400);
            return;
        }
        // 快速连续修改（连点 NumberBox 步进等）时按调用顺序串行提交，
        // 避免多个 /api/config 并发到达引擎后乱序落盘，导致最终保存不是用户最后设的值。
        await _configSaveGate.WaitAsync().ConfigureAwait(true);
        try
        {
            var (ok, json, err) = await Engine.PostJsonAsync("/api/config", patch).ConfigureAwait(true);
            if (!ok)
            {
                ShowToast("保存失败：" + err, ToastKind.Error, 3200);
                return;
            }
            if (json is JsonObject o && o["config"] is JsonObject cfg) Config = (JsonObject)cfg.DeepClone();
            if (toast) ShowToast("设置已保存", ToastKind.Success, 1200);
            Notify();
        }
        finally
        {
            _configSaveGate.Release();
        }
    }

    public async Task SavePrefsAsync(JsonObject patch, bool toast = false)
    {
        if (Offline)
        {
            ShowToast("未连接到钓鱼引擎", ToastKind.Error, 2400);
            return;
        }
        var (ok, _, err) = await Engine.PostJsonAsync("/api/prefs", patch).ConfigureAwait(true);
        if (!ok)
        {
            ShowToast("偏好保存失败：" + err, ToastKind.Error, 3200);
            return;
        }
        if (Prefs is JsonObject copy)
        {
            var merged = (JsonObject)copy.DeepClone();
            foreach (var kv in patch) merged[kv.Key] = kv.Value?.DeepClone();
            Prefs = merged;
        }
        if (toast) ShowToast("设置已保存", ToastKind.Success, 1200);
        Notify();
    }

    public async Task ControlAsync(string action)
    {
        if (Offline)
        {
            ShowToast("未连接到钓鱼引擎，无法" + (action == "start" ? "开始" : "停止"), ToastKind.Error, 2600);
            return;
        }
        var patch = new JsonObject { ["action"] = action };
        var (ok, json, err) = await Engine.PostJsonAsync("/api/control", patch).ConfigureAwait(true);
        if (!ok)
        {
            ShowToast(err, ToastKind.Error, 3600);
            return;
        }
        if (json is JsonObject o)
        {
            Running = JsonHelpers.GetBool(o, "running", action == "start");
            StateText = JsonHelpers.GetString(o, "state", StateText);
        }
        ShowToast(action == "start" ? "已启动脚本" : "已停止脚本", ToastKind.Success, 1600);
        if (action == "start" && JsonHelpers.GetBool(Prefs, "minimize_on_start"))
        {
            // 按钮点击立即最小化；标记后，随后轮询发现 running 边沿不会重复触发
            _minimizeHandledThisRun = true;
            RequestMinimize();
        }
        await RefreshAsync().ConfigureAwait(true);
    }

    public async Task RefreshWindowsAsync()
    {
        if (Offline)
        {
            ShowToast("离线模式无法检测窗口", ToastKind.Info);
            return;
        }
        var (ok, json, err) = await Engine.PostJsonAsync("/api/refresh").ConfigureAwait(true);
        if (!ok)
        {
            ShowToast("检测失败：" + err, ToastKind.Error, 2800);
            return;
        }
        if (json is JsonObject o) GameWindow = JsonHelpers.GetString(o, "gameWindow", GameWindow);
        Notify();
        if (GameWindow.StartsWith("未检测")) ShowToast("未检测到游戏窗口", ToastKind.Info, 1800);
        else ShowToast("检测到：" + GameWindow, ToastKind.Success, 1800);
    }

    public async Task ExportStatsAsync()
    {
        if (Offline)
        {
            ShowToast("未连接到钓鱼引擎", ToastKind.Error);
            return;
        }
        var (ok, _, err) = await Engine.PostJsonAsync("/api/stats/export").ConfigureAwait(true);
        if (ok) ShowToast(@"钓鱼统计已写入 logs\fish_stats.log", ToastKind.Success, 2200);
        else ShowToast("导出失败：" + err, ToastKind.Error, 2800);
    }

    public async Task OpenLogsAsync()
    {
        if (Offline)
        {
            ShowToast("未连接到钓鱼引擎", ToastKind.Error);
            return;
        }
        var (ok, _, err) = await Engine.PostJsonAsync("/api/open-logs").ConfigureAwait(true);
        if (!ok) ShowToast("打开失败：" + err, ToastKind.Error, 2800);
    }

    public async Task ClearStatsAsync()
    {
        if (Offline)
        {
            ShowToast("未连接到钓鱼引擎", ToastKind.Error);
            return;
        }
        var (ok, _, err) = await Engine.PostJsonAsync("/api/stats/clear").ConfigureAwait(true);
        if (!ok)
        {
            ShowToast("清除失败：" + err, ToastKind.Error, 2800);
            return;
        }
        // 清除后强制刷新到归零：若恰好与 1.5s 轮询并发，RefreshAsync 会被 _polling 互斥跳过，
        // 上方 KPI 数值会滞留到下一次轮询；这里重试直到 state 归零（最多约 1.2s）。
        for (var i = 0; i < 6; i++)
        {
            await RefreshAsync().ConfigureAwait(true);
            int c = Counts[0] + Counts[1] + Counts[2] + Counts[3] + Counts[4];
            if (c == 0 && Casts == 0 && Bites == 0 && Caught == 0 && Escaped == 0 && Extended == 0) break;
            await Task.Delay(200).ConfigureAwait(true);
        }
        ShowToast("已清除全部统计", ToastKind.Info, 1400);
    }

    public void ClearRoiOverlayState() => RoiOverlayActive = false;

    /// <summary>
    /// 开启/关闭游戏窗口上的彩色识别框覆盖层（与旧版一致，点「识别框」「打开调试识别框」时显示）。
    /// 返回 (当前是否已显示, 提示信息)；没有游戏窗口时引擎会返回提示，并在游戏启动后自动显示。
    /// </summary>
    public async Task<(bool active, string message)> SetRoiOverlayAsync(bool enabled, JsonObject? roi = null)
    {
        if (Offline) return (false, "");
        var payload = new JsonObject { ["enabled"] = enabled };
        if (roi != null) payload["roi"] = roi.DeepClone();
        var (ok, json, err) = await Engine.PostJsonAsync("/api/roi/overlay", payload).ConfigureAwait(true);
        if (!ok) return (false, err);
        bool active = false;
        string msg = "";
        if (json is JsonObject o)
        {
            active = JsonHelpers.GetBool(o, "active");
            msg = JsonHelpers.GetString(o, "message", "");
        }
        RoiOverlayActive = active;
        return (active, msg);
    }

    /// <summary>
    /// 开启覆盖层并等待真正激活。引擎 POST /api/roi/overlay 返回的是 worker 上一轮的状态
    /// （首开必然 false），直接拿它判断会误报「未检测到游戏窗口」，因此这里轮询 GET 状态。
    /// </summary>
    public async Task<(bool active, string message)> EnableRoiOverlayAsync(int timeoutMs = 1500)
    {
        var (active, msg) = await SetRoiOverlayAsync(true).ConfigureAwait(true);
        if (active) return (true, msg);
        long start = Environment.TickCount64;
        while (Environment.TickCount64 - start < timeoutMs)
        {
            await Task.Delay(120).ConfigureAwait(true);
            var (a, w, h, _, _) = await GetRoiOverlayAsync().ConfigureAwait(true);
            if (a && w > 0 && h > 0) return (true, "");
        }
        return (false, msg);
    }

    /// <summary>读取游戏窗口覆盖层当前状态：窗口尺寸、是否已拖动、拖动后的最新 ROI（0~1）。</summary>
    public async Task<(bool active, int width, int height, bool edited, JsonObject roi)> GetRoiOverlayAsync()
    {
        if (Offline) return (false, 0, 0, false, new JsonObject());
        var (ok, json, _) = await Engine.GetJsonAsync("/api/roi/overlay").ConfigureAwait(true);
        if (!ok || json is not JsonObject o) return (false, 0, 0, false, new JsonObject());
        return (
            JsonHelpers.GetBool(o, "active"),
            JsonHelpers.GetInt(o, "width"),
            JsonHelpers.GetInt(o, "height"),
            JsonHelpers.GetBool(o, "edited"),
            o["roi"] is JsonObject ro ? (JsonObject)ro.DeepClone() : new JsonObject());
    }

    /// <summary>以归一化增量模拟拖动（自检/远程调试用；正常交互由覆盖层鼠标消息完成）。</summary>
    public async Task<bool> DragRoiOverlayAsync(string key, int handle, double dx, double dy)
    {
        if (Offline) return false;
        var payload = new JsonObject { ["key"] = key, ["handle"] = handle, ["dx"] = dx, ["dy"] = dy };
        var (ok, json, _) = await Engine.PostJsonAsync("/api/roi/overlay/drag", payload).ConfigureAwait(true);
        return ok && json is JsonObject o && JsonHelpers.GetBool(o, "changed");
    }

    private readonly object _roiLiveLock = new();
    private JsonObject? _roiLiveLatest;
    private bool _roiLiveRunning;

    /// <summary>识别区域对话框调整数值时实时刷新识别框（只保留最新值、串行发送，避免请求乱序）。</summary>
    public void QueueRoiOverlayUpdate(JsonObject roi)
    {
        lock (_roiLiveLock)
        {
            _roiLiveLatest = (JsonObject)roi.DeepClone();
            if (_roiLiveRunning) return;
            _roiLiveRunning = true;
        }
        _ = Task.Run(async () =>
        {
            while (true)
            {
                JsonObject? next;
                lock (_roiLiveLock)
                {
                    next = _roiLiveLatest;
                    _roiLiveLatest = null;
                    if (next == null)
                    {
                        _roiLiveRunning = false;
                        return;
                    }
                }
                try
                {
                    if (Offline) continue;
                    var payload = new JsonObject { ["enabled"] = true, ["roi"] = next };
                    await Engine.PostJsonAsync("/api/roi/overlay", payload).ConfigureAwait(false);
                }
                catch
                {
                    // 实时刷新失败不打断对话框操作
                }
            }
        });
    }

    // ============================ 历史日志 ============================

    public sealed class LogHistoryFile
    {
        public string Name { get; init; } = "";
        public long Size { get; init; }
        public DateTime Modified { get; init; }
        public string SizeText => Size >= 1024 * 1024 ? $"{Size / 1024.0 / 1024.0:0.0} MB" : (Size >= 1024 ? $"{Size / 1024.0:0.0} KB" : $"{Size} B");
        public string Display => $"{Name}    {SizeText}    {Modified:MM-dd HH:mm}";
    }

    public string LogsDirectory
    {
        get
        {
            var dir = DataDir;
            if (string.IsNullOrEmpty(dir)) dir = Engine.ResolveDataDir();
            return Path.Combine(dir, "logs");
        }
    }

    /// <summary>列出 logs 目录下的历史日志文件（前缀：bot_ / fish_stats），按文件名倒序（最新在前）。</summary>
    public List<LogHistoryFile> ListLogHistory(string prefix)
    {
        var list = new List<LogHistoryFile>();
        try
        {
            var dir = LogsDirectory;
            if (!Directory.Exists(dir)) return list;
            foreach (var path in Directory.GetFiles(dir, prefix + "*.log"))
            {
                var fi = new FileInfo(path);
                list.Add(new LogHistoryFile { Name = fi.Name, Size = fi.Length, Modified = fi.LastWriteTime });
            }
            list.Sort((a, b) => string.CompareOrdinal(b.Name, a.Name));
        }
        catch
        {
            // 枚举失败按无历史文件处理
        }
        return list;
    }

    /// <summary>读取历史日志文件（共享读，不受引擎写入占用）；maxLines &gt; 0 时只返回最后 maxLines 行。</summary>
    public string ReadLogHistory(string fileName, int maxLines, out int totalLines, out int shownLines)
    {
        totalLines = 0;
        shownLines = 0;
        try
        {
            var safe = Path.GetFileName(fileName);
            if (string.IsNullOrEmpty(safe)) return "";
            var path = Path.Combine(LogsDirectory, safe);
            if (!File.Exists(path)) return "";
            var lines = new List<string>();
            using (var fs = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete))
            using (var sr = new StreamReader(fs, Encoding.UTF8, true))
            {
                string? line;
                while ((line = sr.ReadLine()) != null) lines.Add(line);
            }
            totalLines = lines.Count;
            if (maxLines > 0 && lines.Count > maxLines)
            {
                lines.RemoveRange(0, lines.Count - maxLines);
                shownLines = maxLines;
            }
            else
            {
                shownLines = lines.Count;
            }
            return string.Join("\n", lines);
        }
        catch
        {
            return "";
        }
    }

    /// <summary>清空运行日志（引擎内存日志环）：跨页面保持清空状态，磁盘上的 bot_*.log 不受影响。</summary>
    public async Task ClearLogsAsync()
    {
        if (Offline)
        {
            ShowToast("未连接到钓鱼引擎", ToastKind.Error, 2400);
            return;
        }
        var (ok, _, err) = await Engine.PostJsonAsync("/api/logs/clear").ConfigureAwait(true);
        if (!ok)
        {
            ShowToast("清空日志失败：" + err, ToastKind.Error, 2800);
            return;
        }
        _logLines = new List<string>();
        Notify();
        await RefreshAsync().ConfigureAwait(true);
        ShowToast("已清空运行日志", ToastKind.Info, 1400);
    }

    public void ShowToast(string message, ToastKind kind = ToastKind.Info, int ms = 2600)
    {
        ToastRequested?.Invoke(message, kind);
    }

    public void Shutdown()
    {
        try { _cts?.Cancel(); } catch { }
        Engine.StopOwnedEngine();
    }

    private void Notify()
    {
        if (_dq == null)
        {
            Changed?.Invoke();
            return;
        }
        _dq.TryEnqueue(() => Changed?.Invoke());
    }
}
