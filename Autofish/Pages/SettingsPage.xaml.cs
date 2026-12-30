using System;
using System.IO;
using System.Text.Json.Nodes;
using System.Threading.Tasks;
using Autofish.Dialogs;
using Autofish.Models;
using Autofish.Services;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media.Imaging;

namespace Autofish.Pages;

public sealed partial class SettingsPage : Page
{
    private readonly AppStore _store = AppStore.Instance;
    private bool _syncing;

    /// <summary>可滚动范围（自检用：确认设置页内容可滚动）。</summary>
    public double ScrollableHeight => SettingsScroll.ScrollableHeight;

    /// <summary>滚动位置（自检用）。</summary>
    public double VerticalOffset => SettingsScroll.VerticalOffset;

    /// <summary>「提醒更新」开关状态（自检用）。</summary>
    public bool UpdateNotifyEnabled => UpdateNotifyToggle.IsOn;

    public void ScrollToBottom()
    {
        SettingsScroll.ChangeView(null, SettingsScroll.ScrollableHeight, null);
    }

    /// <summary>截图辅助：把外观主题下拉框滚到可见区域。</summary>
    public void BringThemeIntoView()
    {
        try { ThemeCombo.StartBringIntoView(); } catch { }
    }

    /// <summary>自检辅助：模拟选择外观主题（0 跟随系统 / 1 深色 / 2 浅色）。</summary>
    public void TestSelectTheme(string pref)
    {
        ThemeCombo.SelectedIndex = pref switch { "dark" => 1, "light" => 2, _ => 0 };
    }

    public SettingsPage()
    {
        InitializeComponent();
        try
        {
            var img = AppPaths.FindAsset("extend_dialog.jpg");
            if (img != null) ExtendImage.Source = new BitmapImage(new Uri(img));
        }
        catch
        {
            // 提示截图加载失败不影响设置页
        }

        Loaded += (_, _) =>
        {
            _store.Changed += OnStoreChanged;
            ApplyFromState();
        };
        Unloaded += (_, _) => _store.Changed -= OnStoreChanged;
    }

    /// <summary>自检辅助：描述设置页滚动容器/内容布局（排查折叠侧栏后的宽度问题）。</summary>
    public string DescribeLayout()
    {
        try
        {
            var scrollPos = SettingsScroll.TransformToVisual(this).TransformPoint(new Windows.Foundation.Point(0, 0));
            var child = SettingsScroll.Content as FrameworkElement;
            double childX = -1, childW = -1;
            if (child != null)
            {
                childX = child.TransformToVisual(this).TransformPoint(new Windows.Foundation.Point(0, 0)).X;
                childW = child.ActualWidth;
            }
            return $"pageW={ActualWidth:0} scrollW={SettingsScroll.ActualWidth:0} scrollX={scrollPos.X:0} viewport={SettingsScroll.ViewportWidth:0} extent={SettingsScroll.ExtentWidth:0} scrollableW={SettingsScroll.ScrollableWidth:0} hoff={SettingsScroll.HorizontalOffset:0} childW={childW:0} childX={childX:0}";
        }
        catch (Exception ex)
        {
            return "layout err: " + ex.Message;
        }
    }

    /// <summary>提示截图是否加载成功（自检用）。</summary>
    public bool HasExtendImage => ExtendImage.Source != null;

    private void OnStoreChanged()
    {
        ApplyFromState();
    }

