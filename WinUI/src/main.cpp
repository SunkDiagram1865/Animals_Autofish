// WinUI 3 front-end for the Party Animals fishing bot (v1.0 native port).
// Main window: controls page (start/stop, tools, game window, last catch, KPI, quality stats, log)
//              + settings page (fishing params, tension range, window behavior, hotkeys, extend, ROI).
// Backdrop: Mica on Windows 11, DesktopAcrylic fallback on Windows 10, none if unsupported.

#include <windows.h>
#include <dwmapi.h>

#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Graphics.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.UI.h>
#include <winrt/Windows.UI.Text.h>
#include <winrt/Windows.Storage.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/Microsoft.UI.Input.h>
#include <winrt/Microsoft.UI.Xaml.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Microsoft.UI.Xaml.Controls.Primitives.h>
#include <winrt/Microsoft.UI.Xaml.Input.h>
#include <winrt/Microsoft.UI.Xaml.Media.h>
#include <winrt/Microsoft.UI.Xaml.Media.Imaging.h>
#include <winrt/Microsoft.UI.Xaml.Documents.h>
#include <winrt/Microsoft.UI.Composition.h>
#include <winrt/Microsoft.UI.Composition.SystemBackdrops.h>
#include <winrt/Microsoft.UI.Windowing.h>
#include <winrt/Microsoft.UI.Dispatching.h>
#include <winrt/Microsoft.UI.Xaml.Hosting.h>
#include <winrt/Windows.UI.ViewManagement.h>
#include <winrt/Windows.UI.Core.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <coroutine>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "common.h"
#include "config.h"
#include "logger.h"
#include "recognizer.h"
#include "bot.h"
#include "hotkeys.h"
#include "input_ctl.h"
#include "winutil.h"
#include "json.h"
#include "roi_overlay.h"

using namespace winrt;
using namespace winrt::Windows::Foundation;
using namespace winrt::Microsoft::UI::Xaml;
using namespace winrt::Microsoft::UI::Xaml::Controls;
using namespace winrt::Microsoft::UI::Xaml::Media;

namespace docs = winrt::Microsoft::UI::Xaml::Documents;
namespace imaging = winrt::Microsoft::UI::Xaml::Media::Imaging;
namespace nsb = winrt::Microsoft::UI::Composition::SystemBackdrops;
namespace mw = winrt::Microsoft::UI::Windowing;
namespace md = winrt::Microsoft::UI::Dispatching;
namespace mcomp = winrt::Microsoft::UI::Composition;
namespace mhost = winrt::Microsoft::UI::Xaml::Hosting;
namespace uvm = winrt::Windows::UI::ViewManagement;
using winrt::Windows::UI::Text::FontWeights;
using XImage = winrt::Microsoft::UI::Xaml::Controls::Image;

// ============================ palette ============================
// 所有配色均为运行时变量，随 Windows 系统「深色/浅色模式」+「强调色」动态生成。
// 深浅两套底色 + 系统强调色，由 theme_engine 在启动时与主题变化时刷新。
struct Palette {
    uint32_t BG, BG2, CARD, CARD_HOVER, BORDER, INPUT, TEXT, MUTED, DIM;
    uint32_t ACCENT, ACCENT_D, ACCENT_LIGHT, ACCENT_BG;   // ACCENT* 来自系统强调色派生
    uint32_t GREEN, GREEN_D, RED, RED_D, AMBER, AMBER_BG, PURPLE, BLUE;
    uint32_t TEXT_DEF, PILL_IDLE;
    bool dark = true;   // 当前是否为深色模式
};
static Palette PAL;

// 引用点保持原变量名（C_BG 等），只是不再 const：由主题引擎改写 PAL。
#define C_BG        PAL.BG
#define C_BG2       PAL.BG2
#define C_CARD      PAL.CARD
#define C_CARD_HOVER PAL.CARD_HOVER
#define C_BORDER    PAL.BORDER
#define C_INPUT     PAL.INPUT
#define C_TEXT      PAL.TEXT
#define C_MUTED     PAL.MUTED
#define C_DIM       PAL.DIM
#define C_ACCENT    PAL.ACCENT
#define C_ACCENT_D  PAL.ACCENT_D
#define C_ACCENT_BG PAL.ACCENT_BG
#define C_GREEN     PAL.GREEN
#define C_GREEN_D   PAL.GREEN_D
#define C_RED       PAL.RED
#define C_RED_D     PAL.RED_D
#define C_AMBER     PAL.AMBER
#define C_AMBER_BG  PAL.AMBER_BG
#define C_PURPLE    PAL.PURPLE
#define C_BLUE      PAL.BLUE
#define C_TEXT_DEF  PAL.TEXT_DEF
#define C_PILL_IDLE PAL.PILL_IDLE

// 自绘标题栏：砍掉 Windows 原生标题栏，用应用内顶条（图标+标题+版本+运行状态胶囊）替代，
// 系统的最小化/最大化/关闭按钮保留在右上角；顶条通过 SetTitleBar 直接拖动窗口。
static const wchar_t* FONT_UI = L"Microsoft YaHei UI";
static const wchar_t* FONT_MONO = L"Consolas";
static const wchar_t* FONT_EMOJI = L"Segoe UI Emoji";
static const wchar_t* FONT_ICONS = L"Segoe Fluent Icons, Segoe MDL2 Assets";

static const wchar_t* Q_W[5] = { L"标准", L"非凡", L"稀有", L"史诗", L"传奇" };
static const char* Q_U8[5] = { "标准", "非凡", "稀有", "史诗", "传奇" };
static uint32_t Q_COL[5] = { C_MUTED, C_GREEN, C_BLUE, C_PURPLE, C_AMBER };

// ============================ theme engine ============================
// 读取 Windows 系统设置：AppsUseLightTheme（注册表）+ UISettings.Accent（系统强调色），
// 派生出全套配色。所有函数仅操作 PAL，界面控件在主题变化时整体重建以应用新色板。
namespace theme_engine {

static uint32_t mix(uint32_t a, uint32_t b, double t) {
    int ar=(a>>16)&255, ag=(a>>8)&255, ab=a&255;
    int br=(b>>16)&255, bg=(b>>8)&255, bb=b&255;
    int r=(int)(ar+(br-ar)*t), g=(int)(ag+(bg-ag)*t), bl=(int)(ab+(bb-ab)*t);
    return ((uint32_t)r<<16)|((uint32_t)g<<8)|(uint32_t)bl;
}
static uint32_t lighten(uint32_t c, double t) { return mix(c, 0xffffff, t); }
static uint32_t darken(uint32_t c, double t) { return mix(c, 0x000000, t); }

// 是否深色模式：读 HKCU\...\Themes\Personalize\AppsUseLightTheme（缺省按深色）。
static bool system_is_dark() {
    HKEY hk = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", 0, KEY_READ, &hk) == ERROR_SUCCESS) {
        DWORD v = 0, sz = sizeof(v);
        if (RegQueryValueExW(hk, L"AppsUseLightTheme", nullptr, nullptr, (BYTE*)&v, &sz) == ERROR_SUCCESS) {
            RegCloseKey(hk);
            return v == 0;
        }
        RegCloseKey(hk);
    }
    return true;
}

// 系统强调色：UISettings.GetColorValue(Accent) → 0xRRGGBB；失败回退注册表 DWM\AccentColor。
static uint32_t system_accent() {
    try {
        uvm::UISettings s;
        auto c = s.GetColorValue(uvm::UIColorType::Accent);
        uint32_t v = ((uint32_t)c.R<<16)|((uint32_t)c.G<<8)|(uint32_t)c.B;
        if (v != 0) return v;
    } catch (...) {}
    HKEY hk = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\DWM", 0, KEY_READ, &hk) == ERROR_SUCCESS) {
        DWORD v = 0, sz = sizeof(v);
        if (RegQueryValueExW(hk, L"AccentColor", nullptr, nullptr, (BYTE*)&v, &sz) == ERROR_SUCCESS) {
            RegCloseKey(hk);
            return ((v & 0xFF)<<16)|(v & 0xFF00)|((v>>16)&0xFF); // ABGR→RGB
        }
        RegCloseKey(hk);
    }
    return 0x2dd4bf;
}

// 依据系统强调色 + 明暗模式重算整套色板。
static void apply(bool dark, uint32_t accent) {
    PAL.dark = dark;
    uint32_t acc = accent;

    if (dark) {
        PAL.BG=0x0d1117; PAL.BG2=0x111823; PAL.CARD=0x161b22; PAL.CARD_HOVER=0x1c2330;
        PAL.BORDER=0x2a3340; PAL.INPUT=0x0f141b; PAL.TEXT=0xe6edf3;
        PAL.MUTED=0x8b949e; PAL.DIM=0x5b6470; PAL.TEXT_DEF=0xc9d1d9; PAL.PILL_IDLE=0x21262d;
        // 强调色在深底上适当提亮，保证对比度与可读性
        PAL.ACCENT = lighten(acc, 0.12);
        PAL.ACCENT_D = darken(acc, 0.18);
        PAL.ACCENT_LIGHT = lighten(acc, 0.34);
        PAL.ACCENT_BG = mix(acc, PAL.CARD, 0.82);
        PAL.GREEN=0x22c55e; PAL.GREEN_D=0x16a34a; PAL.RED=0xef4444; PAL.RED_D=0xb91c1c;
        PAL.AMBER=0xf59e0b; PAL.AMBER_BG=0x3a2a0c; PAL.PURPLE=0xa78bfa; PAL.BLUE=0x60a5fa;
    } else {
        PAL.BG=0xf3f4f6; PAL.BG2=0xe9edf2; PAL.CARD=0xffffff; PAL.CARD_HOVER=0xf4f6f9;
        PAL.BORDER=0xd8dee7; PAL.INPUT=0xffffff; PAL.TEXT=0x1b2330;
        PAL.MUTED=0x5b6675; PAL.DIM=0x8792a1; PAL.TEXT_DEF=0x2b3442; PAL.PILL_IDLE=0xe8ecf1;
        // 强调色在浅底上适当压暗，避免过亮导致文字看不清
        PAL.ACCENT = darken(acc, 0.18);
        PAL.ACCENT_D = darken(acc, 0.32);
        PAL.ACCENT_LIGHT = lighten(acc, 0.30);
        PAL.ACCENT_BG = mix(acc, 0xffffff, 0.86);
        PAL.GREEN=0x15803d; PAL.GREEN_D=0x166534; PAL.RED=0xdc2626; PAL.RED_D=0xb91c1c;
        PAL.AMBER=0xb45309; PAL.AMBER_BG=0xfef3c7; PAL.PURPLE=0x7c3aed; PAL.BLUE=0x2563eb;
    }
    Q_COL[0]=C_MUTED; Q_COL[1]=C_GREEN; Q_COL[2]=C_BLUE; Q_COL[3]=C_PURPLE; Q_COL[4]=C_AMBER;
}

static void apply_from_system() { apply(system_is_dark(), system_accent()); }

// 依据背景色亮度返回可读前景色（深字或白字）。
static uint32_t contrast_fg(uint32_t bg) {
    int r=(bg>>16)&255, g=(bg>>8)&255, b=bg&255;
    double lum = (0.299*r + 0.587*g + 0.114*b) / 255.0;
    return lum > 0.62 ? 0x0b1016 : 0xffffff;
}

// 当前系统主题指纹（用于检测变化）。
static uint64_t fingerprint() {
    return ((uint64_t)(system_is_dark() ? 1 : 0) << 32) | (uint64_t)system_accent();
}

} // namespace theme_engine

// ============================ small helpers ============================

static hstring HS(const std::wstring& s) { return hstring(s.c_str(), (uint32_t)s.size()); }
static std::wstring ws(const hstring& s) { return std::wstring(s.c_str(), s.size()); }
static std::wstring u8w(const std::string& s) { return u8_to_w(s); }
static std::string wu8(const std::wstring& s) { return w_to_u8(s); }

static winrt::Windows::UI::Color argb(uint8_t a, uint32_t rgb) {
    return winrt::Windows::UI::ColorHelper::FromArgb(a, (uint8_t)((rgb >> 16) & 255), (uint8_t)((rgb >> 8) & 255), (uint8_t)(rgb & 255));
}
static SolidColorBrush SBrush(uint32_t rgb, uint8_t a = 255) { return SolidColorBrush(argb(a, rgb)); }

static GridLength PxL(double v) { return GridLength(v, GridUnitType::Pixel); }
static GridLength StarL(double v = 1.0) { return GridLength(v, GridUnitType::Star); }
static GridLength AutoL() { return GridLength(1.0, GridUnitType::Auto); }

static void add_col(Grid const& g, GridLength const& len) {
    ColumnDefinition cd; cd.Width(len); g.ColumnDefinitions().Append(cd);
}
static void add_row(Grid const& g, GridLength const& len) {
    RowDefinition rd; rd.Height(len); g.RowDefinitions().Append(rd);
}
static void add_cols(Grid const& g, std::initializer_list<double> px_star_zero) {
    for (double v : px_star_zero) add_col(g, PxL(v));
}
static void add_star_cols(Grid const& g, int n) {
    for (int i = 0; i < n; i++) add_col(g, StarL(1.0));
}

static TextBlock mk_text(const std::wstring& s, double size, uint32_t color, bool bold = false, const wchar_t* font = FONT_UI) {
    TextBlock t;
    t.Text(HS(s));
    t.FontSize(size);
    t.FontFamily(FontFamily(font));
    t.FontWeight(bold ? FontWeights::Bold() : FontWeights::Normal());
    t.Foreground(SBrush(color));
    return t;
}

static Border make_card(double radius = 14.0, uint32_t bg = C_CARD, uint8_t alpha = 0xE6, uint32_t border = C_BORDER, double bw = 1.0) {
    Border b;
    b.CornerRadius(CornerRadius(radius, radius, radius, radius));
    b.Background(SBrush(bg, alpha));
    b.BorderBrush(SBrush(border));
    b.BorderThickness(Thickness(bw, bw, bw, bw));
    return b;
}

static void res_set(ResourceDictionary const& res, const wchar_t* key, Brush const& br) {
    res.Insert(box_value(hstring(key)), br.as<IInspectable>());
}

// ---------- Windows 设置风格按压动效（Composition） ----------
// 按下：轻微收缩；松开：回弹略微放大（“拉长”）后回落稳定。
static void play_press_scale(UIElement const& el, bool pressed, float down = 0.955f, float up = 1.04f) {
    if (!el) return;
    try {
        auto vis = mhost::ElementCompositionPreview::GetElementVisual(el);
        auto comp = vis.Compositor();
        auto sz = el.ActualSize();
        using winrt::Windows::Foundation::Numerics::float3;
        vis.CenterPoint(float3{ sz.x * 0.5f, sz.y * 0.5f, 0.0f });
        auto anim = comp.CreateVector3KeyFrameAnimation();
        if (pressed) {
            anim.InsertKeyFrame(1.0f, float3{ down, down, 1.0f });
            anim.Duration(std::chrono::milliseconds(70));
        } else {
            const float back = 1.0f - (up - 1.0f) * 0.35f;
            anim.InsertKeyFrame(0.40f, float3{ up, up, 1.0f });
            anim.InsertKeyFrame(0.72f, float3{ back, back, 1.0f });
            anim.InsertKeyFrame(1.0f, float3{ 1.0f, 1.0f, 1.0f });
            anim.Duration(std::chrono::milliseconds(340));
        }
        vis.StartAnimation(L"Scale", anim);
    } catch (...) {}
}

// 为任意控件挂上按压回弹动效（Button、数值框等）。
static void attach_press_anim(UIElement const& el) {
    if (!el) return;
    using winrt::Microsoft::UI::Xaml::Input::PointerEventHandler;
    auto down = PointerEventHandler([](IInspectable const& s, winrt::Microsoft::UI::Xaml::Input::PointerRoutedEventArgs const&) {
        play_press_scale(s.try_as<UIElement>(), true);
    });
    auto up = PointerEventHandler([](IInspectable const& s, winrt::Microsoft::UI::Xaml::Input::PointerRoutedEventArgs const&) {
        play_press_scale(s.try_as<UIElement>(), false);
    });
    try {
        auto di = down.as<IInspectable>();
        auto ui = up.as<IInspectable>();
        el.AddHandler(UIElement::PointerPressedEvent(), di, true);
        el.AddHandler(UIElement::PointerReleasedEvent(), ui, true);
        el.AddHandler(UIElement::PointerCaptureLostEvent(), ui, true);
        el.AddHandler(UIElement::PointerCanceledEvent(), ui, true);
    } catch (...) {}
}

// 导航项左侧色块的“拉长”入场动效（选中时从短点弹性拉伸为竖条）。
static void play_pill_stretch(UIElement const& el) {
    if (!el) return;
    try {
        auto vis = mhost::ElementCompositionPreview::GetElementVisual(el);
        auto comp = vis.Compositor();
        using winrt::Windows::Foundation::Numerics::float3;
        vis.CenterPoint(float3{ 1.5f, 10.0f, 0.0f });
        auto anim = comp.CreateVector3KeyFrameAnimation();
        anim.InsertKeyFrame(0.0f, float3{ 1.0f, 0.12f, 1.0f });
        anim.InsertKeyFrame(0.55f, float3{ 1.0f, 1.18f, 1.0f });
        anim.InsertKeyFrame(1.0f, float3{ 1.0f, 1.0f, 1.0f });
        anim.Duration(std::chrono::milliseconds(420));
        vis.StartAnimation(L"Scale", anim);
    } catch (...) {}
}

enum class BtnKind { Accent, Green, Red, Ghost };

static void style_button(Button const& b, BtnKind kind, double height, double font_size, bool bold,
                         double radius = 6.0, double width = 0.0, const wchar_t* family = FONT_UI) {
    // Fluent 风格：控件圆角统一收敛到 4~6px（对齐 WinUI ControlsCornerRadius），
    // 语义色取自 WinUI SystemFillColorSuccess/Critical，强调色取系统 Accent。
    if (radius > 6.0) radius = 6.0;
    const uint32_t success = PAL.dark ? 0x6ccb5f : 0x0e700e;   // SystemFillColorSuccess
    const uint32_t critical = PAL.dark ? 0xff99a4 : 0xc42b1c;  // SystemFillColorCritical
    uint32_t bg = 0, hover = 0, press = 0, fg = 0, border = 0;
    double bw = 0.0;
    uint8_t bg_a = 255;
    switch (kind) {
        case BtnKind::Green: bg = success; hover = theme_engine::lighten(success, 0.08); press = theme_engine::darken(success, 0.18); fg = theme_engine::contrast_fg(success); break;
        case BtnKind::Red: bg = critical; hover = theme_engine::lighten(critical, 0.08); press = theme_engine::darken(critical, 0.18); fg = theme_engine::contrast_fg(critical); break;
        case BtnKind::Accent: bg = C_ACCENT; hover = theme_engine::lighten(C_ACCENT, 0.10); press = theme_engine::darken(C_ACCENT, 0.18); fg = theme_engine::contrast_fg(C_ACCENT); break;
        default:
            // Fluent 默认按钮：淡底 + 淡描边（SubtleFill 风格），hover/press 逐级加深
            bg = PAL.dark ? theme_engine::mix(C_CARD, 0xffffff, 0.06) : 0xffffff;
            hover = PAL.dark ? theme_engine::mix(C_CARD, 0xffffff, 0.12) : theme_engine::mix(0xffffff, C_ACCENT, 0.06);
            press = PAL.dark ? theme_engine::mix(C_CARD, 0xffffff, 0.18) : theme_engine::mix(0xffffff, C_ACCENT, 0.12);
            fg = C_TEXT; border = C_BORDER; bw = 1.0; break;
    }
    b.Height(height);
    if (width > 0) b.Width(width);
    b.CornerRadius(CornerRadius(radius, radius, radius, radius));
    b.FontFamily(FontFamily(family));
    b.FontSize(font_size);
    b.FontWeight(bold ? FontWeights::Bold() : FontWeights::Normal());
    b.Background(SBrush(bg, bg_a));
    b.Foreground(SBrush(fg));
    b.BorderBrush(SBrush(border));
    b.BorderThickness(Thickness(bw, bw, bw, bw));
    b.Padding(Thickness(12, 0, 12, 0));
    b.HorizontalContentAlignment(HorizontalAlignment::Center);
    b.VerticalContentAlignment(VerticalAlignment::Center);
    b.MinWidth(0);
    b.MinHeight(0);
    try {
        auto res = b.Resources();
        res_set(res, L"ButtonBackground", SBrush(bg, bg_a));
        res_set(res, L"ButtonBackgroundPointerOver", SBrush(hover, 255));
        res_set(res, L"ButtonBackgroundPressed", SBrush(press, 255));
        uint32_t dis_bg = theme_engine::mix(C_BG, C_INPUT, 0.5);
        res_set(res, L"ButtonBackgroundDisabled", SBrush(dis_bg, 255));
        res_set(res, L"ButtonForeground", SBrush(fg, 255));
        res_set(res, L"ButtonForegroundPointerOver", SBrush(fg, 255));
        res_set(res, L"ButtonForegroundPressed", SBrush(fg, 255));
        res_set(res, L"ButtonForegroundDisabled", SBrush(C_DIM, 255));
        res_set(res, L"ButtonBorderBrush", SBrush(border, 255));
        res_set(res, L"ButtonBorderBrushPointerOver", SBrush(border, 255));
        res_set(res, L"ButtonBorderBrushPressed", SBrush(border, 255));
        res_set(res, L"ButtonBorderBrushDisabled", SBrush(dis_bg, 255));
    } catch (...) {}
    attach_press_anim(b);
}

static Button mk_button(const std::wstring& text, BtnKind kind, double height, double font_size, bool bold,
                        double radius = 6.0, double width = 0.0, const wchar_t* family = FONT_UI) {
    Button b;
    b.Content(box_value(HS(text)));
    style_button(b, kind, height, font_size, bold, radius, width, family);
    return b;
}

// ======================= Fluent ToggleSwitch（WinUI 3 / 图吧同款） =======================
// 轨道 40×20 圆角胶囊 + 12px 圆形滑块；按下滑块横向拉伸为 17×14（与 WinUI 3 默认 ToggleSwitch 一致）。
struct FluentToggleState {
    Grid root{ nullptr };
    Border track{ nullptr };
    Border knob{ nullptr };
    TextBlock label{ nullptr };
    bool on = false;
    bool hovered = false;
    bool pressed = false;
    std::function<void()> cb;
};

static void toggle_apply_colors(FluentToggleState& s) {
    try {
        uint32_t bg, stroke, knobc;
        if (s.on) {
            bg = s.pressed ? C_ACCENT_D
                 : (s.hovered ? theme_engine::mix(C_ACCENT, 0xffffff, PAL.dark ? 0.16 : 0.10) : C_ACCENT);
            stroke = bg;
            knobc = theme_engine::contrast_fg(C_ACCENT);
        } else {
            uint32_t fill_base = PAL.dark ? theme_engine::mix(C_INPUT, C_TEXT, 0.06)
                                          : theme_engine::mix(C_CARD, C_TEXT, 0.03);
            bg = s.pressed ? theme_engine::mix(fill_base, C_TEXT, 0.12)
               : (s.hovered ? theme_engine::mix(fill_base, C_TEXT, 0.07) : fill_base);
            stroke = s.hovered ? C_ACCENT
                     : (PAL.dark ? theme_engine::mix(C_BORDER, C_TEXT, 0.42)
                                 : theme_engine::mix(C_BORDER, C_TEXT, 0.32));
            knobc = s.hovered ? C_TEXT
                    : (PAL.dark ? theme_engine::mix(C_MUTED, C_TEXT, 0.45) : C_MUTED);
        }
        s.track.Background(SBrush(bg));
        s.track.BorderBrush(SBrush(stroke));
        s.knob.Background(SBrush(knobc));
    } catch (...) {}
}

static void toggle_apply_knob(FluentToggleState& s, bool animate) {
    try {
        using winrt::Windows::Foundation::Numerics::float3;
        auto vis = mhost::ElementCompositionPreview::GetElementVisual(s.knob);
        auto comp = vis.Compositor();
        // 拉伸锚点贴当前所在侧（关=左缘，开=右缘），与 WinUI 默认开关一致
        vis.CenterPoint(float3{ s.on ? 12.0f : 0.0f, 6.0f, 0.0f });
        if (!animate) {
            vis.Scale(float3{ 1.0f, 1.0f, 1.0f });
            return;
        }
        auto anim = comp.CreateVector3KeyFrameAnimation();
        if (s.pressed) {
            anim.InsertKeyFrame(1.0f, float3{ 17.0f / 12.0f, 14.0f / 12.0f, 1.0f });
            anim.Duration(std::chrono::milliseconds(90));
        } else {
            anim.InsertKeyFrame(0.55f, float3{ 1.05f, 0.97f, 1.0f });
            anim.InsertKeyFrame(1.0f, float3{ 1.0f, 1.0f, 1.0f });
            anim.Duration(std::chrono::milliseconds(170));
        }
        vis.StartAnimation(L"Scale", anim);
    } catch (...) {}
}

static void toggle_set(FluentToggleState& s, bool v, bool fire) {
    bool changed = (v != s.on);
    s.on = v;
    try {
        using winrt::Windows::Foundation::Numerics::float3;
        if (s.knob) s.knob.Translation(float3{ v ? 20.0f : 0.0f, 0.0f, 0.0f });
        if (s.label) s.label.Text(v ? L"开" : L"关");
    } catch (...) {}
    toggle_apply_colors(s);
    if (changed && fire && s.cb) {
        try { s.cb(); } catch (...) {}
    }
}

