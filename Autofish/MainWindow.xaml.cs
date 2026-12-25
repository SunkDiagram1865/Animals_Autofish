using System;
using System.IO;
using System.Numerics;
using System.Text;
using System.Text.Json.Nodes;
using System.Threading.Tasks;
using Autofish.Dialogs;
using Autofish.Models;
using Autofish.Pages;
using Autofish.Services;
using Microsoft.UI;
using Microsoft.UI.Dispatching;
using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Media.Imaging;
using Windows.ApplicationModel.DataTransfer;
using Windows.Foundation;
using Windows.Graphics;
using Windows.Storage;
using Windows.Storage.Streams;
using WinRT.Interop;

namespace Autofish;

public sealed partial class MainWindow : Window
{
    private readonly AppStore _store = AppStore.Instance;
    private readonly DispatcherQueue _dq;
    private readonly DispatcherQueueTimer _toastTimer;

    private string _appliedBackdrop = "";
    private string _appliedTheme = "\u0000";
    private bool _selfTestMode;

    public static MainWindow? Instance { get; private set; }

    private const double ZoomMin = 0.5;
    private const double ZoomMax = 10.0;
    private const double ZoomOpenMs = 240;
    private const double ZoomCloseMs = 220;
    private const double ZoomSmoothTauMs = 70;
    private const double ZoomOpenOpacityMs = 200;
    private double _zoomBaseW, _zoomBaseH;
    // 当前渲染值 + 目标值：滚轮/双击只改目标，由渲染循环逐帧平滑逼近（视图中心缩放）
    private double _zoomScale = 1.0, _zoomPanX, _zoomPanY;
    private double _zoomTargetScale = 1.0, _zoomTargetPanX, _zoomTargetPanY;
    private bool _zoomSmoothing, _zoomOpening, _zoomRenderHooked;
    private bool _zoomClosing;
    private double _zoomOpenFromScale, _zoomOpenFromX, _zoomOpenFromY;
    private double _zoomCloseFromScale, _zoomCloseFromX, _zoomCloseFromY, _zoomCloseFromOpacity;
    private double _zoomThumbScale = 0.5, _zoomThumbPanX, _zoomThumbPanY;
    private long _zoomOpenStartTick, _zoomLastTick, _zoomCloseStartTick;
    private bool _dragging;
    private Point _dragStart, _panStart;
    private string _zoomFileName = "";
    private string _zoomPath = "";
    private string _zoomFileSize = "";
    private int _zoomOpenSeq;

    /// <summary>窗口根元素（供截图页计算缩略图在窗口中的位置，实现从缩略图放大展开的动画）。</summary>
    public UIElement RootElement => RootGrid;

    public MainWindow()
    {
        Instance = this;
        InitializeComponent();
        ZoomOverlay.AddHandler(UIElement.PointerWheelChangedEvent,
            new PointerEventHandler(ZoomOverlay_PointerWheelChanged), true);
        // 图片缩放/平移走合成层属性（不改布局），由渲染循环逐帧插值平滑变化
        ZoomImage.CenterPoint = new Vector3(0, 0, 0);

        Title = AppDefaults.AppTitle;
        ExtendsContentIntoTitleBar = true;
        SetTitleBar(AppTitleBar);

        _dq = DispatcherQueue.GetForCurrentThread();
        _store.Attach(_dq);
        _store.Changed += OnStoreChanged;
        _store.ToastRequested += OnToastRequested;
        _store.MinimizeRequested += OnMinimizeRequested;

        _toastTimer = _dq.CreateTimer();
        _toastTimer.IsRepeating = false;
        _toastTimer.Interval = TimeSpan.FromMilliseconds(2600);
        _toastTimer.Tick += (_, _) => ToastBar.IsOpen = false;

        InitWindow();
        ApplyPrefs();

        RootGrid.Loaded += async (_, _) =>
        {
            ApplyPrefs();
            if (NavView.SelectedItem == null) NavView.SelectedItem = HomeItem;
            await _store.InitializeAsync();
            ApplyPrefs();
            UpdateStatus();

            if (ArgValue("selftest") == "1")
            {
                await RunSelfTestAsync();
                return;
            }
            ApplyStartupArgs();
            _ = CheckUpdateOnStartupAsync();
        };

        Closed += (_, _) =>
        {
            _store.Changed -= OnStoreChanged;
            _store.ToastRequested -= OnToastRequested;
            _store.MinimizeRequested -= OnMinimizeRequested;
            _store.Shutdown();
        };
    }

    private void InitWindow()
    {
        try
        {
            var hwnd = WindowNative.GetWindowHandle(this);
            var windowId = Win32Interop.GetWindowIdFromWindow(hwnd);
            var appWindow = AppWindow.GetFromWindowId(windowId);
            appWindow.Resize(new SizeInt32(1180, 800));
            var workArea = DisplayArea.GetFromWindowId(windowId, DisplayAreaFallback.Primary).WorkArea;
            appWindow.Move(new PointInt32(
                workArea.X + Math.Max(0, (workArea.Width - 1180) / 2),
                workArea.Y + Math.Max(0, (workArea.Height - 800) / 2)));
            appWindow.TitleBar.PreferredHeightOption = TitleBarHeightOption.Tall;
            var ico = AppPaths.FindAsset("icon.ico");
            if (ico != null) appWindow.SetIcon(ico);
        }
        catch
        {
            // 窗口尺寸/图标设置失败不影响运行
        }
    }

    private void ApplyPrefs()
    {
        var backdrop = _store.BackdropPref;
        if (backdrop != _appliedBackdrop)
        {
            _appliedBackdrop = backdrop;
            ApplyBackdrop(backdrop);
        }

        var theme = _store.ThemePref;
        if (theme != _appliedTheme)
        {
            _appliedTheme = theme;
            ApplyTheme(theme);
        }
    }

    private void ApplyBackdrop(string pref)
    {
        try
        {
            SystemBackdrop = pref == "acrylic" ? new DesktopAcrylicBackdrop() : new MicaBackdrop();
        }
        catch
        {
            // 材质设置失败时保持当前材质
        }
    }

    private void ApplyTheme(string pref)
    {
        RootGrid.RequestedTheme = pref switch
        {
            "light" => ElementTheme.Light,
            "dark" => ElementTheme.Dark,
            _ => ElementTheme.Default
        };

        bool dark = pref switch
        {
            "light" => false,
            "dark" => true,
            _ => Application.Current.RequestedTheme == ApplicationTheme.Dark
        };
        ThemeState.Dark = dark;
        ApplyCaptionTheme(dark);
    }

    private void ApplyCaptionTheme(bool dark)
    {
        try
        {
            var bar = AppWindow.TitleBar;
            var foreground = dark ? Colors.White : Colors.Black;
            bar.ButtonForegroundColor = foreground;
            bar.ButtonHoverForegroundColor = foreground;
            bar.ButtonHoverBackgroundColor = dark
                ? Windows.UI.Color.FromArgb(24, 255, 255, 255)
                : Windows.UI.Color.FromArgb(24, 0, 0, 0);
            bar.ButtonBackgroundColor = Colors.Transparent;
            bar.ButtonInactiveBackgroundColor = Colors.Transparent;
        }
        catch
        {
            // 忽略标题栏配色异常
        }
    }

