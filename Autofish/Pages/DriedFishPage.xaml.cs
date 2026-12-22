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
    private static int s_mode;                 // 0=卖出数量 1=剩余数量
    private static bool s_loadedFromPrefs;

    private bool _updating;

    public DriedFishPage()
    {
        InitializeComponent();
        LoadState();
        Refresh();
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

            if (ModeButtons.SelectedIndex != s_mode) ModeButtons.SelectedIndex = s_mode;
            UpdateValueHeader();
            if (s_initial.HasValue) InitialBox.Value = s_initial.Value;
        }
        finally
        {
            _updating = false;
        }
    }

    private void UpdateValueHeader()
    {
        ValueBox.Header = s_mode == 0 ? "卖出数量（小鱼干）" : "剩余数量（小鱼干）";
    }

    private void ModeButtons_SelectionChanged(object sender, SelectionChangedEventArgs e)
    {
        if (_updating) return;
        s_mode = ModeButtons.SelectedIndex == 1 ? 1 : 0;
        UpdateValueHeader();
        _ = SaveStateAsync();
    }

    private async void Record_Click(object sender, RoutedEventArgs e)
    {
        if (double.IsNaN(InitialBox.Value) || double.IsNaN(ValueBox.Value))
        {
            StatusText.Text = "请先填写初始数量和数值";
            return;
        }
        int initial = (int)Math.Round(InitialBox.Value);
        int value = (int)Math.Round(ValueBox.Value);

        if (s_mode == 0)
        {
            // 初始数量 → 卖出后的数量，两者之差即本次卖出所得，从剩余额度扣减
            int gain = value - initial;
            if (gain <= 0)
            {
                StatusText.Text = "卖出数量应大于初始数量";
                return;
            }
            s_remaining -= gain;
            s_initial = value;   // 本次终值作为下次记录的起点
            StatusText.Text = $"本次卖出 {gain} 小鱼干";
        }
        else
        {
            // 直接给出当前剩余额度
            s_remaining = value;
            s_initial = initial;
            StatusText.Text = $"已按剩余数量 {value} 更新";
        }

        ValueBox.Value = double.NaN;
        Refresh();
        await SaveStateAsync();
    }

    private async void Clear_Click(object sender, RoutedEventArgs e)
    {
        s_remaining = Baseline;
        s_initial = null;
        s_mode = 0;
        InitialBox.Value = double.NaN;
        ValueBox.Value = double.NaN;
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
