// 屏幕上方提示卡片实现：GDI+ 分层窗口 + 专用 worker 线程消息泵。
// 与旧版 _Toast 行为一致：屏幕顶部居中、置顶、不抢焦点；常驻卡片点击或按任意键关闭，
// auto_ms>0 的卡片（站位提醒）到点自动消失。
#include "toast_overlay.h"
#include "img.h"

#include <windows.h>
#include <gdiplus.h>

#include <mutex>
#include <thread>
#include <string>
#include <chrono>

namespace toast_overlay {
namespace {

const wchar_t* kClass = L"AutoFishToastOverlay";
const int kCardW = 560;
const int kCardH = 132;
const int kTopY = 18;

struct Request {
    bool show = false;
    unsigned long long seq = 0;
    std::wstring title, body, icon;
    int auto_ms = 0;       // >0 自动消失；0 常驻
    bool key_hint = true;  // 是否显示关闭提示
};

std::mutex g_mu;
std::once_flag g_once;
Request g_req;
unsigned long long g_seq = 0;
unsigned long long g_handled = 0;
unsigned long long g_shown = 0;
Snapshot g_snap;

HWND g_wnd = nullptr;
HHOOK g_hook = nullptr;
bool g_class_registered = false;
int g_x = 0, g_y = kTopY;
// 自动消失计时：当前卡片显示时刻（稳态时钟），仅在 worker 线程读写
std::chrono::steady_clock::time_point g_shown_at{};

LRESULT CALLBACK toast_proc(HWND, UINT, WPARAM, LPARAM);
LRESULT CALLBACK key_hook(int, WPARAM, LPARAM);
void worker_loop();

void ensure_worker() {
    std::call_once(g_once, []() { std::thread(worker_loop).detach(); });
}

void ensure_class() {
    if (g_class_registered) return;
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = toast_proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kClass;
    if (RegisterClassExW(&wc) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) g_class_registered = true;
}

Gdiplus::Color accent_color() {
    COLORREF c = GetSysColor(COLOR_HIGHLIGHT);
    return Gdiplus::Color(255, (BYTE)(c & 0xFF), (BYTE)((c >> 8) & 0xFF), (BYTE)((c >> 16) & 0xFF));
}

void round_path(Gdiplus::GraphicsPath& path, float x, float y, float w, float h, float r) {
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    float d = r * 2;
    path.AddArc(x, y, d, d, 180, 90);
    path.AddArc(x + w - d, y, d, d, 270, 90);
    path.AddArc(x + w - d, y + h - d, d, d, 0, 90);
    path.AddArc(x, y + h - d, d, d, 90, 90);
    path.CloseFigure();
}

void fill_round(Gdiplus::Graphics& g, float x, float y, float w, float h, float r, const Gdiplus::Color& c) {
    Gdiplus::GraphicsPath p;
    round_path(p, x, y, w, h, r);
    Gdiplus::SolidBrush b(c);
    g.FillPath(&b, &p);
}

void stroke_round(Gdiplus::Graphics& g, float x, float y, float w, float h, float r, const Gdiplus::Color& c, float width) {
    Gdiplus::GraphicsPath p;
    round_path(p, x, y, w, h, r);
    Gdiplus::Pen pen(c, width);
    g.DrawPath(&pen, &p);
}

void draw_text(Gdiplus::Graphics& g, const std::wstring& s, float x, float y,
               float size, const Gdiplus::Color& c, bool bold, const wchar_t* family, bool wrap = false) {
    if (s.empty()) return;
    Gdiplus::FontFamily fam(family);
    Gdiplus::Font font(&fam, size, bold ? Gdiplus::FontStyleBold : Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::StringFormat fmt;
    fmt.SetAlignment(Gdiplus::StringAlignmentNear);
    fmt.SetLineAlignment(Gdiplus::StringAlignmentNear);
    if (!wrap) fmt.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap | Gdiplus::StringFormatFlagsMeasureTrailingSpaces);
    Gdiplus::SolidBrush br(c);
    if (wrap) {
        Gdiplus::RectF box(x, y, (float)kCardW - x - 20.0f, (float)kCardH - y - 26.0f);
        g.DrawString(s.c_str(), (INT)s.size(), &font, box, &fmt, &br);
    } else {
        g.DrawString(s.c_str(), (INT)s.size(), &font, Gdiplus::PointF(x, y), &fmt, &br);
    }
}

void paint(const Request& req) {
    if (!g_wnd) return;
    Gdiplus::Bitmap bmp(kCardW, kCardH, PixelFormat32bppPARGB);
    {
        Gdiplus::Graphics g(&bmp);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAlias);
        g.Clear(Gdiplus::Color(0, 0, 0, 0));

        Gdiplus::Color acc = accent_color();
        // 深色卡片 + 主题色描边（与旧版 C_CARD / C_ACCENT 一致）
        fill_round(g, 1.0f, 1.0f, (float)kCardW - 2.0f, (float)kCardH - 2.0f, 14.0f,
                   Gdiplus::Color(247, 30, 30, 30));
        stroke_round(g, 1.0f, 1.0f, (float)kCardW - 2.0f, (float)kCardH - 2.0f, 14.0f, acc, 1.6f);

        // 图标字形（Segoe MDL2 Assets）
        draw_text(g, req.icon.empty() ? L"\uE7BA" : req.icon, 20.0f, 18.0f, 26.0f,
                  acc, false, L"Segoe MDL2 Assets");

        const wchar_t* kFont = L"Microsoft YaHei UI";
        draw_text(g, req.title, 64.0f, 15.0f, 16.0f, Gdiplus::Color(255, 245, 245, 245), true, kFont);
        draw_text(g, req.body, 64.0f, 44.0f, 13.0f, Gdiplus::Color(255, 214, 214, 214), false, kFont, true);
        if (req.key_hint) {
            draw_text(g, L"按任意键或点击关闭", 64.0f, 105.0f, 11.0f,
                      Gdiplus::Color(255, 150, 150, 150), false, kFont);
        }
    }

    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);
    HBITMAP hbmp = nullptr;
    bmp.GetHBITMAP(Gdiplus::Color(0, 0, 0, 0), &hbmp);
    HGDIOBJ old = SelectObject(mem, hbmp);
    POINT ptDst{ g_x, g_y }, ptSrc{ 0, 0 };
    SIZE sz{ kCardW, kCardH };
    BLENDFUNCTION bf{ AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    UpdateLayeredWindow(g_wnd, screen, &ptDst, &sz, mem, &ptSrc, 0, &bf, ULW_ALPHA);
    SelectObject(mem, old);
    DeleteObject(hbmp);
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
}

void destroy_window() {
    if (g_hook) { UnhookWindowsHookEx(g_hook); g_hook = nullptr; }
    if (g_wnd) { DestroyWindow(g_wnd); g_wnd = nullptr; }
    std::lock_guard<std::mutex> lk(g_mu);
    g_snap.active = false;
}

void create_window(const Request& req) {
    ensure_class();
    int sw = GetSystemMetrics(SM_CXSCREEN);
    int x = (sw - kCardW) / 2;
    if (x < 0) x = 0;
    g_x = x; g_y = kTopY;
    g_wnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_NOACTIVATE,
                            kClass, L"", WS_POPUP, g_x, g_y, kCardW, kCardH,
                            nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!g_wnd) return;
    ShowWindow(g_wnd, SW_SHOWNOACTIVATE);
    paint(req);
    g_shown_at = std::chrono::steady_clock::now();
    // 低级别键盘钩子：仅「常驻且带关闭提示」的卡片显示期间安装，回调在 worker 消息泵中
    // 执行，只请求关闭、不拦截输入。自动消失型（如站位提醒）不装钩子，不影响按键。
    if (req.key_hint) {
        g_hook = SetWindowsHookExW(WH_KEYBOARD_LL, key_hook, GetModuleHandleW(nullptr), 0);
    }
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_snap.active = true;
        g_snap.seq = req.seq;
        g_snap.shown = ++g_shown;
        g_snap.title = req.title;
        g_snap.body = req.body;
        g_snap.auto_ms = req.auto_ms;
        g_snap.key_hint = req.key_hint;
    }
}