    private void UpdateStatus()
    {
        // 引擎暂停（鱼桶满 / 鱼饵不足）时 running=false，但状态是「已暂停」而非「已停止」
        bool paused = _store.StateText == "已暂停";
        StatusText.Text = paused ? "已暂停" : (_store.Running ? "运行中" : "已停止");
        var color = paused
            ? (ThemeState.Dark ? Windows.UI.Color.FromArgb(255, 0xE3, 0xA0, 0x3B) : Windows.UI.Color.FromArgb(255, 0xB2, 0x6A, 0x00))
            : _store.Running
                ? (ThemeState.Dark ? Windows.UI.Color.FromArgb(255, 0x6C, 0xCB, 0x5F) : Windows.UI.Color.FromArgb(255, 0x0E, 0x70, 0x0E))
                : (ThemeState.Dark ? Windows.UI.Color.FromArgb(255, 0x9C, 0xA3, 0xAF) : Windows.UI.Color.FromArgb(255, 0x6B, 0x72, 0x80));
        StatusDot.Fill = new SolidColorBrush(color);
    }

    private void OnStoreChanged()
    {
        ApplyPrefs();
        UpdateStatus();
    }

    private void OnToastRequested(string message, ToastKind kind)
    {
        _dq.TryEnqueue(() =>
        {
            ToastBar.Severity = kind switch
            {
                ToastKind.Success => InfoBarSeverity.Success,
                ToastKind.Error => InfoBarSeverity.Error,
                _ => InfoBarSeverity.Informational
            };
            ToastBar.Message = message;
            ToastBar.IsOpen = true;
            _toastTimer.Stop();
            _toastTimer.Start();
        });
    }

    private void OnMinimizeRequested()
    {
        // 自检只验证请求次数与时机，不真的最小化窗口（避免影响后续断言与抓图）
        if (_selfTestMode) return;
        _dq.TryEnqueue(() =>
        {
            try
            {
                if (AppWindow.Presenter is OverlappedPresenter presenter) presenter.Minimize();
            }
            catch
            {
                // 忽略最小化失败
            }
        });
    }

    private void AppTitleBar_PaneToggleRequested(TitleBar sender, object args)
    {
        NavView.IsPaneOpen = !NavView.IsPaneOpen;
    }

    private void NavView_Loaded(object sender, RoutedEventArgs e)
    {
        if (NavView.SelectedItem == null) NavView.SelectedItem = HomeItem;
    }

    private void NavView_SelectionChanged(NavigationView sender, NavigationViewSelectionChangedEventArgs args)
    {
        Type? page = null;
        if (args.IsSettingsSelected)
        {
            page = typeof(SettingsPage);
        }
        else if (args.SelectedItem is NavigationViewItem { Tag: string tag })
        {
            page = tag switch
            {
                "home" => typeof(HomePage),
                "stats" => typeof(StatsPage),
                "driedfish" => typeof(DriedFishPage),
                "console" => typeof(ConsolePage),
                "screenshots" => typeof(ScreenshotsPage),
                "settings" => typeof(SettingsPage),
                "about" => typeof(AboutPage),
                _ => null
            };
        }

        if (page != null && ContentFrame.CurrentSourcePageType != page)
            ContentFrame.Navigate(page);
    }

    // ==================== 测试/验收入口（--goto / --theme / --dialog / --selftest） ====================

    private static string ArgValue(string key)
    {
        foreach (var arg in Environment.GetCommandLineArgs())
        {
            if (arg.StartsWith("--" + key + "=", StringComparison.OrdinalIgnoreCase))
                return arg[(key.Length + 3)..];
        }
        return "";
    }

    // ==================== 全窗口图片放大层 ====================

    private static async Task<BitmapImage?> LoadZoomImageAsync(string path)
    {
        try
        {
            var file = await StorageFile.GetFileFromPathAsync(path);
            using var stream = await file.OpenAsync(FileAccessMode.Read);
            var bmp = new BitmapImage();
            await bmp.SetSourceAsync(stream);
            return bmp;
        }
        catch
        {
            return null;
        }
    }

    public async Task ShowZoomAsync(string path, string fileName, Rect? fromRoot = null)
    {
        int seq = ++_zoomOpenSeq;
        var full = await LoadZoomImageAsync(path);
        if (seq != _zoomOpenSeq) return;
        if (full == null)
        {
            _store.ShowToast("图片读取失败：" + fileName, ToastKind.Error, 2800);
            return;
        }
        _zoomBaseW = Math.Max(1, full.PixelWidth);
        _zoomBaseH = Math.Max(1, full.PixelHeight);
        _zoomFileName = fileName;
        _zoomPath = path;
        try { _zoomFileSize = FormatFileSize(new FileInfo(path).Length); }
        catch { _zoomFileSize = ""; }
        _dragging = false;
        _zoomOpening = false;
        _zoomSmoothing = false;
        _zoomClosing = false;
        ZoomImage.Source = full;
        ZoomImage.Width = _zoomBaseW;
        ZoomImage.Height = _zoomBaseH;
        ZoomOverlay.Opacity = 0;
        ZoomOverlay.Visibility = Visibility.Visible;
        ZoomOverlay.UpdateLayout();

        // 以整个程序窗口为画布，适配整张图并居中
        double vw = Math.Max(1, ZoomStage.ActualWidth);
        double vh = Math.Max(1, ZoomStage.ActualHeight);
        double fit = Math.Clamp(Math.Min(vw / _zoomBaseW, vh / _zoomBaseH), ZoomMin, ZoomMax);
        double finalX = (vw - _zoomBaseW * fit) / 2;
        double finalY = (vh - _zoomBaseH * fit) / 2;

        // 起始状态：默认居中 86% 大小放大；点击缩略图打开时从缩略图位置/尺寸放大（类 Windows 照片）
        double startScale = Math.Max(0.05, fit * 0.86);
        double startX = (vw - _zoomBaseW * startScale) / 2;
        double startY = (vh - _zoomBaseH * startScale) / 2;
        if (fromRoot is Rect srcRoot)
        {
            try
            {
                var src = RootGrid.TransformToVisual(ZoomStage).TransformBounds(srcRoot);
                if (src.Width > 2 && src.Height > 2)
                {
                    startScale = Math.Clamp(src.Width / _zoomBaseW, 0.05, ZoomMax);
                    startX = src.X;
                    startY = src.Y;
                }
            }
            catch { }
        }

        _zoomTargetScale = fit;
        _zoomTargetPanX = finalX;
        _zoomTargetPanY = finalY;
        _zoomThumbScale = startScale;
        _zoomThumbPanX = startX;
        _zoomThumbPanY = startY;
        _zoomOpenFromScale = startScale;
        _zoomOpenFromX = startX;
        _zoomOpenFromY = startY;
        ApplyZoomVisual(startScale, startX, startY);
        _zoomOpening = true;
        _zoomOpenStartTick = Environment.TickCount64;
        UpdateZoomCaption();
        EnsureZoomRenderLoop();
        ZoomOverlay.Focus(FocusState.Keyboard);
    }

