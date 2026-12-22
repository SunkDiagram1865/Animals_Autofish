using System;
using System.Collections.Generic;
using System.Globalization;
using System.Linq;
using Autofish.Dialogs;
using Autofish.Models;
using Autofish.Services;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Documents;
using Microsoft.UI.Text;

namespace Autofish.Pages;

public sealed partial class StatsPage : Page
{
    private readonly AppStore _store = AppStore.Instance;
    private string? _historyFile;

    // 内容缓存：轮询每 1.5s 触发 Refresh，数据没变时不重建 Inlines / ItemsSource，避免「1 秒闪一下」
    private string _lastSummary = "\0";
    private string _lastQuality = "\0";
    private string _lastProb = "\0";
    private string _lastFishStamp = "\0";

    /// <summary>表格 ItemsSource 重建次数（自检用：数据不变时应为 0 次）。</summary>
    public int RowsRebuildCount { get; private set; }

    /// <summary>是否正在查看历史记录（自检用）。</summary>
    public bool IsViewingHistory => _historyFile != null;

    /// <summary>实时统计区域是否可见（自检用）。</summary>
    public bool LiveVisible => LivePanel.Visibility == Visibility.Visible;

    /// <summary>历史表格当前显示的渔获行数（自检用）。</summary>
    public int HistoryRows => HistoryList.Items.Count;

    /// <summary>自检辅助：返回页头三行文本，用于验证「本次共钓到」与「品质统计」分行。</summary>
    public string HeaderSnapshot()
    {
        static string Text(TextBlock tb)
        {
            var sb = new System.Text.StringBuilder();
            foreach (var inline in tb.Inlines)
                if (inline is Run r) sb.Append(r.Text);
            return sb.ToString();
        }
        return $"summary=[{Text(SummaryText)}] quality=[{Text(QualityText)}] prob=[{Text(ProbText)}]";
    }

    public StatsPage()
    {
        InitializeComponent();
        Loaded += (_, _) =>
        {
            _store.Changed += Refresh;
            Refresh();
        };
        Unloaded += (_, _) => _store.Changed -= Refresh;
    }

    private void Refresh()
    {
        // 第 1 行：本次共钓到
        string summary = $"本次共钓到： {_store.Total} 条";
        if (summary != _lastSummary)
        {
            _lastSummary = summary;
            SummaryText.Inlines.Clear();
            SummaryText.Inlines.Add(new Run { Text = "本次共钓到：" });
            SummaryText.Inlines.Add(new Run { Text = $" {_store.Total} ", FontWeight = FontWeights.Bold, Foreground = UiBrushes.Accent });
            SummaryText.Inlines.Add(new Run { Text = "条" });
        }

        // 第 2 行：品质统计（与摘要分行，不再挤在同一行）
        var qb = new System.Text.StringBuilder("品质统计：");
        for (int i = 0; i < AppDefaults.QualityNames.Length; i++)
        {
            if (i > 0) qb.Append("  |  ");
            qb.Append(AppDefaults.QualityNames[i]).Append(' ').Append(_store.Counts[i]);
        }
        string quality = qb.ToString();
        if (quality != _lastQuality)
        {
            _lastQuality = quality;
            QualityText.Inlines.Clear();
            QualityText.Inlines.Add(new Run { Text = "品质统计：", FontWeight = FontWeights.SemiBold, Foreground = UiBrushes.Dim });
            for (int i = 0; i < AppDefaults.QualityNames.Length; i++)
            {
                if (i > 0) QualityText.Inlines.Add(new Run { Text = "  |  ", Foreground = UiBrushes.Dim });
                QualityText.Inlines.Add(new Run
                {
                    Text = $"{AppDefaults.QualityNames[i]} {_store.Counts[i]}",
                    FontWeight = FontWeights.Bold,
                    Foreground = UiBrushes.Quality(i)
                });
            }
        }

        // 第 3 行：实时概率
        int total = _store.Counts.Sum();
        var pb = new System.Text.StringBuilder("实时概率：");
        for (int i = 0; i < AppDefaults.QualityNames.Length; i++)
        {
            if (i > 0) pb.Append("　　");
            double pct = total > 0 ? 100.0 * _store.Counts[i] / total : 0;
            pb.Append(AppDefaults.QualityNames[i]).Append(' ').Append(pct.ToString("0.0")).Append('%');
        }
        string prob = pb.ToString();
        if (prob != _lastProb)
        {
            _lastProb = prob;
            ProbText.Inlines.Clear();
            ProbText.Inlines.Add(new Run { Text = "实时概率：", Foreground = UiBrushes.Dim });
            for (int i = 0; i < AppDefaults.QualityNames.Length; i++)
            {
                if (i > 0) ProbText.Inlines.Add(new Run { Text = "　　" });
                double pct = total > 0 ? 100.0 * _store.Counts[i] / total : 0;
                ProbText.Inlines.Add(new Run
                {
                    Text = $"{AppDefaults.QualityNames[i]} {pct:0.0}%",
                    FontWeight = FontWeights.Bold,
                    Foreground = UiBrushes.Quality(i)
                });
            }
        }

        // 表格：最新在前。数据没变就不重建 ItemsSource（原来每次轮询都 Reverse().ToList() 重新赋值导致闪烁）
        string stamp = FishStamp(_store.FishRows);
        if (stamp != _lastFishStamp)
        {
            _lastFishStamp = stamp;
            RowsList.ItemsSource = _store.FishRows.Reverse().ToList();
            RowsRebuildCount++;
            EmptyText.Visibility = _store.FishRows.Count == 0 ? Visibility.Visible : Visibility.Collapsed;
        }
    }

