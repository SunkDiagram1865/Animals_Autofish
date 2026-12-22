using System;
using System.Diagnostics;
using System.IO;
using System.Net.Http;
using System.Text;
using System.Text.Json.Nodes;
using System.Threading.Tasks;
using Autofish.Models;

namespace Autofish.Services;

/// <summary>
/// 与本地钓鱼引擎 AutofishEngine.exe（复用 WinUI\src 的 Bot / OCR / 热键代码，HTTP 127.0.0.1:5180）通信。
/// 引擎不存在配置时自动释放/启动，退出时结束自己启动的引擎。
/// </summary>
public sealed class EngineClient
{
    private static readonly HttpClient Http = new() { Timeout = TimeSpan.FromSeconds(20) };
    private Process? _ownedEngine;

    public int Port { get; } = ResolvePort();
    public string DataDir { get; private set; } = "";
    public string BaseUrl => $"http://127.0.0.1:{Port}";

    private static int ResolvePort()
    {
        var env = Environment.GetEnvironmentVariable("AUTOFISH_ENGINE_PORT");
        if (!string.IsNullOrWhiteSpace(env) && int.TryParse(env, out var p) && p > 0 && p < 65536) return p;
        return 5180;
    }

    /// <summary>数据目录优先级：AUTOFISH_DATA_DIR → exe 同目录 → 逐级向上查找 WinUI\dist。</summary>
    public string ResolveDataDir()
    {
        var env = Environment.GetEnvironmentVariable("AUTOFISH_DATA_DIR");
        if (!string.IsNullOrWhiteSpace(env) && Directory.Exists(env)) return env;

        var exeDir = AppPaths.ExeDir;
        if (File.Exists(Path.Combine(exeDir, "AutofishEngine.exe")) && File.Exists(Path.Combine(exeDir, "config.json")))
            return exeDir;
        if (File.Exists(Path.Combine(exeDir, "config.json")) && Directory.Exists(Path.Combine(exeDir, "models")))
            return exeDir;

        var dir = new DirectoryInfo(exeDir);
        for (int i = 0; i < 10 && dir != null; i++, dir = dir.Parent)
        {
            var candidate = Path.Combine(dir.FullName, "WinUI", "dist");
            if (File.Exists(Path.Combine(candidate, "config.json")) ||
                File.Exists(Path.Combine(candidate, "AutofishEngine.exe")))
                return candidate;
        }

        // 与引擎 common.cpp 的 user_data_dir() 一致：exe 目录不可写（例如装在 Program Files）
        // 时，配置与日志落到 %APPDATA%\PartyAnimalsFishingBot；否则用 exe 目录。
        if (!IsWritableDir(exeDir)) return AppDataDir();
        return exeDir;
    }

    /// <summary>与引擎 writable_dir 一致：尝试创建临时文件来判断目录是否可写。</summary>
    private static bool IsWritableDir(string dir)
    {
        try
        {
            var tmp = Path.Combine(dir, ".write_test.tmp");
            using (var fs = new FileStream(tmp, FileMode.Create, FileAccess.Write, FileShare.None))
            {
                fs.WriteByte(0);
            }
            File.Delete(tmp);
            return true;
        }
        catch
        {
            return false;
        }
    }

    private static string AppDataDir()
    {
        var appdata = Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData);
        if (string.IsNullOrEmpty(appdata))
            appdata = Environment.GetFolderPath(Environment.SpecialFolder.UserProfile);
        var d = Path.Combine(appdata, "PartyAnimalsFishingBot");
        try { Directory.CreateDirectory(d); } catch { /* 忽略 */ }
        return d;
    }

    public async Task<bool> PingAsync()
    {
        try
        {
            using var resp = await Http.GetAsync(BaseUrl + "/api/ping").ConfigureAwait(false);
            return resp.IsSuccessStatusCode;
        }
        catch
        {
            return false;
        }
    }

    /// <summary>确保引擎在运行：已有引擎直接复用，否则启动 dataDir\AutofishEngine.exe 并等待就绪。</summary>
    public async Task<(bool ok, string error)> EnsureEngineAsync()
    {
        DataDir = ResolveDataDir();
        if (await PingAsync().ConfigureAwait(false)) return (true, "");

        var enginePath = Path.Combine(DataDir, "AutofishEngine.exe");
        if (!File.Exists(enginePath))
            enginePath = Path.Combine(AppPaths.ExeDir, "AutofishEngine.exe");
        if (!File.Exists(enginePath))
            return (false, "找不到钓鱼引擎 AutofishEngine.exe（应位于程序目录 " + AppPaths.ExeDir + "）");

        var psi = new ProcessStartInfo
        {
            FileName = enginePath,
            WorkingDirectory = Path.GetDirectoryName(enginePath) ?? DataDir,
            UseShellExecute = false,
            CreateNoWindow = true
        };
        psi.Environment["AUTOFISH_ENGINE_PORT"] = Port.ToString();

        try
        {
            _ownedEngine = Process.Start(psi);
        }
        catch (Exception ex)
        {
            return (false, "启动钓鱼引擎失败：" + ex.Message);
        }

        for (int i = 0; i < 75; i++)
        {
            await Task.Delay(200).ConfigureAwait(false);
            if (await PingAsync().ConfigureAwait(false)) return (true, "");
            if (_ownedEngine != null && _ownedEngine.HasExited)
                return (false, $"钓鱼引擎启动失败（退出码 {_ownedEngine.ExitCode}）。请确认 {DataDir} 下有 models 与 onnxruntime.dll。");
        }
        return (false, "钓鱼引擎启动超时（AutofishEngine.exe 未响应）");
    }

    public void StopOwnedEngine()
    {
        try
        {
            if (_ownedEngine != null && !_ownedEngine.HasExited)
            {
                _ownedEngine.Kill();
                _ownedEngine.WaitForExit(1500);
            }
        }
        catch
        {
            // 忽略收尾异常
        }
    }

    public async Task<(bool ok, JsonNode? json, string error)> GetJsonAsync(string path)
    {
        try
        {
            using var resp = await Http.GetAsync(BaseUrl + path).ConfigureAwait(false);
            var text = await resp.Content.ReadAsStringAsync().ConfigureAwait(false);
            if (!resp.IsSuccessStatusCode) return (false, TryParse(text), ExtractError(text, (int)resp.StatusCode));
            return (true, TryParse(text), "");
        }
        catch (Exception ex)
        {
            return (false, null, ex.Message);
        }
    }

    public async Task<(bool ok, JsonNode? json, string error)> PostJsonAsync(string path, JsonNode? payload = null)
    {
        try
        {
            var body = payload?.ToJsonString() ?? "{}";
            using var content = new StringContent(body, Encoding.UTF8, "application/json");
            using var resp = await Http.PostAsync(BaseUrl + path, content).ConfigureAwait(false);
            var text = await resp.Content.ReadAsStringAsync().ConfigureAwait(false);
            if (!resp.IsSuccessStatusCode) return (false, TryParse(text), ExtractError(text, (int)resp.StatusCode));
            return (true, TryParse(text), "");
        }
        catch (Exception ex)
        {
            return (false, null, ex.Message);
        }
    }

    private static JsonNode? TryParse(string text)
    {
        try { return string.IsNullOrWhiteSpace(text) ? null : JsonNode.Parse(text); }
        catch { return null; }
    }

    private static string ExtractError(string text, int status)
    {
        var node = TryParse(text);
        if (node is JsonObject o)
        {
            var msg = JsonHelpers.GetString(o, "error", "");
            if (!string.IsNullOrEmpty(msg)) return msg;
        }
        return $"HTTP {status}";
    }
}
