using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Net.Http;
using System.Text;
using System.Text.Json.Nodes;
using System.Text.RegularExpressions;
using System.Threading;
using System.Threading.Tasks;
using Autofish.Models;
using Autofish.Services;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Documents;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Media.Imaging;
using Microsoft.UI.Text;
using Windows.Storage.Streams;

namespace Autofish.Pages;

/// <summary>关于页：当前版本、检查更新（GitHub Releases / tags）、开源地址。</summary>
public sealed partial class AboutPage : Page
{
    private const string RepoUrl = "https://github.com/SunkDiagram1865/Animals_Autofish";
    private const string GithubProfileUrl = "https://github.com/SunkDiagram1865";
    private const string AvatarUrl = "https://avatars.githubusercontent.com/u/125114191?v=4";
    private const string ProfileReadmeApi = "https://api.github.com/repos/SunkDiagram1865/SunkDiagram1865/readme";

    private static readonly HttpClient Http = CreateHttp();

    private static HttpClient CreateHttp()
    {
        var client = new HttpClient { Timeout = TimeSpan.FromSeconds(12) };
        client.DefaultRequestHeaders.UserAgent.ParseAdd("Animals-Autofish/" + AppDefaults.AppVersion);
        return client;
    }

    private static readonly Regex InlineRegex = new(
        @"\*\*(?<b>.+?)\*\*|`(?<c>[^`]+)`|\[(?<lt>[^\]]+)\]\((?<lu>[^)]+)\)",
        RegexOptions.Compiled);
    private static readonly Regex ImageLineRegex = new(
        @"^(?:\[!\[(?<alt>[^\]]*)\]\((?<img>[^)]+)\)\]\((?<link>[^)]+)\)|!\[(?<alt2>[^\]]*)\]\((?<img2>[^)]+)\))$",
        RegexOptions.Compiled);

    private bool _checking;
    private bool _profileLoaded;
    private bool _pageLoaded;
    private CancellationTokenSource? _pageCts;
    private string _releaseUrl = "";

    public AboutPage()
    {
        InitializeComponent();
        VersionText.Text = AppDefaults.AppVersion;
        Loaded += async (_, _) =>
        {
            _pageLoaded = true;
            if (MainWindow.Instance != null)
            {
                MainWindow.Instance.Closed += OnMainWindowClosed;
                MainWindow.Instance.UpdateAvailableChanged += OnUpdateAvailableChanged;
            }
            _pageCts?.Cancel();
            _pageCts = new CancellationTokenSource();
            _ = LoadGithubProfileAsync(_pageCts.Token);
            // 开启「提醒更新」且启动自动检查已发现新版本时，直接显示更新提示（无需手动点击「检查更新」）
            if (MainWindow.Instance is { UpdateReminderEnabled: true, AvailableUpdate: UpdateInfo found })
                ShowAvailableUpdate(found);
            // 仅截图/回归用：--aboutcheck=1 自动触发一次检查更新
            if (Array.Exists(Environment.GetCommandLineArgs(),
                    a => a.Equals("--aboutcheck=1", StringComparison.OrdinalIgnoreCase)))
            {
                await Task.Delay(800);
                await CheckUpdateAsync();
            }
        };
        Unloaded += (_, _) =>
        {
            _pageLoaded = false;
            _profileLoaded = false;
            if (MainWindow.Instance != null)
            {
                MainWindow.Instance.Closed -= OnMainWindowClosed;
                MainWindow.Instance.UpdateAvailableChanged -= OnUpdateAvailableChanged;
            }
            try { _pageCts?.Cancel(); } catch { }
            _pageCts?.Dispose();
            _pageCts = null;
        };
    }

    private void OnMainWindowClosed(object sender, WindowEventArgs args)
    {
        // 窗口关闭时页面不一定先触发 Unloaded：这里立即标记并取消在途请求，避免关闭后回写 UI 导致 fail-fast
        _pageLoaded = false;
        _profileLoaded = false;
        MainWindow.Instance?.UpdateAvailableChanged -= OnUpdateAvailableChanged;
        try { _pageCts?.Cancel(); } catch { }
    }

    private void OnUpdateAvailableChanged()
    {
        if (!_pageLoaded || MainWindow.Instance is not { UpdateReminderEnabled: true }) return;
        if (MainWindow.Instance?.AvailableUpdate is UpdateInfo info) ShowAvailableUpdate(info);
    }