    private static string FishStamp(IEnumerable<FishRow> rows)
    {
        var sb = new System.Text.StringBuilder();
        foreach (var r in rows)
            sb.Append(r.Time).Append('|').Append(r.Quality).Append('|').Append(r.Name).Append('|').Append(r.Weight).Append(';');
        return sb.ToString();
    }

    // ==================== 历史记录 ====================

    /// <summary>
    /// 解析历史统计文件：兼容新纯文本行（[HH:MM:SS]品质 鱼名（重量 千克））、
    /// 旧版 Markdown 表格行（| 时间 | 品质 | 鱼名 | 重量 |）以及带摘要头部的导出文件。
    /// </summary>
    private static List<FishRow> ParseHistoryStats(string text)
    {
        var rows = new List<FishRow>();
        foreach (var raw in text.Split('\n'))
        {
            string line = raw.TrimEnd('\r').Trim();
            if (line.Length == 0) continue;

            if (line.StartsWith("|"))
            {
                var parts = line.Split('|');
                if (parts.Length < 6) continue;
                string t = parts[1].Trim(), q = parts[2].Trim(), nm = parts[3].Trim(), wtext = parts[4].Trim();
                if (t == "时间" || q == "品质" || t.StartsWith("---") || q.StartsWith("---")) continue;
                double.TryParse(wtext, NumberStyles.Float, CultureInfo.InvariantCulture, out double w);
                rows.Add(new FishRow { Time = t, Quality = q, Name = nm, Weight = w });
                continue;
            }

            if (line.StartsWith("["))
            {
                int end = line.IndexOf(']');
                if (end <= 1) continue;
                string t = line.Substring(1, end - 1).Trim();
                string rest = line.Substring(end + 1).Trim();
                string q = "", nm = rest;
                foreach (var qn in AppDefaults.QualityNames)
                {
                    if (rest.StartsWith(qn, StringComparison.Ordinal))
                    {
                        q = qn;
                        nm = rest.Substring(qn.Length).Trim();
                        break;
                    }
                }
                double w = 0;
                int lp = nm.LastIndexOf('（');
                int rp = nm.LastIndexOf('）');
                if (lp >= 0 && rp > lp)
                {
                    string inside = nm.Substring(lp + 1, rp - lp - 1).Replace("千克", "").Trim();
                    if (double.TryParse(inside, NumberStyles.Float, CultureInfo.InvariantCulture, out double pw))
                    {
                        w = pw;
                        nm = nm.Substring(0, lp).Trim();
                    }
                }
                if (nm.Length == 0) nm = "鱼";
                rows.Add(new FishRow { Time = t, Quality = q, Name = nm, Weight = w });
            }
        }
        return rows;
    }

    private void ShowHistory(string fileName)
    {
        var text = _store.ReadLogHistory(fileName, 0, out int total, out _);
        var rows = ParseHistoryStats(text);
        rows.Reverse(); // 最新在上，与实时表格一致
        HistoryList.ItemsSource = rows;
        HistoryEmptyText.Visibility = rows.Count == 0 ? Visibility.Visible : Visibility.Collapsed;
        HistoryBarText.Text = $"正在查看历史记录：{fileName}（{rows.Count} 条渔获，文件 {total} 行）· 当前统计仍在后台记录";
        _historyFile = fileName;
        HistoryBar.Visibility = Visibility.Visible;
        HistoryPanel.Visibility = Visibility.Visible;
        LivePanel.Visibility = Visibility.Collapsed;
    }

    private void BackToLive()
    {
        _historyFile = null;
        HistoryBar.Visibility = Visibility.Collapsed;
        HistoryPanel.Visibility = Visibility.Collapsed;
        LivePanel.Visibility = Visibility.Visible;
        Refresh();
    }

    public void TestShowHistory(string fileName) => ShowHistory(fileName);
    public void TestBackToLive() => BackToLive();

    private async void History_Click(object sender, RoutedEventArgs e)
    {
        try
        {
            var files = _store.ListLogHistory("fish_stats");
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
        await _store.ClearStatsAsync();
    }
}