    private void ApplyFromState()
    {
        _syncing = true;
        try
        {
            var cfg = _store.Config;
            var prefs = _store.Prefs;

            SetNumber(CastMsBox, JsonHelpers.GetDouble(cfg, "cast_ms", 900));
            SetNumber(WaitBiteBox, JsonHelpers.GetDouble(cfg, "wait_bite_timeout_s", 60));
            SetNumber(ReelTimeoutBox, JsonHelpers.GetDouble(cfg, "reel_timeout_s", 40));
            SetNumber(CatchWaitBox, JsonHelpers.GetDouble(cfg, "catch_wait_ms", 1600));
            SetNumber(PollIntervalBox, JsonHelpers.GetDouble(cfg, "poll_interval_ms", 200));
            SetNumber(ExtendCountBox, JsonHelpers.GetDouble(cfg, "extend_count", 0));

            VerifyHintToggle.IsOn = JsonHelpers.GetBool(cfg, "verify_bottom_hint", true);
            AntiKickToggle.IsOn = JsonHelpers.GetBool(cfg, "anti_kick", false);
            LegendaryScreenshotToggle.IsOn = JsonHelpers.GetBool(cfg, "legendary_screenshot", false);
            TensionToggle.IsOn = JsonHelpers.GetBool(cfg, "tension_enabled", true);
            TensionText.Text = $"{JsonHelpers.GetInt(cfg, "tension_min", 0)}% — {JsonHelpers.GetInt(cfg, "tension_max", 21)}%";

            MinimizeToggle.IsOn = JsonHelpers.GetBool(prefs, "minimize_on_start", false);
            UpdateNotifyToggle.IsOn = JsonHelpers.GetBool(prefs, "update_notify", true);
            SetNumber(FocusIntervalBox, JsonHelpers.GetInt(cfg, "focus_interval_s", 5));
            FocusOnStartToggle.IsOn = JsonHelpers.GetBool(cfg, "focus_on_start", false);
            SetNumber(SellThresholdBox, JsonHelpers.GetInt(prefs, "sell_threshold", 20));
            int backdropIndex = _store.BackdropPref == "acrylic" ? 1 : 0;
            if (BackdropCombo.SelectedIndex != backdropIndex) BackdropCombo.SelectedIndex = backdropIndex;

            HotkeyStartButton.Content = JsonHelpers.GetString(cfg, "hotkey_start", "1");
            HotkeyStopButton.Content = JsonHelpers.GetString(cfg, "hotkey_stop", "2");
            HotkeyFocusButton.Content = JsonHelpers.GetString(cfg, "hotkey_focus", "3");

            int themeIndex = _store.ThemePref switch { "dark" => 1, "light" => 2, _ => 0 };
            if (ThemeCombo.SelectedIndex != themeIndex) ThemeCombo.SelectedIndex = themeIndex;

            SavedHint.Text = "修改后自动保存 · " + (string.IsNullOrEmpty(_store.DataDir) ? "（未连接引擎）" : Path.Combine(_store.DataDir, "config.json"));
        }
        finally
        {
            _syncing = false;
        }
    }

    private static void SetNumber(NumberBox box, double value)
    {
        // 正在输入时不覆盖用户输入
        if (box.FocusState != FocusState.Unfocused) return;
        if (double.IsNaN(box.Value) || Math.Abs(box.Value - value) > 1e-9) box.Value = value;
    }

    private async Task SaveNumberAsync(NumberBox box, string key, double min, double max, Func<int> current)
    {
        if (_syncing || double.IsNaN(box.Value)) return;
        int value = (int)Math.Round(Math.Clamp(box.Value, min, max));
        if (Math.Abs(box.Value - value) > 1e-9)
        {
            _syncing = true;
            box.Value = value;
            _syncing = false;
        }
        if (value == current()) return;
        await _store.SaveConfigAsync(new JsonObject { [key] = value });
    }

    // ==================== 钓鱼参数 ====================

    private async void CastMsBox_ValueChanged(NumberBox sender, NumberBoxValueChangedEventArgs args)
        => await SaveNumberAsync(sender, "cast_ms", 100, 10000, () => JsonHelpers.GetInt(_store.Config, "cast_ms", 900));

    private async void WaitBiteBox_ValueChanged(NumberBox sender, NumberBoxValueChangedEventArgs args)
        => await SaveNumberAsync(sender, "wait_bite_timeout_s", 5, 3600, () => JsonHelpers.GetInt(_store.Config, "wait_bite_timeout_s", 60));

    private async void ReelTimeoutBox_ValueChanged(NumberBox sender, NumberBoxValueChangedEventArgs args)
        => await SaveNumberAsync(sender, "reel_timeout_s", 5, 600, () => JsonHelpers.GetInt(_store.Config, "reel_timeout_s", 40));

    private async void CatchWaitBox_ValueChanged(NumberBox sender, NumberBoxValueChangedEventArgs args)
        => await SaveNumberAsync(sender, "catch_wait_ms", 200, 10000, () => JsonHelpers.GetInt(_store.Config, "catch_wait_ms", 1600));

    private async void PollIntervalBox_ValueChanged(NumberBox sender, NumberBoxValueChangedEventArgs args)
        => await SaveNumberAsync(sender, "poll_interval_ms", 50, 2000, () => JsonHelpers.GetInt(_store.Config, "poll_interval_ms", 200));

