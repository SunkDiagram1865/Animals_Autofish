using System;
using System.Text.Json.Nodes;
using System.Threading.Tasks;
using Autofish.Models;
using Autofish.Services;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;

namespace Autofish.Pages;

/// <summary>
/// 小鱼干统计：顶部大数字为今日剩余可卖额度（初始 900），记录卖鱼后递减。
/// 剩余 ≤ 阈值（设置页 sell_threshold，默认 20）时显示整桶卖出提示条；
/// 归零时大数字改为「今天小鱼干已卖完」；右上角「清空」恢复 900。
/// </summary>
public sealed partial class DriedFishPage : Page
{
    private readonly AppStore _store = AppStore.Instance;

    private const int Baseline = 900;

    // Frame 每次导航都会新建页面实例，静态字段保证切页回来状态不丢。
    private static int s_remaining = Baseline;
    private static double? s_initial;
    private static int s_mode;                 // 0=初始+卖出后 1=本次卖出所得
    private static bool s_loadedFromPrefs;

    private bool _updating;
    private bool _initialized;

    public DriedFishPage()
    {
        InitializeComponent();
        LoadState();
        Refresh();
        _initialized = true;
    }

    /// <summary>设置页的整桶卖出阈值，未设置时默认 20。</summary>
    private int Threshold
    {
        get
        {
            int t = JsonHelpers.GetInt(_store.Prefs, "sell_threshold", 20);
            return t < 0 ? 0 : t;
        }
    }

    private void LoadState()
    {
        if (s_loadedFromPrefs) return;
        s_loadedFromPrefs = true;
        var p = _store.Prefs;
        s_remaining = JsonHelpers.GetInt(p, "driedfish_remaining", Baseline);
        s_mode = JsonHelpers.GetInt(p, "driedfish_mode", 0) == 1 ? 1 : 0;
        double init = JsonHelpers.GetDouble(p, "driedfish_initial", double.NaN);
        s_initial = double.IsNaN(init) ? null : init;
    }

    private void Refresh()
    {
        _updating = true;
        try
        {
            if (s_remaining <= 0)
            {
                BigNumber.Text = "今天小鱼干已卖完";
                BigNumber.FontSize = 36;
                BigCaption.Text = "";
                HintBar.Visibility = Visibility.Collapsed;
            }
            else
            {
                BigNumber.Text = s_remaining.ToString();
                BigNumber.FontSize = 96;
                BigCaption.Text = "剩余可卖小鱼干";
                if (s_remaining <= Threshold)
                {
                    HintBar.Visibility = Visibility.Visible;
                    HintBarText.Text = $"可卖小鱼干只剩 {s_remaining} 了，建议整桶卖出，别浪费今日额度";
                }
                else
                {
                    HintBar.Visibility = Visibility.Collapsed;
                }
            }

            if (s_mode == 0) PairModeRadio.IsChecked = true;
            else SingleModeRadio.IsChecked = true;
            UpdateEnabledState();
            if (s_initial.HasValue) InitialBox.Value = s_initial.Value;
        }
        finally
        {
            _updating = false;
        }
    }

    /// <summary>两栏互斥：选中一种记录方式时，另一栏的 NumberBox 变灰不可点。</summary>
    private void UpdateEnabledState()
    {
        bool pair = s_mode == 0;
        InitialBox.IsEnabled = pair;
        PairValueBox.IsEnabled = pair;
        SingleValueBox.IsEnabled = !pair;
    }

    private void ModeRadio_Checked(object sender, RoutedEventArgs e)
    {
        if (_updating || !_initialized) return;
        s_mode = ReferenceEquals(sender, SingleModeRadio) ? 1 : 0;
        UpdateEnabledState();
        _ = SaveStateAsync();
    }

    private async void Record_Click(object sender, RoutedEventArgs e)
    {
        int gain;

        if (s_mode == 0)
        {
            // 左栏：初始数量 = 卖鱼前原有，卖出数量 = 卖出后的总数，差值即本次所得
            if (double.IsNaN(InitialBox.Value) || double.IsNaN(PairValueBox.Value))
            {
                StatusText.Text = "请先填写初始数量和卖出数量";
                return;
            }
            int initial = (int)Math.Round(InitialBox.Value);
            int after = (int)Math.Round(PairValueBox.Value);
            gain = after - initial;
            if (gain <= 0)
            {
                StatusText.Text = "卖出数量应大于初始数量";
                return;
            }
            s_initial = after;   // 本次终值作为下次记录的起点
            PairValueBox.Value = double.NaN;
        }
        else
        {
            // 右栏：只填本次卖出所得，不走初始数量，直接扣减额度
            if (double.IsNaN(SingleValueBox.Value))
            {
                StatusText.Text = "请先填写卖出数量";
                return;
            }
            gain = (int)Math.Round(SingleValueBox.Value);
            if (gain <= 0)
            {
                StatusText.Text = "卖出数量应大于 0";
                return;
            }
            SingleValueBox.Value = double.NaN;
        }

        s_remaining -= gain;
        StatusText.Text = $"本次卖出 {gain} 小鱼干";
        Refresh();
        await SaveStateAsync();
    }

    private async void Clear_Click(object sender, RoutedEventArgs e)
    {
        s_remaining = Baseline;
        s_initial = null;
        s_mode = 0;
        InitialBox.Value = double.NaN;
        PairValueBox.Value = double.NaN;
        SingleValueBox.Value = double.NaN;
        StatusText.Text = "已清空，额度恢复为 900";
        Refresh();
        await SaveStateAsync();
    }

    /// <summary>把页面状态写入 prefs.json（离线时只保留进程内状态）。</summary>
    private async Task SaveStateAsync()
    {
        if (_store.Offline) return;
        var patch = new JsonObject
        {
            ["driedfish_remaining"] = s_remaining,
            ["driedfish_mode"] = s_mode
        };
        if (s_initial.HasValue) patch["driedfish_initial"] = s_initial.Value;
        await _store.SavePrefsAsync(patch);
    }
}
