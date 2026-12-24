using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Threading.Tasks;
using Autofish.Models;
using Autofish.Services;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Media.Imaging;
using Windows.Storage;

namespace Autofish.Pages;

public sealed class ShotItem
{
    public string FileName { get; set; } = "";
    public string Path { get; set; } = "";
    public DateTime SortTime { get; set; }
    public BitmapImage? Thumb { get; set; }
}

public sealed partial class ScreenshotsPage : Page
{
    private static readonly string[] ImageExts = { ".png", ".jpg", ".jpeg", ".bmp", ".webp" };
    private readonly AppStore _store = AppStore.Instance;
    private bool _loaded;
    private bool _refreshing;
    private bool _descending = true;
    private List<ShotItem> _items = new();
    private double _zoomBaseW, _zoomBaseH, _zoomScale = 1.0;
    private string _zoomFileName = "";
    private string _dirSignature = "";
    private DispatcherTimer? _watchTimer;

    /// <summary>截图目录与引擎 exe_dir()/Screenshots 一致，仅在实际截图时由引擎创建。</summary>
    public static string ScreenshotDir => Path.Combine(AppPaths.ExeDir, "Screenshots");

    public ScreenshotsPage()
    {
        InitializeComponent();
        ZoomOverlay.AddHandler(UIElement.PointerWheelChangedEvent,
            new PointerEventHandler(ZoomOverlay_PointerWheelChanged), true);
        Loaded += async (_, _) =>
        {
            _loaded = true;
            await RefreshAsync();
            _dirSignature = DirSignature();
            // 目录内容（新增/删除/修改）变化时自动刷新，无需手动点刷新
            _watchTimer = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(800) };
            _watchTimer.Tick += async (_, _) =>
            {
                string sig = DirSignature();
                if (sig == _dirSignature) return;
                _dirSignature = sig;
                await RefreshAsync();
            };
            _watchTimer.Start();
        };
        Unloaded += (_, _) =>
        {
            _watchTimer?.Stop();
            _watchTimer = null;
        };
    }

    private static string DirSignature()
    {
        string dir = ScreenshotDir;
        if (!Directory.Exists(dir)) return "";
        try
        {
            return string.Join(";", Directory.EnumerateFiles(dir)
                .Where(p => ImageExts.Contains(Path.GetExtension(p), StringComparer.OrdinalIgnoreCase))
                .Select(p =>
                {
                    var fi = new FileInfo(p);
                    return $"{fi.Name}|{fi.LastWriteTimeUtc.Ticks}|{fi.Length}";
                })
                .OrderBy(s => s, StringComparer.Ordinal));
        }
        catch
        {
            return "";
        }
    }

    /// <summary>按可用宽度均分列宽，避免固定 220px 卡片在右侧留下放不下一列的空白。</summary>
    private void UpdateGridColumns()
    {
        if (ShotGrid.ItemsPanelRoot is not ItemsWrapGrid wrap) return;
        double avail = ShotGrid.ActualWidth - 32; // GridView 左右 Padding 各 16
        if (avail <= 0) return;
        const double gap = 8;
        const double minCard = 190;
        const double maxCard = 280;
        int cols = Math.Max(1, (int)Math.Floor((avail + gap) / (minCard + gap)));
        double itemWidth = Math.Clamp((avail - gap * (cols - 1)) / cols, minCard, maxCard);
        wrap.ItemWidth = itemWidth;
    }

    private void ShotGrid_SizeChanged(object sender, SizeChangedEventArgs e) => UpdateGridColumns();

    private async Task RefreshAsync()
    {
        if (_refreshing) return;
        _refreshing = true;
        try
        {
            var loaded = new List<ShotItem>();
            string dir = ScreenshotDir;
            if (Directory.Exists(dir))
            {
                var files = Directory.EnumerateFiles(dir)
                    .Where(p => ImageExts.Contains(Path.GetExtension(p), StringComparer.OrdinalIgnoreCase))
                    .ToArray();
                foreach (var path in files)
                {
                    try
                    {
                        var info = new FileInfo(path);
                        loaded.Add(new ShotItem
                        {
                            FileName = info.Name,
                            Path = path,
                            SortTime = info.LastWriteTime,
                            Thumb = await LoadImageAsync(path, 320)
                        });
                    }
                    catch
                    {
                        // 单张图片读取失败不影响其余图片
                    }
                }
            }

            bool byDate = SortByCombo.SelectedIndex == 0;
            _items = SortItems(loaded, byDate, _descending).ToList();
            ShotGrid.ItemsSource = _items;
            CountText.Text = $"共 {_items.Count} 张";
            EmptyText.Visibility = _items.Count == 0 ? Visibility.Visible : Visibility.Collapsed;
            UpdateGridColumns();
            _dirSignature = DirSignature();
        }
        finally
        {
            _refreshing = false;
        }
    }

    private static IEnumerable<ShotItem> SortItems(IEnumerable<ShotItem> items, bool byDate, bool descending)
    {
        if (byDate)
        {
            return descending
                ? items.OrderByDescending(x => x.SortTime).ThenByDescending(x => x.FileName, StringComparer.OrdinalIgnoreCase)
                : items.OrderBy(x => x.SortTime).ThenBy(x => x.FileName, StringComparer.OrdinalIgnoreCase);
        }
        return descending
            ? items.OrderByDescending(x => x.FileName, StringComparer.OrdinalIgnoreCase)
            : items.OrderBy(x => x.FileName, StringComparer.OrdinalIgnoreCase);
    }

    private static async Task<BitmapImage?> LoadImageAsync(string path, int decodeWidth)
    {
        try
        {
            var file = await StorageFile.GetFileFromPathAsync(path);
            using var stream = await file.OpenAsync(FileAccessMode.Read);
            var bmp = decodeWidth > 0 ? new BitmapImage { DecodePixelWidth = decodeWidth } : new BitmapImage();
            await bmp.SetSourceAsync(stream);
            return bmp;
        }
        catch
        {
            return null;
        }
    }

    private async void SortByCombo_SelectionChanged(object sender, SelectionChangedEventArgs e)
    {
        if (!_loaded) return;
        await RefreshAsync();
    }

    private async void SortOrderButton_Click(object sender, RoutedEventArgs e)
    {
        _descending = !_descending;
        SortOrderButton.Content = _descending ? "降序 ↓" : "升序 ↑";
        await RefreshAsync();
    }

    private async void ShotGrid_ItemClick(object sender, ItemClickEventArgs e)
    {
        if (e.ClickedItem is not ShotItem item) return;
        await ShowZoomAsync(item);
    }

    private async Task ShowZoomAsync(ShotItem item)
    {
        var full = await LoadImageAsync(item.Path, 0);
        if (full == null)
        {
            _store.ShowToast("图片读取失败：" + item.FileName, ToastKind.Error, 2800);
            return;
        }
        _zoomBaseW = Math.Max(1, full.PixelWidth);
        _zoomBaseH = Math.Max(1, full.PixelHeight);
        _zoomScale = 1.0;
        _zoomFileName = item.FileName;
        ZoomImage.Source = full;
        ApplyZoom();
        ZoomOverlay.Visibility = Visibility.Visible;
        ZoomOverlay.Focus(FocusState.Keyboard);
    }

    private void ApplyZoom()
    {
        ZoomImage.Width = Math.Max(1, _zoomBaseW * _zoomScale);
        ZoomImage.Height = Math.Max(1, _zoomBaseH * _zoomScale);
        ZoomCaption.Text = $"{_zoomFileName} · {Math.Round(_zoomScale * 100)}% · 滚轮缩放 / Esc 关闭";
    }

    private void ZoomOverlay_PointerWheelChanged(object sender, PointerRoutedEventArgs e)
    {
        if (ZoomOverlay.Visibility != Visibility.Visible) return;
        int delta = e.GetCurrentPoint(ZoomOverlay).Properties.MouseWheelDelta;
        if (delta == 0) return;
        ApplyWheelDelta(delta);
        e.Handled = true;
    }

    private void ApplyWheelDelta(int delta)
    {
        if (ZoomOverlay.Visibility != Visibility.Visible || delta == 0) return;
        double factor = delta > 0 ? 1.15 : 1.0 / 1.15;
        _zoomScale = Math.Clamp(_zoomScale * factor, 0.1, 12.0);
        ApplyZoom();
    }

    private void ZoomOverlay_KeyDown(object sender, KeyRoutedEventArgs e)
    {
        if (e.Key == Windows.System.VirtualKey.Escape)
        {
            CloseZoom();
            e.Handled = true;
        }
    }

    private void ZoomClose_Click(object sender, RoutedEventArgs e) => CloseZoom();

    private void CloseZoom()
    {
        ZoomOverlay.Visibility = Visibility.Collapsed;
        ZoomImage.Source = null;
        ZoomCaption.Text = "";
        ShotGrid.Focus(FocusState.Programmatic);
    }

    private void OpenFolder_Click(object sender, RoutedEventArgs e)
    {
        string dir = ScreenshotDir;
        if (!Directory.Exists(dir))
        {
            _store.ShowToast("截图文件夹尚不存在（开启「钓到传奇品质截图」并钓到传奇后自动生成）", ToastKind.Info, 3200);
            return;
        }
        try
        {
            Process.Start(new ProcessStartInfo { FileName = dir, UseShellExecute = true });
        }
        catch (Exception ex)
        {
            _store.ShowToast("打开截图文件夹失败：" + ex.Message, ToastKind.Error, 2800);
        }
    }

    // 仅用于自检，复用真实事件路径（--selftest=1 调用，正常流程不触发）
    public void TestSetSort(int by, bool descending)
    {
        SortByCombo.SelectedIndex = by;
        _descending = descending;
        SortOrderButton.Content = descending ? "降序 ↓" : "升序 ↑";
        _ = RefreshAsync();
    }
    public Task TestClickFirstAsync() => _items.Count > 0 ? ShowZoomAsync(_items[0]) : Task.CompletedTask;
    public void TestWheel(int delta) => ApplyWheelDelta(delta);
    public void TestEscape() => CloseZoom();

    /// <summary>仅用于自检：返回当前列表数量、排序方式、方向与放大状态。</summary>
    public string DescribeState()
    {
        string first = _items.Count > 0 ? _items[0].FileName : "(none)";
        double itemW = (ShotGrid.ItemsPanelRoot as ItemsWrapGrid)?.ItemWidth ?? 0;
        return $"count={_items.Count} by={(SortByCombo.SelectedIndex == 0 ? "date" : "name")} " +
               $"order={(_descending ? "desc" : "asc")} first={first} itemW={itemW:0} " +
               $"zoom={(ZoomOverlay.Visibility == Visibility.Visible ? "open" : "closed")} scale={_zoomScale:0.00}";
    }
}