    private async void ExtendCountBox_ValueChanged(NumberBox sender, NumberBoxValueChangedEventArgs args)
        => await SaveNumberAsync(sender, "extend_count", -1, 9999, () => JsonHelpers.GetInt(_store.Config, "extend_count", 0));

    private async void VerifyHintToggle_Toggled(object sender, RoutedEventArgs e)
    {
        if (_syncing) return;
        bool on = VerifyHintToggle.IsOn;
        if (on == JsonHelpers.GetBool(_store.Config, "verify_bottom_hint", true)) return;
        await _store.SaveConfigAsync(new JsonObject { ["verify_bottom_hint"] = on });
    }

    private async void AntiKickToggle_Toggled(object sender, RoutedEventArgs e)
    {
        if (_syncing) return;
        bool on = AntiKickToggle.IsOn;
        if (on == JsonHelpers.GetBool(_store.Config, "anti_kick", false)) return;
        await _store.SaveConfigAsync(new JsonObject { ["anti_kick"] = on });
    }

    private async void LegendaryScreenshotToggle_Toggled(object sender, RoutedEventArgs e)
    {
        if (_syncing) return;
        bool on = LegendaryScreenshotToggle.IsOn;
        if (on == JsonHelpers.GetBool(_store.Config, "legendary_screenshot", false)) return;
        await _store.SaveConfigAsync(new JsonObject { ["legendary_screenshot"] = on });
    }

    // ==================== 收竿张力 ====================

    private async void TensionToggle_Toggled(object sender, RoutedEventArgs e)
    {
        if (_syncing) return;
        bool on = TensionToggle.IsOn;
        if (on == JsonHelpers.GetBool(_store.Config, "tension_enabled", true)) return;
        await _store.SaveConfigAsync(new JsonObject { ["tension_enabled"] = on });
    }

    private async void TensionEdit_Click(object sender, RoutedEventArgs e)
    {
        int lo = JsonHelpers.GetInt(_store.Config, "tension_min", 0);
        int hi = JsonHelpers.GetInt(_store.Config, "tension_max", 21);
        var dialog = new TensionDialog(lo, hi) { XamlRoot = XamlRoot };
        if (await dialog.ShowAsync() != ContentDialogResult.Primary) return;
        await _store.SaveConfigAsync(new JsonObject
        {
            ["tension_min"] = dialog.Lo,
            ["tension_max"] = dialog.Hi
        });
        _store.ShowToast($"指针范围已保存：{dialog.Lo}% ~ {dialog.Hi}%", ToastKind.Success, 1600);
    }

    private async void TensionReset_Click(object sender, RoutedEventArgs e)
    {
        await _store.SaveConfigAsync(new JsonObject
        {
            ["tension_min"] = 0,
            ["tension_max"] = 21
        });
        _store.ShowToast("张力范围已恢复默认：左 0% / 右 21%", ToastKind.Success, 1600);
    }

    // ==================== 小鱼干统计 ====================

    private async void SellThresholdBox_ValueChanged(NumberBox sender, NumberBoxValueChangedEventArgs args)
    {
        if (_syncing || double.IsNaN(sender.Value)) return;
        int value = (int)Math.Round(Math.Clamp(sender.Value, 0, 900));
        if (value == JsonHelpers.GetInt(_store.Prefs, "sell_threshold", 20)) return;
        await _store.SavePrefsAsync(new JsonObject { ["sell_threshold"] = value });
    }

    // ==================== 窗口行为 ====================

    private async void MinimizeToggle_Toggled(object sender, RoutedEventArgs e)
    {
        if (_syncing) return;
        bool on = MinimizeToggle.IsOn;
        if (on == JsonHelpers.GetBool(_store.Prefs, "minimize_on_start", false)) return;
        await _store.SavePrefsAsync(new JsonObject { ["minimize_on_start"] = on });
    }

    private async void UpdateNotifyToggle_Toggled(object sender, RoutedEventArgs e)
    {
        if (_syncing) return;
        bool on = UpdateNotifyToggle.IsOn;
        if (on == JsonHelpers.GetBool(_store.Prefs, "update_notify", true)) return;
        await _store.SavePrefsAsync(new JsonObject { ["update_notify"] = on });
        MainWindow.Instance?.OnUpdateReminderChanged(on);
    }

