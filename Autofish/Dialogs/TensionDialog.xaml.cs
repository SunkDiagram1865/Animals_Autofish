using System;
using Autofish.Models;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Controls.Primitives;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Media.Imaging;
using Microsoft.UI.Xaml.Shapes;
using Windows.Foundation;

namespace Autofish.Dialogs;

/// <summary>
/// 指针范围编辑（对照旧版 v4.1 ui/tension_editor 移植）：
/// 在 1600×900 的游戏截图（tension_bg.jpg）上按弧线常量绘制高亮弧段与两个可拖动圆点。
/// 画面坐标常量（ARC_LEFT / ARC_RIGHT / CX / CY / R）来自旧版 ui/tension_bg.pyc。
/// </summary>
public sealed partial class TensionDialog : ContentDialog
{
    private const double FrameW = 1600.0;
    private const double FrameH = 900.0;
    private const double CanvasW = 640.0;
    private const double CanvasH = 360.0;
    private const double K = CanvasW / FrameW;

    private const double ArcLeft = 668.0;
    private const double ArcRight = 932.0;
    private const double ArcCx = 798.8;
    private const double ArcCy = 934.7;
    private const double ArcR = 167.8;

    private const double HandleRadius = 11.0;
    private const double HitRadius = 26.0;

    public int Lo { get; private set; }
    public int Hi { get; private set; }

    /// <summary>自检辅助：背景图是否加载成功。</summary>
    public bool HasImage => BgImage.Source != null;

    /// <summary>自检辅助：当前提示文字。</summary>
    public string WarningText => WarnText.Text;

    /// <summary>自检辅助：滑块与数值的当前状态。</summary>
    public string SliderState => $"lo={Lo} loSlider={LoSlider.Value:0} hi={Hi} hiSlider={HiSlider.Value:0}";

    private Polyline? _arcLine;
    private Ellipse? _loDot;
    private Ellipse? _hiDot;
    private Border? _loTag;
    private Border? _hiTag;
    private TextBlock? _loTagText;
    private TextBlock? _hiTagText;
    private string? _drag;
    private bool _visualReady;
    private bool _syncing;

    public TensionDialog(int lo, int hi)
    {
        InitializeComponent();

        Lo = Math.Clamp(lo, 0, 99);
        Hi = Math.Clamp(hi, 1, 100);
        if (Hi <= Lo) Hi = Math.Min(100, Lo + 1);

        // 滑块初始值（先赋 Value 再收紧 Minimum，避免 RangeBase 的 Value < Minimum 校验异常）
        LoSlider.Value = Lo;
        HiSlider.Value = Hi;
        HiSlider.Minimum = 1;

        LoadBackground();
        BuildVisuals();
        UpdateVisuals();
    }

    private void LoadBackground()
    {
        try
        {
            var path = AppPaths.FindAsset("tension_bg.jpg");
            if (path == null)
            {
                BgMissingText.Visibility = Visibility.Visible;
                return;
            }
            BgImage.Source = new BitmapImage(new Uri(path));
        }
        catch
        {
            BgMissingText.Visibility = Visibility.Visible;
        }
    }

    private void BuildVisuals()
    {
        _arcLine = new Polyline
        {
            Stroke = new SolidColorBrush(Windows.UI.Color.FromArgb(255, 0x22, 0xD3, 0xEE)),
            StrokeThickness = 4,
            StrokeLineJoin = PenLineJoin.Round,
            StrokeStartLineCap = PenLineCap.Round,
            StrokeEndLineCap = PenLineCap.Round,
            IsHitTestVisible = false
        };
        OverlayCanvas.Children.Add(_arcLine);

        (_loDot, _loTag, _loTagText) = MakeHandle();
        (_hiDot, _hiTag, _hiTagText) = MakeHandle();
        _visualReady = true;
    }

    private (Ellipse dot, Border tag, TextBlock text) MakeHandle()
    {
        var dot = new Ellipse
        {
            Width = HandleRadius * 2,
            Height = HandleRadius * 2,
            Fill = new SolidColorBrush(Windows.UI.Color.FromArgb(255, 0xF8, 0xFA, 0xFC)),
            Stroke = new SolidColorBrush(Windows.UI.Color.FromArgb(255, 0x0B, 0x0F, 0x14)),
            StrokeThickness = 2,
            IsHitTestVisible = false
        };
        var text = new TextBlock
        {
            FontSize = 11,
            FontWeight = Microsoft.UI.Text.FontWeights.SemiBold,
            Foreground = new SolidColorBrush(Microsoft.UI.Colors.White)
        };
        var tag = new Border
        {
            Background = new SolidColorBrush(Windows.UI.Color.FromArgb(0xCC, 0x0B, 0x0F, 0x14)),
            CornerRadius = new CornerRadius(4),
            Padding = new Thickness(5, 1, 5, 2),
            Child = text,
            IsHitTestVisible = false
        };
        OverlayCanvas.Children.Add(dot);
        OverlayCanvas.Children.Add(tag);
        return (dot, tag, text);
    }

    private static double TensionToFrameX(int value) => ArcLeft + (ArcRight - ArcLeft) * value / 100.0;

    private static double ArcY(double frameX)
    {
        double dx = Math.Clamp(frameX - ArcCx, -(ArcR - 0.01), ArcR - 0.01);
        return ArcCy - Math.Sqrt(ArcR * ArcR - dx * dx);
    }