    /// <summary>在「检查更新」位置显示发现新版本的提示与打开按钮（自动检查/手动检查共用）。</summary>
    private void ShowAvailableUpdate(UpdateInfo info)
    {
        _releaseUrl = info.Url;
        OpenReleaseLink.Content = $"打开最新版本页面（{info.Tag}）";
        OpenReleaseLink.Visibility = Visibility.Visible;
        SetStatus(InfoBarSeverity.Success, $"发现新版本：{info.Tag}（当前版本 {AppDefaults.AppVersion}）");
    }

    /// <summary>自检用：检查更新区域当前显示状态。</summary>
    public string UpdateStatusSnapshot()
        => $"open={UpdateBar.IsOpen} msg=[{UpdateBar.Message}] link_visible={OpenReleaseLink.Visibility} link=[{OpenReleaseLink.Content}]";

    /// <summary>自检用：模拟手动点击「检查更新」得到新版本结果。</summary>
    public void TestShowAvailableUpdate(UpdateInfo info) => ShowAvailableUpdate(info);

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
            var info = await UpdateService.FetchLatestAsync();
            if (info == null || string.IsNullOrWhiteSpace(info.Tag))
            {
                SetStatus(InfoBarSeverity.Warning, "未找到可用的版本信息");
                return;
            }

            var current = UpdateService.ParseVersion(AppDefaults.AppVersion);
            var latest = UpdateService.ParseVersion(info.Tag);
            bool newer = latest > current;
            if (newer)
            {
                ShowAvailableUpdate(info);
            }
            else
            {
                SetStatus(InfoBarSeverity.Success, $"已是最新版本（当前版本 {AppDefaults.AppVersion}）");
            }
            MainWindow.Instance?.SetUpdateAvailable(newer, info);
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

    private void SetStatus(InfoBarSeverity severity, string message)
    {
        if (!_pageLoaded) return;
        UpdateBar.Severity = severity;
        UpdateBar.Message = message;
        UpdateBar.IsOpen = true;
    }

    // ==================== GitHub 个人主页 / 自我介绍 README ====================

    private async Task LoadGithubProfileAsync(CancellationToken ct)
    {
        if (_profileLoaded) return;
        _profileLoaded = true;
        try
        {
            var avatar = await LoadImageSourceAsync(AvatarUrl, ct);
            if (!ct.IsCancellationRequested && _pageLoaded && avatar != null) AvatarBrush.ImageSource = avatar;
        }
        catch { }

        try
        {
            using var resp = await Http.GetAsync(ProfileReadmeApi, ct);
            if (ct.IsCancellationRequested || !_pageLoaded) return;
            if (!resp.IsSuccessStatusCode)
            {
                ReadmeStatusText.Text = $"加载 GitHub 自我介绍失败（HTTP {(int)resp.StatusCode}）";
                return;
            }
            var root = JsonNode.Parse(await resp.Content.ReadAsStringAsync(ct)) as JsonObject;
            if (ct.IsCancellationRequested || !_pageLoaded) return;
            var b64 = JsonHelpers.GetString(root, "content", "");
            if (string.IsNullOrWhiteSpace(b64))
            {
                ReadmeStatusText.Text = "未找到 GitHub 自我介绍 README.md";
                return;
            }
            var text = Encoding.UTF8.GetString(Convert.FromBase64String(b64));
            ReadmeStatusText.Text = "来自 github.com/SunkDiagram1865 的 README.md";
            RenderMarkdown(text, ct);
        }
        catch (OperationCanceledException)
        {
            // 页面卸载/窗口关闭时取消，避免关闭后回写 UI
        }
        catch (Exception ex)
        {
            if (_pageLoaded) ReadmeStatusText.Text = "加载 GitHub 自我介绍失败：" + ex.Message;
        }
    }

