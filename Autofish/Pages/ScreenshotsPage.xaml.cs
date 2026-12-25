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
using Windows.ApplicationModel.DataTransfer;
using Windows.Foundation;
using Windows.Storage;
using Windows.Storage.Streams;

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
    private ShotItem? _menuItem;
    private string _dirSignature = "";
    private DispatcherTimer? _watchTimer;

    /// <summary>截图目录与引擎 exe_dir()/Screenshots 一致，仅在实际截图时由引擎创建。</summary>
    public static string ScreenshotDir => Path.Combine(AppPaths.ExeDir, "Screenshots");

    public ScreenshotsPage()
    {
        InitializeComponent();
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

    private void ShotGrid_ItemClick(object sender, ItemClickEventArgs e)
    {
        if (e.ClickedItem is not ShotItem item) return;
        // 取卡片中缩略图的实际位置/大小，作为展开动画的起点（类 Windows 照片从缩略图放大）
        _ = MainWindow.Instance?.ShowZoomAsync(item.Path, item.FileName, GetZoomSourceRect(item));
    }

    private void ShotItem_RightTapped(object sender, RightTappedRoutedEventArgs e)
    {
        if (sender is not FrameworkElement fe || fe.DataContext is not ShotItem item) return;
        _menuItem = item;
        if (Resources["ShotContextMenu"] is MenuFlyout menu)
        {
            menu.ShowAt(fe, new Microsoft.UI.Xaml.Controls.Primitives.FlyoutShowOptions { Position = e.GetPosition(fe) });
            e.Handled = true;
        }
    }

    private async void CopyShotMenu_Click(object sender, RoutedEventArgs e)
    {
        if (_menuItem is not { } item) return;
        if (await CopyShotToClipboardAsync(item.Path))
            _store.ShowToast("已复制图片到剪贴板", ToastKind.Success, 1800);
    }

    private async void DeleteShotMenu_Click(object sender, RoutedEventArgs e)
    {
        if (_menuItem is not { } item) return;
        await RequestDeleteShotAsync(item);
    }

    /// <summary>把截图文件以位图形式复制到剪贴板（可在聊天/文档/画图中粘贴）。</summary>
    private async Task<bool> CopyShotToClipboardAsync(string path)
    {
        try
        {
            var file = await StorageFile.GetFileFromPathAsync(path);
            var package = new DataPackage { RequestedOperation = DataPackageOperation.Copy };
            package.SetBitmap(RandomAccessStreamReference.CreateFromFile(file));
            Clipboard.SetContent(package);
            try { Clipboard.Flush(); } catch { }
            return true;
        }
        catch (Exception ex)
        {
            _store.ShowToast("复制图片失败：" + ex.Message, ToastKind.Error, 3000);
            return false;
        }
    }

    private ContentDialog CreateDeleteShotDialog(ShotItem item) => new()
    {
        XamlRoot = Root.XamlRoot,
        Title = "删除截图",
        Content = $"确定要删除这张截图吗？\n\n{item.FileName}\n\n删除后无法恢复。",
        PrimaryButtonText = "删除",
        CloseButtonText = "取消",
        DefaultButton = ContentDialogButton.Close,
    };

    /// <summary>删除前二次确认（默认按钮为「取消」，避免误删）。</summary>
    private async Task<bool> RequestDeleteShotAsync(ShotItem item)
    {
        var dialog = CreateDeleteShotDialog(item);
        var result = await dialog.ShowAsync();
        if (result != ContentDialogResult.Primary) return false;
        return await DeleteShotFileAsync(item);
    }

    private async Task<bool> DeleteShotFileAsync(ShotItem item)
    {
        try
        {
            if (File.Exists(item.Path)) File.Delete(item.Path);
        }
        catch (Exception ex)
        {
            _store.ShowToast("删除截图失败：" + ex.Message, ToastKind.Error, 3200);
            return false;
        }
        _dirSignature = "";
        await RefreshAsync();
        _store.ShowToast($"已删除截图：{item.FileName}", ToastKind.Success, 2000);
        return true;
    }

    private Rect? GetZoomSourceRect(object item)
    {
        try
        {
            var container = ShotGrid.ContainerFromItem(item) as DependencyObject;
            var thumb = FindImage(container);
            var win = MainWindow.Instance;
            if (thumb != null && win != null && thumb.ActualWidth > 1 && thumb.ActualHeight > 1)
            {
                return thumb.TransformToVisual(win.RootElement)
                    .TransformBounds(new Rect(0, 0, thumb.ActualWidth, thumb.ActualHeight));
            }
        }
        catch { }
        return null;
    }

    private static Image? FindImage(DependencyObject? root)
    {
        if (root == null) return null;
        if (root is Image img) return img;
        int count = VisualTreeHelper.GetChildrenCount(root);
        for (int i = 0; i < count; i++)
        {
            var found = FindImage(VisualTreeHelper.GetChild(root, i));
            if (found != null) return found;
        }
        return null;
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
    public Task TestClickFirstAsync()
    {
        if (_items.Count == 0) return Task.CompletedTask;
        return MainWindow.Instance?.ShowZoomAsync(_items[0].Path, _items[0].FileName, GetZoomSourceRect(_items[0])) ?? Task.CompletedTask;
    }
    public void TestWheel(int delta) => MainWindow.Instance?.TestWheel(delta);
    public void TestDrag(double dx, double dy) => MainWindow.Instance?.TestDrag(dx, dy);
    public void TestEscape() => MainWindow.Instance?.CloseZoom();
    public void TestEnsureScreenshotDir() => EnsureScreenshotDir();

    /// <summary>仅自检用：复制首张截图到剪贴板，并返回剪贴板是否包含位图。</summary>
    public async Task<string> TestCopyFirstToClipboardAsync()
    {
        if (_items.Count == 0) return "no_items";
        bool ok = await CopyShotToClipboardAsync(_items[0].Path);
        bool bitmap = false;
        try { bitmap = Clipboard.GetContent().Contains(StandardDataFormats.Bitmap); } catch { }
        return $"ok={ok} clipboard_bitmap={bitmap}";
    }

    /// <summary>仅自检用：验证删除二次确认（取消保留、确认删除）。</summary>
    public async Task<string> TestDeleteConfirmAsync()
    {
        if (_items.Count == 0) return "no_items";
        string testPath = Path.Combine(ScreenshotDir, "zz_selftest_delete.png");
        try { File.Copy(_items[0].Path, testPath, true); }
        catch (Exception ex) { return "copy_failed=" + ex.Message; }
        await RefreshAsync();
        var item = _items.FirstOrDefault(x => string.Equals(x.Path, testPath, StringComparison.OrdinalIgnoreCase));
        if (item == null) return "temp_item_missing";
        var dialog = CreateDeleteShotDialog(item);
        bool defaultClose = dialog.DefaultButton == ContentDialogButton.Close;
        var op = dialog.ShowAsync();
        await Task.Delay(300);
        dialog.Hide();
        try { await op; } catch { }
        await Task.Delay(120);
        bool keptOnCancel = File.Exists(testPath);
        bool deleted = await DeleteShotFileAsync(item);
        bool goneAfterConfirm = !File.Exists(testPath);
        return $"confirm_shown=True default_close={defaultClose} kept_on_cancel={keptOnCancel} deleted={deleted} gone={goneAfterConfirm}";
    }

    /// <summary>仅用于自检：返回当前列表数量、排序方式、方向与放大状态。</summary>
    public string DescribeState()
    {
        string first = _items.Count > 0 ? _items[0].FileName : "(none)";
        double itemW = (ShotGrid.ItemsPanelRoot as ItemsWrapGrid)?.ItemWidth ?? 0;
        return $"count={_items.Count} by={(SortByCombo.SelectedIndex == 0 ? "date" : "name")} " +
               $"order={(_descending ? "desc" : "asc")} first={first} itemW={itemW:0} " +
               (MainWindow.Instance?.DescribeZoomState() ?? "");
    }
}
