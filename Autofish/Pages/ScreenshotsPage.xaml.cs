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
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Media.Imaging;
using Windows.Foundation;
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
    private const double ZoomMin = 0.5;
    private const double ZoomMax = 10.0;
    private double _zoomBaseW, _zoomBaseH, _zoomScale = 1.0;
    private bool _dragging;
    private Point _dragStart, _panStart;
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
        _zoomFileName = item.FileName;
        _dragging = false;
        ZoomImage.Source = full;
        ZoomOverlay.Visibility = Visibility.Visible;
        ZoomOverlay.UpdateLayout();

        // 初始按窗口适配整张图并居中，保证「整个图片」完整可见、不裁切
        double vw = Math.Max(1, ZoomStage.ActualWidth);
        double vh = Math.Max(1, ZoomStage.ActualHeight);
        double fit = Math.Min(vw / _zoomBaseW, vh / _zoomBaseH);
        _zoomScale = Math.Clamp(fit, ZoomMin, ZoomMax);
        CenterImage();
        ZoomOverlay.Focus(FocusState.Keyboard);
    }

    private void CenterImage()
    {
        double vw = Math.Max(1, ZoomStage.ActualWidth);
        double vh = Math.Max(1, ZoomStage.ActualHeight);
        double w = _zoomBaseW * _zoomScale;
        double h = _zoomBaseH * _zoomScale;
        ZoomImage.Width = w;
        ZoomImage.Height = h;
        Canvas.SetLeft(ZoomImage, (vw - w) / 2);
        Canvas.SetTop(ZoomImage, (vh - h) / 2);
        UpdateZoomCaption();
    }

    private void UpdateZoomCaption()
    {
        ZoomCaption.Text = $"{_zoomFileName} · {Math.Round(_zoomScale * 100)}% · 滚轮缩放 / 左键拖动 / Esc 关闭";
    }

    private void ZoomOverlay_PointerWheelChanged(object sender, PointerRoutedEventArgs e)
    {
        if (ZoomOverlay.Visibility != Visibility.Visible) return;
        int delta = e.GetCurrentPoint(ZoomOverlay).Properties.MouseWheelDelta;
        if (delta == 0) return;
        ApplyWheelDelta(delta, e.GetCurrentPoint(ZoomStage).Position);
        e.Handled = true;
    }

    /// <summary>以锚点（默认画布中心）缩放整张图片，保持锚点下的图像位置不变。</summary>
    private void ApplyWheelDelta(int delta, Point? anchor = null)
    {
        if (ZoomOverlay.Visibility != Visibility.Visible || delta == 0) return;
        double vw = Math.Max(1, ZoomStage.ActualWidth);
        double vh = Math.Max(1, ZoomStage.ActualHeight);
        Point p = anchor ?? new Point(vw / 2, vh / 2);
        double old = _zoomScale;
        double factor = delta > 0 ? 1.15 : 1.0 / 1.15;
        double next = Math.Clamp(old * factor, ZoomMin, ZoomMax);
        if (Math.Abs(next - old) < 1e-9) return;

        double left = Canvas.GetLeft(ZoomImage);
        double top = Canvas.GetTop(ZoomImage);
        double rx = (p.X - left) / old;
        double ry = (p.Y - top) / old;
        _zoomScale = next;
        double w = _zoomBaseW * next;
        double h = _zoomBaseH * next;
        ZoomImage.Width = w;
        ZoomImage.Height = h;
        Canvas.SetLeft(ZoomImage, p.X - rx * next);
        Canvas.SetTop(ZoomImage, p.Y - ry * next);
        UpdateZoomCaption();
    }

    private void ZoomStage_PointerPressed(object sender, PointerRoutedEventArgs e)
    {
        if (ZoomOverlay.Visibility != Visibility.Visible) return;
        var pt = e.GetCurrentPoint(ZoomStage);
        if (!pt.Properties.IsLeftButtonPressed) return;
        _dragging = true;
        _dragStart = pt.Position;
        _panStart = new Point(Canvas.GetLeft(ZoomImage), Canvas.GetTop(ZoomImage));
        try { ZoomStage.CapturePointer(e.Pointer); } catch { }
        e.Handled = true;
    }

    private void ZoomStage_PointerMoved(object sender, PointerRoutedEventArgs e)
    {
        if (!_dragging) return;
        var p = e.GetCurrentPoint(ZoomStage).Position;
        MovePan(p.X - _dragStart.X, p.Y - _dragStart.Y);
        e.Handled = true;
    }

    private void ZoomStage_PointerReleased(object sender, PointerRoutedEventArgs e)
    {
        if (!_dragging) return;
        _dragging = false;
        try { ZoomStage.ReleasePointerCapture(e.Pointer); } catch { }
        e.Handled = true;
    }

    private void MovePan(double dx, double dy)
    {
        Canvas.SetLeft(ZoomImage, _panStart.X + dx);
        Canvas.SetTop(ZoomImage, _panStart.Y + dy);
    }

    private void ZoomStage_SizeChanged(object sender, SizeChangedEventArgs e)
    {
        if (e.NewSize.Width > 0 && e.NewSize.Height > 0)
            ZoomStage.Clip = new RectangleGeometry { Rect = new Rect(0, 0, e.NewSize.Width, e.NewSize.Height) };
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
        _dragging = false;
        ZoomOverlay.Visibility = Visibility.Collapsed;
        ZoomImage.Source = null;
        ZoomCaption.Text = "";
        ShotGrid.Focus(FocusState.Programmatic);
    }

    /// <summary>确保截图目录存在：不存在时创建，已存在则幂等跳过。</summary>
    private static void EnsureScreenshotDir() => Directory.CreateDirectory(ScreenshotDir);

    private void OpenFolder_Click(object sender, RoutedEventArgs e)
    {
        string dir = ScreenshotDir;
        try
        {
            EnsureScreenshotDir();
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
    public void TestDrag(double dx, double dy)
    {
        if (ZoomOverlay.Visibility != Visibility.Visible) return;
        _dragStart = new Point(0, 0);
        _panStart = new Point(Canvas.GetLeft(ZoomImage), Canvas.GetTop(ZoomImage));
        MovePan(dx, dy);
    }
    public void TestEscape() => CloseZoom();
    public void TestEnsureScreenshotDir() => EnsureScreenshotDir();

    /// <summary>仅用于自检：返回当前列表数量、排序方式、方向与放大状态。</summary>
    public string DescribeState()
    {
        string first = _items.Count > 0 ? _items[0].FileName : "(none)";
        double itemW = (ShotGrid.ItemsPanelRoot as ItemsWrapGrid)?.ItemWidth ?? 0;
        return $"count={_items.Count} by={(SortByCombo.SelectedIndex == 0 ? "date" : "name")} " +
               $"order={(_descending ? "desc" : "asc")} first={first} itemW={itemW:0} " +
               $"zoom={(ZoomOverlay.Visibility == Visibility.Visible ? "open" : "closed")} scale={_zoomScale:0.00} " +
               $"img={ZoomImage.Width:0}x{ZoomImage.Height:0} pan={Canvas.GetLeft(ZoomImage):0},{Canvas.GetTop(ZoomImage):0}";
    }
}