void worker_loop() {
    gdiplus_init();
    for (;;) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Request req;
        bool need = false;
        int cur_auto_ms = 0;
        bool cur_show = false;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            if (g_handled != g_seq) { req = g_req; g_handled = g_seq; need = true; }
            cur_auto_ms = g_req.auto_ms;
            cur_show = g_req.show;
        }
        if (need) {
            destroy_window();
            if (req.show) create_window(req);
        } else if (g_wnd && cur_show && cur_auto_ms > 0) {
            // 自动消失：到点后走与 hide() 相同的请求路径销毁窗口（线程安全）
            auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - g_shown_at).count();
            if (elapsed >= cur_auto_ms) hide();
        }
        Sleep(20);
    }
}

LRESULT CALLBACK toast_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    if (m == WM_LBUTTONDOWN) { hide(); return 0; }
    return DefWindowProcW(h, m, wp, lp);
}

LRESULT CALLBACK key_hook(int code, WPARAM wp, LPARAM lp) {
    if (code >= 0 && (wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN)) hide();
    return CallNextHookEx(nullptr, code, wp, lp);
}

} // namespace

void show(const std::wstring& title, const std::wstring& body, const std::wstring& icon,
          int auto_ms, bool key_hint) {
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_req = Request{ true, ++g_seq, title, body, icon, auto_ms, key_hint };
        g_snap.seq = g_seq;
    }
    ensure_worker();
}

void hide() {
    std::lock_guard<std::mutex> lk(g_mu);
    g_req = Request{ false, ++g_seq, L"", L"", L"", 0, false };
    g_snap.seq = g_seq;
}

bool active() {
    std::lock_guard<std::mutex> lk(g_mu);
    return g_snap.active;
}

Snapshot snapshot() {
    std::lock_guard<std::mutex> lk(g_mu);
    return g_snap;
}

} // namespace toast_overlay