    /// <summary>写入当前渲染值（合成层 Scale/Translation，不改布局）。</summary>
    private void ApplyZoomVisual(double scale, double panX, double panY)
    {
        _zoomScale = scale;
        _zoomPanX = panX;
        _zoomPanY = panY;
        ZoomImage.CenterPoint = new Vector3(0, 0, 0);
        ZoomImage.Scale = new Vector3((float)scale, (float)scale, 1);
        ZoomImage.Translation = new Vector3((float)panX, (float)panY, 0);
    }

    /// <summary>设定缩放/平移目标，由渲染循环逐帧平滑逼近（中心缩放）。</summary>
    private void SetZoomTargetAnimated(double scale, double panX, double panY)
    {
        _zoomTargetScale = scale;
        _zoomTargetPanX = panX;
        _zoomTargetPanY = panY;
        _zoomSmoothing = true;
        EnsureZoomRenderLoop();
        UpdateZoomCaption();
    }

    private void EnsureZoomRenderLoop()
    {
        if (_zoomRenderHooked) return;
        _zoomRenderHooked = true;
        _zoomLastTick = Environment.TickCount64;
        CompositionTarget.Rendering += ZoomRenderTick;
    }

    private void StopZoomRenderLoopIfIdle()
    {
        if (!_zoomRenderHooked) return;
        if (_zoomOpening || _zoomSmoothing || _zoomClosing || _dragging) return;
        _zoomRenderHooked = false;
        CompositionTarget.Rendering -= ZoomRenderTick;
    }

    /// <summary>每帧渲染回调：打开动画按 240ms ease-out 展开；滚轮/双击则指数平滑逼近目标。</summary>
    private void ZoomRenderTick(object? sender, object e)
    {
        long now = Environment.TickCount64;
        double dt = (now - _zoomLastTick) / 1000.0;
        _zoomLastTick = now;
        if (_zoomClosing)
        {
            // 关闭动画：向缩略图位置/尺寸平滑缩小，同时遮罩淡出
            double t = Math.Clamp((now - _zoomCloseStartTick) / ZoomCloseMs, 0, 1);
            double k = t * t * (3 - 2 * t);
            ApplyZoomVisual(
                _zoomCloseFromScale + (_zoomThumbScale - _zoomCloseFromScale) * k,
                _zoomCloseFromX + (_zoomThumbPanX - _zoomCloseFromX) * k,
                _zoomCloseFromY + (_zoomThumbPanY - _zoomCloseFromY) * k);
            ZoomOverlay.Opacity = _zoomCloseFromOpacity * (1 - k);
            if (t >= 1) FinishCloseZoom();
        }
        else if (_zoomOpening)
        {
            double t = Math.Clamp((now - _zoomOpenStartTick) / ZoomOpenMs, 0, 1);
            double k = 1 - Math.Pow(1 - t, 3);
            ApplyZoomVisual(
                _zoomOpenFromScale + (_zoomTargetScale - _zoomOpenFromScale) * k,
                _zoomOpenFromX + (_zoomTargetPanX - _zoomOpenFromX) * k,
                _zoomOpenFromY + (_zoomTargetPanY - _zoomOpenFromY) * k);
            double ft = Math.Clamp((now - _zoomOpenStartTick) / ZoomOpenOpacityMs, 0, 1);
            ZoomOverlay.Opacity = ft * ft * (3 - 2 * ft);
            if (t >= 1)
            {
                _zoomOpening = false;
                ApplyZoomVisual(_zoomTargetScale, _zoomTargetPanX, _zoomTargetPanY);
                ZoomOverlay.Opacity = 1;
            }
        }
        else if (_zoomSmoothing)
        {
            if (dt < 0.001) dt = 0.001;
            double a = 1 - Math.Exp(-dt / (ZoomSmoothTauMs / 1000.0));
            double s = _zoomScale + (_zoomTargetScale - _zoomScale) * a;
            double x = _zoomPanX + (_zoomTargetPanX - _zoomPanX) * a;
            double y = _zoomPanY + (_zoomTargetPanY - _zoomPanY) * a;
            bool done = Math.Abs(_zoomTargetScale - s) < 0.0005 &&
                        Math.Abs(_zoomTargetPanX - x) < 0.05 &&
                        Math.Abs(_zoomTargetPanY - y) < 0.05;
            if (done)
            {
                s = _zoomTargetScale;
                x = _zoomTargetPanX;
                y = _zoomTargetPanY;
                _zoomSmoothing = false;
            }
            ApplyZoomVisual(s, x, y);
        }
        StopZoomRenderLoopIfIdle();
    }

    private static string FormatFileSize(long bytes)
    {
        if (bytes < 1024) return $"{bytes} B";
        if (bytes < 1024 * 1024) return $"{bytes / 1024.0:0.#} KB";
        return $"{bytes / (1024.0 * 1024.0):0.##} MB";
    }

    private void UpdateZoomCaption()
    {
        ZoomCaption.Text = $"{_zoomFileName} · {Math.Round(_zoomTargetScale * 100)}% · {_zoomFileSize}";
    }

    private void ZoomOverlay_PointerWheelChanged(object sender, PointerRoutedEventArgs e)
    {
        if (ZoomOverlay.Visibility != Visibility.Visible) return;
        int delta = e.GetCurrentPoint(ZoomOverlay).Properties.MouseWheelDelta;
        if (delta == 0) return;
        ApplyWheelDelta(delta);
        e.Handled = true;
    }

    /// <summary>以视图中心为锚点缩放整张图片（不跟随鼠标位置），由渲染循环平滑逼近目标。</summary>
    private void ApplyWheelDelta(int delta)
    {
        if (ZoomOverlay.Visibility != Visibility.Visible || delta == 0) return;
        if (_zoomClosing) return;
        // 打开动画进行中：先停在当前画面，再从当前位置平滑缩放
        if (_zoomOpening)
        {
            _zoomOpening = false;
            ZoomOverlay.Opacity = 1;
            _zoomTargetScale = _zoomScale;
            _zoomTargetPanX = _zoomPanX;
            _zoomTargetPanY = _zoomPanY;
        }
        double vw = Math.Max(1, ZoomStage.ActualWidth);
        double vh = Math.Max(1, ZoomStage.ActualHeight);
        double cx = vw / 2, cy = vh / 2;
        double old = _zoomTargetScale;
        double factor = delta > 0 ? 1.15 : 1.0 / 1.15;
        double next = Math.Clamp(old * factor, ZoomMin, ZoomMax);
        if (Math.Abs(next - old) < 1e-9) return;

        double rx = (cx - _zoomTargetPanX) / old;
        double ry = (cy - _zoomTargetPanY) / old;
        SetZoomTargetAnimated(next, cx - rx * next, cy - ry * next);
    }