    private async void FocusIntervalBox_ValueChanged(NumberBox sender, NumberBoxValueChangedEventArgs args)
        => await SaveNumberAsync(sender, "focus_interval_s", 1, 3600, () => JsonHelpers.GetInt(_store.Config, "focus_interval_s", 5));

    private async void FocusOnStartToggle_Toggled(object sender, RoutedEventArgs e)
    {
        if (_syncing) return;
        bool on = FocusOnStartToggle.IsOn;
        if (on == JsonHelpers.GetBool(_store.Config, "focus_on_start", false)) return;
        await _store.SaveConfigAsync(new JsonObject { ["focus_on_start"] = on });
    }

    private async void BackdropCombo_SelectionChanged(object sender, SelectionChangedEventArgs e)
    {
        if (_syncing) return;
        string pref = BackdropCombo.SelectedIndex == 1 ? "acrylic" : "mica";
        if (pref == _store.BackdropPref) return;
        await _store.SavePrefsAsync(new JsonObject { ["backdrop"] = pref });
        _store.ShowToast(pref == "acrylic" ? "窗口材质：毛玻璃 (Acrylic)" : "窗口材质：云母 (Mica)", ToastKind.Success, 1500);
    }

    private async void ThemeCombo_SelectionChanged(object sender, SelectionChangedEventArgs e)
    {
        if (_syncing) return;
        string pref = ThemeCombo.SelectedIndex switch { 1 => "dark", 2 => "light", _ => "" };
        if (pref == _store.ThemePref) return;
        await _store.SavePrefsAsync(new JsonObject { ["theme"] = pref });
        _store.ShowToast(
            pref switch { "dark" => "外观主题：深色", "light" => "外观主题：浅色", _ => "外观主题：跟随系统" },
            ToastKind.Success,
            1500);
    }

    // ==================== 快捷键 ====================

    private async void HotkeyStart_Click(object sender, RoutedEventArgs e)
    {
        var dialog = new HotkeyDialog("start", JsonHelpers.GetString(_store.Config, "hotkey_start", "1")) { XamlRoot = XamlRoot };
        if (await dialog.ShowAsync() != ContentDialogResult.Primary || string.IsNullOrEmpty(dialog.CapturedKey)) return;
        await _store.SaveConfigAsync(new JsonObject { ["hotkey_start"] = dialog.CapturedKey });
        _store.ShowToast("热键已设置为 " + dialog.CapturedKey, ToastKind.Success, 1600);
    }

    private async void HotkeyStop_Click(object sender, RoutedEventArgs e)
    {
        var dialog = new HotkeyDialog("stop", JsonHelpers.GetString(_store.Config, "hotkey_stop", "2")) { XamlRoot = XamlRoot };
        if (await dialog.ShowAsync() != ContentDialogResult.Primary || string.IsNullOrEmpty(dialog.CapturedKey)) return;
        await _store.SaveConfigAsync(new JsonObject { ["hotkey_stop"] = dialog.CapturedKey });
        _store.ShowToast("热键已设置为 " + dialog.CapturedKey, ToastKind.Success, 1600);
    }

    private async void HotkeyFocus_Click(object sender, RoutedEventArgs e)
    {
        var dialog = new HotkeyDialog("focus", JsonHelpers.GetString(_store.Config, "hotkey_focus", "3")) { XamlRoot = XamlRoot };
        if (await dialog.ShowAsync() != ContentDialogResult.Primary || string.IsNullOrEmpty(dialog.CapturedKey)) return;
        await _store.SaveConfigAsync(new JsonObject { ["hotkey_focus"] = dialog.CapturedKey });
        _store.ShowToast("热键已设置为 " + dialog.CapturedKey, ToastKind.Success, 1600);
    }

    // ==================== 识别区域 ====================

    private async void RoiEdit_Click(object sender, RoutedEventArgs e)
    {
        // 未检测到游戏窗口时不显示「识别框调试」面板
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
        await _store.SaveConfigAsync(new JsonObject { ["roi"] = dialog.BuildRoi() });
        _store.ShowToast("识别区域已保存", ToastKind.Success, 1600);
    }

    private async void RoiReset_Click(object sender, RoutedEventArgs e)
    {
        await _store.SaveConfigAsync(AppDefaults.DefaultRoiPatch());
        _store.ShowToast("识别区域已恢复默认", ToastKind.Success, 1600);
    }
}
