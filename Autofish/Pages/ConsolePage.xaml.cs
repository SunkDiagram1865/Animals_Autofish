using System;
using System.Collections.Generic;
using Autofish.Dialogs;
using Autofish.Models;
using Autofish.Services;
using Microsoft.UI.Dispatching;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Documents;
using Microsoft.UI.Xaml.Media;

namespace Autofish.Pages;

public sealed partial class ConsolePage : Page
{
    private readonly AppStore _store = AppStore.Instance;
    private string _lastSignature = "";
    private string? _historyFile;
    private List<string>? _historyLines;

    /// <summary>当前实际渲染的日志行数（空态占位不计；自检用）。</summary>
    public int RenderedLines { get; private set; }

    /// <summary>是否正在查看历史记录（自检用）。</summary>
    public bool IsViewingHistory => _historyFile != null;

    public ConsolePage()
    {
        InitializeComponent();
        Loaded += (_, _) =>
        {
            _store.Changed += Refresh;
            _lastSignature = "";
            Refresh();
        };
        Unloaded += (_, _) => _store.Changed -= Refresh;
    }

    private void Refresh()
    {
        List<string> lines;
        string key;
        if (_historyFile != null)
        {
            lines = new List<string>(_historyLines ?? new List<string>());
            key = "hist:" + _historyFile;
        }
        else
        {
            lines = new List<string>(_store.LogLines);
            if (lines.Count > 400) lines.RemoveRange(0, lines.Count - 400);
            key = "live";
        }

        string signature = $"{key}|{lines.Count}|{(lines.Count > 0 ? lines[^1] : "")}|{(ThemeState.Dark ? "d" : "l")}";
        if (signature == _lastSignature) return;
        _lastSignature = signature;

        LogPanel.Children.Clear();
        if (lines.Count == 0)
        {
            RenderedLines = 0;
            LogPanel.Children.Add(new TextBlock
            {
                Text = "暂无日志",
                Foreground = UiBrushes.Dim,
                FontSize = 13
            });
            return;
        }
        RenderedLines = lines.Count;

        // 用单个可选中 TextBlock（多行 Run）：支持拖动选中、Ctrl+C 复制多行日志
        var block = new TextBlock
        {
            FontFamily = new FontFamily("Consolas"),
            FontSize = 12,
            TextWrapping = TextWrapping.Wrap,
            IsTextSelectionEnabled = true,
            LineHeight = 18,
            LineStackingStrategy = LineStackingStrategy.BlockLineHeight
        };
        foreach (var line in lines)
        {
            var run = new Run { Text = line };
            if (line.Contains("[ERROR]")) run.Foreground = UiBrushes.Error;
            else if (line.Contains("[WARN]")) run.Foreground = UiBrushes.Warn;
            block.Inlines.Add(run);
            block.Inlines.Add(new Run { Text = "\n" });
        }
        LogPanel.Children.Add(block);

        // 目标滚动位置必须等新内容布局完成后再取：ScrollableHeight 在 Children 替换时尚未更新。
        // 实时日志默认停在最新一行（底部），查看历史时回到顶部；禁用动画避免刷新时滚动闪烁。
        DispatcherQueue.TryEnqueue(DispatcherQueuePriority.Low, () =>
        {
            try
            {
                LogScroll.UpdateLayout();
                double target = _historyFile == null ? LogScroll.ScrollableHeight : 0;
                LogScroll.ChangeView(null, target, null, true);
            }
            catch { /* 滚动失败忽略 */ }
        });
    }

    // ==================== 历史记录 ====================

    private void ShowHistory(string fileName)
    {
        _historyFile = fileName;
        // 历史记录完整显示：不截断行数（maxLines = 0 读取全部）
        var text = _store.ReadLogHistory(fileName, 0, out int total, out _);
        var parsed = new List<string>();
        if (!string.IsNullOrEmpty(text))
        {
            foreach (var l in text.Split('\n')) parsed.Add(l.TrimEnd('\r'));
        }
        _historyLines = parsed;
        HistoryBarText.Text = $"正在查看历史记录：{fileName}（共 {total} 行）· 当前实时日志仍在后台记录";
        HistoryBar.Visibility = Visibility.Visible;
        _lastSignature = "";
        Refresh();
    }

    private void BackToLive()
    {
        _historyFile = null;
        _historyLines = null;
        HistoryBar.Visibility = Visibility.Collapsed;
        _lastSignature = "";
        Refresh();
    }

    public void TestShowHistory(string fileName) => ShowHistory(fileName);
    public void TestBackToLive() => BackToLive();

    private async void History_Click(object sender, RoutedEventArgs e)
    {
        try
        {
            var files = _store.ListLogHistory("bot_");
            var dlg = new HistoryDialog(files) { XamlRoot = XamlRoot };
            await dlg.ShowAsync();
            if (string.IsNullOrEmpty(dlg.PickedKey)) return;
            ShowHistory(dlg.PickedKey);
        }
        catch (Exception ex)
        {
            _store.ShowToast("打开历史记录失败：" + ex.Message, ToastKind.Error, 3200);
        }
    }

    private void BackToLive_Click(object sender, RoutedEventArgs e) => BackToLive();

    private async void OpenLogs_Click(object sender, RoutedEventArgs e)
    {
        await _store.OpenLogsAsync();
    }

    private async void Clear_Click(object sender, RoutedEventArgs e)
    {
        _lastSignature = "";
        await _store.ClearLogsAsync();
        _lastSignature = "";
    }
}