    private void ZoomStage_PointerPressed(object sender, PointerRoutedEventArgs e)
    {
        if (ZoomOverlay.Visibility != Visibility.Visible) return;
        if (_zoomClosing) return;
        var pt = e.GetCurrentPoint(ZoomStage);
        if (!pt.Properties.IsLeftButtonPressed) return;
        // 拖动立即接管当前画面：停止动画/平滑，图片 1:1 跟手
        _zoomOpening = false;
        _zoomSmoothing = false;
        ZoomOverlay.Opacity = 1;
        _zoomTargetScale = _zoomScale;
        _zoomTargetPanX = _zoomPanX;
        _zoomTargetPanY = _zoomPanY;
        _dragging = true;
        _dragStart = pt.Position;
        _panStart = new Point(_zoomPanX, _zoomPanY);
        try { ZoomStage.CapturePointer(e.Pointer); } catch { }
        e.Handled = true;
    }

    private void ZoomStage_PointerMoved(object sender, PointerRoutedEventArgs e)
    {
        if (!_dragging) return;
        var p = e.GetCurrentPoint(ZoomStage).Position;
        MoveZoomPan(p.X - _dragStart.X, p.Y - _dragStart.Y);
        e.Handled = true;
    }

    private void ZoomStage_PointerReleased(object sender, PointerRoutedEventArgs e)
    {
        if (!_dragging) return;
        _dragging = false;
        try { ZoomStage.ReleasePointerCapture(e.Pointer); } catch { }
        e.Handled = true;
        StopZoomRenderLoopIfIdle();
    }

    private void MoveZoomPan(double dx, double dy)
    {
        double x = _panStart.X + dx;
        double y = _panStart.Y + dy;
        _zoomTargetPanX = x;
        _zoomTargetPanY = y;
        ApplyZoomVisual(_zoomScale, x, y);
    }