    private void UpdateVisuals()
    {
        if (!_visualReady || _arcLine == null || _loDot == null || _hiDot == null ||
            _loTag == null || _hiTag == null || _loTagText == null || _hiTagText == null) return;

        double xLo = TensionToFrameX(Lo);
        double xHi = TensionToFrameX(Hi);

        // 高亮弧段：沿圆弧从 Lo 到 Hi 采样
        _arcLine.Points.Clear();
        for (double x = xLo; x < xHi; x += 3.0)
            _arcLine.Points.Add(new Point(x * K, ArcY(x) * K));
        _arcLine.Points.Add(new Point(xHi * K, ArcY(xHi) * K));

        PlaceDot(_loDot, xLo);
        PlaceDot(_hiDot, xHi);

        _loTagText.Text = $"左 {Lo}%";
        _hiTagText.Text = $"右 {Hi}%";
        PlaceTag(_loTag, xLo);
        PlaceTag(_hiTag, xHi);

        RangeText.Text = $"左 {Lo}% · 右 {Hi}%";
        WarnText.Text = (Hi - Lo) < 10
            ? "范围太窄：指针一超过右点就松手，会一直收不上线"
            : (Lo <= 3 && Hi >= 97)
                ? "几乎全程按住：张力会一直顶到红区"
                : "";

        // 同步两个拉动条与右侧百分比（拖圆点时滑块跟随）
        _syncing = true;
        try
        {
            if (Math.Abs(LoSlider.Value - Lo) > 0.01) LoSlider.Value = Lo;
            if (Math.Abs(HiSlider.Value - Hi) > 0.01) HiSlider.Value = Hi;
        }
        finally
        {
            _syncing = false;
        }
        LoSliderText.Text = $"{Lo}%";
        HiSliderText.Text = $"{Hi}%";
    }

    private static void PlaceDot(Ellipse dot, double frameX)
    {
        Canvas.SetLeft(dot, frameX * K - HandleRadius);
        Canvas.SetTop(dot, ArcY(frameX) * K - HandleRadius);
    }

    private static void PlaceTag(Border tag, double frameX)
    {
        tag.Measure(new Size(double.PositiveInfinity, double.PositiveInfinity));
        double w = tag.DesiredSize.Width;
        double h = tag.DesiredSize.Height;
        double x = Math.Clamp(frameX * K - w / 2, 2, CanvasW - w - 2);
        double y = ArcY(frameX) * K - HandleRadius - h - 4;
        Canvas.SetLeft(tag, x);
        Canvas.SetTop(tag, y);
    }

    private static double Distance(Point a, Point b)
    {
        double dx = a.X - b.X;
        double dy = a.Y - b.Y;
        return Math.Sqrt(dx * dx + dy * dy);
    }

    private string? HitTest(Point p)
    {
        double xLo = TensionToFrameX(Lo);
        double xHi = TensionToFrameX(Hi);
        var lp = new Point(xLo * K, ArcY(xLo) * K);
        var hp = new Point(xHi * K, ArcY(xHi) * K);
        double dl = Distance(p, lp);
        double dh = Distance(p, hp);
        if (dl <= HitRadius && dl <= dh) return "lo";
        if (dh <= HitRadius) return "hi";
        return null;
    }

    private void Overlay_PointerPressed(object sender, PointerRoutedEventArgs e)
    {
        var pt = e.GetCurrentPoint(OverlayCanvas).Position;
        _drag = HitTest(pt);
        if (_drag != null)
        {
            OverlayCanvas.CapturePointer(e.Pointer);
            e.Handled = true;
        }
    }

    private void Overlay_PointerMoved(object sender, PointerRoutedEventArgs e)
    {
        if (_drag == null) return;
        var pt = e.GetCurrentPoint(OverlayCanvas).Position;
        double frameX = pt.X / K;
        double value = (frameX - ArcLeft) / (ArcRight - ArcLeft) * 100.0;
        int rounded = (int)Math.Round(value);
        if (_drag == "lo") Lo = Math.Clamp(rounded, 0, Math.Max(0, Hi - 1));
        else Hi = Math.Clamp(rounded, Math.Min(100, Lo + 1), 100);
        UpdateVisuals();
        e.Handled = true;
    }

    private void Overlay_PointerReleased(object sender, PointerRoutedEventArgs e)
    {
        if (_drag == null) return;
        _drag = null;
        OverlayCanvas.ReleasePointerCaptures();
        e.Handled = true;
    }

    private void LoSlider_ValueChanged(object sender, RangeBaseValueChangedEventArgs e)
    {
        if (_syncing || !_visualReady) return;
        int v = (int)Math.Round(e.NewValue);
        if (v == Lo) return;
        Lo = Math.Clamp(v, 0, Math.Max(0, Hi - 1));
        UpdateVisuals();
    }

    private void HiSlider_ValueChanged(object sender, RangeBaseValueChangedEventArgs e)
    {
        if (_syncing || !_visualReady) return;
        int v = (int)Math.Round(e.NewValue);
        if (v == Hi) return;
        Hi = Math.Clamp(v, Math.Min(100, Lo + 1), 100);
        UpdateVisuals();
    }

    /// <summary>自检辅助：模拟把某个把手拖到指定百分比（含与旧版一致的边界钳制）。</summary>
    public void TestDragTo(string which, int value)
    {
        if (which == "lo") Lo = Math.Clamp(value, 0, Math.Max(0, Hi - 1));
        else Hi = Math.Clamp(value, Math.Min(100, Lo + 1), 100);
        UpdateVisuals();
    }

    /// <summary>自检辅助：模拟拖动某一侧的拉动条到指定百分比。</summary>
    public void TestSliderSet(string which, int value)
    {
        if (which == "lo") LoSlider.Value = value;
        else HiSlider.Value = value;
        UpdateVisuals();
    }
}
