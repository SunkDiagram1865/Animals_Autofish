using System;
using System.Collections.Generic;
using System.Text.Json.Nodes;
using Autofish.Models;
using Autofish.Services;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;

namespace Autofish.Dialogs;

/// <summary>
/// 识别框调试面板（对照旧版桌面端）：不再填写数值，而是在游戏画面覆盖层上拖动方框 /
/// 小方块调整 5 个识别区域。面板轮询引擎覆盖层状态，实时显示尺寸与「等待识别 / 已调整」。
/// </summary>
public sealed partial class RoiDialog : ContentDialog
{
    private readonly Dictionary<string, TextBlock> _status = new();
    private readonly DispatcherTimer _timer;
    private bool _polling;
    private bool _closed;

    private JsonObject _latestRoi = new();
    private int _width, _height;
    private bool _edited;

    /// <summary>点「保存并关闭」后为 true（宿主据此写回配置）。</summary>
    public bool Saved { get; private set; }

    /// <summary>自检辅助：面板当前显示的摘要。</summary>
    public string Describe() =>
        $"size={_width}x{_height} edited={_edited} cards={_status.Count} " +
        $"status0={(_status.TryGetValue("exclaim", out var t) ? t.Text : "?")}";

    public RoiDialog(JsonObject config)
    {
        InitializeComponent();

        var roi = JsonHelpers.GetObject(config, "roi");
        _latestRoi = CloneRoi(roi);

        foreach (var def in AppDefaults.RoiDefs)
        {
            var card = new Border
            {
                Background = (Brush)Application.Current.Resources["CardBackgroundFillColorDefaultBrush"],
                BorderBrush = (Brush)Application.Current.Resources["CardStrokeColorDefaultBrush"],
                BorderThickness = new Thickness(1),
                CornerRadius = new CornerRadius(6),
                Padding = new Thickness(14, 10, 14, 12)
            };
            var stack = new StackPanel { Spacing = 8 };

            var head = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 9 };
            head.Children.Add(new Border
            {
                Width = 9,
                Height = 9,
                VerticalAlignment = VerticalAlignment.Center,
                Background = new SolidColorBrush(ParseHex(def.ColorHex)),
                CornerRadius = new CornerRadius(2)
            });
            head.Children.Add(new TextBlock
            {
                Text = $"{def.Label}（{def.Key}）",
                FontSize = 13,
                FontWeight = Microsoft.UI.Text.FontWeights.SemiBold,
                VerticalAlignment = VerticalAlignment.Center
            });
            stack.Children.Add(head);

            var status = new TextBlock
            {
                Text = "等待识别...",
                FontSize = 12,
                Foreground = (Brush)Application.Current.Resources["TextFillColorSecondaryBrush"]
            };
            ToolTipService.SetToolTip(status, def.Desc);
            stack.Children.Add(status);
            _status[def.Key] = status;
            card.Child = stack;
            CardsPanel.Children.Add(card);
        }

        _timer = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(350) };
        _timer.Tick += async (_, _) => await PollAsync();
        Closed += (_, _) => { _closed = true; _timer.Stop(); };
        _ = PollAsync();
        _timer.Start();
    }

    private static Windows.UI.Color ParseHex(string hex)
    {
        var s = hex.TrimStart('#');
        return Windows.UI.Color.FromArgb(255,
            Convert.ToByte(s.Substring(0, 2), 16),
            Convert.ToByte(s.Substring(2, 2), 16),
            Convert.ToByte(s.Substring(4, 2), 16));
    }

    private static JsonObject CloneRoi(JsonObject roi)
    {
        var copy = new JsonObject();
        foreach (var def in AppDefaults.RoiDefs)
        {
            var v = JsonHelpers.GetDoubleArray(roi, def.Key, def.Def);
            var arr = new JsonArray();
            foreach (var d in v) arr.Add(d);
            copy[def.Key] = arr;
        }
        return copy;
    }

    private async System.Threading.Tasks.Task PollAsync()
    {
        if (_polling || _closed) return;
        _polling = true;
        try
        {
            var (active, w, h, edited, roi) = await AppStore.Instance.GetRoiOverlayAsync();
            if (_closed) return;
            _width = w; _height = h; _edited = edited;
            if (roi.Count > 0) _latestRoi = roi;
            WindowSizeText.Text = active && w > 0 && h > 0 ? $"游戏窗口 {w}×{h}" : "游戏窗口 —";

            foreach (var def in AppDefaults.RoiDefs)
            {
                if (!_status.TryGetValue(def.Key, out var tb)) continue;
                var v = JsonHelpers.GetDoubleArray(_latestRoi, def.Key, def.Def);
                bool changed = false;
                for (int i = 0; i < 4; i++)
                    if (Math.Abs(v[i] - def.Def[i]) > 0.0005) { changed = true; break; }
                tb.Text = changed
                    ? $"已调整：{v[0]:0.00}, {v[1]:0.00} → {v[2]:0.00}, {v[3]:0.00}"
                    : (edited ? "已识别，等待调整" : "等待识别...");
                tb.Foreground = changed
                    ? new SolidColorBrush(ParseHex(def.ColorHex))
                    : (Brush)Application.Current.Resources["TextFillColorSecondaryBrush"];
            }
        }
        catch
        {
            // 轮询失败不打断面板操作
        }
        finally
        {
            _polling = false;
        }
    }

    /// <summary>返回覆盖层当前（含拖动调整后）的 ROI，供宿主写回引擎配置。</summary>
    public JsonObject BuildRoi()
    {
        var result = new JsonObject();
        foreach (var def in AppDefaults.RoiDefs)
        {
            var v = JsonHelpers.GetDoubleArray(_latestRoi, def.Key, def.Def);
            if (v[0] < v[2] && v[1] < v[3])
            {
                var arr = new JsonArray();
                foreach (var d in v) arr.Add(Math.Round(d, 4));
                result[def.Key] = arr;
            }
        }
        return result;
    }

    private async void Save_Click(object sender, RoutedEventArgs e)
    {
        await PollAsync();
        Saved = true;
        Hide();
    }

    private void Cancel_Click(object sender, RoutedEventArgs e)
    {
        Saved = false;
        Hide();
    }

    /// <summary>把覆盖层预览恢复为默认区域（不写配置，关面板时才生效）。</summary>
    private async void Reset_Click(object sender, RoutedEventArgs e)
    {
        var def = (JsonObject)AppDefaults.DefaultRoiPatch()["roi"]!.DeepClone();
        await AppStore.Instance.SetRoiOverlayAsync(true, def);
        _latestRoi = CloneRoi(def);
        _edited = false;
        foreach (var d in AppDefaults.RoiDefs)
        {
            if (_status.TryGetValue(d.Key, out var tb))
            {
                tb.Text = "等待识别...";
                tb.Foreground = (Brush)Application.Current.Resources["TextFillColorSecondaryBrush"];
            }
        }
        await PollAsync();
    }

    /// <summary>自检辅助：模拟点「保存并关闭」。</summary>
    public void TestSave() { Saved = true; Hide(); }
}