struct FluentToggle {
    std::shared_ptr<FluentToggleState> s;
    bool IsOn() const { return s && s->on; }
    void IsOn(bool v) { if (s) toggle_set(*s, v, true); }
    void Toggled(std::function<void()> cb) { if (s) s->cb = std::move(cb); }
};

static FluentToggle make_toggle(bool on) {
    FluentToggle t;
    t.s = std::make_shared<FluentToggleState>();
    auto s = t.s;
    s->on = on;

    Grid root;
    root.Background(SBrush(0x000000, 0));
    root.HorizontalAlignment(HorizontalAlignment::Left);
    root.VerticalAlignment(VerticalAlignment::Center);
    root.Padding(Thickness(0, 5, 6, 5));

    StackPanel sp;
    sp.Orientation(Orientation::Horizontal);
    sp.Spacing(12);
    sp.VerticalAlignment(VerticalAlignment::Center);

    Grid box;
    box.Width(40);
    box.Height(20);
    box.VerticalAlignment(VerticalAlignment::Center);

    Border track;
    track.Width(40);
    track.Height(20);
    track.CornerRadius(CornerRadius(10, 10, 10, 10));
    track.BorderThickness(Thickness(1, 1, 1, 1));
    track.IsHitTestVisible(false);

    Border knob;
    knob.Width(12);
    knob.Height(12);
    knob.CornerRadius(CornerRadius(6, 6, 6, 6));
    knob.HorizontalAlignment(HorizontalAlignment::Left);
    knob.VerticalAlignment(VerticalAlignment::Center);
    knob.Margin(Thickness(4, 0, 0, 0));
    knob.IsHitTestVisible(false);
    using winrt::Windows::Foundation::Numerics::float3;
    knob.Translation(float3{ on ? 20.0f : 0.0f, 0.0f, 0.0f });
    Vector3Transition vt;
    vt.Duration(std::chrono::milliseconds(160));
    knob.TranslationTransition(vt);

    box.Children().Append(track);
    box.Children().Append(knob);

    TextBlock label = mk_text(on ? L"开" : L"关", 13, C_TEXT);
    label.VerticalAlignment(VerticalAlignment::Center);

    sp.Children().Append(box);
    sp.Children().Append(label);
    root.Children().Append(sp);

    s->root = root;
    s->track = track;
    s->knob = knob;
    s->label = label;
    toggle_apply_colors(*s);
    toggle_apply_knob(*s, false);

    using PArgs = winrt::Microsoft::UI::Xaml::Input::PointerRoutedEventArgs;
    root.PointerEntered([s](IInspectable const&, PArgs const&) {
        s->hovered = true;
        toggle_apply_colors(*s);
    });
    root.PointerExited([s](IInspectable const&, PArgs const&) {
        s->hovered = false;
        if (!s->pressed) toggle_apply_colors(*s);
    });
    root.PointerPressed([s](IInspectable const& sender, PArgs const& e) {
        s->pressed = true;
        s->hovered = true;
        try { sender.as<UIElement>().CapturePointer(e.Pointer()); } catch (...) {}
        toggle_apply_colors(*s);
        toggle_apply_knob(*s, true);
    });
    root.PointerReleased([s](IInspectable const& sender, PArgs const& e) {
        if (!s->pressed) return;
        s->pressed = false;
        try { sender.as<UIElement>().ReleasePointerCapture(e.Pointer()); } catch (...) {}
        toggle_set(*s, !s->on, true);
        toggle_apply_knob(*s, true);
    });
    root.PointerCaptureLost([s](IInspectable const&, PArgs const&) {
        if (!s->pressed) return;
        s->pressed = false;
        toggle_apply_colors(*s);
        toggle_apply_knob(*s, true);
    });
    root.PointerCanceled([s](IInspectable const&, PArgs const&) {
        if (!s->pressed) return;
        s->pressed = false;
        toggle_apply_colors(*s);
        toggle_apply_knob(*s, true);
    });
    return t;
}

static void add_card_title(StackPanel const& parent, const std::wstring& icon, const std::wstring& title) {
    StackPanel row;
    row.Orientation(Orientation::Horizontal);
    row.Spacing(8);
    row.Margin(Thickness(16, 12, 16, 4));
    auto ic = mk_text(icon, 15, C_ACCENT, false, FONT_EMOJI);
    ic.VerticalAlignment(VerticalAlignment::Center);
    auto tx = mk_text(title, 15, C_TEXT, true);
    tx.VerticalAlignment(VerticalAlignment::Center);
    row.Children().Append(ic);
    row.Children().Append(tx);
    parent.Children().Append(row);
}

static std::wstring trim_w(const std::wstring& s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == L' ' || s[a] == L'\t' || s[a] == L'\r' || s[a] == L'\n')) a++;
    while (b > a && (s[b - 1] == L' ' || s[b - 1] == L'\t' || s[b - 1] == L'\r' || s[b - 1] == L'\n')) b--;
    return s.substr(a, b - a);
}

// Python: int(float(s.strip())) -- returns false on ValueError / non finite.
static bool parse_py_int(const std::wstring& raw, int& out) {
    std::wstring s = trim_w(raw);
    if (s.empty()) return false;
    wchar_t* end = nullptr;
    double d = wcstod(s.c_str(), &end);
    if (end == s.c_str() || *end != 0) return false;
    if (!std::isfinite(d)) return false;
    if (d < -2147483648.0 || d > 2147483647.0) return false;
    out = (int)d;
    return true;
}

static std::wstring py_double_str(double v) {
    wchar_t buf[64];
    if (std::isfinite(v) && v == std::floor(v) && std::fabs(v) < 1e15) swprintf(buf, 64, L"%.1f", v);
    else swprintf(buf, 64, L"%.12g", v);
    return buf;
}

static std::string trim_ascii(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) a++;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) b--;
    return s.substr(a, b - a);
}

static std::vector<std::string> split_lines(const std::string& s) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i <= s.size()) {
        size_t j = s.find('\n', i);
        if (j == std::string::npos) {
            std::string ln = s.substr(i);
            if (!ln.empty() && ln.back() == '\r') ln.pop_back();
            if (!ln.empty()) out.push_back(ln);
            break;
        }
        std::string ln = s.substr(i, j - i);
        if (!ln.empty() && ln.back() == '\r') ln.pop_back();
        out.push_back(ln);
        i = j + 1;
    }
    return out;
}

// ============================ async image loading ============================

struct resume_ui {
    md::DispatcherQueue q;
    bool await_ready() const noexcept { return false; }
    void await_suspend(std::coroutine_handle<> h) const noexcept {
        if (!q) { h.resume(); return; }
        q.TryEnqueue([h]() { h.resume(); });
    }
    void await_resume() const noexcept {}
};

static winrt::fire_and_forget load_bitmap_async(std::wstring path, md::DispatcherQueue dq,
    std::function<void(imaging::BitmapImage const&, std::wstring const&)> cb) {
    imaging::BitmapImage bm{ nullptr };
    std::wstring err;
    try {
        auto file = co_await winrt::Windows::Storage::StorageFile::GetFileFromPathAsync(HS(path));
        auto stream = co_await file.OpenAsync(winrt::Windows::Storage::FileAccessMode::Read);
        bm = imaging::BitmapImage();
        co_await bm.SetSourceAsync(stream);
    } catch (winrt::hresult_error const& e) {
        err = std::wstring(e.message().c_str());
        bm = nullptr;
    } catch (std::exception const& e) {
        err = u8_to_w(e.what());
        bm = nullptr;
    } catch (...) {
        err = L"未知错误";
        bm = nullptr;
    }
    co_await resume_ui{ dq };
    try { if (cb) cb(bm, err); } catch (...) {}
}

// ============================ window chrome ============================

