using System;
using System.Diagnostics;
using System.Net;
using System.Net.Http;
using System.Text.Json.Nodes;
using System.Threading.Tasks;
using Autofish.Models;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;

namespace Autofish.Pages;

/// <summary>关于页：当前版本、检查更新（GitHub Releases / tags）、开源地址。</summary>
public sealed partial class AboutPage : Page
{
    private const string RepoUrl = "https://github.com/SunkDiagram1865/Animals_Autofish";
    private const string ReleasesApi = "https://api.github.com/repos/SunkDiagram1865/Animals_Autofish/releases/latest";
    private const string TagsApi = "https://api.github.com/repos/SunkDiagram1865/Animals_Autofish/tags?per_page=100";

    private static readonly HttpClient Http = CreateHttp();

    private static HttpClient CreateHttp()
    {
        var client = new HttpClient { Timeout = TimeSpan.FromSeconds(12) };
        client.DefaultRequestHeaders.UserAgent.ParseAdd("Animals-Autofish/" + AppDefaults.AppVersion);
        client.DefaultRequestHeaders.Accept.ParseAdd("application/vnd.github+json");
        return client;
    }

    private bool _checking;
    private string _releaseUrl = "";

    public AboutPage()
    {
        InitializeComponent();
        VersionText.Text = AppDefaults.AppVersion;
        Loaded += async (_, _) =>
        {
            // 仅截图/回归用：--aboutcheck=1 自动触发一次检查更新
            if (Array.Exists(Environment.GetCommandLineArgs(),
                    a => a.Equals("--aboutcheck=1", StringComparison.OrdinalIgnoreCase)))
            {
                await Task.Delay(800);
                await CheckUpdateAsync();
            }
        };
    }

    private async void CheckUpdate_Click(object sender, RoutedEventArgs e) => await CheckUpdateAsync();

    private async Task CheckUpdateAsync()
    {
        if (_checking) return;
        _checking = true;
        CheckUpdateButton.IsEnabled = false;
        OpenReleaseLink.Visibility = Visibility.Collapsed;
        _releaseUrl = "";
        SetStatus(InfoBarSeverity.Informational, "正在检查更新…");
        try
        {
            var (tag, url) = await FetchLatestAsync();
            if (string.IsNullOrWhiteSpace(tag))
            {
                SetStatus(InfoBarSeverity.Warning, "未找到可用的版本信息");
                return;
            }

            var current = ParseVersion(AppDefaults.AppVersion);
            var latest = ParseVersion(tag);
            if (latest > current)
            {
                _releaseUrl = url;
                OpenReleaseLink.Content = $"打开最新版本页面（{tag}）";
                OpenReleaseLink.Visibility = Visibility.Visible;
                SetStatus(InfoBarSeverity.Success, $"发现新版本：{tag}（当前版本 {AppDefaults.AppVersion}）");
            }
            else
            {
                SetStatus(InfoBarSeverity.Success, $"已是最新版本（当前版本 {AppDefaults.AppVersion}）");
            }
        }
        catch (Exception ex)
        {
            SetStatus(InfoBarSeverity.Error, "检查更新失败：" + ex.Message);
        }
        finally
        {
            _checking = false;
            CheckUpdateButton.IsEnabled = true;
        }
    }

    /// <summary>读取最新 Release；仓库没有 Release 时退回 tags 中版本号最高的一项。</summary>
    private static async Task<(string tag, string url)> FetchLatestAsync()
    {
        using var resp = await Http.GetAsync(ReleasesApi);
        if (resp.IsSuccessStatusCode)
        {
            var root = JsonNode.Parse(await resp.Content.ReadAsStringAsync()) as JsonObject;
            var tag = JsonHelpers.GetString(root, "tag_name", "");
            var url = JsonHelpers.GetString(root, "html_url", "");
            if (!string.IsNullOrWhiteSpace(tag))
                return (tag, string.IsNullOrWhiteSpace(url) ? RepoUrl + "/releases" : url);
        }
        else if (resp.StatusCode != HttpStatusCode.NotFound)
        {
            throw new InvalidOperationException($"GitHub 返回 HTTP {(int)resp.StatusCode}");
        }

        using var tagsResp = await Http.GetAsync(TagsApi);
        if (!tagsResp.IsSuccessStatusCode)
            throw new InvalidOperationException($"GitHub 返回 HTTP {(int)tagsResp.StatusCode}");

        string bestTag = "";
        var best = new Version(0, 0, 0);
        if (JsonNode.Parse(await tagsResp.Content.ReadAsStringAsync()) is JsonArray arr)
        {
            foreach (var item in arr)
            {
                if (item is not JsonObject o) continue;
                var tag = JsonHelpers.GetString(o, "name", "");
                if (string.IsNullOrWhiteSpace(tag)) continue;
                var v = ParseVersion(tag);
                if (bestTag.Length == 0 || v > best)
                {
                    best = v;
                    bestTag = tag;
                }
            }
        }
        return (bestTag, bestTag.Length > 0
            ? RepoUrl + "/tree/" + Uri.EscapeDataString(bestTag)
            : RepoUrl + "/releases");
    }

    /// <summary>把 "v1.2.1" / "1.2" / "v1.2.1-beta" 解析成可比较的 Version。</summary>
    private static Version ParseVersion(string text)
    {
        var s = (text ?? "").Trim().TrimStart('v', 'V');
        int cut = s.IndexOfAny(new[] { '-', '+' });
        if (cut >= 0) s = s.Substring(0, cut);
        var parts = s.Split('.');
        int major = 0, minor = 0, build = 0;
        if (parts.Length > 0) int.TryParse(parts[0], out major);
        if (parts.Length > 1) int.TryParse(parts[1], out minor);
        if (parts.Length > 2) int.TryParse(parts[2], out build);
        return new Version(major, minor, build);
    }

    private void SetStatus(InfoBarSeverity severity, string message)
    {
        UpdateBar.Severity = severity;
        UpdateBar.Message = message;
        UpdateBar.IsOpen = true;
    }

    private void OpenRepo_Click(object sender, RoutedEventArgs e) => OpenUrl(RepoUrl);

    private void OpenReleaseLink_Click(object sender, RoutedEventArgs e)
    {
        if (!string.IsNullOrEmpty(_releaseUrl)) OpenUrl(_releaseUrl);
    }

    private void OpenUrl(string url)
    {
        try
        {
            Process.Start(new ProcessStartInfo { FileName = url, UseShellExecute = true });
        }
        catch (Exception ex)
        {
            SetStatus(InfoBarSeverity.Error, "无法打开链接：" + ex.Message);
        }
    }

    /// <summary>自检用：当前版本、开源地址、更新状态。</summary>
    public string Describe()
        => $"version={VersionText.Text} repo={RepoUrlText.Text} update_open={UpdateBar.IsOpen}";
}
