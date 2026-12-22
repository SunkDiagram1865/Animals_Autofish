using System;
using System.Linq;
using Autofish.Dialogs;
using Autofish.Models;
using Autofish.Services;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;

namespace Autofish.Pages;

public sealed partial class HomePage : Page
{
    private readonly AppStore _store = AppStore.Instance;

    public HomePage()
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
        StartButton.IsEnabled = !_store.Running;
        StopButton.IsEnabled = _store.Running;

        GameWindowText.Text = string.IsNullOrEmpty(_store.GameWindow) ? "未检测" : _store.GameWindow;

        if (_store.FishRows.Count == 0)
        {
            LastCatchText.Text = "还没有钓到鱼";
        }
        else
        {
            var r = _store.FishRows[^1];
            LastCatchText.Text = $"{r.Quality} · {r.Name} · {r.WeightText} 千克 · {r.Time}";
        }

        int total = _store.Counts.Sum();
        var probs = AppDefaults.QualityNames.Select((q, i) =>
            $"{q} {(total > 0 ? 100.0 * _store.Counts[i] / total : 0).ToString("0.0")}%");
        ProbText.Text = string.Join("　", probs);

        KpiCastsText.Text = _store.Casts.ToString();
        KpiBitesText.Text = _store.Bites.ToString();
        KpiCaughtText.Text = _store.Caught.ToString();
        KpiEscapedText.Text = _store.Escaped.ToString();
        KpiExtendedText.Text = _store.Extended.ToString();

        QCount0Text.Text = _store.Counts[0].ToString();
        QCount1Text.Text = _store.Counts[1].ToString();
        QCount2Text.Text = _store.Counts[2].ToString();
        QCount3Text.Text = _store.Counts[3].ToString();
        QCount4Text.Text = _store.Counts[4].ToString();
    }

    private async void StartButton_Click(object sender, RoutedEventArgs e)
    {
        await _store.ControlAsync("start");
    }

    private async void StopButton_Click(object sender, RoutedEventArgs e)
    {
        await _store.ControlAsync("stop");
    }

    private async void RefreshWindows_Click(object sender, RoutedEventArgs e)
    {
        await _store.RefreshWindowsAsync();
    }

    private async void RoiButton_Click(object sender, RoutedEventArgs e)
    {
        // 未检测到游戏窗口时不显示「识别框调试」面板（覆盖层此时也无法激活）
        var (active, msg) = await _store.EnableRoiOverlayAsync();
        if (!active)
        {
            _store.ShowToast(string.IsNullOrEmpty(msg) ? "未检测到游戏窗口，请先启动游戏并点击「检测窗口」" : msg,
                ToastKind.Info, 2600);
            return;
        }
        var dialog = new RoiDialog(_store.Config) { XamlRoot = XamlRoot };
        try
        {
            await dialog.ShowAsync();
        }
        finally
        {
            await _store.SetRoiOverlayAsync(false);
        }
        if (!dialog.Saved) return;
        var newRoi = dialog.BuildRoi();
        await _store.SaveConfigAsync(new System.Text.Json.Nodes.JsonObject { ["roi"] = newRoi });
        _store.ShowToast("识别区域已保存", ToastKind.Success, 1600);
    }

    /// <summary>自检辅助：返回主页所有数值文本，用于验证「清除全部」后界面是否同步归零。</summary>
    public string StatsSnapshot() =>
        $"kpi={KpiCastsText.Text}/{KpiBitesText.Text}/{KpiCaughtText.Text}/{KpiEscapedText.Text}/{KpiExtendedText.Text}" +
        $" quality={QCount0Text.Text}/{QCount1Text.Text}/{QCount2Text.Text}/{QCount3Text.Text}/{QCount4Text.Text}";

    private async void ClearStats_Click(object sender, RoutedEventArgs e)
    {
        await _store.ClearStatsAsync();
    }
}