    private static async Task<ImageSource?> LoadImageSourceAsync(string url, CancellationToken ct = default)
    {
        using var timeoutCts = CancellationTokenSource.CreateLinkedTokenSource(ct);
        timeoutCts.CancelAfter(TimeSpan.FromSeconds(8));
        var token = timeoutCts.Token;
        try
        {
            using var resp = await Http.GetAsync(url, token);
            if (!resp.IsSuccessStatusCode) return null;
            var bytes = await resp.Content.ReadAsByteArrayAsync(token);
            if (token.IsCancellationRequested) return null;
            if (bytes.Length == 0) return null;
            var mediaType = resp.Content.Headers.ContentType?.MediaType ?? "";
            bool svg = mediaType.Contains("svg", StringComparison.OrdinalIgnoreCase)
                    || url.Contains("skillicons.dev", StringComparison.OrdinalIgnoreCase)
                    || url.EndsWith(".svg", StringComparison.OrdinalIgnoreCase);
            var stream = new InMemoryRandomAccessStream();
            using (var writer = new DataWriter(stream.GetOutputStreamAt(0)))
            {
                writer.WriteBytes(bytes);
                await writer.StoreAsync();
                await writer.FlushAsync();
                writer.DetachStream();
            }
            stream.Seek(0);
            if (svg)
            {
                // WinUI 自带的 SvgImageSource（Direct2D SVG）不渲染 <text> 与 CSS class 样式，
                // 带文字的统计卡片（github-readme-stats 等）只会显示底框（两条黑条 / 纯白）。
                // 含 <text> 的 SVG 先用 Svg.Skia 栅格化为 PNG 位图再显示，简单图标仍走 SvgImageSource。
                if (ContainsTextElement(bytes))
                {
                    var png = await Task.Run(() => SvgRasterizer.TryRasterize(bytes), token);
                    if (png != null && !token.IsCancellationRequested)
                    {
                        var pngStream = new InMemoryRandomAccessStream();
                        using (var pw = new DataWriter(pngStream.GetOutputStreamAt(0)))
                        {
                            pw.WriteBytes(png);
                            await pw.StoreAsync();
                            await pw.FlushAsync();
                            pw.DetachStream();
                        }
                        pngStream.Seek(0);
                        var raster = new BitmapImage();
                        await raster.SetSourceAsync(pngStream);
                        return raster;
                    }
                }
                var svgImage = new SvgImageSource();
                await svgImage.SetSourceAsync(stream);
                return svgImage;
            }
            var bmp = new BitmapImage();
            await bmp.SetSourceAsync(stream);
            return bmp;
        }
        catch
        {
            return null;
        }
    }

    /// <summary>SVG 是否包含 &lt;text&gt; 元素（此类 SVG 的 WinUI 原生 SvgImageSource 只画底框）。</summary>
    private static bool ContainsTextElement(byte[] bytes)
    {
        ReadOnlySpan<byte> needle = "<text"u8;
        return bytes.AsSpan().IndexOf(needle) >= 0;
    }

    private async void LoadMarkdownImageAsync(Image image, HyperlinkButton fallback, string url, string alt, CancellationToken ct)
    {
        var source = await LoadImageSourceAsync(url, ct);
        if (ct.IsCancellationRequested || !_pageLoaded) return;
        if (source == null)
        {
            image.Visibility = Visibility.Collapsed;
            fallback.Content = $"{(string.IsNullOrEmpty(alt) ? "图片" : alt)}（图片加载失败，点击打开链接）";
            fallback.Visibility = Visibility.Visible;
            return;
        }
        image.Source = source;
    }

    private void OpenGithubProfile_Click(object sender, RoutedEventArgs e) => OpenUrl(GithubProfileUrl);