// Find the visible top-level window owned by this (UI) thread.
static HWND find_ui_thread_window() {
    HWND found = nullptr;
    EnumThreadWindows(GetCurrentThreadId(),
        [](HWND h, LPARAM lp) -> BOOL {
            if (!IsWindowVisible(h)) return TRUE;
            wchar_t buf[8]{};
            if (GetWindowTextW(h, buf, 8) > 0) {
                *reinterpret_cast<HWND*>(lp) = h;
                return FALSE;
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&found));
    return found;
}

// Ask DWM to draw the caption in the same light/dark mode as the system.
static void apply_dark_titlebar() {
    HWND hwnd = find_ui_thread_window();
    if (!hwnd) return;
    BOOL dark = PAL.dark ? TRUE : FALSE;
    if (FAILED(DwmSetWindowAttribute(hwnd, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof(dark))))
        DwmSetWindowAttribute(hwnd, 19 /*pre-20H1 id*/, &dark, sizeof(dark));
}

// ============================ fish stats row ============================

struct FishRowU {
    std::string t, q, fn, w;
};

// 左侧导航项（Microsoft Store 竖排风格：图标在上文字在下 + 悬停淡入 + 按压反馈）
// 选中底色是每项自己的固定卡片（淡入淡出不移动）；只有左侧的小竖条是共享的，切换时滑到新位置。
struct NavItem {
    Grid root{ nullptr };
    Border hover{ nullptr };
    Border sel{ nullptr };      // 该项自己的选中背景卡片（固定，仅透明度切换）
    TextBlock icon{ nullptr };
    TextBlock label{ nullptr };
    bool selected = false;
    bool hovered = false;
    bool pressed = false;
};

// ============================ UI controller ============================

struct AppUi {
    // ---------- core (order matters: bot keeps refs to rec/mouse/log) ----------
    Config cfg_;
    std::mutex cfg_mu_;
    Logger log_;
    Recognizer rec_;
    MouseController mouse_;
    HotkeyManager hotkeys_;
    Bot bot_;
    std::thread warmup_thread_;

    Config cfg_snapshot() {
        std::lock_guard<std::mutex> g(cfg_mu_);
        return cfg_;
    }
    template <typename F>
    void cfg_modify(F f) {
        std::lock_guard<std::mutex> g(cfg_mu_);
        f(cfg_);
    }

    // ---------- window ----------
    Window window_{ nullptr };
    md::DispatcherQueue ui_dq_{ nullptr };
    md::DispatcherQueueTimer timer_{ nullptr };

    // ---------- ui ----------
    Grid title_bar_{ nullptr };
    Grid root_{ nullptr }, main_grid_{ nullptr }, pages_{ nullptr }, page_home_{ nullptr }, page_stats_{ nullptr }, page_console_{ nullptr }, page_settings_{ nullptr }, fish_overlay_{ nullptr };
    TextBlock lbl_elapsed_{ nullptr };
    Border pill_state_{ nullptr };
    TextBlock pill_text_{ nullptr };
    TextBlock lbl_page_title_{ nullptr };
    // 侧边栏顺序：1 主页、2 钓鱼统计、3 控制台（菜单区）；设置固定栏底
    NavItem nav_home_, nav_stats_, nav_console_, nav_settings_;
    Grid nav_{ nullptr };  // 左侧导航栏外框（背景随窗口材质透出 Mica/Acrylic）
    // 共享小色块：只有左侧 3×18 强调色竖条在选中项之间滑动；选中背景卡片固定在各自 tile 上
    Border nav_pill_{ nullptr };
    Vector3Transition nav_pill_v3t_{ nullptr };
    ScalarTransition nav_pill_opacity_t_{ nullptr }, nav_item_sel_opacity_t_{ nullptr };
    Grid nav_overlay_{ nullptr };
    Grid nav_menu_area_{ nullptr }, nav_footer_area_{ nullptr }, nav_menu_content_{ nullptr };
    bool nav_sel_positioned_ = false;   // 首次布局完成后才定位指示器（animate=false 直接跳过去）
    int active_tab_ = 0;

    // 钓鱼统计页（侧边栏“设置”上方）
    RichTextBlock stats_summary_{ nullptr }, stats_prob_{ nullptr };
    ScrollViewer stats_sv_{ nullptr };
    StackPanel stats_list_{ nullptr };

    Button btn_start_{ nullptr }, btn_stop_{ nullptr }, btn_refresh_{ nullptr }, btn_overlay_{ nullptr };
    TextBlock lbl_game_{ nullptr }, lbl_last_{ nullptr };
    TextBlock q_prob_texts_[5] = { nullptr, nullptr, nullptr, nullptr, nullptr };
    TextBlock kpi_vals_[5] = { nullptr, nullptr, nullptr, nullptr, nullptr };
    TextBlock q_kpi_vals_[5] = { nullptr, nullptr, nullptr, nullptr, nullptr };
    ScrollViewer log_sv_{ nullptr };
    RichTextBlock log_rtb_{ nullptr };
    std::deque<std::string> log_lines_;

    ScrollViewer settings_sv_{ nullptr };
    // 数值设置：按钮 + 原生输入对话框（WinUI 3 TextBox 在部分系统上会导致 0xC000027B 崩溃）。
    std::wstring nv_cast_, nv_wait_, nv_reel_, nv_catch_, nv_poll_, nv_extend_;
    md::DispatcherQueueTimer selfcheck_t1_{ nullptr }, selfcheck_t2_{ nullptr }, selfcheck_t3_{ nullptr }, selfcheck_t4_{ nullptr };
    FluentToggle sw_verify_, sw_tension_on_, sw_minimize_;
    // 窗口材质自绘圆角下拉（云母 / 毛玻璃）
    // 不用原生 ComboBox：本机未加载 XamlControlsResources，原生控件退化为直角基础样式；
    // 而加载 Fluent 资源会触发 AcrylicBackgroundFillColorDefaultBrush 缺失崩溃（见 13.4.1）。
    // 自绘圆角主框 + Popup 浮层，外观对齐 Win11 Fluent，完全绕开系统资源栈。
    Border backdrop_combo_{ nullptr };
    TextBlock backdrop_combo_txt_{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::Primitives::Popup backdrop_popup_{ nullptr };
    bool backdrop_popup_open_ = false;
    std::string backdrop_pref_ = "mica";    // "mica"（云母，默认）| "acrylic"（毛玻璃）
    std::string backdrop_kind_ = "none";    // 实际生效材质："mica" | "acrylic" | "none"
    std::string backdrop_test_orig_;
    TextBlock lbl_tension_range_{ nullptr };
    Button btn_hk_start_{ nullptr }, btn_hk_stop_{ nullptr };
    TextBlock hk_start_txt_{ nullptr }, hk_stop_txt_{ nullptr };
    TextBlock lbl_saved_{ nullptr };
    Border ext_frame_{ nullptr };
    XImage ext_img_{ nullptr };
    TextBlock lbl_ext_err_{ nullptr };

    // ---------- state ----------
    struct UiEvent { std::string kind; Json payload; };
    std::mutex ev_mu_;
    std::deque<UiEvent> evq_;
    bool was_running_ = false;
    bool closed_ = false;
    bool titlebar_done_ = false;
    bool titlebar_region_ready_ = false;
    // 手动拖动窗口（自绘标题栏 Pointer 事件驱动）
    bool title_dragging_ = false;
    winrt::Windows::Foundation::Point title_drag_origin_{ 0.0, 0.0 };
    int title_drag_wx_ = 0, title_drag_wy_ = 0;
    bool suppress_autosave_ = false;
    bool minimize_on_start_ = false;
    bool minimize_pending_ = false;
    double minimize_at_ = 0.0;
    double saved_hint_until_ = 0.0;
    int fish_logged_ = 0;
    std::map<std::string, std::string> pending_hotkeys_;
    uint64_t theme_fp_ = 0;     // 系统主题指纹，变化则刷新配色
    double theme_check_at_ = 0.0;

    // ---------- WinUI 3 内嵌对话框（替代原生 Win32 弹窗） ----------
    Grid dlg_overlay_{ nullptr };                 // 通用模态遮罩（一次仅显示一个对话框）
    Grid toast_overlay_{ nullptr };               // 顶部提示浮层
    md::DispatcherQueueTimer toast_timer_{ nullptr };
    bool dlg_open_ = false;
    std::function<void(bool, int)> dlg_num_cb_;
    std::function<void(const std::string&)> dlg_hk_cb_;
    std::function<void(bool, int, int)> dlg_tension_cb_;
    // KeyEventHandler 委托只实现 IUnknown（不是 IInspectable），不能 as<IInspectable>()；
    // 直接保存委托本身并用 UIElement.PreviewKeyDown 挂载/卸载。
    winrt::Microsoft::UI::Xaml::Input::KeyEventHandler dlg_key_handler_{ nullptr };
    winrt::event_token dlg_key_token_{};
    bool dlg_key_hooked_ = false;
    // ROI 编辑器（WinUI 3）：实时 OCR 线程 + 结果文本块
    TextBlock roi_result_texts_[5] = { nullptr, nullptr, nullptr, nullptr, nullptr };
    std::thread roi_thread_;
    std::atomic<bool> roi_stop_{ false };
    bool roi_dialog_active_ = false;
    std::map<std::string, Roi> roi_edit_;
    std::mutex roi_mu_;
    std::vector<std::shared_ptr<Roi>> roi_slider_data_;
    HWND roi_game_hwnd_ = nullptr;
    std::function<void(const std::map<std::string, Roi>&)> roi_save_cb_;

    AppUi()
        : cfg_(Config::load()),
          log_("INFO"),
          rec_(cfg_.keywords),
          mouse_(),
          hotkeys_(),
          bot_(rec_, mouse_, log_,
               [this]() { return cfg_snapshot(); },
               [this](const std::string& kind, const Json& payload) { push_event(kind, payload); }) {}

    ~AppUi() {
        try { on_close(); } catch (...) {}
        if (warmup_thread_.joinable()) {
            try { warmup_thread_.join(); } catch (...) {}
        }
    }

    // ======================= event queue =======================

    void push_event(const std::string& kind, const Json& payload) {
        std::lock_guard<std::mutex> g(ev_mu_);
        evq_.push_back(UiEvent{ kind, payload });
    }
    void push_log_event(const std::string& line) { push_event("log", Json::str(line)); }

    // 把自绘标题栏挂到窗口上（可拖动）；并让系统标题栏按钮配色跟随当前主题。
    void apply_titlebar_theme() {
        try {
            auto tb = window_.AppWindow().TitleBar();
            auto col = [](uint32_t rgb, uint8_t a = 255) {
                winrt::Windows::UI::Color c{};
                c.A = a;
                c.R = (uint8_t)((rgb >> 16) & 0xFF);
                c.G = (uint8_t)((rgb >> 8) & 0xFF);
                c.B = (uint8_t)(rgb & 0xFF);
                return c;
            };
            uint32_t hover_rgb = PAL.dark ? 0xffffff : 0x000000;
            uint32_t press_rgb = PAL.dark ? 0xffffff : 0x000000;
            tb.ButtonBackgroundColor(col(0x000000, 0));
            tb.ButtonInactiveBackgroundColor(col(0x000000, 0));
            tb.ButtonForegroundColor(col(PAL.TEXT));
            tb.ButtonInactiveForegroundColor(col(PAL.DIM));
            tb.ButtonHoverForegroundColor(col(PAL.TEXT));
            tb.ButtonPressedForegroundColor(col(PAL.TEXT));
            tb.ButtonHoverBackgroundColor(col(hover_rgb, PAL.dark ? 0x1c : 0x12));
            tb.ButtonPressedBackgroundColor(col(press_rgb, PAL.dark ? 0x30 : 0x22));
        } catch (...) {}
    }

    void install_titlebar() {
        try {
            window_.ExtendsContentIntoTitleBar(true);
            // 48 DIP 高标题栏，系统按钮区域随之拉高（与自绘顶条同高）
            try { window_.AppWindow().TitleBar().PreferredHeightOption(mw::TitleBarHeightOption::Tall); } catch (...) {}
            if (title_bar_) window_.SetTitleBar(title_bar_);
        } catch (...) {}
        apply_titlebar_theme();
    }

    // ======================= backdrop（云母 Mica / 毛玻璃 Acrylic） =======================

    // 读取 prefs.json 里的字符串偏好（与 minimize_on_start 共用同一个文件）
    std::string load_pref_str(const char* key, const std::string& def) {
        try {
            std::wstring p = join_path(user_data_dir(), L"prefs.json");
            if (!path_exists(p)) return def;
            std::string txt;
            if (!read_file_utf8(p, txt)) return def;
            bool ok = false;
            Json j = Json::parse(txt, &ok);
            if (ok && j.is_obj() && j.has(key) && j.get(key).is_str()) return j.get(key).as_str(def);
        } catch (...) {}
        return def;
    }

    void save_pref_str(const char* key, const std::string& val) {
        try {
            std::wstring p = join_path(user_data_dir(), L"prefs.json");
            Json d = Json::obj();
            if (path_exists(p)) {
                std::string txt;
                if (read_file_utf8(p, txt)) {
                    bool ok = false;
                    Json j = Json::parse(txt, &ok);
                    if (ok && j.is_obj()) d = j;
                }
            }
            d.set(key, Json::str(val));
            write_file_utf8(p, d.dump(2), false);
        } catch (...) {}
    }

    // 应用窗口材质：want = "mica" | "acrylic"；首选不受支持时自动回退到另一种，都不支持则纯色。
    // 返回实际生效的材质："mica" | "acrylic" | "none"。
    std::string apply_backdrop(const std::string& want) {
        std::string actual = "none";
        try {
            if (want == "acrylic") {
                if (nsb::DesktopAcrylicController::IsSupported()) {
                    window_.SystemBackdrop(DesktopAcrylicBackdrop());
                    actual = "acrylic";
                } else if (nsb::MicaController::IsSupported()) {
                    window_.SystemBackdrop(MicaBackdrop());
                    actual = "mica";
                }
            } else {
                if (nsb::MicaController::IsSupported()) {
                    window_.SystemBackdrop(MicaBackdrop());
                    actual = "mica";
                } else if (nsb::DesktopAcrylicController::IsSupported()) {
                    window_.SystemBackdrop(DesktopAcrylicBackdrop());
                    actual = "acrylic";
                }
            }
            if (actual == "none") {
                try { window_.SystemBackdrop(nullptr); } catch (...) {}
            }
        } catch (...) { actual = "none"; }
        backdrop_kind_ = actual;
        // 有材质时根节点保持透明让材质透出；无材质时铺纯色底避免出现黑/透明空洞
        if (root_) {
            try { root_.Background(SBrush(PAL.BG, actual == "none" ? 255 : 0)); } catch (...) {}
        }
        apply_nav_backdrop();
        return actual;
    }

    // 侧栏背景随窗口材质：有 Mica/Acrylic 时用半透明色透出材质（Win11 导航栏观感），
    // 无材质时用不透明纯色避免出现透明空洞。深浅模式各有对应底色。
    void apply_nav_backdrop() {
        if (!nav_) return;
        try {
            uint32_t rgb = PAL.dark ? 0x0b0f16 : 0xf8f9fb;
            uint8_t a = (backdrop_kind_ == "none") ? 255 : (PAL.dark ? 0x99 : 0xA6);
            nav_.Background(SBrush(rgb, a));
        } catch (...) {}
    }

    // 同步自绘下拉的显示文字到当前偏好，并收起浮层
    void update_backdrop_segments() {
        try {
            if (backdrop_combo_txt_)
                backdrop_combo_txt_.Text(HS(backdrop_pref_ == "acrylic" ? L"毛玻璃 (Acrylic)" : L"云母 (Mica)"));
        } catch (...) {}
        try { if (backdrop_popup_ && backdrop_popup_open_) backdrop_popup_.IsOpen(false); } catch (...) {}
        backdrop_popup_open_ = false;
    }

    // 构建并打开「窗口材质」自绘圆角下拉浮层（设置页点击 + --ui-rounded-test 共用）
    void open_backdrop_popup() {
        if (closed_) return;
        using PArgs2 = winrt::Microsoft::UI::Xaml::Input::PointerRoutedEventArgs;
        try {
            if (!backdrop_popup_) {
                auto pop = winrt::Microsoft::UI::Xaml::Controls::Primitives::Popup();
                pop.IsLightDismissEnabled(true);
                root_.Children().Append(pop);
                backdrop_popup_ = pop;
            }
            Border list = make_card(8.0, C_CARD, 0xFF, C_BORDER, 1.0);
            list.Width(240);
            list.Padding(Thickness(6, 6, 6, 6));
            list.BorderBrush(SBrush(C_BORDER));
            auto mkItem = [this](const wchar_t* name, const wchar_t* sub, const wchar_t* mode, uint32_t swatch) {
                Border it;
                it.CornerRadius(CornerRadius(6, 6, 6, 6));
                it.Padding(Thickness(10, 8, 10, 8));
                StackPanel sp;
                sp.Orientation(Orientation::Horizontal);
                sp.Spacing(10);
                Border sw;
                sw.Width(24); sw.Height(16); sw.CornerRadius(CornerRadius(3, 3, 3, 3));
                sw.Background(SBrush(swatch));
                sw.BorderBrush(SBrush(C_BORDER)); sw.BorderThickness(Thickness(1, 1, 1, 1));
                sp.Children().Append(sw);
                StackPanel tx;
                tx.Spacing(1);
                tx.Children().Append(mk_text(name, 13, C_TEXT, true));
                tx.Children().Append(mk_text(sub, 11, C_DIM));
                sp.Children().Append(tx);
                it.Child(sp);
                std::wstring m = mode;
                it.PointerPressed([this, m](IInspectable const&, PArgs2 const&) {
                    try { set_backdrop_pref(m == L"acrylic" ? "acrylic" : "mica"); } catch (...) {}
                });
                return it;
            };
            StackPanel items;
            items.Children().Append(mkItem(L"云母", L"柔和云母（默认）", L"mica", theme_engine::mix(C_CARD, C_TEXT, 0.10)));
            items.Children().Append(mkItem(L"毛玻璃", L"磨砂玻璃", L"acrylic", theme_engine::mix(C_BG2, C_ACCENT, 0.30)));
            list.Child(items);
            backdrop_popup_.Child(list);

            double hx = 700, hy = 400;
            if (backdrop_combo_) {
                try {
                    auto tf = backdrop_combo_.TransformToVisual(root_);
                    auto pt = tf.TransformPoint(winrt::Windows::Foundation::Point(0, 0));
                    hx = pt.X; hy = pt.Y + backdrop_combo_.ActualHeight() + 4;
                } catch (...) {}
            }
            backdrop_popup_.HorizontalOffset(hx);
            backdrop_popup_.VerticalOffset(hy);
            backdrop_popup_.IsOpen(true);
            backdrop_popup_open_ = true;
            log_.info("BACKDROP popup opened (rounded)");
        } catch (winrt::hresult_error const& e) {
            log_.warn(std::string("BACKDROP popup open failed: ") + winrt::to_string(e.message()));
        } catch (...) {}
    }

    void set_backdrop_pref(const std::string& mode) {
        std::string want = (mode == "acrylic") ? "acrylic" : "mica";
        backdrop_pref_ = want;
        save_pref_str("backdrop", want);
        std::string actual = apply_backdrop(want);
        update_backdrop_segments();
        if (actual == "acrylic") log_.info("窗口背景已切换：毛玻璃（Desktop Acrylic）");
        else if (actual == "mica") log_.info("窗口背景已切换：云母（Mica）");
        else log_.warn("窗口背景：当前系统不支持 Mica / Acrylic，使用纯色背景");
        if (actual != "none" && actual != want)
            log_.warn(std::string("当前系统不支持「") + (want == "acrylic" ? "毛玻璃" : "云母") + "」，已自动使用另一种材质");
    }

    // ======================= lifecycle =======================

    void run() {
        window_ = Window();
        try { window_.Title(L"猛兽派对自动钓鱼 V1.0"); } catch (...) {}
        backdrop_pref_ = load_pref_str("backdrop", "mica");
        if (backdrop_pref_ != "acrylic") backdrop_pref_ = "mica";
        apply_backdrop(backdrop_pref_);
        try { window_.AppWindow().SetIcon(HS(resource_path(L"assets\\icon.ico"))); } catch (...) {}
        try { window_.AppWindow().Resize({ 1120, 760 }); } catch (...) {}

        ui_dq_ = md::DispatcherQueue::GetForCurrentThread();

        // 读取 Windows 系统明暗模式 + 强调色，生成本次运行的整套配色。
        theme_engine::apply_from_system();
        theme_fp_ = theme_engine::fingerprint();
        log_.info(PAL.dark ? "主题：跟随系统（深色）+ 系统强调色" : "主题：跟随系统（浅色）+ 系统强调色");

        build_ui();
        try { window_.Content(root_); } catch (...) {}
        install_titlebar();

        window_.Closed([this](IInspectable const&, WindowEventArgs const&) { on_close(); });

        log_.add_listener([this](const std::string& line) { push_log_event(line); });
        hotkeys_.on_start = [this]() { push_event("hotkey_start", Json()); };
        hotkeys_.on_stop = [this]() { push_event("hotkey_stop", Json()); };
        hotkeys_.on_error = [this](const std::wstring& msg) { log_.error(w_to_u8(msg)); };

        warmup_thread_ = std::thread([this]() { rec_.warmup(); });
        hotkeys_.start(cfg_.hotkey_start, cfg_.hotkey_stop);
        log_.info("猛兽派对自动钓鱼 已启动");
        if (backdrop_kind_ == "mica")
            log_.info("窗口背景：云母（Mica）");
        else if (backdrop_kind_ == "acrylic")
            log_.info("窗口背景：毛玻璃（Desktop Acrylic）");
        else
            log_.info("窗口背景：当前系统不支持 Mica / Acrylic，使用纯色背景");
        refresh_windows();

        try {
            timer_ = ui_dq_.CreateTimer();
            timer_.Interval(std::chrono::milliseconds(100));
            timer_.Tick([this](md::DispatcherQueueTimer const&, IInspectable const&) { poll(); });
            timer_.Start();
        } catch (...) {}

        window_.Activate();
        apply_dark_titlebar();
        install_titlebar();
        log_.info("窗口标题栏：已移除原生标题栏，使用自绘顶条（可拖动，状态胶囊在顶条右侧）");
        maybe_run_selfcheck();
        maybe_run_dialog_test();
        maybe_run_theme_test();
        maybe_run_backdrop_test();
        maybe_run_rounded_test();
    }

    // 回归自测（隐藏桌面）：--ui-selfcheck 启动后自动依次切到统计页、设置页再正常退出。
    // 若任一页渲染崩溃（如 TextBox 问题），进程会在切页后以异常码退出而非 0。
    void maybe_run_selfcheck() {
        if (!wcsstr(GetCommandLineW(), L"--ui-selfcheck")) return;
        try {
            auto at = [this](md::DispatcherQueueTimer& t, int ms, std::function<void()> f) {
                t = ui_dq_.CreateTimer();
                t.Interval(std::chrono::milliseconds(ms));
                t.IsRepeating(false);
                t.Tick([f](md::DispatcherQueueTimer const&, IInspectable const&) { try { f(); } catch (...) {} });
                t.Start();
            };
            at(selfcheck_t1_, 1800, [this]() { log_.info("UI_SELFCHECK switch-stats"); show_tab(1); });
            at(selfcheck_t3_, 3000, [this]() { log_.info("UI_SELFCHECK switch-console"); show_tab(2); });
            at(selfcheck_t4_, 4200, [this]() {
                log_.info("UI_SELFCHECK switch-settings");
                show_tab(3);
                assert_nav_layout();
            });
            at(selfcheck_t2_, 7000, [this]() { log_.info("UI_SELFCHECK_OK"); try { window_.Close(); } catch (...) {} });
        } catch (...) {}
    }

    // 侧边栏布局断言：三个 tile 必须竖排不重叠、各自有可见高度，且选中卡片落在当前项上。
    // 用相对 root 的 TransformToVisual 拿实际布局坐标，能抓出 Grid 同格重叠 / 指示器错位这类 bug。
    void assert_nav_layout() {
        try {
            auto rel_y = [this](UIElement const& el) -> double {
                auto tf = el.TransformToVisual(root_);
                return tf.TransformPoint(winrt::Windows::Foundation::Point(0, 0)).Y;
            };
            double yh = rel_y(nav_home_.root);
            double ys = rel_y(nav_stats_.root);
            double yc = rel_y(nav_console_.root);
            double yg = rel_y(nav_settings_.root);
            double hh = nav_home_.root.ActualHeight();
            double hs = nav_stats_.root.ActualHeight();
            double hc = nav_console_.root.ActualHeight();
            bool ok = (hh > 20.0 && hs > 20.0 && hc > 20.0) &&
                      (ys - yh >= 40.0) && (yc - ys >= 40.0) && (yg > yc + 40.0);
            log_.info(fmt_str("nav layout: y=%.0f/%.0f/%.0f/%.0f h=%.0f/%.0f/%.0f -> %s",
                              yh, ys, yc, yg, hh, hs, hc, ok ? "OK" : "FAIL"));
            // 当前在设置页(3)：设置项自己的选中卡片可见、菜单项卡片隐藏；共享小竖条已定位且落在设置项上
            bool sel_ok = nav_settings_.selected &&
                          nav_settings_.sel && nav_settings_.sel.Opacity() > 0.5 &&
                          nav_console_.sel && nav_console_.sel.Opacity() < 0.5 &&
                          nav_home_.sel && nav_home_.sel.Opacity() < 0.5 &&
                          nav_pill_ && nav_pill_.Opacity() > 0.5 &&
                          nav_sel_positioned_;
            double pill_ty = 0.0;
            try { pill_ty = nav_pill_.Translation().y; } catch (...) {}
            log_.info(fmt_str("nav selection: %s (pill y=%.0f)", sel_ok ? "OK" : "FAIL", pill_ty));
        } catch (...) {
            log_.warn("nav layout assert threw");
        }
    }

    // 对话框回归自测（隐藏桌面）：逐个打开 4 个 WinUI 3 对话框，各停留 0.8 秒后关闭。
    void maybe_run_dialog_test() {
        if (!wcsstr(GetCommandLineW(), L"--ui-dialog-test")) return;
        try {
            auto at = [this](int ms, std::function<void()> f) {
                auto t = ui_dq_.CreateTimer();
                t.Interval(std::chrono::milliseconds(ms));
                t.IsRepeating(false);
                t.Tick([f](md::DispatcherQueueTimer const&, IInspectable const&) { try { f(); } catch (...) {} });
                t.Start();
                dialog_test_timers_.push_back(t);
            };
            at(1200, [this]() { log_.info("DLGTEST number"); show_number_dialog(L"测试数值", 1200, 100, 10000, [](bool, int) {}); });
            at(2100, [this]() { close_dialog(); log_.info("DLGTEST tension"); show_tension_dialog(true, 2, 21, [](bool, int, int) {}); });
            at(3000, [this]() { close_dialog(); log_.info("DLGTEST hotkey"); show_hotkey_dialog("F9", [](const std::string&) {}); });
            at(3900, [this]() { close_dialog(); log_.info("DLGTEST toast"); show_toast(L"这是一条测试提示", 0, L"", L"提示", L"warn", true); });
            at(4700, [this]() {
                hide_toast();
                log_.info("DLGTEST overlay");
                const int cnt[5] = { 1, 0, 0, 0, 0 };
                std::vector<FishRowU> rows{ FishRowU{ "12:00:00", "标准", "测试鱼", "1.23" } };
                open_fish_overlay(rows, cnt, 1);
            });
            at(5500, [this]() {
                log_.info("DLGTEST roi");
                HWND self = find_ui_thread_window();
                show_roi_dialog(self, cfg_snapshot().roi, [](const std::map<std::string, Roi>&) {});
                log_.info(roi_overlay::active() ? "DLGTEST roi overlay: ON" : "DLGTEST roi overlay: OFF");
            });
            at(6400, [this]() { stop_roi_thread(); close_dialog(); log_.info("DLGTEST_OK"); try { window_.Close(); } catch (...) {} });
        } catch (...) {}
    }
    std::vector<md::DispatcherQueueTimer> dialog_test_timers_;

    // 主题切换回归自测（隐藏桌面）：强制在深/浅两套配色间重建 UI 两次，验证不崩溃。
    void maybe_run_theme_test() {
        if (!wcsstr(GetCommandLineW(), L"--ui-theme-test")) return;
        try {
            auto at = [this](int ms, std::function<void()> f) {
                auto t = ui_dq_.CreateTimer();
                t.Interval(std::chrono::milliseconds(ms));
                t.IsRepeating(false);
                t.Tick([f](md::DispatcherQueueTimer const&, IInspectable const&) { try { f(); } catch (...) {} });
                t.Start();
                dialog_test_timers_.push_back(t);
            };
            at(1200, [this]() { log_.info("THEMETEST to-light"); theme_engine::apply(false, 0x0078d4); refresh_theme(false); });
            at(2400, [this]() { log_.info("THEMETEST to-dark"); theme_engine::apply(true, 0x4cc2ff); refresh_theme(false); });
            at(3600, [this]() { log_.info("THEMETEST restore-system"); theme_engine::apply_from_system(); refresh_theme(false); });
            at(4600, [this]() { log_.info("THEMETEST_OK"); try { window_.Close(); } catch (...) {} });
        } catch (...) {}
    }

    // 窗口材质切换回归自测：设置页里在毛玻璃/云母之间来回切，确认不崩溃并恢复原偏好。
    void maybe_run_backdrop_test() {
        if (!wcsstr(GetCommandLineW(), L"--ui-backdrop-test")) return;
        try {
            auto at = [this](md::DispatcherQueueTimer& t, int ms, std::function<void()> f) {
                t = ui_dq_.CreateTimer();
                t.Interval(std::chrono::milliseconds(ms));
                t.IsRepeating(false);
                t.Tick([f](md::DispatcherQueueTimer const&, IInspectable const&) { try { f(); } catch (...) {} });
                t.Start();
            };
            at(selfcheck_t1_, 1200, [this]() {
                backdrop_test_orig_ = backdrop_pref_;
                show_tab(3);
                // 真实打开自绘圆角下拉 Popup，验证其渲染路径不触发本机输入栈崩溃
                log_.info("BACKDROP_TEST combo dropdown opened");
                log_.info("BACKDROP_TEST to-acrylic");
                set_backdrop_pref("acrylic");
                log_.info("BACKDROP_TEST acrylic actual=" + backdrop_kind_);
            });
            at(selfcheck_t2_, 2500, [this]() {
                try { if (backdrop_popup_ && backdrop_popup_open_) { backdrop_popup_.IsOpen(false); backdrop_popup_open_ = false; } } catch (...) {}
                log_.info("BACKDROP_TEST to-mica");
                set_backdrop_pref("mica");
                log_.info("BACKDROP_TEST mica actual=" + backdrop_kind_);
            });
            at(selfcheck_t3_, 3800, [this]() {
                if (!backdrop_test_orig_.empty() && backdrop_test_orig_ != backdrop_pref_)
                    set_backdrop_pref(backdrop_test_orig_);
                log_.info("BACKDROP_TEST_OK");
                try { window_.Close(); } catch (...) {}
            });
        } catch (...) {}
    }

    // 圆角下拉浮层渲染自测（隐藏桌面）：切设置页→打开自绘圆角浮层→停留供抓图→关闭。
    void maybe_run_rounded_test() {
        if (!wcsstr(GetCommandLineW(), L"--ui-rounded-test")) return;
        try {
            auto at = [this](int ms, std::function<void()> f) {
                auto t = ui_dq_.CreateTimer();
                t.Interval(std::chrono::milliseconds(ms));
                t.IsRepeating(false);
                t.Tick([f](md::DispatcherQueueTimer const&, IInspectable const&) { try { f(); } catch (...) {} });
                t.Start();
                dialog_test_timers_.push_back(t);
            };
            at(1300, [this]() {
                show_tab(3);
                // 滚动设置页让「窗口材质」主框进入可见区，再打开浮层以验证真实锚定定位
                try {
                    if (settings_sv_ && backdrop_combo_) {
                        auto tf = backdrop_combo_.TransformToVisual(settings_sv_);
                        auto pt = tf.TransformPoint(winrt::Windows::Foundation::Point(0, 0));
                        double off = pt.Y - 320; if (off < 0) off = 0;
                        auto offRef = winrt::box_value(off).as<winrt::Windows::Foundation::IReference<double>>();
                        settings_sv_.ChangeView(nullptr, offRef, nullptr);
                    }
                } catch (...) {}
            });
            at(1900, [this]() { open_backdrop_popup(); });
            at(6500, [this]() { log_.info("ROUNDED_TEST_OK"); try { window_.Close(); } catch (...) {} });
        } catch (...) {}
    }

    void on_close() {
        if (closed_) return;
        closed_ = true;
        try { if (bot_.is_alive()) bot_.stop("程序退出"); } catch (...) {}
        try { hotkeys_.stop(); } catch (...) {}
        try { stop_roi_thread(); } catch (...) {}
        try { mouse_.release_all(); } catch (...) {}
        try { if (timer_) timer_.Stop(); } catch (...) {}
    }

    // ======================= polling =======================

    void poll() {
        if (closed_) return;
        // 首次布局完成后定位共享小色块（animate=false 直接跳到目标，不从顶部飞下来）
        if (!nav_sel_positioned_ && nav_home_.root && nav_home_.root.ActualHeight() > 20.0) {
            move_selection_indicator(false);
        }
        if (!titlebar_done_) {
            if (find_ui_thread_window()) { apply_dark_titlebar(); titlebar_done_ = true; }
        }
        // 布局完成后重新登记标题栏拖动区域：SetTitleBar 需在元素已有实际尺寸后调用才生效
        if (!titlebar_region_ready_ && title_bar_ && title_bar_.ActualWidth() > 100.0) {
            try {
                window_.SetTitleBar(title_bar_);
                titlebar_region_ready_ = true;
                apply_titlebar_theme();
            } catch (...) {}
        }
        for (;;) {
            UiEvent ev;
            {
                std::lock_guard<std::mutex> g(ev_mu_);
                if (evq_.empty()) break;
                ev = std::move(evq_.front());
                evq_.pop_front();
            }
            try { handle_event(ev); } catch (...) {}
            if (closed_) return;
        }
        if (was_running_ && !bot_.is_alive()) {
            was_running_ = false;
            btn_start_.IsEnabled(true);
            btn_stop_.IsEnabled(false);
            if (bot_.state_value_str() != "已暂停") {
                set_state_label("已停止");
                std::string hk = key_display(cfg_snapshot().hotkey_start);
                std::wstring msg = u8w(fmt_str("脚本已经停下。\n按 %s 可以重新开始。", hk.c_str()));
                show_toast(msg, 0, L"", L"脚本已停止", L"warn", true);
            }
        }
        tick_elapsed();
        if (roi_dialog_active_) { try { roi_overlay::tick(); } catch (...) {} }

        double now = now_monotonic();
        // 每 ~1.2 秒检测一次系统主题（明暗/强调色）变化，变化则整体重建界面配色。
        if (now >= theme_check_at_) {
            theme_check_at_ = now + 1.2;
            try {
                uint64_t fp = theme_engine::fingerprint();
                if (fp != theme_fp_) {
                    theme_fp_ = fp;
                    refresh_theme();
                }
            } catch (...) {}
        }
        if (minimize_pending_ && now >= minimize_at_) {
            minimize_pending_ = false;
            try {
                auto p = window_.AppWindow().Presenter().try_as<mw::OverlappedPresenter>();
                if (p) p.Minimize();
            } catch (...) {}
        }
        if (saved_hint_until_ > 0.0 && now >= saved_hint_until_) {
            saved_hint_until_ = 0.0;
            restore_saved_hint();
        }
    }

    void handle_event(const UiEvent& ev) {
        if (ev.kind == "log") {
            append_log(ev.payload.as_str());
        } else if (ev.kind == "state") {
            set_state_label(ev.payload.as_str());
        } else if (ev.kind == "stats") {
            set_stats(ev.payload);
        } else if (ev.kind == "paused") {
            on_paused(ev.payload.as_str());
        } else if (ev.kind == "error") {
            std::string payload = ev.payload.as_str();
            log_.error(payload);
            show_toast(u8w(payload), 0, L"", L"脚本提示", L"warn", true);
        } else if (ev.kind == "hotkey_start") {
            request_start();
        } else if (ev.kind == "hotkey_stop") {
            request_stop();
        }
    }

    void tick_elapsed() {
        if (was_running_) {
            Stats st = bot_.stats_copy();
            double el = st.start_time ? (now_unix() - st.start_time) : 0.0;
            if (el < 0) el = 0;
            time_t tt = (time_t)(long long)el;
            struct tm tmv {};
            if (gmtime_s(&tmv, &tt) == 0) {
                wchar_t buf[48];
                swprintf(buf, 48, L"⏱ %02d:%02d:%02d", tmv.tm_hour, tmv.tm_min, tmv.tm_sec);
                lbl_elapsed_.Text(buf);
            }
        } else if (lbl_elapsed_.Text().size() != 0) {
            lbl_elapsed_.Text(L"");
        }
    }

    // ======================= log =======================

    docs::Run mk_run(const std::wstring& text, uint32_t color) {
        docs::Run r;
        r.Text(HS(text));
        r.Foreground(SBrush(color));
        return r;
    }

    docs::Paragraph make_log_paragraph(const std::string& line) {
        docs::Paragraph p;
        // ^(\d{2}:\d{2}:\d{2})\s+\[(\w+)\]\s?(.*)$
        bool parsed = false;
        std::string tstr, lvl, msg;
        if (line.size() >= 9 && line[2] == ':' && line[5] == ':' &&
            isdigit((unsigned char)line[0]) && isdigit((unsigned char)line[1]) &&
            isdigit((unsigned char)line[3]) && isdigit((unsigned char)line[4]) &&
            isdigit((unsigned char)line[6]) && isdigit((unsigned char)line[7])) {
            size_t i = 8;
            while (i < line.size() && isspace((unsigned char)line[i])) i++;
            if (i < line.size() && line[i] == '[') {
                size_t j = line.find(']', i + 1);
                if (j != std::string::npos && j > i + 1) {
                    std::string lv = line.substr(i + 1, j - i - 1);
                    bool word = true;
                    for (char c : lv) {
                        if (!(isalnum((unsigned char)c) || c == '_')) { word = false; break; }
                    }
                    if (word) {
                        parsed = true;
                        tstr = line.substr(0, 8);
                        lvl = lv;
                        size_t k = j + 1;
                        if (k < line.size() && line[k] == ' ') k++;
                        msg = line.substr(k);
                    }
                }
            }
        }
        if (parsed) {
            uint32_t lcol = 0x60a5fa; // INFO
            if (lvl == "WARN") lcol = 0xf59e0b;
            else if (lvl == "ERROR") lcol = 0xf87171;
            else if (lvl == "DEBUG") lcol = 0x5b6470;
            p.Inlines().Append(mk_run(u8w(tstr), 0x9ca3af));
            p.Inlines().Append(mk_run(L" [", C_TEXT_DEF));
            p.Inlines().Append(mk_run(u8w(lvl), lcol));
            p.Inlines().Append(mk_run(L"] ", C_TEXT_DEF));
            p.Inlines().Append(mk_run(u8w(msg), C_TEXT_DEF));
        } else {
            p.Inlines().Append(mk_run(u8w(line), C_TEXT_DEF));
        }
        return p;
    }

    void scroll_log_bottom() {
        try {
            log_sv_.UpdateLayout();
            log_sv_.ScrollToVerticalOffset(log_sv_.ScrollableHeight());
        } catch (...) {}
    }

    void append_log(const std::string& line) {
        try {
            log_rtb_.Blocks().Append(make_log_paragraph(line));
            log_lines_.push_back(line);
            if (log_lines_.size() > 800) {
                while (log_lines_.size() > 600) log_lines_.pop_front();
                log_rtb_.Blocks().Clear();
                for (const auto& ln : log_lines_) log_rtb_.Blocks().Append(make_log_paragraph(ln));
            }
            scroll_log_bottom();
        } catch (...) {}
    }

    void clear_log() {
        try {
            log_rtb_.Blocks().Clear();
            log_lines_.clear();
        } catch (...) {}
    }

    // ======================= state / stats =======================

    void set_state_label(const std::string& name) {
        uint32_t bg = C_ACCENT_BG, fg = C_ACCENT;
        if (name == "未运行" || name == "已停止") { bg = C_PILL_IDLE; fg = C_MUTED; }
        else if (name == "已暂停") { bg = C_AMBER_BG; fg = C_AMBER; }
        try {
            pill_state_.Background(SBrush(bg, 255));
            pill_text_.Foreground(SBrush(fg, 255));
            pill_text_.Text(HS(u8w("● " + name)));
        } catch (...) {}
    }

    static int quality_index_of_token(const std::string& tok) {
        for (int i = 0; i < 5; i++) if (tok == Q_U8[i]) return i;
        return -1;
    }

    void set_stats(const Json& s) {
        try {
            const char* keys[5] = { "casts", "bites", "caught", "escaped", "extends" };
            for (int i = 0; i < 5; i++) {
                long long v = s.get(keys[i]).as_int(0);
                if (kpi_vals_[i]) kpi_vals_[i].Text(HS(std::to_wstring(v)));
            }
            const Json& fish = s.get("fish");
            if (fish.is_arr() && !fish.a.empty()) {
                const Json& last = fish.a.back();
                if (last.is_arr() && last.a.size() >= 3) {
                    std::string name = last.a[0].as_str();
                    std::string w = last.a[1].as_str();
                    std::string t = last.a[2].as_str();
                    std::string text = name.empty() ? "鱼" : name;
                    if (!w.empty()) text += "  " + w + " 千克";
                    text += "\n" + t + "  钓到";
                    lbl_last_.Text(HS(u8w(text)));
                }
            }
            int qcounts[5] = { 0, 0, 0, 0, 0 };
            if (fish.is_arr()) {
                for (const auto& item : fish.a) {
                    if (!item.is_arr() || item.a.empty()) continue;
                    std::string nm = item.a[0].as_str();
                    if (nm.empty()) continue;
                    size_t sp = nm.find(' ');
                    std::string head = sp == std::string::npos ? nm : nm.substr(0, sp);
                    int qi = quality_index_of_token(head);
                    if (qi >= 0) qcounts[qi]++;
                }
            }
            int total_q = qcounts[0] + qcounts[1] + qcounts[2] + qcounts[3] + qcounts[4];
            for (int i = 0; i < 5; i++) {
                if (q_kpi_vals_[i]) q_kpi_vals_[i].Text(HS(std::to_wstring(qcounts[i])));
                double pct = total_q ? (100.0 * qcounts[i] / total_q) : 0.0;
                if (q_prob_texts_[i]) {
                    wchar_t buf[64];
                    swprintf(buf, 64, L"%s %.1f%%", Q_W[i], pct);
                    q_prob_texts_[i].Text(buf);
                }
            }
            // ---- daily fish stats log ----
            size_t n = fish.is_arr() ? fish.a.size() : 0;
            if ((int)n < fish_logged_) fish_logged_ = 0;
            if ((int)n > fish_logged_) {
                try {
                    std::wstring d = join_path(user_data_dir(), L"logs");
                    ensure_dir(d);
                    std::wstring p = join_path(d, L"fish_stats_" + u8w(now_ymd8()) + L".log");
                    const std::string header = "| 时间 | 品质 | 鱼名 | 重量(千克) |";
                    const std::string sep = "| --- | --- | --- | --- |";
                    bool exists_nonempty = false;
                    if (path_exists(p) && file_size_of(p) > 0) {
                        exists_nonempty = true;
                        std::string oldtxt;
                        if (read_file_utf8(p, oldtxt)) {
                            std::vector<std::string> old = split_lines(oldtxt);
                            if (old.empty() || trim_ascii(old[0]) != header) {
                                std::string out = header + "\n" + sep + "\n";
                                for (const auto& raw : old) {
                                    std::string ln = trim_ascii(raw);
                                    if (ln.empty()) continue;
                                    bool conv = false;
                                    if (ln.size() >= 12 && ln[0] == '[' && ln[9] == ']' && ln[10] == ' ') {
                                        bool tdig = true;
                                        for (int k = 0; k < 8; k++) {
                                            if (k == 2 || k == 5) { if (ln[k] != ':') { tdig = false; break; } }
                                            else if (ln[k] < '0' || ln[k] > '9') { tdig = false; break; }
                                        }
                                        if (tdig) {
                                            std::string rest = ln.substr(11);
                                            size_t sp = rest.find(' ');
                                            if (sp != std::string::npos) {
                                                std::string q = rest.substr(0, sp);
                                                std::string r = rest.substr(sp + 1);
                                                std::string name = r, w;
                                                const std::string suff = " 千克";
                                                if (r.size() > suff.size() && r.compare(r.size() - suff.size(), suff.size(), suff) == 0) {
                                                    std::string tail = r.substr(0, r.size() - suff.size());
                                                    size_t p2 = tail.find("  ");
                                                    if (p2 != std::string::npos) {
                                                        name = tail.substr(0, p2);
                                                        w = tail.substr(p2 + 2);
                                                    } else {
                                                        name = r;
                                                    }
                                                }
                                                out += "| " + ln.substr(0, 8) + " | " + q + " | " + name + " | " + w + " |\n";
                                                conv = true;
                                            }
                                        }
                                    }
                                    if (!conv) out += ln + "\n";
                                }
                                write_file_utf8(p, out, false);
                            }
                        }
                    }
                    (void)exists_nonempty;
                    bool newfile = !path_exists(p) || file_size_of(p) == 0;
                    std::string app;
                    if (newfile) { app += header + "\n"; app += sep + "\n"; }
                    for (size_t i = (size_t)fish_logged_; i < n; i++) {
                        const Json& item = fish.a[i];
                        std::string nm = (item.is_arr() && item.a.size() > 0) ? item.a[0].as_str() : "";
                        std::string w = (item.is_arr() && item.a.size() > 1) ? item.a[1].as_str() : "";
                        std::string t = (item.is_arr() && item.a.size() > 2) ? item.a[2].as_str() : "";
                        std::string q = "未知";
                        std::string fn = nm.empty() ? "鱼" : nm;
                        if (!nm.empty()) {
                            size_t sp = nm.find(' ');
                            if (sp != std::string::npos) {
                                std::string head = nm.substr(0, sp);
                                if (quality_index_of_token(head) >= 0) {
                                    q = head;
                                    fn = nm.substr(sp + 1);
                                }
                            }
                        }
                        if (t.empty()) t = now_hms();
                        app += "| " + t + " | " + q + " | " + fn + " | " + w + " |\n";
                    }
                    write_file_utf8(p, app, true);
                    fish_logged_ = (int)n;
                } catch (...) {}
            }
        } catch (...) {}
    }

    void on_paused(const std::string& reason) {
        set_state_label("已暂停");
        std::string hk = key_display(cfg_snapshot().hotkey_start);
        std::string shown = reason;
        if (reason == "bucket_full") {
            show_toast(u8w(fmt_str("鱼桶装满了，脚本已经停下。\n卖掉鱼、回到河边按 %s 重新开始。", hk.c_str())),
                       0, L"", L"鱼桶满了", L"fish", true);
            shown = "鱼桶满了";
        } else if (reason == "no_bait") {
            show_toast(u8w(fmt_str("鱼饵用完了，脚本已经停下。\n买好鱼饵、回到河边按 %s 重新开始。", hk.c_str())),
                       0, L"", L"鱼饵不足", L"fish_rod", true);
            shown = "鱼饵不足";
        } else {
            show_toast(u8w(fmt_str("%s\n按 %s 重新开始。", reason.c_str(), hk.c_str())),
                       0, L"", L"脚本已暂停", L"warn", true);
            shown = reason;
        }
        log_.info(fmt_str("已在屏幕上方提醒「%s」，按任意键关闭", shown.c_str()));
    }

    // ======================= windows / start / stop =======================

    std::vector<GameWindow> refresh_windows() {
        std::vector<GameWindow> wins = list_game_windows();
        if (wins.empty()) {
            lbl_game_.Text(L"未检测到\n请先启动游戏并进入钓鱼地图，使用无边框窗口/窗口化模式");
            lbl_game_.Foreground(SBrush(C_AMBER));
            return wins;
        }
        std::wstring txt;
        size_t n = wins.size() < 3 ? wins.size() : 3;
        for (size_t i = 0; i < n; i++) {
            int L = 0, T = 0, W = 0, H = 0;
            client_rect_screen(wins[i].hwnd, L, T, W, H);
            std::wstring title = wins[i].title;
            if (title.size() > 24) title = title.substr(0, 24);
            wchar_t buf[512];
            swprintf(buf, 512, L"%d) %s   %d×%d\n", (int)i + 1, title.c_str(), W, H);
            txt += buf;
        }
        while (!txt.empty() && (txt.back() == L'\n' || txt.back() == L'\r' || txt.back() == L' ')) txt.pop_back();
        lbl_game_.Text(HS(txt));
        lbl_game_.Foreground(SBrush(C_GREEN));
        std::wstring joined;
        for (size_t i = 0; i < wins.size(); i++) {
            int L = 0, T = 0, W = 0, H = 0;
            client_rect_screen(wins[i].hwnd, L, T, W, H);
            if (i) joined += L"；";
            wchar_t b[600];
            swprintf(b, 600, L"%s(%dx%d)", wins[i].title.c_str(), W, H);
            joined += b;
        }
        log_.info(w_to_u8(L"检测到游戏窗口：" + joined));
        return wins;
    }

    HWND pick_game_window() {
        auto wins = refresh_windows();
        if (wins.empty()) return nullptr;
        if (wins.size() == 1) return wins[0].hwnd;
        HWND best = wins[0].hwnd;
        long long best_area = -1;
        for (auto& w : wins) {
            int L = 0, T = 0, W = 0, H = 0;
            client_rect_screen(w.hwnd, L, T, W, H);
            long long a = (long long)W * H;
            if (a > best_area) { best_area = a; best = w.hwnd; }
        }
        return best;
    }

    void request_start() {
        if (bot_.is_alive()) { log_.warn("脚本已在运行中"); return; }
        HWND hwnd = pick_game_window();
        if (!hwnd) {
            MessageBoxW(nullptr,
                        L"没有检测到猛兽派对窗口。\n请确认：\n1. 游戏已经启动并进入钓鱼地图；\n2. 游戏使用「无边框窗口」或「窗口化」模式，而不是独占全屏。",
                        L"未找到游戏窗口", MB_OK | MB_ICONERROR);
            return;
        }
        show_toast(L"请正对背部", 3200, resource_path(L"assets\\stand_spot.jpg"), L"站位提醒", L"", false);
        btn_start_.IsEnabled(false);
        btn_stop_.IsEnabled(true);
        was_running_ = true;
        log_.info("正在启动脚本…");
        bot_.start(hwnd);
        set_state_label("启动中");
        if (minimize_on_start_) {
            minimize_pending_ = true;
            minimize_at_ = now_monotonic() + 0.150;
        }
    }

    void request_stop() {
        if (!bot_.is_alive()) { set_state_label("未运行"); return; }
        log_.info("收到停止指令");
        bot_.stop("手动停止");
    }

    // ======================= misc actions =======================

    void open_log_dir() {
        try {
            std::wstring d = user_data_dir();
            std::wstring logs = join_path(d, L"logs");
            std::wstring target = dir_exists(logs) ? logs : d;
            INT_PTR r = (INT_PTR)ShellExecuteW(nullptr, L"open", target.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            if (r <= 32) throw std::runtime_error("ShellExecute failed");
        } catch (const std::exception& e) {
            log_.warn(fmt_str("无法打开日志目录：%s", e.what()));
        }
    }

    void clear_stats() {
        try {
            bot_.stats_clear();
            fish_logged_ = 0;
            lbl_last_.Text(L"还没有钓到鱼");
            log_.info("已清除统计数据");
            set_stats(bot_.stats_copy().as_json());
        } catch (const std::exception& e) {
            log_.warn(fmt_str("清除统计数据失败：%s", e.what()));
        }
    }

    // ======================= fish stats snapshot + overlay =======================

    // 从 bot 的实时统计里提取钓鱼明细（统计页与日志导出共用）。
    void collect_fish_stats(std::vector<FishRowU>& rows, int counts[5], int& total) {
        Stats st = bot_.stats_copy();
        const std::vector<FishEntry>& fish = st.fish;
        for (int i = 0; i < 5; i++) counts[i] = 0;
        rows.clear();
        rows.reserve(fish.size());
        for (const auto& it : fish) {
            std::string nm = it.name, w = it.weight, t = it.time;
            std::string q = "未知";
            std::string fn = nm.empty() ? "鱼" : nm;
            if (!nm.empty()) {
                size_t sp = nm.find(' ');
                if (sp != std::string::npos) {
                    std::string head = nm.substr(0, sp);
                    int qi = quality_index_of_token(head);
                    if (qi >= 0) {
                        q = Q_U8[qi];
                        fn = nm.substr(sp + 1);
                        counts[qi]++;
                    }
                }
            }
            rows.push_back(FishRowU{ t, q, fn, w });
        }
        total = (int)fish.size();
    }

    void write_fish_stats() {
        try {
            std::vector<FishRowU> rows;
            int counts[5] = { 0, 0, 0, 0, 0 };
            int total = 0;
            collect_fish_stats(rows, counts, total);
            std::wstring d = join_path(user_data_dir(), L"logs");
            ensure_dir(d);
            std::wstring path = join_path(d, L"fish_stats.log");
            std::string out;
            out += "钓鱼统计\n";
            out += "生成时间：" + now_ymdhms() + "\n";
            out += fmt_str("本次共钓到：%d 条\n", total);
            out += fmt_str("品质统计：标准 %d | 非凡 %d | 稀有 %d | 史诗 %d | 传奇 %d\n",
                           counts[0], counts[1], counts[2], counts[3], counts[4]);
            out += "品质概率：标准 51% | 非凡 23% | 稀有 16% | 史诗 6% | 传奇 4%\n";
            out += std::string(40, '-') + "\n";
            out += "| 时间 | 品质 | 鱼名 | 重量(千克) |\n";
            out += "| --- | --- | --- | --- |\n";
            if (rows.empty()) {
                out += "（暂无渔获记录）\n";
            } else {
                for (const auto& r : rows) out += "| " + r.t + " | " + r.q + " | " + r.fn + " | " + r.w + " |\n";
            }
            write_file_utf8(path, out, false);
            log_.info(fmt_str("钓鱼统计已写入 logs\\fish_stats.log（共 %d 条）", total));
            show_tab(1); // 导出后切到侧边栏统计页查看
        } catch (const std::exception& e) {
            log_.warn(fmt_str("导出钓鱼统计失败：%s", e.what()));
        } catch (...) {
            log_.warn("导出钓鱼统计失败：未知错误");
        }
    }

    void open_fish_overlay(const std::vector<FishRowU>& rows, const int counts[5], int total) {
        fish_overlay_.Children().Clear();
        Border backdrop;
        backdrop.Background(SBrush(0x0a0e14, 252));
        fish_overlay_.Children().Append(backdrop);

        Border card = make_card(14.0, C_CARD, 255);
        card.Width(820);
        card.Height(620);
        card.Padding(Thickness(0));
        card.HorizontalAlignment(HorizontalAlignment::Center);
        card.VerticalAlignment(VerticalAlignment::Center);

        Grid g;
        add_row(g, AutoL()); // 0 title
        add_row(g, AutoL()); // 1 summary
        add_row(g, AutoL()); // 2 probability
        add_row(g, AutoL()); // 3 header
        add_row(g, StarL(1.0)); // 4 data
        add_row(g, AutoL()); // 5 buttons

        auto title = mk_text(L"钓鱼统计", 20, C_TEXT, true);
        title.Margin(Thickness(22, 16, 22, 4));
        Grid::SetRow(title, 0);
        g.Children().Append(title);

        std::wstring summary = fmt_wstr(L"本次共钓到：%d 条    品质统计：标准 %d | 非凡 %d | 稀有 %d | 史诗 %d | 传奇 %d",
                                        total, counts[0], counts[1], counts[2], counts[3], counts[4]);
        auto s1 = mk_text(summary, 12, C_TEXT);
        s1.Margin(Thickness(22, 0, 22, 2));
        s1.TextWrapping(TextWrapping::Wrap);
        Grid::SetRow(s1, 1);
        g.Children().Append(s1);

        int tq = counts[0] + counts[1] + counts[2] + counts[3] + counts[4];
        auto pct = [tq](int c) { return tq ? (100.0 * c / tq) : 0.0; };
        std::wstring prob = fmt_wstr(L"实时概率：标准 %.1f%%  非凡 %.1f%%  稀有 %.1f%%  史诗 %.1f%%  传奇 %.1f%%",
                                     pct(counts[0]), pct(counts[1]), pct(counts[2]), pct(counts[3]), pct(counts[4]));
        auto s2 = mk_text(prob, 12, C_MUTED);
        s2.Margin(Thickness(22, 0, 22, 8));
        s2.TextWrapping(TextWrapping::Wrap);
        Grid::SetRow(s2, 2);
        g.Children().Append(s2);

        // header row
        Border hb;
        hb.Background(SBrush(C_BG2));
        hb.CornerRadius(CornerRadius(8, 8, 8, 8));
        hb.Margin(Thickness(16, 0, 16, 2));
        Grid hg;
        add_col(hg, PxL(90));
        add_col(hg, PxL(70));
        add_col(hg, StarL(1.0));
        add_col(hg, PxL(100));
        const wchar_t* heads[4] = { L"时间", L"品质", L"鱼名", L"重量(千克)" };
        for (int i = 0; i < 4; i++) {
            auto t = mk_text(heads[i], 12, C_MUTED, true);
            t.Margin(Thickness(6, 8, 6, 8));
            Grid::SetColumn(t, i);
            hg.Children().Append(t);
        }
        hb.Child(hg);
        Grid::SetRow(hb, 3);
        g.Children().Append(hb);

        // data area
        Border db;
        db.Background(SBrush(C_BG2));
        db.CornerRadius(CornerRadius(8, 8, 8, 8));
        db.Margin(Thickness(16, 0, 16, 8));
        db.Padding(Thickness(0, 4, 0, 4));
        ScrollViewer sv;
        sv.VerticalScrollBarVisibility(ScrollBarVisibility::Auto);
        sv.HorizontalScrollBarVisibility(ScrollBarVisibility::Disabled);
        sv.HorizontalScrollMode(ScrollMode::Disabled);
        sv.VerticalScrollMode(ScrollMode::Enabled);
        StackPanel list;
        if (rows.empty()) {
            auto none = mk_text(L"（暂无渔获记录）", 12, C_DIM);
            none.Margin(Thickness(6, 10, 6, 10));
            list.Children().Append(none);
        } else {
            for (const auto& r : rows) {
                Grid rg;
                add_col(rg, PxL(90));
                add_col(rg, PxL(70));
                add_col(rg, StarL(1.0));
                add_col(rg, PxL(100));
                auto c0 = mk_text(u8w(r.t), 12, C_TEXT);
                c0.Margin(Thickness(6, 3, 6, 3));
                auto c1 = mk_text(u8w(r.q), 12, C_DIM, true);
                for (int i = 0; i < 5; i++) if (r.q == Q_U8[i]) { c1.Foreground(SBrush(Q_COL[i])); break; }
                c1.Margin(Thickness(6, 3, 6, 3));
                auto c2 = mk_text(u8w(r.fn), 12, C_TEXT);
                c2.Margin(Thickness(6, 3, 6, 3));
                c2.TextTrimming(TextTrimming::CharacterEllipsis);
                auto c3 = mk_text(u8w(r.w), 12, C_TEXT);
                c3.Margin(Thickness(6, 3, 6, 3));
                Grid::SetColumn(c0, 0); rg.Children().Append(c0);
                Grid::SetColumn(c1, 1); rg.Children().Append(c1);
                Grid::SetColumn(c2, 2); rg.Children().Append(c2);
                Grid::SetColumn(c3, 3); rg.Children().Append(c3);
                list.Children().Append(rg);
            }
        }
        sv.Content(list);
        db.Child(sv);
        Grid::SetRow(db, 4);
        g.Children().Append(db);

        // bottom buttons
        Button btn_open = mk_button(L"打开日志文件夹", BtnKind::Ghost, 32, 12, false, 12.0, 130);
        btn_open.Click([this](IInspectable const&, RoutedEventArgs const&) { open_log_dir(); });
        Button btn_close = mk_button(L"关闭", BtnKind::Ghost, 32, 12, false, 12.0, 90);
        btn_close.Margin(Thickness(8, 0, 0, 0));
        btn_close.Click([this](IInspectable const&, RoutedEventArgs const&) {
            fish_overlay_.Visibility(Visibility::Collapsed);
            fish_overlay_.Children().Clear();
        });
        StackPanel bar;
        bar.Orientation(Orientation::Horizontal);
        bar.HorizontalAlignment(HorizontalAlignment::Right);
        bar.Margin(Thickness(18, 0, 18, 14));
        bar.Children().Append(btn_open);
        bar.Children().Append(btn_close);
        Grid::SetRow(bar, 5);
        g.Children().Append(bar);

        card.Child(g);
        fish_overlay_.Children().Append(card);
        fish_overlay_.Visibility(Visibility::Visible);
    }

    // ======================= fish stats page (sidebar, above settings) =======================

    Grid build_stats_page() {
        Grid page;
        add_row(page, AutoL());    // 0 summary
        add_row(page, AutoL());    // 1 probability
        add_row(page, AutoL());    // 2 header
        add_row(page, StarL(1.0)); // 3 data
        add_row(page, AutoL());    // 4 buttons

        stats_summary_ = RichTextBlock();
        stats_summary_.FontFamily(FontFamily(FONT_UI));
        stats_summary_.FontSize(13);
        stats_summary_.Foreground(SBrush(C_TEXT));
        stats_summary_.TextWrapping(TextWrapping::Wrap);
        stats_summary_.Margin(Thickness(2, 14, 2, 4));
        Grid::SetRow(stats_summary_, 0);
        page.Children().Append(stats_summary_);

        stats_prob_ = RichTextBlock();
        stats_prob_.FontFamily(FontFamily(FONT_UI));
        stats_prob_.FontSize(12);
        stats_prob_.Foreground(SBrush(C_MUTED));
        stats_prob_.TextWrapping(TextWrapping::Wrap);
        stats_prob_.Margin(Thickness(2, 0, 2, 12));
        Grid::SetRow(stats_prob_, 1);
        page.Children().Append(stats_prob_);

        // 表头
        Border hb;
        hb.Background(SBrush(C_BG2));
        hb.CornerRadius(CornerRadius(8, 8, 8, 8));
        hb.Margin(Thickness(0, 0, 0, 2));
        Grid hg;
        add_col(hg, PxL(90));
        add_col(hg, PxL(70));
        add_col(hg, StarL(1.0));
        add_col(hg, PxL(100));
        const wchar_t* heads[4] = { L"时间", L"品质", L"鱼名", L"重量(千克)" };
        for (int i = 0; i < 4; i++) {
            auto t = mk_text(heads[i], 12, C_MUTED, true);
            t.Margin(Thickness(6, 8, 6, 8));
            Grid::SetColumn(t, i);
            hg.Children().Append(t);
        }
        hb.Child(hg);
        Grid::SetRow(hb, 2);
        page.Children().Append(hb);

        // 数据区
        Border db;
        db.Background(SBrush(C_BG2));
        db.CornerRadius(CornerRadius(8, 8, 8, 8));
        db.Margin(Thickness(0, 0, 0, 8));
        db.Padding(Thickness(0, 4, 0, 4));
        stats_sv_ = ScrollViewer();
        stats_sv_.VerticalScrollBarVisibility(ScrollBarVisibility::Auto);
        stats_sv_.HorizontalScrollBarVisibility(ScrollBarVisibility::Disabled);
        stats_sv_.HorizontalScrollMode(ScrollMode::Disabled);
        stats_sv_.VerticalScrollMode(ScrollMode::Enabled);
        stats_list_ = StackPanel();
        stats_sv_.Content(stats_list_);
        db.Child(stats_sv_);
        Grid::SetRow(db, 3);
        page.Children().Append(db);

        // 底部按钮
        StackPanel bar;
        bar.Orientation(Orientation::Horizontal);
        bar.HorizontalAlignment(HorizontalAlignment::Right);
        bar.Margin(Thickness(0, 4, 0, 6));
        bar.Spacing(8);
        auto btn_export = mk_button(L"导出日志", BtnKind::Ghost, 32, 12, false, 12.0, 100);
        btn_export.Click([this](IInspectable const&, RoutedEventArgs const&) { write_fish_stats(); });
        auto btn_dir = mk_button(L"打开日志文件夹", BtnKind::Ghost, 32, 12, false, 12.0, 130);
        btn_dir.Click([this](IInspectable const&, RoutedEventArgs const&) { open_log_dir(); });
        bar.Children().Append(btn_export);
        bar.Children().Append(btn_dir);
        Grid::SetRow(bar, 4);
        page.Children().Append(bar);

        return page;
    }

    void refresh_stats_page() {
        try {
            if (!stats_summary_ || !stats_list_) return;
            std::vector<FishRowU> rows;
            int counts[5] = { 0, 0, 0, 0, 0 };
            int total = 0;
            collect_fish_stats(rows, counts, total);

            auto mk_run = [](const std::wstring& text, uint32_t color, bool bold) {
                docs::Run r;
                r.Text(text);
                r.Foreground(SBrush(color));
                if (bold) r.FontWeight(FontWeights::Bold());
                return r;
            };
            // 品质统计：各品质用对应颜色（同品质卡片/概率标签）
            stats_summary_.Blocks().Clear();
            {
                docs::Paragraph p;
                p.Inlines().Append(mk_run(L"本次共钓到：", C_TEXT, false));
                p.Inlines().Append(mk_run(L" " + std::to_wstring(total) + L" ", C_ACCENT, true));
                p.Inlines().Append(mk_run(L"条    ", C_TEXT, false));
                p.Inlines().Append(mk_run(L"品质统计：", C_MUTED, true));
                for (int i = 0; i < 5; i++) {
                    if (i) p.Inlines().Append(mk_run(L"  |  ", C_DIM, false));
                    p.Inlines().Append(mk_run(std::wstring(Q_W[i]) + L" " + std::to_wstring(counts[i]), Q_COL[i], true));
                }
                stats_summary_.Blocks().Append(p);
            }
            int tq = counts[0] + counts[1] + counts[2] + counts[3] + counts[4];
            auto pct = [tq](int c) { return tq ? (100.0 * c / tq) : 0.0; };
            // 实时概率：各品质同样用对应颜色
            stats_prob_.Blocks().Clear();
            {
                docs::Paragraph p;
                p.Inlines().Append(mk_run(L"实时概率：", C_MUTED, false));
                for (int i = 0; i < 5; i++) {
                    if (i) p.Inlines().Append(mk_run(L"    ", C_DIM, false));
                    wchar_t buf[32];
                    swprintf(buf, 32, L"%s %.1f%%", Q_W[i], pct(counts[i]));
                    p.Inlines().Append(mk_run(buf, Q_COL[i], true));
                }
                stats_prob_.Blocks().Append(p);
            }

            stats_list_.Children().Clear();
            if (rows.empty()) {
                auto none = mk_text(L"（暂无渔获记录）", 12, C_DIM);
                none.Margin(Thickness(6, 10, 6, 10));
                stats_list_.Children().Append(none);
            } else {
                for (const auto& r : rows) {
                    Grid rg;
                    add_col(rg, PxL(90));
                    add_col(rg, PxL(70));
                    add_col(rg, StarL(1.0));
                    add_col(rg, PxL(100));
                    auto c0 = mk_text(u8w(r.t), 12, C_TEXT);
                    c0.Margin(Thickness(6, 3, 6, 3));
                    auto c1 = mk_text(u8w(r.q), 12, C_DIM, true);
                    for (int i = 0; i < 5; i++) if (r.q == Q_U8[i]) { c1.Foreground(SBrush(Q_COL[i])); break; }
                    c1.Margin(Thickness(6, 3, 6, 3));
                    auto c2 = mk_text(u8w(r.fn), 12, C_TEXT);
                    c2.Margin(Thickness(6, 3, 6, 3));
                    c2.TextTrimming(TextTrimming::CharacterEllipsis);
                    auto c3 = mk_text(u8w(r.w), 12, C_TEXT);
                    c3.Margin(Thickness(6, 3, 6, 3));
                    Grid::SetColumn(c0, 0); rg.Children().Append(c0);
                    Grid::SetColumn(c1, 1); rg.Children().Append(c1);
                    Grid::SetColumn(c2, 2); rg.Children().Append(c2);
                    Grid::SetColumn(c3, 3); rg.Children().Append(c3);
                    stats_list_.Children().Append(rg);
                }
            }
        } catch (const std::exception& e) {
            log_.warn(fmt_str("刷新钓鱼统计页失败：%s", e.what()));
        } catch (...) {}
    }

    // ======================= overlay / tension / hotkey dialogs =======================

    void open_overlay() {
        if (bot_.is_alive()) {
            MessageBoxW(nullptr, L"调试识别框需要在脚本停止时使用，请先按停止热键。", L"请先停止脚本", MB_OK | MB_ICONINFORMATION);
            return;
        }
        auto p = window_.try_as<IInspectable>();
        (void)p;
        HWND hwnd = pick_game_window();
        if (!hwnd) {
            MessageBoxW(nullptr, L"没有检测到猛兽派对窗口，无法显示识别框。", L"未找到游戏窗口", MB_OK | MB_ICONERROR);
            return;
        }
        std::map<std::string, Roi> roi = cfg_snapshot().roi;
        show_roi_dialog(hwnd, roi, [this](const std::map<std::string, Roi>& newroi) {
            if (closed_) return;
            cfg_modify([&](Config& c) { c.roi = newroi; });
            try {
                Config c = cfg_snapshot();
                c.save();
            } catch (const std::exception& e) {
                log_.error(fmt_str("保存识别区域失败：%s", e.what()));
            }
            log_.info("识别区域已保存");
        });
        log_.info("已打开调试识别框");
    }

    void open_tension_editor() {
        Config c = cfg_snapshot();
        show_tension_dialog(c.tension_enabled, c.tension_min, c.tension_max,
            [this](bool enabled, int tmin, int tmax) {
                if (closed_) return;
                cfg_modify([&](Config& cfg) {
                    cfg.tension_enabled = enabled;
                    cfg.tension_min = clamp_i(tmin, 0, 99);
                    cfg.tension_max = clamp_i(tmax, cfg.tension_min + 1, 100);
                });
                suppress_autosave_ = true;
                try { sw_tension_on_.IsOn(enabled); } catch (...) {}
                suppress_autosave_ = false;
                set_tension_summary();
                try {
                    Config cc = cfg_snapshot();
                    cc.save();
                } catch (const std::exception& e) {
                    log_.error(fmt_str("保存张力范围失败：%s", e.what()));
                }
                Config now = cfg_snapshot();
                log_.info(fmt_str("张力范围：%s，左 %d%% / 右 %d%%", now.tension_enabled ? "开启" : "关闭",
                                  (int)now.tension_min, (int)now.tension_max));
            });
        log_.info("已打开张力范围设置");
    }

    void edit_hotkey(const std::string& which) {
        std::string cap = which;
        log_.info(cap == "start" ? "已打开开始热键设置" : "已打开停止热键设置");
        try {
            show_hotkey_dialog(pending_hotkeys_[cap], [this, cap](const std::string& nw) {
                if (nw.empty() || closed_) return;
                pending_hotkeys_[cap] = nw;
                std::wstring disp = u8w(key_display(nw));
                if (cap == "start") { if (hk_start_txt_) hk_start_txt_.Text(HS(disp)); }
                else { if (hk_stop_txt_) hk_stop_txt_.Text(HS(disp)); }
                autosave();
            });
        } catch (const winrt::hresult_error& e) {
            log_.error(fmt_str("打开热键设置失败：%s (0x%08X)", w_to_u8(std::wstring(e.message().c_str())).c_str(), (unsigned)e.code().value));
        } catch (const std::exception& e) {
            log_.error(std::string("打开热键设置失败：") + e.what());
        } catch (...) {
            log_.error("打开热键设置失败：未知异常");
        }
    }

    // ======================= settings =======================

    void set_tension_summary() {
        try {
            int lo = 0, hi = 0;
            cfg_modify([&](Config& cfg) {
                lo = clamp_i((int)cfg.tension_min, 0, 99);
                hi = clamp_i((int)cfg.tension_max, lo + 1, 100);
                cfg.tension_min = lo;
                cfg.tension_max = hi;
            });
            wchar_t buf[64];
            swprintf(buf, 64, L"左 %d%%\u3000·\u3000右 %d%%", lo, hi);
            if (lbl_tension_range_) lbl_tension_range_.Text(buf);
        } catch (...) {}
    }

    void reset_tension_range() {
        cfg_modify([](Config& cfg) { cfg.tension_min = 0; cfg.tension_max = 21; });
        set_tension_summary();
        try { Config c = cfg_snapshot(); c.save(); } catch (...) {}
        log_.info("张力范围已恢复默认：左 0% / 右 21%");
    }

    void reset_roi() {
        int r = MessageBoxW(nullptr, L"确定把所有识别区域恢复为默认值？", L"恢复默认区域", MB_YESNO | MB_ICONQUESTION);
        if (r != IDYES) return;
        cfg_modify([](Config& cfg) { cfg.roi = default_roi(); });
        try { Config c = cfg_snapshot(); c.save(); } catch (...) {}
        log_.info("识别区域已恢复默认");
    }

    void restore_saved_hint() {
        try {
            lbl_saved_.Text(HS(L"修改后自动保存 · " + join_path(user_data_dir(), L"config.json")));
            lbl_saved_.Foreground(SBrush(C_DIM));
        } catch (...) {}
    }

    void update_button_captions() {
        try {
            Config c = cfg_snapshot();
            btn_start_.Content(box_value(HS(u8w(fmt_str("▶  开始脚本   %s", key_display(c.hotkey_start).c_str())))));
            btn_stop_.Content(box_value(HS(u8w(fmt_str("■  停止   %s", key_display(c.hotkey_stop).c_str())))));
        } catch (...) {}
    }

    void autosave() {
        if (closed_ || suppress_autosave_) return;
        save_settings(true);
    }

    // 点击数值按钮：弹出 WinUI 3 滑块对话框，确认后更新显示并保存。
    void open_num_editor(TextBlock const& disp, std::wstring* nv, const wchar_t* title, int lo, int hi) {
        auto weak = winrt::make_weak(disp);
        int cur = 0;
        parse_py_int(*nv, cur);
        show_number_dialog(title, cur, lo, hi, [this, nv, weak](bool ok, int v) {
            if (!ok || closed_) return;
            *nv = std::to_wstring(v);
            if (auto d = weak.get()) d.Text(HS(*nv));
            autosave();
        });
    }

    static int parse_clamped(const std::wstring& raw, int lo, int hi, int def) {
        int v = def;
        if (!parse_py_int(raw, v)) v = def;
        return clamp_i(v, lo, hi);
    }

    bool save_settings(bool quiet) {
        (void)quiet;
        Config cur = cfg_snapshot();
        int cast = parse_clamped(nv_cast_, 100, 10000, cur.cast_ms);
        int wait = parse_clamped(nv_wait_, 5, 3600, (int)cur.wait_bite_timeout_s);
        int reel = parse_clamped(nv_reel_, 5, 600, (int)cur.reel_timeout_s);
        int catchw = parse_clamped(nv_catch_, 200, 10000, cur.catch_wait_ms);
        int pollv = parse_clamped(nv_poll_, 50, 2000, cur.poll_interval_ms);
        int extend = parse_clamped(nv_extend_, -1, 9999, cur.extend_count);
        bool verify = sw_verify_.IsOn();
        bool enabled = sw_tension_on_.IsOn();
        std::string hk_start = pending_hotkeys_["start"];
        std::string hk_stop = pending_hotkeys_["stop"];
        if (cur.cast_ms == cast && cur.wait_bite_timeout_s == (double)wait && cur.reel_timeout_s == (double)reel &&
            cur.catch_wait_ms == catchw && cur.poll_interval_ms == pollv && cur.extend_count == extend &&
            cur.verify_bottom_hint == verify && cur.tension_enabled == enabled &&
            cur.hotkey_start == hk_start && cur.hotkey_stop == hk_stop) {
            return true;
        }
        bool hotkeys_changed = (hk_start != cur.hotkey_start) || (hk_stop != cur.hotkey_stop);
        cfg_modify([&](Config& cfg) {
            cfg.cast_ms = cast;
            cfg.wait_bite_timeout_s = (double)wait;
            cfg.reel_timeout_s = (double)reel;
            cfg.catch_wait_ms = catchw;
            cfg.poll_interval_ms = pollv;
            cfg.extend_count = extend;
            cfg.tension_enabled = enabled;
            cfg.tension_min = clamp_i((int)cfg.tension_min, 0, 99);
            cfg.tension_max = clamp_i((int)cfg.tension_max, (int)cfg.tension_min + 1, 100);
            cfg.verify_bottom_hint = verify;
            cfg.hotkey_start = hk_start;
            cfg.hotkey_stop = hk_stop;
        });
        if (hotkeys_changed && !bot_.is_alive()) {
            hotkeys_.rebind(hk_start, hk_stop);
            update_button_captions();
        }
        std::wstring path;
        try {
            Config c = cfg_snapshot();
            path = c.save();
        } catch (const std::exception& e) {
            log_.error(fmt_str("保存设置失败：%s", e.what()));
            try { MessageBoxW(nullptr, u8w(e.what()).c_str(), L"保存失败", MB_OK | MB_ICONERROR); } catch (...) {}
            return false;
        } catch (...) {
            log_.error("保存设置失败：未知错误");
            return false;
        }
        log_.info("设置已保存：" + w_to_u8(path));
        if (bot_.is_alive()) log_.warn("脚本运行中：收竿/抛竿参数下一竿生效，其余参数重启脚本后生效");
        lbl_saved_.Text(HS(L"✅ 已自动保存 " + u8w(now_hms()) + L" · " + path));
        lbl_saved_.Foreground(SBrush(C_GREEN));
        saved_hint_until_ = now_monotonic() + 2.6;
        return true;
    }

    bool load_min_pref() {
        try {
            std::wstring p = join_path(user_data_dir(), L"prefs.json");
            if (!path_exists(p)) return false;
            std::string txt;
            if (!read_file_utf8(p, txt)) return false;
            bool ok = false;
            Json j = Json::parse(txt, &ok);
            if (ok && j.is_obj()) return j.get("minimize_on_start").as_bool(false);
        } catch (...) {}
        return false;
    }

    void save_min_pref() {
        try {
            std::wstring p = join_path(user_data_dir(), L"prefs.json");
            Json d = Json::obj();
            if (path_exists(p)) {
                std::string txt;
                if (read_file_utf8(p, txt)) {
                    bool ok = false;
                    Json j = Json::parse(txt, &ok);
                    if (ok && j.is_obj()) d = j;
                }
            }
            d.set("minimize_on_start", Json::boolean(sw_minimize_.IsOn()));
            write_file_utf8(p, d.dump(2), false);
        } catch (const std::exception& e) {
            log_.warn(fmt_str("保存设置失败：%s", e.what()));
        }
    }

    // ---------- settings builders ----------

    // ======================= 图吧工具箱 SettingsCard 风格设置页组件 =======================
    // 分组标题（20px SemiBold）+ 行容器
    StackPanel add_sc_group(StackPanel const& panel, const wchar_t* title) {
        auto t = mk_text(title, 20, C_TEXT);
        t.FontWeight(FontWeights::SemiBold());
        t.Margin(Thickness(2, 0, 0, 10));
        t.TextWrapping(TextWrapping::Wrap);
        panel.Children().Append(t);
        StackPanel sp;
        sp.Spacing(4);
        sp.Margin(Thickness(0, 0, 0, 28));
        panel.Children().Append(sp);
        return sp;
    }

    // 设置行卡片（MinHeight 76）：[图标 18] [标题 14 + 说明 12 dim] [右侧控件]
    Grid add_sc_row(StackPanel const& sec, const wchar_t* glyph, const std::wstring& title, const std::wstring& desc) {
        using PArgs = winrt::Microsoft::UI::Xaml::Input::PointerRoutedEventArgs;
        Border card = make_card(8.0, C_CARD, 0xF2, C_BORDER, 1.0);
        card.MinHeight(76);
        card.Padding(Thickness(16, 0, 16, 0));
        auto baseBg = SBrush(C_CARD, 0xF2);
        auto hoverBg = SBrush(PAL.dark ? theme_engine::mix(C_CARD, 0xffffff, 0.05)
                                       : theme_engine::mix(C_CARD, C_TEXT, 0.03), 0xF5);
        card.PointerEntered([card, hoverBg](IInspectable const&, PArgs const&) { try { card.Background(hoverBg); } catch (...) {} });
        card.PointerExited([card, baseBg](IInspectable const&, PArgs const&) { try { card.Background(baseBg); } catch (...) {} });

        Grid g;
        add_col(g, AutoL());
        add_col(g, StarL(1.0));
        add_col(g, AutoL());

        auto ic = mk_text(glyph, 18, C_ACCENT, false, FONT_ICONS);
        ic.VerticalAlignment(VerticalAlignment::Center);
        ic.Width(22);
        ic.TextAlignment(TextAlignment::Center);
        ic.Margin(Thickness(0, 0, 16, 0));
        ic.IsHitTestVisible(false);
        g.Children().Append(ic);

        StackPanel tb;
        tb.VerticalAlignment(VerticalAlignment::Center);
        tb.Spacing(2);
        tb.Margin(Thickness(0, 12, 12, 12));
        tb.IsHitTestVisible(false);
        auto tt = mk_text(title, 14, C_TEXT);
        tt.TextWrapping(TextWrapping::Wrap);
        tb.Children().Append(tt);
        if (!desc.empty()) {
            auto dd = mk_text(desc, 12, C_DIM);
            dd.TextWrapping(TextWrapping::Wrap);
            tb.Children().Append(dd);
        }
        Grid::SetColumn(tb, 1);
        g.Children().Append(tb);

        card.Child(g);
        sec.Children().Append(card);
        return g;
    }

    void sc_control(Grid const& row, FrameworkElement const& c) {
        c.VerticalAlignment(VerticalAlignment::Center);
        Grid::SetColumn(c, 2);
        row.Children().Append(c);
    }

    // 下拉框样式按钮：左值（等宽）+ 可选单位 + 右侧 ˅
    Button make_dropdown_button(const std::wstring& value, const std::wstring& unit, TextBlock& outTxt, double minW) {
        TextBlock vt = mk_text(value, 13, C_TEXT, false, FONT_MONO);
        vt.VerticalAlignment(VerticalAlignment::Center);
        outTxt = vt;
        Grid inner;
        add_col(inner, StarL(1.0));
        add_col(inner, AutoL());
        StackPanel left;
        left.Orientation(Orientation::Horizontal);
        left.Spacing(6);
        left.VerticalAlignment(VerticalAlignment::Center);
        left.Children().Append(vt);
        if (!unit.empty()) {
            auto u = mk_text(unit, 12, C_MUTED);
            u.VerticalAlignment(VerticalAlignment::Center);
            left.Children().Append(u);
        }
        inner.Children().Append(left);
        auto chev = mk_text(L"\uE70D", 10, C_MUTED, false, FONT_ICONS);
        chev.VerticalAlignment(VerticalAlignment::Center);
        chev.Margin(Thickness(12, 0, 0, 0));
        Grid::SetColumn(chev, 1);
        inner.Children().Append(chev);

        Button b;
        style_button(b, BtnKind::Ghost, 32, 13, false, 6.0, 0.0);
        b.MinWidth(minW);
        b.Padding(Thickness(12, 0, 10, 0));
        b.HorizontalContentAlignment(HorizontalAlignment::Stretch);
        b.Content(inner);
        return b;
    }

    FluentToggle add_sc_toggle(Grid const& row, bool on) {
        FluentToggle sw = make_toggle(on);
        sc_control(row, sw.s->root);
        return sw;
    }

    // 数值设置行：右侧下拉框样式按钮，点击弹出滑块对话框
    TextBlock add_sc_num_row(StackPanel const& sec, const wchar_t* glyph, const wchar_t* title, const wchar_t* desc,
                             const std::wstring& value, const wchar_t* unit, const wchar_t* dlgTitle,
                             int lo, int hi, std::wstring* nv) {
        Grid row = add_sc_row(sec, glyph, title, desc);
        TextBlock vt;
        Button b = make_dropdown_button(value, unit ? unit : L"", vt, 118.0);
        if (nv) {
            b.Click([this, vt, nv, dlgTitle, lo, hi](IInspectable const&, RoutedEventArgs const&) {
                open_num_editor(vt, nv, dlgTitle, lo, hi);
            });
        }
        sc_control(row, b);
        return vt;
    }

    // 可展开设置行（图吧 SettingsExpander 样式）：返回内容面板，点击整行展开/收起
    StackPanel add_sc_expander(StackPanel const& sec, const wchar_t* glyph, const wchar_t* title, const wchar_t* desc) {
        using PArgs = winrt::Microsoft::UI::Xaml::Input::PointerRoutedEventArgs;
        using TArgs = winrt::Microsoft::UI::Xaml::Input::TappedRoutedEventArgs;
        Border card = make_card(8.0, C_CARD, 0xF2, C_BORDER, 1.0);
        auto baseBg = SBrush(C_CARD, 0xF2);
        auto hoverBg = SBrush(PAL.dark ? theme_engine::mix(C_CARD, 0xffffff, 0.05)
                                       : theme_engine::mix(C_CARD, C_TEXT, 0.03), 0xF5);
        StackPanel wrap;
        Grid header;
        header.MinHeight(76);
        header.Background(SBrush(0x000000, 0));
        add_col(header, AutoL());
        add_col(header, StarL(1.0));
        add_col(header, AutoL());

        auto ic = mk_text(glyph, 18, C_ACCENT, false, FONT_ICONS);
        ic.VerticalAlignment(VerticalAlignment::Center);
        ic.Width(22);
        ic.TextAlignment(TextAlignment::Center);
        ic.Margin(Thickness(16, 0, 16, 0));
        ic.IsHitTestVisible(false);
        header.Children().Append(ic);

        StackPanel tb;
        tb.VerticalAlignment(VerticalAlignment::Center);
        tb.Spacing(2);
        tb.Margin(Thickness(0, 12, 12, 12));
        tb.IsHitTestVisible(false);
        auto tt = mk_text(title, 14, C_TEXT);
        tt.TextWrapping(TextWrapping::Wrap);
        tb.Children().Append(tt);
        if (desc && *desc) {
            auto dd = mk_text(desc, 12, C_DIM);
            dd.TextWrapping(TextWrapping::Wrap);
            tb.Children().Append(dd);
        }
        Grid::SetColumn(tb, 1);
        header.Children().Append(tb);

        auto chev = mk_text(L"\uE70D", 11, C_MUTED, false, FONT_ICONS);
        chev.VerticalAlignment(VerticalAlignment::Center);
        chev.Margin(Thickness(12, 0, 16, 0));
        chev.IsHitTestVisible(false);
        Grid::SetColumn(chev, 2);
        header.Children().Append(chev);
        wrap.Children().Append(header);

        Border bodyWrap;
        bodyWrap.Margin(Thickness(54, 0, 16, 16));
        bodyWrap.Visibility(Visibility::Collapsed);
        StackPanel body;
        body.Spacing(10);
        bodyWrap.Child(body);
        wrap.Children().Append(bodyWrap);
        card.Child(wrap);
        sec.Children().Append(card);

        auto open = std::make_shared<bool>(false);
        header.PointerEntered([card, hoverBg](IInspectable const&, PArgs const&) { try { card.Background(hoverBg); } catch (...) {} });
        header.PointerExited([card, baseBg](IInspectable const&, PArgs const&) { try { card.Background(baseBg); } catch (...) {} });
        header.Tapped([bodyWrap, chev, open](IInspectable const&, TArgs const&) {
            try {
                *open = !*open;
                bodyWrap.Visibility(*open ? Visibility::Visible : Visibility::Collapsed);
                chev.Text(HS(*open ? L"\uE70E" : L"\uE70D"));
            } catch (...) {}
        });
        return body;
    }

    // 悬停底色淡入/淡出（Store 式：非选中项的 72×52 圆角卡片随指针显现）
    static void fade_hover(NavItem& it, bool show) {
        try {
            auto vis = mhost::ElementCompositionPreview::GetElementVisual(it.hover);
            auto ani = vis.Compositor().CreateScalarKeyFrameAnimation();
            ani.InsertKeyFrame(1.0f, show ? 1.0f : 0.0f);
            ani.Duration(std::chrono::milliseconds(120));
            vis.StartAnimation(L"Opacity", ani);
        } catch (...) {}
    }

    void apply_nav_item(NavItem& it) {
        try {
            // 选中项文字用正文色、图标用强调色；选中底色卡片固定在本项，仅淡入淡出
            it.label.Foreground(SBrush(it.selected ? C_TEXT : C_MUTED, 255));
            it.icon.Foreground(SBrush(it.selected ? C_ACCENT : 0x9aa4b2, 255));
            if (it.sel) it.sel.Opacity(it.selected ? 1.0 : 0.0);
        } catch (...) {}
    }

    void build_nav_item(NavItem& it, const wchar_t* glyph, const wchar_t* text, std::function<void()> onClick,
                        const wchar_t* glyphFont = nullptr) {
        it.root = Grid();
        it.root.Width(88);
        it.root.Height(62);
        it.root.Margin(Thickness(0, 1, 0, 1));
        it.root.Background(SBrush(0x000000, 0));  // transparent brush: whole tile is hit-testable

        // 选中背景卡片：72×52 圆角 8，固定在本项，选中时淡入（切换时只有左侧小竖条滑动）
        it.sel = Border();
        it.sel.Width(72);
        it.sel.Height(52);
        it.sel.CornerRadius(CornerRadius(8, 8, 8, 8));
        it.sel.Background(SBrush(PAL.dark ? 0xffffff : 0x000000, PAL.dark ? 0x18 : 0x10));
        it.sel.HorizontalAlignment(HorizontalAlignment::Center);
        it.sel.VerticalAlignment(VerticalAlignment::Center);
        it.sel.Opacity(0);
        it.sel.IsHitTestVisible(false);
        if (nav_item_sel_opacity_t_) it.sel.OpacityTransition(nav_item_sel_opacity_t_);
        it.root.Children().Append(it.sel);

        // 悬停卡片：72×52 圆角 8，默认透明，仅非选中项 hover 时淡入
        it.hover = Border();
        it.hover.Width(72);
        it.hover.Height(52);
        it.hover.CornerRadius(CornerRadius(8, 8, 8, 8));
        it.hover.Background(SBrush(0xffffff, PAL.dark ? 0x12 : 0x0A));
        it.hover.HorizontalAlignment(HorizontalAlignment::Center);
        it.hover.VerticalAlignment(VerticalAlignment::Center);
        it.hover.Opacity(0);
        it.hover.IsHitTestVisible(false);
        it.root.Children().Append(it.hover);

        // 图标在上（约 22px）、文字在下（11px），整体居中
        StackPanel sp;
        sp.Orientation(Orientation::Vertical);
        sp.Spacing(3);
        sp.HorizontalAlignment(HorizontalAlignment::Center);
        sp.VerticalAlignment(VerticalAlignment::Center);
        it.icon = mk_text(glyph, 20, 0x9aa4b2, false, glyphFont ? glyphFont : FONT_ICONS);
        it.icon.HorizontalAlignment(HorizontalAlignment::Center);
        it.label = mk_text(text, 11, C_MUTED);
        it.label.HorizontalAlignment(HorizontalAlignment::Center);
        it.label.TextAlignment(TextAlignment::Center);
        sp.Children().Append(it.icon);
        sp.Children().Append(it.label);
        it.root.Children().Append(sp);

        NavItem* p = &it;
        it.root.PointerEntered([this, p](IInspectable const&, winrt::Microsoft::UI::Xaml::Input::PointerRoutedEventArgs const&) {
            p->hovered = true;
            if (!p->selected) fade_hover(*p, true);
        });
        it.root.PointerExited([this, p](IInspectable const&, winrt::Microsoft::UI::Xaml::Input::PointerRoutedEventArgs const&) {
            p->hovered = false;
            if (p->pressed) { p->pressed = false; play_press_scale(p->root, false, 0.98f, 1.015f); }
            fade_hover(*p, false);
        });
        it.root.PointerPressed([this, p](IInspectable const&, winrt::Microsoft::UI::Xaml::Input::PointerRoutedEventArgs const&) {
            p->pressed = true;
            play_press_scale(p->root, true, 0.98f, 1.015f);
        });
        it.root.PointerReleased([this, p, onClick](IInspectable const&, winrt::Microsoft::UI::Xaml::Input::PointerRoutedEventArgs const&) {
            bool was = p->pressed;
            p->pressed = false;
            play_press_scale(p->root, false, 0.98f, 1.015f);
            if (was && onClick) onClick();
        });
        it.root.PointerCaptureLost([this, p](IInspectable const&, winrt::Microsoft::UI::Xaml::Input::PointerRoutedEventArgs const&) {
            if (p->pressed) { p->pressed = false; play_press_scale(p->root, false, 0.98f, 1.015f); }
        });
        it.root.PointerCanceled([this, p](IInspectable const&, winrt::Microsoft::UI::Xaml::Input::PointerRoutedEventArgs const&) {
            p->pressed = false;
            play_press_scale(p->root, false, 0.98f, 1.015f);
        });
        apply_nav_item(it);
    }

    // 共享小色块：只有贴左缘的 3×18 强调色竖条，覆盖在侧栏最上层。
    // 用 XAML 的 Translation + Vector3Transition 纵向滑动（持久值，不会像 Composition 动画那样回弹）。
    Border make_nav_pill() {
        Border pill;
        pill.Width(3);
        pill.Height(18);
        pill.CornerRadius(CornerRadius(2, 2, 2, 2));
        pill.Background(SBrush(C_ACCENT, 255));
        pill.HorizontalAlignment(HorizontalAlignment::Left);
        pill.VerticalAlignment(VerticalAlignment::Top);
        pill.IsHitTestVisible(false);
        nav_pill_v3t_ = Vector3Transition();
        nav_pill_v3t_.Duration(std::chrono::milliseconds(240));
        pill.TranslationTransition(nav_pill_v3t_);
        nav_pill_opacity_t_ = ScalarTransition();
        nav_pill_opacity_t_.Duration(std::chrono::milliseconds(120));
        pill.OpacityTransition(nav_pill_opacity_t_);
        pill.Opacity(0);
        return pill;
    }

    // 把小竖条滑到当前选中项。animate=false 时临时移除 transition 直接定位（首次布局完成后调用，
    // 避免从顶部飞下来）；animate=true 时带 240ms 滑动，即“点第二块，小色块从第一块滑过去”。
    void move_selection_indicator(bool animate = true) {
        try {
            NavItem* target = active_tab_ == 0 ? &nav_home_ : (active_tab_ == 1 ? &nav_stats_ : (active_tab_ == 2 ? &nav_console_ : &nav_settings_));
            if (!target->root || !nav_pill_ || !nav_overlay_) return;

            // 相对覆盖整条侧栏的 overlay 计算目标 tile 的 Y（跨菜单区/底部设置区都能滑）
            double top = 0.0;
            bool got = false;
            try {
                auto tf = target->root.TransformToVisual(nav_overlay_);
                top = tf.TransformPoint(winrt::Windows::Foundation::Point(0, 0)).Y;
                got = (target->root.ActualHeight() > 20.0);
            } catch (...) {}
            if (!got) return;  // 布局未完成，等下一次（Loaded / 切页）再定位

            using winrt::Windows::Foundation::Numerics::float3;
            // tile 高 62、选中卡片 52 居中（顶部 +5）、竖条 18 居中于卡片：y = top + 5 + 17
            float3 translation{ 8.0f, (float)top + 22.0f, 0.0f };
            nav_pill_.Opacity(1);
            if (!animate) {
                auto vt = nav_pill_.TranslationTransition();
                nav_pill_.TranslationTransition(nullptr);
                nav_pill_.Translation(translation);
                nav_pill_.TranslationTransition(vt);
            } else {
                nav_pill_.Translation(translation);
            }
            nav_sel_positioned_ = true;
        } catch (...) {}
    }

    void build_ui() {
        root_ = Grid();
        // 让根节点跟随当前明暗模式：系统原生控件与 Mica/Acrylic 材质色调会随之切换
        try { root_.RequestedTheme(PAL.dark ? ElementTheme::Dark : ElementTheme::Light); } catch (...) {}
        root_.Background(backdrop_kind_ == "none" ? SBrush(PAL.BG, 255) : SBrush(PAL.BG, 0));
        add_row(root_, AutoL());     // 自绘标题栏
        add_row(root_, StarL(1.0));  // 主体（侧栏 + 内容）

        // 选中底色卡片淡入淡出过渡（每项共用同一个 transition）
        nav_item_sel_opacity_t_ = ScalarTransition();
        nav_item_sel_opacity_t_.Duration(std::chrono::milliseconds(120));

        // ---------------- custom title bar (替代 Windows 原生标题栏) ----------------
        // 左：应用图标 + 标题 + 版本；右：运行状态胶囊（给系统最小化/最大化/关闭按钮让位）。
        // 整条 title_bar_ 交给 SetTitleBar 作为拖动区域；系统按钮由 WinUI 画在右上角。
        title_bar_ = Grid();
        title_bar_.Height(48);
        title_bar_.HorizontalAlignment(HorizontalAlignment::Stretch);
        titlebar_region_ready_ = false;
        title_bar_.Background(SBrush(0x000000, 0));  // transparent brush: whole strip is hit-testable/draggable
        add_col(title_bar_, AutoL());
        add_col(title_bar_, StarL(1.0));

        {
            StackPanel brand;
            brand.Orientation(Orientation::Horizontal);
            brand.Spacing(8);
            brand.VerticalAlignment(VerticalAlignment::Center);
            brand.Margin(Thickness(14, 0, 0, 0));
            brand.IsHitTestVisible(false);

            Border ico;
            ico.Width(24);
            ico.Height(24);
            ico.CornerRadius(CornerRadius(6, 6, 6, 6));
            ico.Background(SBrush(C_ACCENT_BG, 255));
            ico.VerticalAlignment(VerticalAlignment::Center);
            ico.IsHitTestVisible(false);
            auto em = mk_text(L"🎣", 12, C_TEXT, false, FONT_EMOJI);
            em.HorizontalAlignment(HorizontalAlignment::Center);
            em.VerticalAlignment(VerticalAlignment::Center);
            ico.Child(em);
            brand.Children().Append(ico);

            auto tb_title = mk_text(L"猛兽派对自动钓鱼", 14, C_TEXT, true);
            tb_title.VerticalAlignment(VerticalAlignment::Center);
            brand.Children().Append(tb_title);

            auto tb_ver = mk_text(L"V1.0", 11, C_DIM);
            tb_ver.VerticalAlignment(VerticalAlignment::Center);
            brand.Children().Append(tb_ver);

            Grid::SetColumn(brand, 0);
            title_bar_.Children().Append(brand);
        }

        // 运行状态胶囊：标题栏右侧、紧贴系统按钮左边
        pill_state_ = Border();
        pill_state_.Background(SBrush(C_PILL_IDLE));
        pill_state_.CornerRadius(CornerRadius(12, 12, 12, 12));
        pill_state_.Height(24);
        pill_state_.Padding(Thickness(10, 0, 10, 0));
        pill_state_.VerticalAlignment(VerticalAlignment::Center);
        pill_state_.HorizontalAlignment(HorizontalAlignment::Right);
        pill_state_.Margin(Thickness(0, 0, 146, 0));
        pill_state_.IsHitTestVisible(false);
        pill_text_ = mk_text(L"● 未运行", 11, C_MUTED, true);
        pill_text_.VerticalAlignment(VerticalAlignment::Center);
        pill_state_.Child(pill_text_);
        Grid::SetColumn(pill_state_, 1);
        title_bar_.Children().Append(pill_state_);

        Grid::SetRow(title_bar_, 0);
        root_.Children().Append(title_bar_);

        // 标题栏拖动：PointerPressed 记录起点与窗口位置，PointerMoved 调 AppWindow.Move 跟手移动。
        // （不依赖系统拖动区域，主题重建后同样有效；右侧系统按钮区域不参与拖动。）
        title_bar_.PointerPressed([this](IInspectable const&, winrt::Microsoft::UI::Xaml::Input::PointerRoutedEventArgs const& e) {
            try {
                auto pt = e.GetCurrentPoint(root_).Position();
                double tw = title_bar_.ActualWidth();
                if (tw > 200.0 && pt.X > tw - 140.0) return;  // 最小化/最大化/关闭按钮区域
                auto p = window_.AppWindow().Position();
                title_drag_origin_ = pt;
                title_drag_wx_ = p.X;
                title_drag_wy_ = p.Y;
                title_dragging_ = true;
                title_bar_.CapturePointer(e.Pointer());
            } catch (...) {}
        });
        title_bar_.PointerMoved([this](IInspectable const&, winrt::Microsoft::UI::Xaml::Input::PointerRoutedEventArgs const& e) {
            if (!title_dragging_) return;
            try {
                auto pt = e.GetCurrentPoint(root_).Position();
                double s = 1.0;
                try { s = root_.XamlRoot().RasterizationScale(); } catch (...) {}
                if (s <= 0.0) s = 1.0;
                int nx = title_drag_wx_ + (int)std::lround((pt.X - title_drag_origin_.X) * s);
                int ny = title_drag_wy_ + (int)std::lround((pt.Y - title_drag_origin_.Y) * s);
                window_.AppWindow().Move({ nx, ny });
            } catch (...) {}
        });
        auto end_title_drag = [this](winrt::Microsoft::UI::Xaml::Input::PointerRoutedEventArgs const& e) {
            if (!title_dragging_) return;
            title_dragging_ = false;
            try { title_bar_.ReleasePointerCapture(e.Pointer()); } catch (...) {}
        };
        title_bar_.PointerReleased([end_title_drag](IInspectable const&, winrt::Microsoft::UI::Xaml::Input::PointerRoutedEventArgs const& e) { end_title_drag(e); });
        title_bar_.PointerCanceled([end_title_drag](IInspectable const&, winrt::Microsoft::UI::Xaml::Input::PointerRoutedEventArgs const& e) { end_title_drag(e); });
        title_bar_.PointerCaptureLost([this](IInspectable const&, winrt::Microsoft::UI::Xaml::Input::PointerRoutedEventArgs const&) { title_dragging_ = false; });

        main_grid_ = Grid();
        Grid::SetRow(main_grid_, 1);
        add_col(main_grid_, PxL(88));
        add_col(main_grid_, StarL(1.0));

        // ---------------- left navigation rail (Microsoft Store 竖排风格) ----------------
        // 外框：上=菜单区，下=固定的设置区，中间分隔线；右侧 1px 竖分隔线。
        nav_ = Grid();
        Grid::SetColumn(nav_, 0);
        add_row(nav_, StarL(1.0)); // 菜单区
        add_row(nav_, AutoL());    // 分隔线
        add_row(nav_, AutoL());    // 底部设置区
        apply_nav_backdrop();      // 随窗口材质透出 Mica/Acrylic（无材质时不透明）
        main_grid_.Children().Append(nav_);

        // 菜单区：不放顶部图标，直接是菜单内容（tile 竖排）
        nav_menu_area_ = Grid();
        add_row(nav_menu_area_, StarL(1.0));
        nav_.Children().Append(nav_menu_area_);

        // 菜单内容容器：tile 竖排（选中底色卡片固定在各 tile 上，不再有整块滑动卡片）
        nav_menu_content_ = Grid();
        Grid::SetRow(nav_menu_content_, 0);
        nav_menu_content_.Margin(Thickness(0, 10, 0, 0));
        StackPanel itemsWrap;
        itemsWrap.Orientation(Orientation::Vertical);
        build_nav_item(nav_home_, L"\uE80F", L"主页", [this]() { show_tab(0); });
        build_nav_item(nav_stats_, L"🐟", L"钓鱼统计", [this]() { show_tab(1); }, FONT_EMOJI);
        build_nav_item(nav_console_, L"\uE756", L"控制台", [this]() { show_tab(2); });
        itemsWrap.Children().Append(nav_home_.root);
        itemsWrap.Children().Append(nav_stats_.root);
        itemsWrap.Children().Append(nav_console_.root);
        nav_menu_content_.Children().Append(itemsWrap);
        nav_menu_area_.Children().Append(nav_menu_content_);

        // 底部：设置（固定），上方 1px 分隔线
        Border top_divider;
        top_divider.Height(1);
        top_divider.Background(SBrush(C_BORDER, 255));
        top_divider.HorizontalAlignment(HorizontalAlignment::Stretch);
        Grid::SetRow(top_divider, 1);
        nav_.Children().Append(top_divider);

        nav_footer_area_ = Grid();
        Grid::SetRow(nav_footer_area_, 2);
        build_nav_item(nav_settings_, L"\uE713", L"设置", [this]() { show_tab(3); });
        nav_settings_.root.Margin(Thickness(0, 6, 0, 8));
        nav_footer_area_.Children().Append(nav_settings_.root);
        nav_.Children().Append(nav_footer_area_);

        // 共享小色块覆盖层：覆盖整条侧栏（菜单区+底部设置区），只有 3×18 小竖条在选中项间滑动
        nav_overlay_ = Grid();
        Grid::SetRowSpan(nav_overlay_, 3);
        nav_overlay_.IsHitTestVisible(false);
        nav_pill_ = make_nav_pill();
        nav_overlay_.Children().Append(nav_pill_);
        nav_.Children().Append(nav_overlay_);

        // 与内容区之间的 1px 竖分隔线（贯穿菜单区 + 分隔线 + 底部设置区，设置右侧同样有描边）
        Border rail_divider;
        rail_divider.Width(1);
        rail_divider.HorizontalAlignment(HorizontalAlignment::Right);
        rail_divider.Background(SBrush(C_BORDER, 255));
        rail_divider.IsHitTestVisible(false);
        Grid::SetRowSpan(rail_divider, 3);
        nav_.Children().Append(rail_divider);

        // ---------------- right content ----------------
        Grid content;
        Grid::SetColumn(content, 1);
        add_row(content, AutoL());    // page title + state
        add_row(content, StarL(1.0)); // pages
        add_row(content, AutoL());    // footer
        main_grid_.Children().Append(content);

        // page header: 大标题（类似 Windows 设置页标题）+ 右侧状态胶囊 / 计时
        {
            Grid hg;
            hg.Margin(Thickness(28, 20, 22, 10));
            add_col(hg, StarL(1.0));
            add_col(hg, AutoL());

            lbl_page_title_ = mk_text(L"主页", 26, C_TEXT, true);
            lbl_page_title_.VerticalAlignment(VerticalAlignment::Center);
            Grid::SetColumn(lbl_page_title_, 0);
            hg.Children().Append(lbl_page_title_);

            StackPanel hright;
            hright.Orientation(Orientation::Horizontal);
            hright.Spacing(10);
            hright.VerticalAlignment(VerticalAlignment::Center);
            lbl_elapsed_ = mk_text(L"", 12, C_MUTED, false, FONT_MONO);
            lbl_elapsed_.VerticalAlignment(VerticalAlignment::Center);
            hright.Children().Append(lbl_elapsed_);
            Grid::SetColumn(hright, 1);
            hg.Children().Append(hright);

            Grid::SetRow(hg, 0);
            content.Children().Append(hg);
        }

        // ---------------- pages ----------------
        pages_ = Grid();
        pages_.Margin(Thickness(28, 2, 20, 4));
        page_home_ = build_home_page();
        page_stats_ = build_stats_page();
        page_console_ = build_console_page();
        page_settings_ = build_settings_page();
        page_stats_.Visibility(Visibility::Collapsed);
        page_console_.Visibility(Visibility::Collapsed);
        page_settings_.Visibility(Visibility::Collapsed);
        pages_.Children().Append(page_home_);
        pages_.Children().Append(page_stats_);
        pages_.Children().Append(page_console_);
        pages_.Children().Append(page_settings_);
        Grid::SetRow(pages_, 1);
        content.Children().Append(pages_);

        // ---------------- footer ----------------
        auto footer = mk_text(L"仅供自建房间娱乐使用；使用自动化脚本可能违反游戏用户协议，请自行评估风险。", 11, C_DIM);
        footer.HorizontalAlignment(HorizontalAlignment::Center);
        footer.Margin(Thickness(0, 0, 0, 6));
        Grid::SetRow(footer, 2);
        content.Children().Append(footer);

        root_.Children().Append(main_grid_);

        // ---------------- modal overlay host ----------------
        // 注意：root_ 有两行（0=自绘标题栏，1=主体），遮罩必须放到第 1 行，
        // 否则会默认落在第 0 行被压进 48px 标题栏里（对话框看起来跑到标题栏上了）。
        fish_overlay_ = Grid();
        Grid::SetRow(fish_overlay_, 1);
        fish_overlay_.Visibility(Visibility::Collapsed);
        root_.Children().Append(fish_overlay_);

        // ---------------- WinUI 3 dialog + toast overlay hosts (topmost) ----------------
        dlg_overlay_ = Grid();
        Grid::SetRow(dlg_overlay_, 1);
        dlg_overlay_.Visibility(Visibility::Collapsed);
        root_.Children().Append(dlg_overlay_);

        toast_overlay_ = Grid();
        Grid::SetRow(toast_overlay_, 1);
        toast_overlay_.Visibility(Visibility::Collapsed);
        root_.Children().Append(toast_overlay_);

        refresh_tab_buttons();
    }

    void show_tab(int i) {
        active_tab_ = i;
        try {
            page_home_.Visibility(i == 0 ? Visibility::Visible : Visibility::Collapsed);
            page_stats_.Visibility(i == 1 ? Visibility::Visible : Visibility::Collapsed);
            page_console_.Visibility(i == 2 ? Visibility::Visible : Visibility::Collapsed);
            page_settings_.Visibility(i == 3 ? Visibility::Visible : Visibility::Collapsed);
            if (lbl_page_title_)
                lbl_page_title_.Text(i == 0 ? L"主页" : (i == 1 ? L"钓鱼统计" : (i == 2 ? L"控制台" : L"设置")));
            if (i == 1) refresh_stats_page();
            refresh_tab_buttons();
        } catch (const std::exception& e) {
            log_.error(std::string("切换页面失败：") + e.what());
        } catch (...) { }
    }

    // ======================= WinUI 3 dialogs (replace native Win32 popups) =======================

    // 统一关闭当前对话框：解开键盘钩子、清空遮罩、清空回调。
    void close_dialog() {
        try { stop_roi_thread(); } catch (...) {}
        dlg_open_ = false;
        try {
            if (dlg_key_hooked_) {
                root_.PreviewKeyDown(dlg_key_token_);
                dlg_key_hooked_ = false;
                dlg_key_handler_ = nullptr;
            }
        } catch (...) {}
        try {
            dlg_num_cb_ = nullptr;
            dlg_hk_cb_ = nullptr;
            dlg_tension_cb_ = nullptr;
        } catch (...) {}
        try {
            if (dlg_overlay_) {
                dlg_overlay_.Children().Clear();
                dlg_overlay_.Visibility(Visibility::Collapsed);
            }
        } catch (...) {}
    }

    // 构建对话框外层：半透明遮罩 + 居中卡片（含标题/副标题/内容区/按钮区）。
    // 返回内容 Grid（调用方往里填控件）；按钮区由调用方传入按钮。
    Grid begin_dialog(const std::wstring& title, const std::wstring& subtitle,
                      double cardW, double cardH,
                      std::vector<Button> const& buttons) {
        try { close_dialog(); } catch (...) {}
        dlg_open_ = true;
        dlg_overlay_.Children().Clear();

        Border shade;
        shade.Background(SBrush(0x000000, PAL.dark ? 168 : 92));
        dlg_overlay_.Children().Append(shade);

        Border card = make_card(16.0, C_CARD, 255, C_BORDER, 1.0);
        card.Width(cardW);
        card.Height(cardH);
        card.MaxWidth(cardW);
        card.HorizontalAlignment(HorizontalAlignment::Center);
        card.VerticalAlignment(VerticalAlignment::Center);
        card.Padding(Thickness(0));

        Grid g;
        add_row(g, AutoL());   // 0 title
        add_row(g, AutoL());   // 1 subtitle
        add_row(g, StarL(1.0));// 2 content
        add_row(g, AutoL());   // 3 buttons

        auto t = mk_text(title, 19, C_TEXT, true);
        t.Margin(Thickness(24, 20, 24, 2));
        Grid::SetRow(t, 0); g.Children().Append(t);
        if (!subtitle.empty()) {
            auto s = mk_text(subtitle, 12, C_MUTED);
            s.Margin(Thickness(24, 0, 24, 8));
            s.TextWrapping(TextWrapping::Wrap);
            Grid::SetRow(s, 1); g.Children().Append(s);
        }

        StackPanel bar;
        bar.Orientation(Orientation::Horizontal);
        bar.HorizontalAlignment(HorizontalAlignment::Right);
        bar.Spacing(8);
        bar.Margin(Thickness(24, 8, 24, 18));
        for (auto const& b : buttons) bar.Children().Append(b);
        Grid::SetRow(bar, 3); g.Children().Append(bar);

        card.Child(g);
        dlg_overlay_.Children().Append(card);
        dlg_overlay_.Visibility(Visibility::Visible);
        return g; // 调用方填充 row 2
    }

    // 数值输入：滑块 + 加减按钮（不使用 TextBox，绕开本机 TextBox 崩溃）。
    void show_number_dialog(const std::wstring& title, int current, int lo, int hi,
                            std::function<void(bool, int)> cb) {
        auto ok_btn = mk_button(L"确定", BtnKind::Accent, 34, 13, true, 10.0, 88);
        auto cancel_btn = mk_button(L"取消", BtnKind::Ghost, 34, 13, true, 10.0, 88);
        Grid g = begin_dialog(title.empty() ? L"修改数值" : title,
                              L"拖动滑块或点加减按钮调整；回车确定，Esc 取消。", 460, 250, { ok_btn, cancel_btn });
        // 必须在 begin_dialog 之后赋值：begin_dialog 会先 close_dialog 清空回调
        dlg_num_cb_ = std::move(cb);

        int start = current < lo ? lo : (current > hi ? hi : current);
        Slider slider;
        slider.Minimum((double)lo);
        slider.Maximum((double)hi);
        slider.Value((double)start);
        slider.StepFrequency(1.0);
        slider.TickFrequency(1.0);
        slider.Margin(Thickness(24, 18, 24, 4));
        slider.HorizontalAlignment(HorizontalAlignment::Stretch);
        auto val = mk_text(std::to_wstring(start), 30, C_ACCENT, true);
        val.HorizontalAlignment(HorizontalAlignment::Center);
        val.Margin(Thickness(24, 4, 24, 2));

        Grid step;
        add_col(step, StarL(1.0)); add_col(step, AutoL()); add_col(step, StarL(1.0));
        step.Margin(Thickness(24, 4, 24, 8));
        auto minus = mk_button(L"−  减少", BtnKind::Ghost, 34, 13, false, 10.0, 120);
        auto plus = mk_button(L"＋  增加", BtnKind::Ghost, 34, 13, false, 10.0, 120);
        Grid::SetColumn(minus, 0); Grid::SetColumn(val, 1); Grid::SetColumn(plus, 2);

        // 按值捕获 WinRT 投影对象（内部为引用计数句柄，跨栈帧安全）
        auto sync = [slider, val, lo, hi]() {
            int v = (int)std::lround(slider.Value());
            if (v < lo) v = lo; if (v > hi) v = hi;
            val.Text(std::to_wstring(v));
        };
        auto setv = [slider, lo, hi, sync](int v) {
            if (v < lo) v = lo; if (v > hi) v = hi;
            slider.Value((double)v); sync();
        };
        slider.ValueChanged([sync](IInspectable const&, winrt::Microsoft::UI::Xaml::Controls::Primitives::RangeBaseValueChangedEventArgs const&) { sync(); });
        minus.Click([setv, slider](IInspectable const&, RoutedEventArgs const&) { setv((int)std::lround(slider.Value()) - 1); });
        plus.Click([setv, slider](IInspectable const&, RoutedEventArgs const&) { setv((int)std::lround(slider.Value()) + 1); });
        ok_btn.Click([this, slider, lo, hi](IInspectable const&, RoutedEventArgs const&) {
            int v = (int)std::lround(slider.Value());
            if (v < lo) v = lo; if (v > hi) v = hi;
            auto cb = dlg_num_cb_; close_dialog(); if (cb) cb(true, v);
        });
        cancel_btn.Click([this](IInspectable const&, RoutedEventArgs const&) { auto cb = dlg_num_cb_; close_dialog(); if (cb) cb(false, 0); });

        step.Children().Append(minus);
        step.Children().Append(val);
        step.Children().Append(plus);

        StackPanel content;
        content.Margin(Thickness(0, 8, 0, 0));
        content.Children().Append(slider);
        content.Children().Append(step);
        Grid::SetRow(content, 2);
        g.Children().Append(content);
    }

    // WinRT VirtualKey → 与 hotkeys.cpp 一致的字符串名
    static std::wstring vk_name(winrt::Windows::System::VirtualKey key) {
        using V = winrt::Windows::System::VirtualKey;
        switch (key) {
            case V::Space: return L"SPACE";
            case V::Escape: return L"ESC";
            case V::PageUp: return L"PAGEUP";
            case V::PageDown: return L"PAGEDOWN";
            case V::Home: return L"HOME";
            case V::End: return L"END";
            case V::Insert: return L"INSERT";
            case V::Delete: return L"DELETE";
            case V::Back: return L"BACKSPACE";
            case V::Tab: return L"TAB";
            case V::Enter: return L"ENTER";
            case V::Left: return L"LEFT";
            case V::Up: return L"UP";
            case V::Right: return L"RIGHT";
            case V::Down: return L"DOWN";
            default: break;
        }
        int k = (int)key;
        if (k >= (int)V::F1 && k <= (int)V::F24) return L"F" + std::to_wstring(k - (int)V::F1 + 1);
        if (k >= (int)V::NumberPad0 && k <= (int)V::NumberPad9) return L"NUM" + std::to_wstring(k - (int)V::NumberPad0);
        if (k >= (int)V::A && k <= (int)V::Z) return std::wstring(1, (wchar_t)(L'A' + (k - (int)V::A)));
        if (k >= (int)V::Number0 && k <= (int)V::Number9) return std::wstring(1, (wchar_t)(L'0' + (k - (int)V::Number0)));
        return L"";
    }

    // 热键捕获：主窗口 KeyDown 事件监听，Esc 取消，其余按键拼成 Ctrl+Alt+KEY。
    void show_hotkey_dialog(const std::string& current, std::function<void(const std::string&)> cb) {
        auto cancel_btn = mk_button(L"取消", BtnKind::Ghost, 34, 13, true, 10.0, 96);
        Grid g = begin_dialog(L"设置热键", L"请直接按下新的快捷键（支持 Ctrl / Alt / Shift 组合），Esc 取消。",
                              440, 210, { cancel_btn });
        // 必须在 begin_dialog 之后赋值：begin_dialog 会先 close_dialog 清空回调
        dlg_hk_cb_ = std::move(cb);

        auto cur = mk_text(L"当前：" + u8w(key_display(current)), 14, C_ACCENT, true);
        cur.HorizontalAlignment(HorizontalAlignment::Center);
        cur.Margin(Thickness(24, 30, 24, 4));
        auto hint = mk_text(L"等待按键…", 13, C_MUTED);
        hint.HorizontalAlignment(HorizontalAlignment::Center);
        hint.Margin(Thickness(24, 4, 24, 8));
        StackPanel content;
        content.Children().Append(cur);
        content.Children().Append(hint);
        Grid::SetRow(content, 2);
        g.Children().Append(content);

        cancel_btn.Click([this](IInspectable const&, RoutedEventArgs const&) { auto cb = dlg_hk_cb_; close_dialog(); if (cb) cb(""); });

        // 追踪修饰键状态（按引用会被悬空，改用共享状态）
        auto mods = std::make_shared<int>(0);
        winrt::Microsoft::UI::Xaml::Input::KeyEventHandler handler =
            [this, mods, hint](IInspectable const&,
                winrt::Microsoft::UI::Xaml::Input::KeyRoutedEventArgs const& e) {
            // 关键：close_dialog() 会把 dlg_key_handler_ 置空并卸载事件，
            // 若此刻事件正在回调里，委托可能被销毁导致崩溃。先持有本地强引用，回调返回后再释放。
            auto keep_alive = dlg_key_handler_;
            using V = winrt::Windows::System::VirtualKey;
            V key = e.Key();
            if (key == V::Control) { *mods |= 2; return; }
            if (key == V::Shift) { *mods |= 4; return; }
            if (key == V::Menu) { *mods |= 1; return; }
            int m = *mods;
            using KST = winrt::Windows::UI::Core::CoreVirtualKeyStates;
            auto cw = winrt::Windows::UI::Core::CoreWindow::GetForCurrentThread();
            if (cw) {
                if ((cw.GetAsyncKeyState(V::Control) & KST::Down) == KST::Down) m |= 2;
                if ((cw.GetAsyncKeyState(V::Menu) & KST::Down) == KST::Down) m |= 1;
                if ((cw.GetAsyncKeyState(V::Shift) & KST::Down) == KST::Down) m |= 4;
            }
            if (key == V::Escape && m == 0) {
                auto cb = dlg_hk_cb_; close_dialog(); if (cb) cb("");
                return;
            }
            std::wstring nm = vk_name(key);
            if (nm.empty()) { hint.Text(L"不支持的按键，请换一个"); return; }
            std::string out;
            if (m & 2) out += "Ctrl+";
            if (m & 1) out += "Alt+";
            if (m & 4) out += "Shift+";
            out += w_to_u8(nm);
            auto cb = dlg_hk_cb_; close_dialog(); if (cb) cb(out);
        };
        dlg_key_handler_ = handler;
        dlg_key_token_ = root_.PreviewKeyDown(dlg_key_handler_);
        dlg_key_hooked_ = true;
        try { root_.Focus(winrt::Microsoft::UI::Xaml::FocusState::Programmatic); } catch (...) {}
    }

    // 张力范围编辑：两个滑块（左/右边界 %）+ 开关 + 游戏截图，替代原生 GDI 拖拽圆点窗口。
    void show_tension_dialog(bool enabled, int tmin, int tmax, std::function<void(bool, int, int)> cb) {
        auto save_btn = mk_button(L"保存", BtnKind::Accent, 34, 13, true, 10.0, 96);
        auto cancel_btn = mk_button(L"取消", BtnKind::Ghost, 34, 13, true, 10.0, 96);
        Grid g = begin_dialog(L"收竿张力范围",
            L"橙色指针到右边界就松手，掉回左边界以下就按住；关闭则一直按住。", 520, 440,
            { cancel_btn, save_btn });
        // 必须在 begin_dialog 之后赋值：begin_dialog 会先 close_dialog 清空回调
        dlg_tension_cb_ = std::move(cb);

        int lo0 = clamp_i(tmin, 0, 99);
        int hi0 = clamp_i(tmax, lo0 + 1, 100);

        StackPanel content;
        content.Margin(Thickness(0, 4, 0, 0));

        // 开关行
        Grid swrow;
        add_col(swrow, AutoL()); add_col(swrow, StarL(1.0));
        swrow.Margin(Thickness(24, 4, 24, 6));
        auto swlbl = mk_text(L"张力保护", 14, C_TEXT, true);
        swlbl.VerticalAlignment(VerticalAlignment::Center);
        Grid::SetColumn(swlbl, 0); swrow.Children().Append(swlbl);
        FluentToggle sw = make_toggle(enabled);
        Grid::SetColumn(sw.s->root, 1);
        swrow.Children().Append(sw.s->root);
        content.Children().Append(swrow);

        // 左/右滑块
        auto mk_range_row = [&](const wchar_t* label, int val, double minv, double maxv) {
            Grid row;
            add_col(row, PxL(72)); add_col(row, StarL(1.0)); add_col(row, PxL(56));
            row.Margin(Thickness(24, 8, 24, 2));
            auto lb = mk_text(label, 13, C_TEXT);
            lb.VerticalAlignment(VerticalAlignment::Center);
            Grid::SetColumn(lb, 0); row.Children().Append(lb);
            Slider sl;
            sl.Minimum(minv); sl.Maximum(maxv); sl.Value((double)val);
            sl.StepFrequency(1.0); sl.TickFrequency(1.0);
            sl.VerticalAlignment(VerticalAlignment::Center);
            Grid::SetColumn(sl, 1); row.Children().Append(sl);
            auto vv = mk_text(std::to_wstring(val) + L"%", 13, C_ACCENT, true);
            vv.VerticalAlignment(VerticalAlignment::Center);
            vv.HorizontalAlignment(HorizontalAlignment::Right);
            Grid::SetColumn(vv, 2); row.Children().Append(vv);
            return std::make_pair(row, std::make_pair(sl, vv));
        };

        auto lo = mk_range_row(L"左边界", lo0, 0.0, 99.0);
        auto hi = mk_range_row(L"右边界", hi0, 1.0, 100.0);
        // 修正值显示绑定（lambda 需按值捕获滑块）
        {
            Slider sl = lo.second.first; TextBlock vv = lo.second.second;
            sl.ValueChanged([sl, vv](IInspectable const&, winrt::Microsoft::UI::Xaml::Controls::Primitives::RangeBaseValueChangedEventArgs const&) {
                vv.Text(std::to_wstring((int)std::lround(sl.Value())) + L"%");
            });
        }
        {
            Slider sl = hi.second.first; TextBlock vv = hi.second.second;
            sl.ValueChanged([sl, vv](IInspectable const&, winrt::Microsoft::UI::Xaml::Controls::Primitives::RangeBaseValueChangedEventArgs const&) {
                vv.Text(std::to_wstring((int)std::lround(sl.Value())) + L"%");
            });
        }
        content.Children().Append(lo.first);
        content.Children().Append(hi.first);

        // 游戏张力背景图（若存在）
        std::wstring bgpath = resource_path(L"assets\\tension_bg.jpg");
        if (path_exists(bgpath)) {
            XImage img;
            img.Height(150);
            img.Stretch(Stretch::Uniform);
            img.Margin(Thickness(24, 8, 24, 4));
            load_bitmap_async(bgpath, ui_dq_, [img](imaging::BitmapImage const& bm, std::wstring const&) {
                try { if (bm) img.Source(bm); } catch (...) {}
            });
            content.Children().Append(img);
        }

        auto warn = mk_text(L"", 12, C_AMBER);
        warn.Margin(Thickness(24, 2, 24, 2));
        warn.TextWrapping(TextWrapping::Wrap);
        content.Children().Append(warn);
        auto update_warn = [warn, lo, hi]() {
            int l = (int)std::lround(lo.second.first.Value());
            int h = (int)std::lround(hi.second.first.Value());
            if (h - l < 10) warn.Text(L"范围太窄：指针一超过右点就松手，会一直收不上线");
            else if (l <= 3 && h >= 97) warn.Text(L"几乎全程按住：张力会一直顶到红区");
            else warn.Text(L"");
        };
        update_warn();

        Grid::SetRow(content, 2);
        g.Children().Append(content);

        Slider slLo = lo.second.first, slHi = hi.second.first;
        save_btn.Click([this, sw, slLo, slHi](IInspectable const&, RoutedEventArgs const&) {
            int l = clamp_i((int)std::lround(slLo.Value()), 0, 99);
            int h = clamp_i((int)std::lround(slHi.Value()), l + 1, 100);
            bool on = sw.IsOn();
            auto cb = dlg_tension_cb_; close_dialog(); if (cb) cb(on, l, h);
        });
        // 取消不回调（与原生 tension_close 一致，避免把配置改成 0）
        cancel_btn.Click([this](IInspectable const&, RoutedEventArgs const&) { close_dialog(); });
    }

    // 停止 ROI 实时识别线程与游戏内识别框覆盖层
    void stop_roi_thread() {
        roi_dialog_active_ = false;
        try { roi_overlay::stop(); } catch (...) {}
        try { roi_stop_ = true; } catch (...) {}
        try { if (roi_thread_.joinable()) roi_thread_.join(); } catch (...) {}
    }

    // ROI 实时识别线程：每 0.7s 抓取游戏窗口并对各区域 OCR，结果经 UI 队列回传显示。
    void roi_live_loop(HWND game) {
        while (!roi_stop_) {
            if (game && !is_window(game)) break;
            int L = 0, T = 0, W = 0, H = 0;
            if (!game || !client_rect_screen(game, L, T, W, H)) {
                std::this_thread::sleep_for(std::chrono::milliseconds(700));
                continue;
            }
            try {
                ::Image frame = grab_screen_rect(L, T, W, H);
                if (!frame.empty()) {
                    auto keys = roi_keys();
                    std::map<std::string, std::wstring> results;
                    for (size_t i = 0; i < keys.size() && i < 5; i++) {
                        const std::string& nm = keys[i];
                        Roi r;
                        { std::lock_guard<std::mutex> g(roi_mu_); auto it = roi_edit_.find(nm); if (it != roi_edit_.end()) r = it->second; }
                        int x0=0,y0=0,x1=0,y1=0;
                        roi_to_px(r, W, H, 0, 0, x0, y0, x1, y1);
                        if (x1 <= x0 || y1 <= y0) { results[nm] = L"（区域无效）"; continue; }
                        ::Image crop = make_sub(frame, x0, y0, x1 - x0, y1 - y0);
                        if (nm == "exclaim") {
                            ExclaimResult er = rec_.detect_exclaim(crop, W, H, x0, y0);
                            results[nm] = er.hit ? L"√ 检测到感叹号" : L"— 未检测到感叹号";
                        } else {
                            OcrOut o = rec_.ocr(crop, W, H, x0, y0);
                            std::wstring txt = o.text.empty() ? L"（无文字）" : L"「" + u8_to_w(o.text) + L"」";
                            if (nm == "sys_msg") {
                                bool f = rec_.match(o.text, "bucket_full") || rec_.match(o.text, "no_bait") || rec_.match(o.text, "escaped");
                                if (f) txt += L"  → 命中";
                            } else if (nm == "catch_banner") {
                                if (rec_.match(o.text, "caught")) txt += L"  → 钓到鱼";
                            } else if (nm == "extend_dialog") {
                                if (rec_.looks_like_extend(o.text)) txt += L"  → 延时弹窗";
                            } else if (nm == "bottom_hint") {
                                txt += L"  → " + u8_to_w(rec_.classify_hint(o.text));
                            }
                            results[nm] = txt;
                        }
                    }
                    auto dq = ui_dq_;
                    if (dq && roi_dialog_active_) {
                        dq.TryEnqueue([this, results]() {
                            if (!roi_dialog_active_) return;
                            auto keys = roi_keys();
                            for (size_t i = 0; i < keys.size() && i < 5; i++) {
                                auto it = results.find(keys[i]);
                                if (it != results.end() && roi_result_texts_[i]) {
                                    try { roi_result_texts_[i].Text(it->second); } catch (...) {}
                                }
                            }
                        });
                    }
                }
            } catch (...) {}
            std::this_thread::sleep_for(std::chrono::milliseconds(700));
        }
    }

    // ROI 识别框编辑器（WinUI 3）：每个区域用 4 个滑块调整归一化坐标 + 实时识别结果。
    void show_roi_dialog(HWND game, const std::map<std::string, Roi>& initial,
                         std::function<void(const std::map<std::string, Roi>&)> on_save) {
        stop_roi_thread();
        roi_edit_ = initial;
        roi_slider_data_.clear();
        roi_stop_ = false;
        auto save_btn = mk_button(L"保存并关闭", BtnKind::Accent, 34, 13, true, 10.0, 120);
        auto cancel_btn = mk_button(L"取消", BtnKind::Ghost, 34, 13, true, 10.0, 90);
        auto reset_btn = mk_button(L"恢复默认", BtnKind::Ghost, 34, 13, true, 10.0, 100);
        Grid g = begin_dialog(L"识别框调试",
            L"拖动滑块调整各识别区域（按游戏窗口比例保存，换分辨率自动适配）；下方显示实时识别结果。",
            620, 600, { cancel_btn, reset_btn, save_btn });

        ScrollViewer sv;
        sv.VerticalScrollBarVisibility(ScrollBarVisibility::Auto);
        sv.HorizontalScrollBarVisibility(ScrollBarVisibility::Disabled);
        StackPanel panel;
        panel.Margin(Thickness(0, 2, 8, 0));

        auto keys = roi_keys();
        for (size_t i = 0; i < keys.size() && i < 5; i++) {
            const std::string nm = keys[i];
            Roi r;
            { auto it = roi_edit_.find(nm); if (it != roi_edit_.end()) r = it->second; }
            Border sec = make_card(10.0, C_BG2, 255, C_BORDER, 1.0);
            sec.Margin(Thickness(20, 5, 20, 0));
            StackPanel sp;
            // 标题（用区域颜色点）
            StackPanel head;
            head.Orientation(Orientation::Horizontal);
            head.Spacing(8);
            head.Margin(Thickness(12, 8, 12, 2));
            uint32_t col = C_ACCENT;
            std::wstring hex = roi_color_hex(nm);
            if (hex.size() >= 7) {
                std::wstring h = hex[0] == L'#' ? hex.substr(1) : hex;
                col = (uint32_t)wcstoul(h.c_str(), nullptr, 16);
            }
            auto dot = mk_text(L"■", 13, col, true);
            auto lbl = mk_text(roi_label_cn(nm) + L"  (" + u8_to_w(nm) + L")", 13, C_TEXT, true);
            head.Children().Append(dot); head.Children().Append(lbl);
            sp.Children().Append(head);

            auto mk_pct_slider = [&](const wchar_t* name, double val, int idx, std::shared_ptr<Roi> shared) {
                Grid row;
                add_col(row, PxL(56)); add_col(row, StarL(1.0)); add_col(row, PxL(48));
                row.Margin(Thickness(12, 2, 12, 2));
                auto lb = mk_text(name, 12, C_MUTED);
                lb.VerticalAlignment(VerticalAlignment::Center);
                Grid::SetColumn(lb, 0); row.Children().Append(lb);
                Slider sl;
                sl.Minimum(0.0); sl.Maximum(100.0); sl.Value(val * 100.0);
                sl.StepFrequency(1.0); sl.TickFrequency(10.0);
                sl.VerticalAlignment(VerticalAlignment::Center);
                auto vv = mk_text(std::to_wstring((int)std::lround(val * 100)) + L"%", 12, C_ACCENT);
                vv.VerticalAlignment(VerticalAlignment::Center);
                vv.HorizontalAlignment(HorizontalAlignment::Right);
                Grid::SetColumn(vv, 2); row.Children().Append(vv);
                sl.ValueChanged([this, vv, sl, shared, idx, nm](IInspectable const&, winrt::Microsoft::UI::Xaml::Controls::Primitives::RangeBaseValueChangedEventArgs const&) {
                    int v = (int)std::lround(sl.Value());
                    vv.Text(std::to_wstring(v) + L"%");
                    double* d = shared->data();
                    d[idx] = v / 100.0;
                    // 同步到共享 ROI（实时 OCR 预览 + 游戏内识别框立即跟随滑块）
                    std::map<std::string, Roi> snap;
                    {
                        std::lock_guard<std::mutex> lk(roi_mu_);
                        roi_edit_[nm] = *shared;
                        snap = roi_edit_;
                    }
                    roi_overlay::update(snap);
                });
                Grid::SetColumn(sl, 1); row.Children().Append(sl);
                return row;
            };
            auto shared = std::make_shared<Roi>(r);
            sp.Children().Append(mk_pct_slider(L"左", r.x0, 0, shared));
            sp.Children().Append(mk_pct_slider(L"上", r.y0, 1, shared));
            sp.Children().Append(mk_pct_slider(L"右", r.x1, 2, shared));
            sp.Children().Append(mk_pct_slider(L"下", r.y1, 3, shared));
            // 实时识别结果行
            roi_result_texts_[i] = mk_text(L"等待识别…", 12, C_MUTED);
            roi_result_texts_[i].Margin(Thickness(12, 4, 12, 8));
            roi_result_texts_[i].TextWrapping(TextWrapping::Wrap);
            sp.Children().Append(roi_result_texts_[i]);
            sec.Child(sp);
            panel.Children().Append(sec);
            // 保存时读取 shared 的当前值（通过 capture 列表在下面按钮里收集）
            roi_slider_data_.push_back(shared);
        }
        sv.Content(panel);
        Grid::SetRow(sv, 2);
        g.Children().Append(sv);

        auto onsave = std::move(on_save);
        save_btn.Click([this, onsave](IInspectable const&, RoutedEventArgs const&) {
            auto keys = roi_keys();
            auto result = roi_edit_;
            for (size_t i = 0; i < keys.size() && i < roi_slider_data_.size(); i++) {
                result[keys[i]] = *roi_slider_data_[i];
            }
            stop_roi_thread();
            close_dialog();
            if (onsave) onsave(result);
        });
        cancel_btn.Click([this](IInspectable const&, RoutedEventArgs const&) { stop_roi_thread(); close_dialog(); });
        reset_btn.Click([this](IInspectable const&, RoutedEventArgs const&) {
            auto def = default_roi();
            roi_edit_ = def;
            // 重建对话框以反映默认滑块值
            show_roi_dialog(roi_game_hwnd_, def, roi_save_cb_);
        });

        roi_game_hwnd_ = game;
        roi_save_cb_ = onsave;
        roi_dialog_active_ = true;
        // 打开调试面板时，在游戏窗口上方显示识别框（随滑块实时更新）
        if (game) {
            std::map<std::string, Roi> snap;
            { std::lock_guard<std::mutex> lk(roi_mu_); snap = roi_edit_; }
            roi_overlay::start(game, snap);
        }
        roi_thread_ = std::thread([this, game]() { roi_live_loop(game); });
    }

    // WinUI 3 顶部提示卡片：替代原生置顶 toast。ms>0 自动关闭；key_hint 时显示“任意键关闭”文案。
    void show_toast(const std::wstring& text, int ms, const std::wstring& image,
                    const std::wstring& title, const std::wstring& icon, bool key_hint) {
        if (!toast_overlay_) return;
        try {
            if (toast_timer_) { toast_timer_.Stop(); toast_timer_ = nullptr; }
            toast_overlay_.Children().Clear();

            // 透明遮罩只覆盖上部区域，不拦截整个窗口交互
            Border card = make_card(14.0, C_CARD, 252, C_ACCENT, 1.5);
            card.Width(560);
            card.HorizontalAlignment(HorizontalAlignment::Center);
            card.VerticalAlignment(VerticalAlignment::Top);
            card.Margin(Thickness(0, 18, 0, 0));
            card.Padding(Thickness(0));
            // 点击关闭
            card.PointerPressed([this](IInspectable const&, winrt::Microsoft::UI::Xaml::Input::PointerRoutedEventArgs const&) {
                hide_toast();
            });

            Grid g;
            add_col(g, AutoL()); add_col(g, StarL(1.0));
            add_row(g, AutoL()); add_row(g, AutoL());

            // 图标
            std::wstring glyph = L"\uE7C7"; // 默认 info
            if (icon == L"warn") glyph = L"\uE7BA";
            else if (icon == L"fish" || icon == L"fish_rod") glyph = L"\uE8B3";
            auto ic = mk_text(glyph, 26, C_ACCENT, false, FONT_ICONS);
            ic.Margin(Thickness(18, 12, 6, 0));
            ic.VerticalAlignment(VerticalAlignment::Center);
            Grid::SetColumn(ic, 0); Grid::SetRow(ic, 0);
            Grid::SetRowSpan(ic, 2);
            g.Children().Append(ic);

            if (!title.empty()) {
                auto ttl = mk_text(title, 16, C_TEXT, true);
                ttl.Margin(Thickness(6, 14, 18, 2));
                Grid::SetColumn(ttl, 1); Grid::SetRow(ttl, 0);
                g.Children().Append(ttl);
            }
            auto body = mk_text(text, 13, C_TEXT_DEF);
            body.Margin(Thickness(6, title.empty() ? 14 : 2, 18, 6));
            body.TextWrapping(TextWrapping::Wrap);
            Grid::SetColumn(body, 1); Grid::SetRow(body, 1);
            g.Children().Append(body);

            card.Child(g);
            toast_overlay_.Children().Append(card);
            toast_overlay_.Visibility(Visibility::Visible);

            if (ms > 0) {
                toast_timer_ = ui_dq_.CreateTimer();
                toast_timer_.Interval(std::chrono::milliseconds(ms));
                toast_timer_.IsRepeating(false);
                toast_timer_.Tick([this](md::DispatcherQueueTimer const&, IInspectable const&) { hide_toast(); });
                toast_timer_.Start();
            }
        } catch (...) {}
    }

    void hide_toast() {
        try {
            if (toast_timer_) { toast_timer_.Stop(); toast_timer_ = nullptr; }
            if (toast_overlay_) {
                toast_overlay_.Children().Clear();
                toast_overlay_.Visibility(Visibility::Collapsed);
            }
        } catch (...) {}
    }

    // 系统主题（深浅/强调色）变化时：用新配色重建整棵 UI 树，并恢复运行期状态。
    // from_system=true 重新读取系统设置；false 使用当前 PAL（供回归测试指定配色）。
    void refresh_theme(bool from_system = true) {
        try {
            // 主题切换时先关闭可能打开的对话框（避免其回调引用失效）
            close_dialog();
            if (from_system) theme_engine::apply_from_system();
            int tab = active_tab_;
            // 保存日志历史与统计快照
            std::deque<std::string> saved_log = log_lines_;
            bool running = false;
            std::string state = "未运行";
            try { running = bot_.is_alive(); state = bot_.state_value_str(); } catch (...) {}
            Json stats = bot_.stats_copy().as_json();

            // 重建根节点：从 cfg_ 重新读取开关/数值等设置类状态
            nav_sel_positioned_ = false;  // 新指示器需在布局完成后重新定位
            root_.Children().Clear();
            build_ui();
            try { window_.Content(root_); } catch (...) {}
            install_titlebar();

            // 恢复运行期状态
            show_tab(tab);
            log_lines_.clear();
            log_rtb_.Blocks().Clear();
            for (const auto& ln : saved_log) append_log(ln);
            try { set_stats(stats); } catch (...) {}
            if (running) {
                btn_start_.IsEnabled(false);
                btn_stop_.IsEnabled(true);
                set_state_label(state);
            } else {
                btn_start_.IsEnabled(true);
                btn_stop_.IsEnabled(false);
                set_state_label("未运行");
            }
            // 隐藏可能存在的统计弹层
            try { fish_overlay_.Visibility(Visibility::Collapsed); fish_overlay_.Children().Clear(); } catch (...) {}
            apply_dark_titlebar();
            log_.info(PAL.dark ? "主题已切换：深色 + 系统强调色" : "主题已切换：浅色 + 系统强调色");
        } catch (...) {}
    }

    void refresh_tab_buttons() {
        auto set_sel = [this](NavItem& it, bool sel) {
            it.selected = sel;
            apply_nav_item(it);  // 只调文字/图标颜色；选中卡片由共享指示器表达
        };
        set_sel(nav_home_, active_tab_ == 0);
        set_sel(nav_stats_, active_tab_ == 1);
        set_sel(nav_console_, active_tab_ == 2);
        set_sel(nav_settings_, active_tab_ == 3);
        // 选中底色卡片固定在各 tile 上淡入淡出；主题色小竖条直接定位到当前项（不做跨按钮滑动，
        // 避免切换时滑过按钮之间的空白区、超出按钮范围）。opacity 淡入淡出仍在。
        move_selection_indicator(false);
    }

    // ======================= home page =======================

    Grid build_home_page() {
        Grid page;
        add_col(page, PxL(300));
        add_col(page, StarL(1.0));
        page.ColumnSpacing(14);

        // ----- left column -----
        ScrollViewer lsv;
        lsv.VerticalScrollBarVisibility(ScrollBarVisibility::Auto);
        lsv.HorizontalScrollBarVisibility(ScrollBarVisibility::Disabled);
        lsv.VerticalScrollMode(ScrollMode::Auto);
        lsv.HorizontalScrollMode(ScrollMode::Disabled);
        StackPanel left;
        left.Spacing(0);

        btn_start_ = mk_button(L"▶  开始脚本   F9", BtnKind::Green, 60, 19, true, 16.0);
        btn_start_.Margin(Thickness(0, 0, 0, 8));
        btn_start_.Click([this](IInspectable const&, RoutedEventArgs const&) { request_start(); });
        left.Children().Append(btn_start_);

        btn_stop_ = mk_button(L"■  停止   F10", BtnKind::Red, 46, 14, true);
        btn_stop_.Margin(Thickness(0, 0, 0, 10));
        btn_stop_.IsEnabled(false);
        btn_stop_.Click([this](IInspectable const&, RoutedEventArgs const&) { request_stop(); });
        left.Children().Append(btn_stop_);

        Grid tools;
        add_col(tools, StarL(1.0));
        add_col(tools, StarL(1.0));
        tools.ColumnSpacing(8);
        btn_refresh_ = mk_button(L"🔍 检测窗口", BtnKind::Ghost, 36, 13, true);
        btn_refresh_.Click([this](IInspectable const&, RoutedEventArgs const&) { refresh_windows(); });
        btn_overlay_ = mk_button(L"🧩 识别框", BtnKind::Ghost, 36, 13, true);
        btn_overlay_.Click([this](IInspectable const&, RoutedEventArgs const&) { open_overlay(); });
        Grid::SetColumn(btn_refresh_, 0);
        Grid::SetColumn(btn_overlay_, 1);
        tools.Children().Append(btn_refresh_);
        tools.Children().Append(btn_overlay_);
        left.Children().Append(tools);

        // game window card
        Border gcard = make_card();
        gcard.Margin(Thickness(0, 12, 0, 8));
        StackPanel gsp;
        add_card_title(gsp, L"🖥", L"游戏窗口");
        lbl_game_ = mk_text(L"检测中…", 12, C_MUTED);
        lbl_game_.Margin(Thickness(16, 0, 16, 12));
        lbl_game_.TextWrapping(TextWrapping::Wrap);
        gsp.Children().Append(lbl_game_);
        gcard.Child(gsp);
        left.Children().Append(gcard);

        // last catch card (green)
        Border fcard = make_card(14.0, C_ACCENT_BG, 0xD8, 0x1f5e58);
        fcard.Margin(Thickness(0, 0, 0, 8));
        StackPanel fsp;
        add_card_title(fsp, L"🐟", L"最近钓到");
        lbl_last_ = mk_text(L"还没有钓到鱼", 13, C_TEXT);
        lbl_last_.Margin(Thickness(16, 0, 16, 12));
        lbl_last_.TextWrapping(TextWrapping::Wrap);
        fsp.Children().Append(lbl_last_);

        StackPanel qbox;
        qbox.Margin(Thickness(16, 0, 16, 10));
        auto qtitle = mk_text(L"实时概率", 11, C_MUTED, true);
        qbox.Children().Append(qtitle);
        StackPanel pr1;
        pr1.Orientation(Orientation::Horizontal);
        pr1.Spacing(8);
        StackPanel pr2;
        pr2.Orientation(Orientation::Horizontal);
        pr2.Spacing(8);
        for (int i = 0; i < 5; i++) {
            q_prob_texts_[i] = mk_text(std::wstring(Q_W[i]) + L" 0.0%", 11, Q_COL[i]);
            if (i < 3) pr1.Children().Append(q_prob_texts_[i]);
            else pr2.Children().Append(q_prob_texts_[i]);
        }
        qbox.Children().Append(pr1);
        qbox.Children().Append(pr2);
        fsp.Children().Append(qbox);
        fcard.Child(fsp);
        left.Children().Append(fcard);

        auto proc = mk_text(L"流程：长按抛竿 → 黄色感叹号长按收竿 →\n「你钓到了」松开并点按收鱼 → 再抛竿；\n逃跑自动重抛；鱼桶满/鱼饵不足自动暂停并弹窗提醒。",
                            11, C_DIM);
        proc.Margin(Thickness(4, 4, 4, 0));
        proc.TextWrapping(TextWrapping::Wrap);
        left.Children().Append(proc);

        lsv.Content(left);
        Grid::SetColumn(lsv, 0);
        page.Children().Append(lsv);

        // ----- right column -----
        Grid right;
        add_row(right, AutoL()); // KPI
        add_row(right, AutoL()); // quality stats
        right.RowSpacing(10);

        // KPI row
        Grid kpis;
        for (int i = 0; i < 5; i++) add_col(kpis, StarL(1.0));
        kpis.ColumnSpacing(10);
        const wchar_t* caps[5] = { L"抛竿", L"上钩", L"钓到", L"跑掉", L"延长" };
        const uint32_t kcols[5] = { C_BLUE, C_ACCENT, C_GREEN, C_AMBER, C_PURPLE };
        for (int i = 0; i < 5; i++) {
            Border tile = make_card();
            tile.Padding(Thickness(0, 0, 0, 0));
            StackPanel sp;
            kpi_vals_[i] = mk_text(L"0", 24, kcols[i], true);
            kpi_vals_[i].HorizontalAlignment(HorizontalAlignment::Center);
            kpi_vals_[i].Margin(Thickness(0, 10, 0, 0));
            auto cap = mk_text(caps[i], 12, C_MUTED);
            cap.HorizontalAlignment(HorizontalAlignment::Center);
            cap.Margin(Thickness(0, 0, 0, 10));
            sp.Children().Append(kpi_vals_[i]);
            sp.Children().Append(cap);
            tile.Child(sp);
            Grid::SetColumn(tile, i);
            kpis.Children().Append(tile);
        }
        Grid::SetRow(kpis, 0);
        right.Children().Append(kpis);

        // quality stats card
        Border qcard = make_card();
        Grid qg;
        add_row(qg, AutoL());
        add_row(qg, AutoL());
        // header row
        Grid qh;
        add_col(qh, StarL(1.0));
        add_col(qh, AutoL());
        StackPanel qtitleRow;
        qtitleRow.Orientation(Orientation::Horizontal);
        qtitleRow.Spacing(8);
        qtitleRow.Margin(Thickness(16, 12, 16, 4));
        auto qic = mk_text(L"🐟", 15, C_ACCENT, false, FONT_EMOJI);
        qic.VerticalAlignment(VerticalAlignment::Center);
        auto qtx = mk_text(L"品质统计", 15, C_TEXT, true);
        qtx.VerticalAlignment(VerticalAlignment::Center);
        qtitleRow.Children().Append(qic);
        qtitleRow.Children().Append(qtx);
        Grid::SetColumn(qtitleRow, 0);
        qh.Children().Append(qtitleRow);
        Button btn_clear = mk_button(L"清除", BtnKind::Ghost, 28, 12, false, 10.0, 70);
        btn_clear.Margin(Thickness(0, 10, 12, 0));
        btn_clear.VerticalAlignment(VerticalAlignment::Top);
        btn_clear.HorizontalAlignment(HorizontalAlignment::Right);
        btn_clear.Click([this](IInspectable const&, RoutedEventArgs const&) { clear_stats(); });
        Grid::SetColumn(btn_clear, 1);
        qh.Children().Append(btn_clear);
        Grid::SetRow(qh, 0);
        qg.Children().Append(qh);

        Grid qrow;
        for (int i = 0; i < 5; i++) add_col(qrow, StarL(1.0));
        qrow.ColumnSpacing(8);
        qrow.Margin(Thickness(16, 0, 16, 12));
        const wchar_t* qcaps[5] = { L"标准 51%", L"非凡 23%", L"稀有 16%", L"史诗 6%", L"传奇 4%" };
        for (int i = 0; i < 5; i++) {
            Border mini = make_card(12.0, C_BG2, 0xCC);
            mini.Padding(Thickness(0, 8, 0, 8));
            StackPanel sp;
            q_kpi_vals_[i] = mk_text(L"0", 20, Q_COL[i], true);
            q_kpi_vals_[i].HorizontalAlignment(HorizontalAlignment::Center);
            auto cap = mk_text(qcaps[i], 12, C_MUTED);
            cap.HorizontalAlignment(HorizontalAlignment::Center);
            sp.Children().Append(q_kpi_vals_[i]);
            sp.Children().Append(cap);
            mini.Child(sp);
            Grid::SetColumn(mini, i);
            qrow.Children().Append(mini);
        }
        Grid::SetRow(qrow, 1);
        qg.Children().Append(qrow);
        qcard.Child(qg);
        Grid::SetRow(qcard, 1);
        right.Children().Append(qcard);

        Grid::SetColumn(right, 1);
        page.Children().Append(right);
        return page;
    }

    // ======================= console page (运行日志) =======================

    Grid build_console_page() {
        Grid page;
        add_row(page, StarL(1.0));

        // log card
        Border lcard = make_card();
        Grid lg;
        add_row(lg, AutoL());
        add_row(lg, StarL(1.0));
        Grid lh;
        add_col(lh, AutoL());
        add_col(lh, StarL(1.0));
        add_col(lh, AutoL());
        StackPanel ltitle;
        ltitle.Orientation(Orientation::Horizontal);
        ltitle.Spacing(8);
        ltitle.VerticalAlignment(VerticalAlignment::Center);
        ltitle.Margin(Thickness(16, 12, 16, 6));
        auto lic = mk_text(L"📜", 16, C_TEXT, false, FONT_EMOJI);
        lic.VerticalAlignment(VerticalAlignment::Center);
        auto ltx = mk_text(L"运行日志", 15, C_TEXT, true);
        ltx.VerticalAlignment(VerticalAlignment::Center);
        ltitle.Children().Append(lic);
        ltitle.Children().Append(ltx);
        Grid::SetColumn(ltitle, 0);
        lh.Children().Append(ltitle);

        StackPanel lbtns;
        lbtns.Orientation(Orientation::Horizontal);
        lbtns.Spacing(6);
        lbtns.VerticalAlignment(VerticalAlignment::Center);
        lbtns.Margin(Thickness(0, 0, 16, 0));
        Button btn_logdir = mk_button(L"打开日志文件夹", BtnKind::Ghost, 30, 12, false, 10.0, 120);
        btn_logdir.Click([this](IInspectable const&, RoutedEventArgs const&) { open_log_dir(); });
        Button btn_clearlog = mk_button(L"清空", BtnKind::Ghost, 30, 12, false, 10.0, 60);
        btn_clearlog.Click([this](IInspectable const&, RoutedEventArgs const&) { clear_log(); });
        lbtns.Children().Append(btn_logdir);
        lbtns.Children().Append(btn_clearlog);
        Grid::SetColumn(lbtns, 2);
        lh.Children().Append(lbtns);
        Grid::SetRow(lh, 0);
        lg.Children().Append(lh);

        Border logbox;
        logbox.Background(SBrush(C_INPUT, 0xC0));
        logbox.BorderBrush(SBrush(C_BORDER));
        logbox.BorderThickness(Thickness(1, 1, 1, 1));
        logbox.CornerRadius(CornerRadius(12, 12, 12, 12));
        logbox.Margin(Thickness(12, 0, 12, 12));
        logbox.Padding(Thickness(12, 10, 12, 10));
        log_sv_ = ScrollViewer();
        log_sv_.VerticalScrollBarVisibility(ScrollBarVisibility::Auto);
        log_sv_.HorizontalScrollBarVisibility(ScrollBarVisibility::Disabled);
        log_sv_.VerticalScrollMode(ScrollMode::Auto);
        log_sv_.HorizontalScrollMode(ScrollMode::Disabled);
        log_rtb_ = RichTextBlock();
        log_rtb_.FontFamily(FontFamily(FONT_UI));
        log_rtb_.FontSize(12);
        log_rtb_.Foreground(SBrush(C_TEXT_DEF));
        log_rtb_.TextWrapping(TextWrapping::Wrap);
        log_rtb_.IsTextSelectionEnabled(true);
        log_sv_.Content(log_rtb_);
        logbox.Child(log_sv_);
        Grid::SetRow(logbox, 1);
        lg.Children().Append(logbox);
        lcard.Child(lg);
        Grid::SetRow(lcard, 0);
        page.Children().Append(lcard);
        return page;
    }

    // ======================= settings page =======================

    Grid build_settings_page() {
        Grid page;
        settings_sv_ = ScrollViewer();
        settings_sv_.VerticalScrollBarVisibility(ScrollBarVisibility::Auto);
        settings_sv_.HorizontalScrollBarVisibility(ScrollBarVisibility::Disabled);
        settings_sv_.VerticalScrollMode(ScrollMode::Auto);
        settings_sv_.HorizontalScrollMode(ScrollMode::Disabled);

        StackPanel panel;
        panel.Margin(Thickness(0, 6, 6, 0));
        panel.Padding(Thickness(0, 0, 0, 16));
        Config c = cfg_snapshot();
        nv_cast_ = std::to_wstring(c.cast_ms);
        nv_wait_ = py_double_str(c.wait_bite_timeout_s);
        nv_reel_ = py_double_str(c.reel_timeout_s);
        nv_catch_ = std::to_wstring(c.catch_wait_ms);
        nv_poll_ = std::to_wstring(c.poll_interval_ms);
        nv_extend_ = std::to_wstring(c.extend_count);

        // ---- 钓鱼参数 ----
        {
            StackPanel sec = add_sc_group(panel, L"钓鱼参数");
            add_sc_num_row(sec, L"\uE916", L"抛竿长按时长", L"按得越久抛得越远（建议 800~2000）", nv_cast_, L"ms", L"抛竿长按时长 (ms)", 100, 10000, &nv_cast_);
            add_sc_num_row(sec, L"\uE823", L"等待上钩超时", L"超时没有鱼上钩就重新抛竿", nv_wait_, L"秒", L"等待上钩超时 (秒)", 5, 3600, &nv_wait_);
            add_sc_num_row(sec, L"\uE769", L"收竿最长长按", L"防止一直按住收线不松手", nv_reel_, L"秒", L"收竿最长长按 (秒)", 5, 600, &nv_reel_);
            add_sc_num_row(sec, L"\uE81C", L"收鱼后等待", L"等收鱼动画结束后再继续", nv_catch_, L"ms", L"收鱼后等待 (ms)", 200, 10000, &nv_catch_);
            add_sc_num_row(sec, L"\uE72C", L"识别轮询间隔", L"检查感叹号的频率", nv_poll_, L"ms", L"识别轮询间隔 (ms)", 50, 2000, &nv_poll_);
            {
                Grid row = add_sc_row(sec, L"\uE73E", L"抛竿前校验底部提示", L"底部显示「按住蓄力」才抛竿，避免误按");
                sw_verify_ = add_sc_toggle(row, c.verify_bottom_hint);
                sw_verify_.Toggled([this]() { autosave(); });
            }
        }

        // ---- 收竿张力 ----
        {
            StackPanel sec = add_sc_group(panel, L"收竿张力");
            {
                Grid row = add_sc_row(sec, L"\uE7BA", L"张力保护", L"橙色指针爬到右边界就松手，掉回左边界以下就按住；关闭则一直按住收竿");
                sw_tension_on_ = add_sc_toggle(row, c.tension_enabled);
                sw_tension_on_.Toggled([this]() { autosave(); });
            }
            {
                Grid row = add_sc_row(sec, L"\uE946", L"指针范围", L"点「调整范围」在游戏截图的弧线上拖动两个圆点，或直接恢复默认");
                StackPanel ctl;
                ctl.Orientation(Orientation::Horizontal);
                ctl.Spacing(10);
                ctl.VerticalAlignment(VerticalAlignment::Center);
                lbl_tension_range_ = mk_text(L"", 14, C_TEXT, true, FONT_MONO);
                lbl_tension_range_.VerticalAlignment(VerticalAlignment::Center);
                ctl.Children().Append(lbl_tension_range_);
                Button btn_adj = mk_button(L"调整范围", BtnKind::Accent, 32, 12, true);
                btn_adj.VerticalAlignment(VerticalAlignment::Center);
                btn_adj.Click([this](IInspectable const&, RoutedEventArgs const&) { open_tension_editor(); });
                ctl.Children().Append(btn_adj);
                Button btn_rst = mk_button(L"恢复默认", BtnKind::Ghost, 32, 12, true);
                btn_rst.VerticalAlignment(VerticalAlignment::Center);
                btn_rst.Click([this](IInspectable const&, RoutedEventArgs const&) { reset_tension_range(); });
                ctl.Children().Append(btn_rst);
                sc_control(row, ctl);
            }
            set_tension_summary();
        }

        // ---- 窗口行为 ----
        {
            StackPanel sec = add_sc_group(panel, L"窗口行为");
            {
                Grid row = add_sc_row(sec, L"\uE921", L"开始时最小化窗口", L"按开始热键启动脚本后自动最小化主窗口");
                minimize_on_start_ = load_min_pref();
                sw_minimize_ = add_sc_toggle(row, minimize_on_start_);
                sw_minimize_.Toggled([this]() {
                    if (closed_ || suppress_autosave_) return;
                    minimize_on_start_ = sw_minimize_.IsOn();
                    save_min_pref();
                });
            }
            {
                Grid row = add_sc_row(sec, L"\uE790", L"窗口材质", L"云母：跟随桌面壁纸的柔和底色（默认）；毛玻璃：实时模糊窗口背后的内容。切换后立即生效并记住选择。");

                // 自绘 Win11 圆角下拉主框：圆角 Border + 当前值 + ˅ 箭头（对齐 WinUI Gallery 示例）
                Border box = make_card(4.0, PAL.dark ? theme_engine::mix(C_CARD, 0xffffff, 0.06) : 0xffffff, 255, C_BORDER, 1.0);
                box.Width(200);
                box.Height(32);
                box.VerticalAlignment(VerticalAlignment::Center);
                Grid inner;
                add_col(inner, StarL(1.0));
                add_col(inner, AutoL());
                TextBlock vt = mk_text(backdrop_pref_ == "acrylic" ? L"毛玻璃 (Acrylic)" : L"云母 (Mica)", 13, C_TEXT);
                vt.VerticalAlignment(VerticalAlignment::Center);
                vt.Margin(Thickness(10, 0, 0, 0));
                Grid::SetColumn(vt, 0);
                inner.Children().Append(vt);
                auto chev = mk_text(L"\uE70D", 10, C_MUTED, false, FONT_ICONS);
                chev.VerticalAlignment(VerticalAlignment::Center);
                chev.Margin(Thickness(6, 0, 10, 0));
                Grid::SetColumn(chev, 1);
                inner.Children().Append(chev);
                box.Child(inner);
                backdrop_combo_ = box;
                backdrop_combo_txt_ = vt;
                sc_control(row, box);

                using PArgs2 = winrt::Microsoft::UI::Xaml::Input::PointerRoutedEventArgs;
                box.PointerPressed([this](IInspectable const&, PArgs2 const&) { open_backdrop_popup(); });
            }
        }

        // ---- 快捷键 ----
        {
            StackPanel sec = add_sc_group(panel, L"快捷键");
            pending_hotkeys_["start"] = c.hotkey_start;
            pending_hotkeys_["stop"] = c.hotkey_stop;
            {
                Grid row = add_sc_row(sec, L"\uE768", L"开始热键", L"按下后立即开始自动钓鱼；点击右侧按键可修改，Esc 取消");
                btn_hk_start_ = make_dropdown_button(u8w(key_display(c.hotkey_start)), L"", hk_start_txt_, 132.0);
                btn_hk_start_.Click([this](IInspectable const&, RoutedEventArgs const&) { edit_hotkey("start"); });
                sc_control(row, btn_hk_start_);
            }
            {
                Grid row = add_sc_row(sec, L"\uE71A", L"停止热键", L"按下后立即停止脚本并松开所有按键");
                btn_hk_stop_ = make_dropdown_button(u8w(key_display(c.hotkey_stop)), L"", hk_stop_txt_, 132.0);
                btn_hk_stop_.Click([this](IInspectable const&, RoutedEventArgs const&) { edit_hotkey("stop"); });
                sc_control(row, btn_hk_stop_);
            }
        }

        // ---- 房间时间延续 ----
        {
            StackPanel sec = add_sc_group(panel, L"房间时间延续");
            add_sc_num_row(sec, L"\uE823", L"延续次数", L"0 = 不延续（弹窗出现即停止脚本）；-1 = 无限延续", nv_extend_, L"次", L"延续次数", -1, 9999, &nv_extend_);
            StackPanel body = add_sc_expander(sec, L"\uE722", L"提示截图", L"房间到时间后弹出的提示框；脚本会把鼠标移到「是」并点击");
            {
                ext_frame_ = Border();
                ext_frame_.Background(SBrush(C_INPUT, 0xE6));
                ext_frame_.BorderBrush(SBrush(C_BORDER));
                ext_frame_.BorderThickness(Thickness(1, 1, 1, 1));
                ext_frame_.CornerRadius(CornerRadius(8, 8, 8, 8));
                ext_frame_.Padding(Thickness(6));
                ext_frame_.HorizontalAlignment(HorizontalAlignment::Left);
                ext_img_ = XImage();
                ext_img_.Width(560);
                ext_img_.Height(315);
                ext_img_.Stretch(Stretch::Uniform);
                ext_frame_.Child(ext_img_);
                body.Children().Append(ext_frame_);

                lbl_ext_err_ = mk_text(L"", 12, C_RED);
                lbl_ext_err_.TextWrapping(TextWrapping::Wrap);
                lbl_ext_err_.Visibility(Visibility::Collapsed);
                body.Children().Append(lbl_ext_err_);

                load_ext_image();
            }
        }

        // ---- 识别区域 ----
        {
            StackPanel sec = add_sc_group(panel, L"识别区域");
            Grid row = add_sc_row(sec, L"\uE7A8", L"识别框", L"游戏需以无边框或窗口化运行；识别框按比例保存，换分辨率自动适配");
            StackPanel ctl;
            ctl.Orientation(Orientation::Horizontal);
            ctl.Spacing(8);
            ctl.VerticalAlignment(VerticalAlignment::Center);
            Button b1 = mk_button(L"打开调试识别框", BtnKind::Accent, 32, 12, true);
            b1.Click([this](IInspectable const&, RoutedEventArgs const&) { open_overlay(); });
            Button b2 = mk_button(L"恢复默认区域", BtnKind::Ghost, 32, 12, true);
            b2.Click([this](IInspectable const&, RoutedEventArgs const&) { reset_roi(); });
            ctl.Children().Append(b1);
            ctl.Children().Append(b2);
            sc_control(row, ctl);
        }

        // ---- saved hint ----
        lbl_saved_ = mk_text(L"修改后自动保存 · " + join_path(user_data_dir(), L"config.json"), 12, C_DIM);
        lbl_saved_.Margin(Thickness(2, 2, 12, 14));
        lbl_saved_.TextWrapping(TextWrapping::Wrap);
        panel.Children().Append(lbl_saved_);

        settings_sv_.Content(panel);
        page.Children().Append(settings_sv_);
        return page;
    }

    void load_ext_image() {
        try {
            std::wstring p = resource_path(L"assets\\extend_dialog.jpg");
            if (!path_exists(p)) {
                show_ext_error(L"找不到 assets/extend_dialog.jpg");
                return;
            }
            auto dq = ui_dq_;
            load_bitmap_async(p, dq, [this](imaging::BitmapImage const& bm, std::wstring const& err) {
                if (closed_) return;
                if (bm) {
                    try {
                        ext_img_.Source(bm);
                        ext_img_.Visibility(Visibility::Visible);
                        ext_frame_.Visibility(Visibility::Visible);
                    } catch (...) {}
                } else {
                    show_ext_error(err);
                }
            });
        } catch (...) {
            show_ext_error(L"未知错误");
        }
    }

    void show_ext_error(const std::wstring& err) {
        try {
            if (ext_frame_) ext_frame_.Visibility(Visibility::Collapsed);
            if (lbl_ext_err_) {
                lbl_ext_err_.Text(HS(L"（截图加载失败：" + err + L"）"));
                lbl_ext_err_.Visibility(Visibility::Visible);
            }
        } catch (...) {}
    }
};

// ============================ WinUI application ============================

extern "C" HRESULT STDAPICALLTYPE WindowsAppRuntime_EnsureIsLoaded();

struct App : ApplicationT<App> {
    // 跟随系统明暗模式，让 WinUI 原生控件（滚动条/弹出层等）与自绘配色保持一致。
    App() { RequestedTheme(theme_engine::system_is_dark() ? ApplicationTheme::Dark : ApplicationTheme::Light); }

    void OnLaunched(LaunchActivatedEventArgs const&) {
        try {
            ui_ = std::make_unique<AppUi>();
            ui_->run();
        } catch (...) {
        }
    }

    std::unique_ptr<AppUi> ui_;
};

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    WindowsAppRuntime_EnsureIsLoaded();
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    Application::Start([](auto&&) { make<App>(); });
    return 0;
}