    /// <summary>
    /// 双击缩放（与滚轮一致以视图中心为锚）：未到 100% 时放大到 100%，已在 100% 以上时回到适配整图居中。
    /// </summary>
    private void ZoomStage_DoubleTapped(object sender, DoubleTappedRoutedEventArgs e)
    {
        if (ZoomOverlay.Visibility != Visibility.Visible) return;
        if (_zoomClosing) return;
        if (_zoomOpening)
        {
            _zoomOpening = false;
            ZoomOverlay.Opacity = 1;
            _zoomTargetScale = _zoomScale;
            _zoomTargetPanX = _zoomPanX;
            _zoomTargetPanY = _zoomPanY;
        }
        double vw = Math.Max(1, ZoomStage.ActualWidth);
        double vh = Math.Max(1, ZoomStage.ActualHeight);
        double fit = Math.Clamp(Math.Min(vw / _zoomBaseW, vh / _zoomBaseH), ZoomMin, ZoomMax);
        if (_zoomTargetScale < 0.999)
        {
            double cx = vw / 2, cy = vh / 2;
            double rx = (cx - _zoomTargetPanX) / _zoomTargetScale;
            double ry = (cy - _zoomTargetPanY) / _zoomTargetScale;
            const double target = 1.0;
            SetZoomTargetAnimated(target, cx - rx * target, cy - ry * target);
        }
        else
        {
            SetZoomTargetAnimated(fit, (vw - _zoomBaseW * fit) / 2, (vh - _zoomBaseH * fit) / 2);
        }
        e.Handled = true;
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

    private async void ZoomCopyMenu_Click(object sender, RoutedEventArgs e)
    {
        if (string.IsNullOrEmpty(_zoomPath)) return;
        string path = _zoomPath;
        try
        {
            var file = await StorageFile.GetFileFromPathAsync(path);
            var package = new DataPackage { RequestedOperation = DataPackageOperation.Copy };
            package.SetBitmap(RandomAccessStreamReference.CreateFromFile(file));
            Clipboard.SetContent(package);
            try { Clipboard.Flush(); } catch { }
            _store.ShowToast("已复制图片到剪贴板", ToastKind.Success, 1800);
        }
        catch (Exception ex)
        {
            _store.ShowToast("复制图片失败：" + ex.Message, ToastKind.Error, 3000);
        }
    }

    private async void ZoomDeleteMenu_Click(object sender, RoutedEventArgs e)
    {
        if (string.IsNullOrEmpty(_zoomPath)) return;
        string path = _zoomPath;
        string name = _zoomFileName;
        var dialog = new ContentDialog
        {
            XamlRoot = RootGrid.XamlRoot,
            Title = "删除截图",
            Content = $"确定要删除这张截图吗？\n\n{name}\n\n删除后无法恢复。",
            PrimaryButtonText = "删除",
            CloseButtonText = "取消",
            DefaultButton = ContentDialogButton.Close,
        };
        var result = await dialog.ShowAsync();
        if (result != ContentDialogResult.Primary) return;
        try
        {
            if (File.Exists(path)) File.Delete(path);
        }
        catch (Exception ex)
        {
            _store.ShowToast("删除截图失败：" + ex.Message, ToastKind.Error, 3200);
            return;
        }
        CloseZoom();
        _store.ShowToast($"已删除截图：{name}", ToastKind.Success, 2000);
    }

    public void CloseZoom()
    {
        if (ZoomOverlay.Visibility != Visibility.Visible)
        {
            _zoomOpenSeq++;
            return;
        }
        if (_zoomClosing) return;
        _zoomOpenSeq++;
        _dragging = false;
        _zoomOpening = false;
        _zoomSmoothing = false;
        // 关闭动画：从当前画面缩小回缩略图位置（或打开时的起点），遮罩淡出后再真正隐藏
        _zoomCloseFromScale = _zoomScale;
        _zoomCloseFromX = _zoomPanX;
        _zoomCloseFromY = _zoomPanY;
        _zoomCloseFromOpacity = ZoomOverlay.Opacity;
        _zoomCloseStartTick = Environment.TickCount64;
        _zoomClosing = true;
        EnsureZoomRenderLoop();
    }

    private void FinishCloseZoom()
    {
        _zoomClosing = false;
        ZoomOverlay.Visibility = Visibility.Collapsed;
        ZoomImage.Source = null;
        ZoomImage.Scale = new Vector3(1, 1, 1);
        ZoomImage.Translation = new Vector3(0, 0, 0);
        ZoomOverlay.Opacity = 1;
        ZoomCaption.Text = "";
    }

    // 仅用于自检，复用真实事件路径
    public void TestWheel(int delta) => ApplyWheelDelta(delta);
    public void TestDrag(double dx, double dy)
    {
        if (ZoomOverlay.Visibility != Visibility.Visible) return;
        _zoomOpening = false;
        _zoomSmoothing = false;
        ZoomOverlay.Opacity = 1;
        _zoomTargetScale = _zoomScale;
        _zoomTargetPanX = _zoomPanX;
        _zoomTargetPanY = _zoomPanY;
        _dragStart = new Point(0, 0);
        _panStart = new Point(_zoomPanX, _zoomPanY);
        MoveZoomPan(dx, dy);
    }
    public string DescribeZoomState()
    {
        return $"stage={ZoomStage.ActualWidth:0}x{ZoomStage.ActualHeight:0} " +
               $"zoom={((ZoomOverlay.Visibility == Visibility.Visible && !_zoomClosing) ? "open" : "closed")} scale={_zoomTargetScale:0.00} " +
               $"img={ZoomImage.Width * _zoomTargetScale:0}x{ZoomImage.Height * _zoomTargetScale:0} " +
               $"pan={_zoomTargetPanX:0},{_zoomTargetPanY:0} " +
               $"caption=[{ZoomCaption.Text}]";
    }

    private void ApplyStartupArgs()
    {
        var go = ArgValue("goto");
        if (!string.IsNullOrEmpty(go))
        {
            switch (go)
            {
                case "stats": NavView.SelectedItem = StatsItem; break;
                case "driedfish": NavView.SelectedItem = DriedFishItem; break;
                case "console": NavView.SelectedItem = ConsoleItem; break;
                case "screenshots": NavView.SelectedItem = ScreenshotsItem; break;
                case "settings": NavView.SelectedItem = SettingsItem; break;
                case "about": NavView.SelectedItem = AboutItem; break;
                default: NavView.SelectedItem = HomeItem; break;
            }
        }

        var theme = ArgValue("theme");
        if (theme == "light" || theme == "dark") ApplyTheme(theme);

        var dialog = ArgValue("dialog");
        if (!string.IsNullOrEmpty(dialog)) _ = OpenTestDialogAsync(dialog);

        var scroll = ArgValue("scroll");
        if (scroll == "bottom" || scroll == "theme") _ = ScrollSettingsForShotAsync(scroll);

        if (ArgValue("collapse") == "1") _ = CollapsePaneForTestAsync();

        var history = ArgValue("history");
        if (!string.IsNullOrEmpty(history)) _ = ShowHistoryForShotAsync(history);
    }

    /// <summary>启动检查结果：是否有新版本显示（侧边栏「关于」小红点）。</summary>
    public bool UpdateAvailable { get; private set; }

    /// <summary>检查发现的新版本信息（无更新时为 null），关于页据此自动显示「发现新版本」提示。</summary>
    public UpdateInfo? AvailableUpdate { get; private set; }

    /// <summary>设置页「提醒更新」开关状态（prefs.update_notify，缺省开启）。</summary>
    public bool UpdateReminderEnabled => JsonHelpers.GetBool(_store.Prefs, "update_notify", true);

    /// <summary>更新状态变化（关于页订阅后自动刷新「发现新版本」提示）。</summary>
    public event Action? UpdateAvailableChanged;

    /// <summary>设置侧边栏「关于」小红点并记录新版本信息（发现新版本显示 / 清除）。</summary>
    public void SetUpdateAvailable(bool available, UpdateInfo? info = null)
    {
        // 关闭「提醒更新」时不保留更新状态：不显示小红点，关于页也不再自动显示（只能手动点击检查）
        bool effective = available && UpdateReminderEnabled;
        UpdateAvailable = effective;
        AvailableUpdate = effective ? info : null;
        void Apply()
        {
            try { AboutUpdateDot.Visibility = effective ? Visibility.Visible : Visibility.Collapsed; } catch { }
            try { UpdateAvailableChanged?.Invoke(); } catch { }
        }
        if (_dq == null || _dq.HasThreadAccess) { Apply(); return; }
        _dq.TryEnqueue(Apply);
    }

    /// <summary>启动自动检查更新：prefs.update_notify（默认开启）为真时执行，失败静默。</summary>
    private async Task CheckUpdateOnStartupAsync()
    {
        try
        {
            if (!JsonHelpers.GetBool(_store.Prefs, "update_notify", true)) return;
            var info = await UpdateService.FetchLatestAsync();
            if (info == null || string.IsNullOrWhiteSpace(info.Tag)) return;
            // 等待网络期间用户可能关闭了提醒更新开关
            if (!JsonHelpers.GetBool(_store.Prefs, "update_notify", true)) return;
            SetUpdateAvailable(UpdateService.IsNewer(info.Tag), info);
        }
        catch
        {
            // 启动自动检查失败不影响使用
        }
    }

    /// <summary>设置页「提醒更新」开关变化：关闭立即隐藏小红点；开启则立即检查一次。</summary>
    public async void OnUpdateReminderChanged(bool enabled)
    {
        if (!enabled)
        {
            SetUpdateAvailable(false);
            return;
        }
        await CheckUpdateOnStartupAsync();
    }

    private async Task ShowHistoryForShotAsync(string kind)
    {
        // 截图辅助：冷启动时 Frame 导航与页面加载可能晚于固定 1.5s 延迟，
        // 改为轮询等待目标页面就绪（最多约 10s），避免拍到实时页。
        for (var i = 0; i < 25; i++)
        {
            await Task.Delay(400);
            try
            {
                if (kind == "console" && ContentFrame.Content is ConsolePage cp)
                {
                    var files = _store.ListLogHistory("bot_");
                    if (files.Count > 0) { cp.TestShowHistory(files[0].Name); return; }
                }
                else if (kind == "stats" && ContentFrame.Content is StatsPage sp)
                {
                    var files = _store.ListLogHistory("fish_stats");
                    if (files.Count > 0) { sp.TestShowHistory(files[0].Name); return; }
                }
            }
            catch
            {
                // 仅截图辅助，忽略并继续等待
            }
        }
    }

    private async Task CollapsePaneForTestAsync()
    {
        await Task.Delay(1200);
        try { NavView.IsPaneOpen = false; } catch { }
    }

    private void LogLayout(System.Text.StringBuilder log, string tag)
    {
        try
        {
            var p = ContentFrame.TransformToVisual(RootGrid).TransformPoint(new Windows.Foundation.Point(0, 0));
            log.AppendLine($"{DateTime.Now:HH:mm:ss.fff} layout[{tag}] paneOpen={NavView.IsPaneOpen} displayMode={NavView.DisplayMode} navW={NavView.ActualWidth:0} navH={NavView.ActualHeight:0} frameW={ContentFrame.ActualWidth:0} frameX={p.X:0} frameY={p.Y:0} rootW={RootGrid.ActualWidth:0} openLen={NavView.OpenPaneLength} compactLen={NavView.CompactPaneLength} pageW={(ContentFrame.Content as FrameworkElement)?.ActualWidth:0}");
        }
        catch (Exception ex)
        {
            log.AppendLine("layout log failed: " + ex.Message);
        }
    }

    private async Task ScrollSettingsForShotAsync(string mode)
    {
        await Task.Delay(800);
        try
        {
            if (ContentFrame.Content is not SettingsPage page) return;
            if (mode == "theme") page.BringThemeIntoView();
            else page.ScrollToBottom();
        }
        catch
        {
            // 仅截图辅助，忽略异常
        }
    }

    private async Task OpenTestDialogAsync(string kind)
    {
        await Task.Delay(500);
        try
        {
            ContentDialog dialog = kind switch
            {
                "tension" => new TensionDialog(
                    JsonHelpers.GetInt(_store.Config, "tension_min", 0),
                    JsonHelpers.GetInt(_store.Config, "tension_max", 21)),
                "roi" => new RoiDialog(_store.Config),
                _ => new HotkeyDialog("start", JsonHelpers.GetString(_store.Config, "hotkey_start", "1"))
            };
            if (dialog is TensionDialog tension && ArgValue("tensionrange") is { Length: > 0 } range)
            {
                var parts = range.Split(',');
                if (parts.Length == 2 && int.TryParse(parts[0], out int tLo) && int.TryParse(parts[1], out int tHi))
                {
                    tension.TestDragTo("lo", tLo);
                    tension.TestDragTo("hi", tHi);
                }
            }
            if (dialog is RoiDialog roiDialog)
            {
                // 与「识别框」按钮一致：打开面板时在游戏窗口上显示彩色识别框，关闭时收起
                var (ovActive, ovMsg) = await _store.EnableRoiOverlayAsync();
                bool forceRoi = ArgValue("forceroi") is { Length: > 0 };
                try
                {
                    File.WriteAllText(Path.Combine(AppPaths.ExeDir, "autofish_dialog.log"),
                        $"dialog=roi overlay_active={ovActive} message={ovMsg} force={forceRoi} shown={ovActive || forceRoi}\n", Encoding.UTF8);
                }
                catch { /* 诊断日志失败忽略 */ }
                if (!ovActive && !forceRoi)
                {
                    // 未检测到游戏窗口时不显示「识别框调试」（--forceroi=1 仅供截图自检）
                    _store.ShowToast(string.IsNullOrEmpty(ovMsg) ? "未检测到游戏窗口，请先启动游戏并点击「检测窗口」" : ovMsg,
                        ToastKind.Info, 2600);
                    return;
                }
                dialog.XamlRoot = RootGrid.XamlRoot;
                try { await dialog.ShowAsync(); }
                finally { await _store.SetRoiOverlayAsync(false); }
                return;
            }
            dialog.XamlRoot = RootGrid.XamlRoot;
            await dialog.ShowAsync();
        }
        catch
        {
            // 测试弹窗异常不影响主流程
        }
    }

    private async Task RunSelfTestAsync()
    {
        var log = new StringBuilder();
        void L(string s) => log.AppendLine($"{DateTime.Now:HH:mm:ss.fff} {s}");
        _selfTestMode = true;
        try
        {
            L("SELFTEST_BEGIN");
            L($"title={Title}");
            L($"engine_offline={_store.Offline} dataDir={_store.DataDir}");
            L($"state running={_store.Running} state={_store.StateText} gameWindow={_store.GameWindow} logs={_store.LogLines.Count}");
            L($"config cast_ms={JsonHelpers.GetInt(_store.Config, "cast_ms", -1)} hotkey={JsonHelpers.GetString(_store.Config, "hotkey_start", "?")}/{JsonHelpers.GetString(_store.Config, "hotkey_stop", "?")}");
            L($"prefs backdrop={_store.BackdropPref} theme={_store.ThemePref}");
            L($"titlebar_style=0x{WindowStyleHex():X8}");

            foreach (var (name, item) in new[] { ("home", HomeItem), ("stats", StatsItem), ("console", ConsoleItem) })
            {
                NavView.SelectedItem = item;
                await Task.Delay(350);
                L($"page={name} current={ContentFrame.CurrentSourcePageType?.Name}");
                if (name == "stats" && ContentFrame.Content is StatsPage spHdr)
                {
                    L($"stats_header {spHdr.HeaderSnapshot()}");
                    // 无变化不重建：跨两次 1.5s 轮询，ItemsSource 重建次数应为 0（否则就是「1 秒闪一下」）
                    int rb0 = spHdr.RowsRebuildCount;
                    await Task.Delay(3400);
                    L($"stats_no_flicker rebuilds={spHdr.RowsRebuildCount - rb0} rows={_store.FishRows.Count}");
                }
            }
            NavView.SelectedItem = ScreenshotsItem;
            await Task.Delay(500);
            L($"page=screenshots current={ContentFrame.CurrentSourcePageType?.Name}");
            if (ContentFrame.Content is ScreenshotsPage shotPage)
            {
                L($"shots_default {shotPage.DescribeState()}");
                shotPage.TestSetSort(0, false); await Task.Delay(350);
                L($"shots_date_asc {shotPage.DescribeState()}");
                shotPage.TestSetSort(1, true); await Task.Delay(350);
                L($"shots_name_desc {shotPage.DescribeState()}");
                shotPage.TestSetSort(0, true); await Task.Delay(350);
                await shotPage.TestClickFirstAsync(); await Task.Delay(250);
                L($"shots_zoom_open {shotPage.DescribeState()}");
                shotPage.TestWheel(120); await Task.Delay(100);
                L($"shots_zoom_in {shotPage.DescribeState()}");
                shotPage.TestWheel(-120); await Task.Delay(100);
                L($"shots_zoom_out {shotPage.DescribeState()}");
                shotPage.TestDrag(45, -30); await Task.Delay(100);
                L($"shots_zoom_drag {shotPage.DescribeState()}");
                for (var i = 0; i < 30; i++) shotPage.TestWheel(120);
                L($"shots_zoom_max {shotPage.DescribeState()}");
                for (var i = 0; i < 60; i++) shotPage.TestWheel(-120);
                L($"shots_zoom_min {shotPage.DescribeState()}");
                shotPage.TestEscape();
                L($"shots_zoom_closed {shotPage.DescribeState()}");
                shotPage.TestEnsureScreenshotDir();
                L($"shots_dir_exists={Directory.Exists(ScreenshotsPage.ScreenshotDir)}");
                L($"shots_copy {await shotPage.TestCopyFirstToClipboardAsync()}");
                L($"shots_delete {await shotPage.TestDeleteConfirmAsync()}");
                await Task.Delay(300);
                L($"shots_after_delete {shotPage.DescribeState()}");
            }
            NavView.SelectedItem = SettingsItem;
            await Task.Delay(350);
            L($"page=settings current={ContentFrame.CurrentSourcePageType?.Name}");
            if (ContentFrame.Content is SettingsPage settingsPage)
            {
                L($"update_notify={settingsPage.UpdateNotifyEnabled}");
                L($"settings_scrollable={settingsPage.ScrollableHeight:0}");
                L($"extend_image_loaded={settingsPage.HasExtendImage}");
                settingsPage.ScrollToBottom();
                await Task.Delay(350);
                L($"settings_scrolled={settingsPage.VerticalOffset:0}");

                // 外观主题下拉框往返测试（结束后恢复原选择）
                string origTheme = _store.ThemePref;
                settingsPage.TestSelectTheme("light");
                await Task.Delay(350);
                L($"theme_combo=light pref={_store.ThemePref} dark_state={ThemeState.Dark} requested={RootGrid.RequestedTheme}");
                settingsPage.TestSelectTheme("dark");
                await Task.Delay(350);
                L($"theme_combo=dark pref={_store.ThemePref} dark_state={ThemeState.Dark} requested={RootGrid.RequestedTheme}");
                settingsPage.TestSelectTheme(string.IsNullOrEmpty(origTheme) ? "system" : origTheme);
                await Task.Delay(350);
                L($"theme_combo=restored pref={_store.ThemePref}");
            }

            // 配置读写往返（写回当前值，不改动用户配置）
            int castMs = JsonHelpers.GetInt(_store.Config, "cast_ms", 900);
            await _store.SaveConfigAsync(new System.Text.Json.Nodes.JsonObject { ["cast_ms"] = castMs }, toast: false);
            L($"config_roundtrip cast_ms={JsonHelpers.GetInt(_store.Config, "cast_ms", -1)}");

            foreach (var kind in new[] { "tension", "roi", "hotkey" })
            {
                ContentDialog dialog = kind switch
                {
                    "tension" => new TensionDialog(0, 21),
                    "roi" => new RoiDialog(_store.Config),
                    _ => new HotkeyDialog("start", "1")
                };
                dialog.XamlRoot = RootGrid.XamlRoot;
                var op = dialog.ShowAsync();
                await Task.Delay(400);
                if (dialog is TensionDialog td)
                {
                    L($"tension_dialog image={td.HasImage} lo={td.Lo} hi={td.Hi} warn=\"{td.WarningText}\"");
                    td.TestDragTo("hi", 60);
                    L($"tension_drag hi->60 lo={td.Lo} hi={td.Hi}");
                    td.TestDragTo("lo", 99);
                    L($"tension_drag lo->99 (clamp to hi-1) lo={td.Lo} hi={td.Hi}");
                    td.TestDragTo("lo", 5);
                    td.TestDragTo("hi", 8);
                    L($"tension_drag narrow lo={td.Lo} hi={td.Hi} warn=\"{td.WarningText}\"");
                    td.TestSliderSet("hi", 70);
                    td.TestSliderSet("lo", 10);
                    L($"tension_slider hi->70 lo->10 {td.SliderState}");
                    td.TestDragTo("hi", 60);
                    L($"tension_drag hi->60 (slider follows) {td.SliderState}");
                    td.TestSliderSet("lo", 99);
                    L($"tension_slider lo->99 (clamp to hi-1) {td.SliderState} warn=\"{td.WarningText}\"");
                }
                L($"dialog={kind} shown");
                if (dialog is RoiDialog rd)
                {
                    var (ovActive, ovMsg) = await _store.EnableRoiOverlayAsync();
                    L($"roi_overlay_on active={ovActive} msg=\"{ovMsg}\"");
                    var (ovStActive, ovStW, ovStH, ovStEdited, ovStRoi) = await _store.GetRoiOverlayAsync();
                    L($"roi_overlay_state active={ovStActive} size={ovStW}x{ovStH} edited={ovStEdited} keys={ovStRoi.Count}");
                    L($"roi_dialog_panel {rd.Describe()}");
                    // 模拟在游戏画面上拖动：整体移动 + 右下把手缩放，验证状态与坐标往返
                    bool mv = await _store.DragRoiOverlayAsync("exclaim", -1, 0.05, 0.03);
                    bool rz = await _store.DragRoiOverlayAsync("catch_banner", 4, 0.03, 0.04);
                    var (_, _, _, ed2, roi2) = await _store.GetRoiOverlayAsync();
                    string ex = roi2["exclaim"]?.ToJsonString() ?? "?";
                    string cb = roi2["catch_banner"]?.ToJsonString() ?? "?";
                    L($"roi_drag move={mv} resize={rz} edited={ed2} exclaim={ex} catch_banner={cb}");
                    await Task.Delay(420);
                    L($"roi_dialog_after_drag {rd.Describe()}");
                    string built = rd.BuildRoi().ToJsonString();
                    L($"roi_build len={built.Length} hasExclaim={built.Contains("exclaim")}");
                    var (ovOff, _) = await _store.SetRoiOverlayAsync(false);
                    L($"roi_overlay_off active={ovOff}");
                }
                dialog.Hide();
                try { await op; } catch { }
                await Task.Delay(150);
                L($"dialog={kind} closed");
            }

            // 控制台清空后跨页面保持：清空 → 切到统计页 → 回控制台仍为空
            NavView.SelectedItem = ConsoleItem;
            await Task.Delay(350);
            int logsBeforeClear = _store.LogLines.Count;
            await _store.ClearLogsAsync();
            await Task.Delay(200);
            string renderedAfterClear = ContentFrame.Content is ConsolePage cpClear ? cpClear.RenderedLines.ToString() : "n/a";
            NavView.SelectedItem = StatsItem;
            await Task.Delay(300);
            NavView.SelectedItem = ConsoleItem;
            await Task.Delay(350);
            string renderedAfterReenter = ContentFrame.Content is ConsolePage cpRe ? cpRe.RenderedLines.ToString() : "n/a";
            L($"console_clear beforeLogs={logsBeforeClear} storeLogs={_store.LogLines.Count} renderedAfterClear={renderedAfterClear} renderedAfterReenter={renderedAfterReenter}");

            // 主页「清除全部」：上方运行概览 KPI 与品质统计一起归零（界面文本级验证）
            NavView.SelectedItem = HomeItem;
            await Task.Delay(350);
            string homeBefore = ContentFrame.Content is HomePage hpB ? hpB.StatsSnapshot() : "n/a";
            await _store.ClearStatsAsync();
            await Task.Delay(350);
            string homeAfter = ContentFrame.Content is HomePage hpA ? hpA.StatsSnapshot() : "n/a";
            L($"home_clear_all before=[{homeBefore}] after=[{homeAfter}]");

            // 「开始时最小化窗口」：热键启动由引擎改状态、C# 轮询发现 running 边沿后触发。
            // 模拟轮询序列：首次采样不触发 → false→true 触发一次 → 持续 true 不重复 → 停止后可再次触发。
            bool prevMinPref = JsonHelpers.GetBool(_store.Prefs, "minimize_on_start");
            await _store.SavePrefsAsync(new JsonObject { ["minimize_on_start"] = true });
            _store.TestResetRunningEdge();
            int m0 = _store.MinimizeRequestCount;
            _store.TestHandleRunningChange(true);            // 首次采样：不应触发
            int m1 = _store.MinimizeRequestCount;
            _store.TestHandleRunningChange(false);
            _store.TestHandleRunningChange(true);            // 边沿：应触发 1 次
            int m2 = _store.MinimizeRequestCount;
            _store.TestHandleRunningChange(true);            // 持续运行：不应重复
            int m3 = _store.MinimizeRequestCount;
            _store.TestHandleRunningChange(false);
            _store.TestHandleRunningChange(true);            // 再次启动：再触发 1 次
            int m4 = _store.MinimizeRequestCount;
            L($"minimize_hotkey firstSample={m1 - m0} edge={m2 - m1} repeatWhileRunning={m3 - m2} restart={m4 - m3} total={m4 - m0}");
            await _store.SavePrefsAsync(new JsonObject { ["minimize_on_start"] = prevMinPref });
            NavView.SelectedItem = ConsoleItem;
            await Task.Delay(350);

            // 查看历史记录：控制台（bot_*.log）→ 覆盖显示 → 返回当前日志
            if (ContentFrame.Content is ConsolePage cpH)
            {
                var hf = _store.ListLogHistory("bot_");
                string hn = hf.Count > 0 ? hf[0].Name : "";
                L($"history_bot files={hf.Count} first={hn}");
                // 历史记录弹窗（真实打开 → 条目数 → 模拟点选第一个历史文件；弹窗内不再有「当前日志」项）
                var hdlg = new HistoryDialog(hf) { XamlRoot = RootGrid.XamlRoot };
                var hdlgOp = hdlg.ShowAsync();
                await Task.Delay(400);
                L($"history_dialog shown items={hdlg.ItemCount}");
                hdlg.TestSelect(hn);
                try { await hdlgOp; } catch { }
                await Task.Delay(150);
                L($"history_dialog picked={hdlg.PickedKey}");
                if (hn.Length > 0)
                {
                    cpH.TestShowHistory(hn);
                    await Task.Delay(200);
                    L($"history_console_viewing viewing={cpH.IsViewingHistory} rendered={cpH.RenderedLines} liveLogs={_store.LogLines.Count}");
                    cpH.TestBackToLive();
                    await Task.Delay(200);
                    L($"history_console_back viewing={cpH.IsViewingHistory} rendered={cpH.RenderedLines}");
                }
            }

            // 查看历史记录：钓鱼统计（fish_stats*）→ 覆盖显示 → 返回当前统计
            await _store.ExportStatsAsync();
            NavView.SelectedItem = StatsItem;
            await Task.Delay(350);
            if (ContentFrame.Content is StatsPage stH)
            {
                var sf = _store.ListLogHistory("fish_stats");
                string sn = sf.Count > 0 ? sf[0].Name : "";
                L($"history_stats files={sf.Count} first={sn}");
                for (int fi = 0; fi < sf.Count && fi < 3; fi++)
                {
                    stH.TestShowHistory(sf[fi].Name);
                    await Task.Delay(150);
                    L($"history_stats_viewing file={sf[fi].Name} viewing={stH.IsViewingHistory} liveVisible={stH.LiveVisible} rows={stH.HistoryRows}");
                }
                if (sf.Count > 0)
                {
                    stH.TestBackToLive();
                    await Task.Delay(200);
                    L($"history_stats_back viewing={stH.IsViewingHistory} liveVisible={stH.LiveVisible}");
                }
            }

            NavView.SelectedItem = SettingsItem;
            await Task.Delay(350);

            NavView.SelectedItem = AboutItem;
            await Task.Delay(350);
            L($"page=about current={ContentFrame.CurrentSourcePageType?.Name}");
            if (ContentFrame.Content is AboutPage aboutPage) L($"about {aboutPage.Describe()}");
            L($"titlebar_subtitle=[{AppTitleBar.Subtitle}] title=[{Title}]");
            var fakeUpdate = new UpdateInfo("v9.9.9", UpdateService.RepoUrl + "/releases/tag/v9.9.9");
            SetUpdateAvailable(true, fakeUpdate);
            await Task.Delay(80);
            L($"update_dot_on visible={AboutUpdateDot.Visibility} available={UpdateAvailable} tag={AvailableUpdate?.Tag}");
            if (ContentFrame.Content is AboutPage aboutPageAuto) L($"about_update_auto {aboutPageAuto.UpdateStatusSnapshot()}");
            SetUpdateAvailable(false);
            await Task.Delay(60);
            L($"update_dot_off visible={AboutUpdateDot.Visibility} available={UpdateAvailable}");
            // 自动检查先发现更新（不在关于页）→ 之后打开关于页应直接显示更新提示
            NavView.SelectedItem = SettingsItem;
            await Task.Delay(250);
            SetUpdateAvailable(true, fakeUpdate);
            await Task.Delay(60);
            NavView.SelectedItem = AboutItem;
            await Task.Delay(400);
            if (ContentFrame.Content is AboutPage aboutPageReopen) L($"about_update_reopen {aboutPageReopen.UpdateStatusSnapshot()}");
            SetUpdateAvailable(false);
            // 「提醒更新」关闭：不显示小红点，关于页也不自动弹出提示（需要用户手动点击检查更新）
            await _store.SavePrefsAsync(new JsonObject { ["update_notify"] = false });
            SetUpdateAvailable(true, fakeUpdate);
            await Task.Delay(60);
            L($"update_off_dot visible={AboutUpdateDot.Visibility} available={UpdateAvailable} tag={AvailableUpdate?.Tag}");
            NavView.SelectedItem = SettingsItem;
            await Task.Delay(250);
            NavView.SelectedItem = AboutItem;
            await Task.Delay(400);
            if (ContentFrame.Content is AboutPage aboutPageOff)
            {
                L($"about_update_off {aboutPageOff.UpdateStatusSnapshot()}");
                aboutPageOff.TestShowAvailableUpdate(fakeUpdate);
                await Task.Delay(60);
                L($"about_update_manual {aboutPageOff.UpdateStatusSnapshot()}");
            }
            await _store.SavePrefsAsync(new JsonObject { ["update_notify"] = true });
            SetUpdateAvailable(false);

            _store.ShowToast("自检提示", ToastKind.Info, 1500);
            await Task.Delay(300);
            L($"toast_open={ToastBar.IsOpen}");

            // 主题切换链路（不写盘）
            ApplyTheme("light");
            await Task.Delay(250);
            L($"theme_light_requested={RootGrid.RequestedTheme} dark_state={ThemeState.Dark}");
            ApplyTheme("dark");
            await Task.Delay(250);
            L($"theme_dark_requested={RootGrid.RequestedTheme} dark_state={ThemeState.Dark}");

            // 折叠/展开侧栏后的布局检查
            LogLayout(log, "expanded");
            if (ContentFrame.Content is SettingsPage sp0) L("settings_layout[expanded] " + sp0.DescribeLayout());
            NavView.IsPaneOpen = false;
            await Task.Delay(600);
            LogLayout(log, "collapsed");
            if (ContentFrame.Content is SettingsPage sp2) L("settings_layout[collapsed] " + sp2.DescribeLayout());
            NavView.IsPaneOpen = true;
            await Task.Delay(600);
            LogLayout(log, "expanded_again");
            if (ContentFrame.Content is SettingsPage sp3) L("settings_layout[expanded_again] " + sp3.DescribeLayout());

            L("SELFTEST_OK");
        }
        catch (Exception ex)
        {
            L("SELFTEST_FAIL " + ex);
        }
        finally
        {
            try { File.WriteAllText(Path.Combine(AppPaths.ExeDir, "autofish_selftest.log"), log.ToString(), Encoding.UTF8); }
            catch
            {
                // 程序目录不可写（例如装在 Program Files）时，自检日志落到数据目录
                try { File.WriteAllText(Path.Combine(_store.DataDir, "autofish_selftest.log"), log.ToString(), Encoding.UTF8); } catch { }
            }
            Close();
        }
    }

    private uint WindowStyleHex()
    {
        try
        {
            var hwnd = WindowNative.GetWindowHandle(this);
            return (uint)GetWindowLongPtr(hwnd, -16).ToInt64();
        }
        catch { return 0; }
    }

    [System.Runtime.InteropServices.DllImport("user32.dll")]
    private static extern IntPtr GetWindowLongPtr(IntPtr hWnd, int nIndex);
}