    private void RenderMarkdown(string markdown, CancellationToken ct)
    {
        ReadmePanel.Children.Clear();
        var lines = markdown.Replace("\r\n", "\n").Replace('\r', '\n').Split('\n');
        int i = 0;
        while (i < lines.Length)
        {
            var raw = lines[i];
            var line = raw.Trim();
            if (line.Length == 0) { i++; continue; }

            if (line.StartsWith("```"))
            {
                var sb = new StringBuilder();
                i++;
                while (i < lines.Length && !lines[i].Trim().StartsWith("```")) { sb.AppendLine(lines[i]); i++; }
                if (i < lines.Length) i++;
                var code = new TextBlock
                {
                    Text = sb.ToString().TrimEnd(),
                    FontFamily = new FontFamily("Consolas"),
                    FontSize = 12,
                    TextWrapping = TextWrapping.Wrap,
                    IsTextSelectionEnabled = true,
                };
                ReadmePanel.Children.Add(new Border
                {
                    Background = new SolidColorBrush(Windows.UI.Color.FromArgb(28, 128, 128, 128)),
                    CornerRadius = new CornerRadius(6),
                    Padding = new Thickness(10, 8, 10, 8),
                    Child = code,
                });
                continue;
            }

            int hashes = 0;
            while (hashes < line.Length && line[hashes] == '#') hashes++;
            if (hashes > 0 && hashes <= 6 && hashes < line.Length && line[hashes] == ' ')
            {
                ReadmePanel.Children.Add(new TextBlock
                {
                    Text = line[(hashes + 1)..].Trim().Replace("**", ""),
                    FontSize = hashes switch { 1 => 22, 2 => 18, 3 => 16, _ => 14 },
                    FontWeight = FontWeights.SemiBold,
                    TextWrapping = TextWrapping.Wrap,
                });
                i++;
                continue;
            }

            if (line.StartsWith(">"))
            {
                var quotes = new List<string>();
                while (i < lines.Length && lines[i].Trim().StartsWith(">"))
                {
                    var q = lines[i].Trim();
                    q = q.Length > 0 && q[0] == '>' ? q[1..].TrimStart() : q;
                    if (q.Length > 0) quotes.Add(q);
                    i++;
                }
                var quotePanel = new StackPanel { Spacing = 4 };
                foreach (var q in quotes) quotePanel.Children.Add(BuildMarkdownText(q, 13, true));
                ReadmePanel.Children.Add(new Border
                {
                    BorderThickness = new Thickness(3, 0, 0, 0),
                    BorderBrush = UiBrushes.Accent,
                    Padding = new Thickness(10, 2, 0, 2),
                    Child = quotePanel,
                });
                continue;
            }

            if (line.StartsWith("- ") || line.StartsWith("* "))
            {
                var item = BuildMarkdownText(line.Substring(2).Trim(), 13, false);
                var row = new Grid();
                row.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
                row.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
                var bullet = new TextBlock
                {
                    Text = "•",
                    FontSize = 13,
                    Margin = new Thickness(2, 0, 8, 0),
                    VerticalAlignment = VerticalAlignment.Top,
                };
                Grid.SetColumn(item, 1);
                row.Children.Add(bullet);
                row.Children.Add(item);
                ReadmePanel.Children.Add(row);
                i++;
                continue;
            }

            if (TryParseImageLine(line, out var imgUrl, out var imgLink, out var imgAlt))
            {
                var image = new Image
                {
                    MaxWidth = 680,
                    MaxHeight = 280,
                    Stretch = Stretch.Uniform,
                    HorizontalAlignment = HorizontalAlignment.Left,
                };
                string openUrl = imgLink.Length > 0 ? imgLink : imgUrl;
                if (imgLink.Length > 0)
                {
                    var url = imgLink;
                    image.Tapped += (_, _) => OpenUrl(url);
                }
                var fallback = new HyperlinkButton
                {
                    HorizontalAlignment = HorizontalAlignment.Left,
                    Visibility = Visibility.Collapsed,
                };
                fallback.Click += (_, _) => OpenUrl(openUrl);
                var box = new StackPanel { Spacing = 4 };
                box.Children.Add(image);
                box.Children.Add(fallback);
                ReadmePanel.Children.Add(box);
                if (ct.IsCancellationRequested || !_pageLoaded) return;
                LoadMarkdownImageAsync(image, fallback, imgUrl, imgAlt, ct);
                i++;
                continue;
            }

            bool indented = raw.Length > raw.TrimStart().Length;
            var paragraph = BuildMarkdownText(line, indented ? 12 : 13, indented);
            if (indented) paragraph.Margin = new Thickness(18, 0, 0, 0);
            ReadmePanel.Children.Add(paragraph);
            i++;
        }
    }

    private static bool TryParseImageLine(string line, out string imgUrl, out string link, out string alt)
    {
        var m = ImageLineRegex.Match(line);
        if (m.Success)
        {
            if (m.Groups["img"].Success)
            {
                imgUrl = m.Groups["img"].Value;
                link = m.Groups["link"].Value;
                alt = m.Groups["alt"].Value;
            }
            else
            {
                imgUrl = m.Groups["img2"].Value;
                link = "";
                alt = m.Groups["alt2"].Value;
            }
            return true;
        }
        imgUrl = link = alt = "";
        return false;
    }

    private RichTextBlock BuildMarkdownText(string text, double fontSize, bool secondary)
    {
        var rtb = new RichTextBlock
        {
            TextWrapping = TextWrapping.Wrap,
            FontSize = fontSize,
            IsTextSelectionEnabled = true,
        };
        if (secondary) rtb.Opacity = 0.78;
        var para = new Paragraph();
        int pos = 0;
        foreach (Match m in InlineRegex.Matches(text))
        {
            if (m.Index > pos) para.Inlines.Add(new Run { Text = text.Substring(pos, m.Index - pos) });
            if (m.Groups["b"].Success)
            {
                para.Inlines.Add(new Run { Text = m.Groups["b"].Value, FontWeight = FontWeights.SemiBold });
            }
            else if (m.Groups["c"].Success)
            {
                para.Inlines.Add(new Run { Text = m.Groups["c"].Value, FontFamily = new FontFamily("Consolas") });
            }
            else if (m.Groups["lt"].Success)
            {
                var url = m.Groups["lu"].Value;
                var link = new Hyperlink();
                link.Inlines.Add(new Run { Text = m.Groups["lt"].Value });
                link.Click += (_, _) => OpenUrl(url);
                para.Inlines.Add(link);
            }
            pos = m.Index + m.Length;
        }
        if (pos < text.Length) para.Inlines.Add(new Run { Text = text.Substring(pos) });
        rtb.Blocks.Add(para);
        return rtb;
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
