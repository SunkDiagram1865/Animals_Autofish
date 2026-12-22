// 识别框游戏内覆盖层实现：GDI+ 绘制 + WS_EX_LAYERED 分层窗口（UpdateLayeredWindow）。
// 调试模式下可直接用鼠标调整 5 个识别区域：拖动方框 = 移动，拖动 8 个白色小方块 = 缩放。
// 去掉 WS_EX_TRANSPARENT 后，分层窗口按 per-pixel alpha 做命中测试：alpha=0 的区域鼠标
// 穿透到游戏，仅「框（淡填充）/把手/标签/顶部提示条」接收鼠标，不抢焦点（WS_EX_NOACTIVATE）。
// 坐标按游戏窗口客户区 0~1 比例保存，换分辨率自动适配；改动由 snapshot() 导出给面板保存。
#include "roi_overlay.h"
#include "common.h"
#include "img.h"
#include "winutil.h"

#include <windows.h>
#include <gdiplus.h>

#include <algorithm>
#include <cmath>
#include <mutex>
#include <string>

namespace roi_overlay {
namespace {

const wchar_t* kClass = L"AutoFishRoiOverlay";

// 把手尺寸与命中半径（像素）
const float kHandleHalf = 5.0f;
const float kHandleHit = 11.0f;
const float kTipH = 44.0f;
const double kMinSpan = 0.01;

// 顶部居中提示胶囊：标题「识别框调试」居中 + 下一行操作说明；最后绘制，保证不被识别框/把手/标签遮挡。
const wchar_t* kTipTitle = L"识别框调试";
const wchar_t* kTipHint = L"拖动方框移动，拖动小方块缩放；完成后点「保存并关闭」";
float g_tip_x = 0.0f, g_tip_w = 0.0f;

HWND g_game = nullptr;
HWND g_wnd = nullptr;
int g_L = 0, g_T = 0, g_W = 0, g_H = 0;
std::map<std::string, Roi> g_roi;
bool g_dirty = false;
bool g_class_registered = false;
bool g_edited = false;
unsigned long long g_edit_seq = 0;

// 保护 g_roi / g_edited / g_edit_seq / g_L..g_H：snapshot() 由 HTTP 线程读取，
// 其余绘制与拖动都在 worker 线程。
std::mutex g_state_mu;

// 拖动状态（仅 worker 线程使用）
bool g_dragging = false;
std::string g_drag_key;
int g_drag_handle = -2;   // -1=移动, 0..7=把手
Roi g_drag_base;
double g_drag_px = 0, g_drag_py = 0;

// 把手顺序：0 左上, 1 上中, 2 右上, 3 右中, 4 右下, 5 下中, 6 左下, 7 左中
void handle_points(float x0, float y0, float x1, float y1, float out[8][2]) {
    float xm = (x0 + x1) / 2.0f, ym = (y0 + y1) / 2.0f;
    out[0][0] = x0; out[0][1] = y0;
    out[1][0] = xm; out[1][1] = y0;
    out[2][0] = x1; out[2][1] = y0;
    out[3][0] = x1; out[3][1] = ym;
    out[4][0] = x1; out[4][1] = y1;
    out[5][0] = xm; out[5][1] = y1;
    out[6][0] = x0; out[6][1] = y1;
    out[7][0] = x0; out[7][1] = ym;
}

LRESULT CALLBACK ov_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp);

// 命中检测：返回 handle（-3=提示条, -1=框内移动, 0..7=把手），未命中返回 false
struct Hit { bool any = false; std::string key; int handle = -2; };

Hit hit_test(int px, int py);
void begin_drag(const Hit& hit, double px, double py);
void move_drag(double px, double py);
void end_drag();

Roi apply_delta(const Roi& base, int handle, double dx, double dy);
void set_roi_locked(const std::string& key, const Roi& r);

void ensure_class() {
    if (g_class_registered) return;
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = ov_proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kClass;
    if (RegisterClassExW(&wc) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) g_class_registered = true;
}

Gdiplus::Color parse_hex(const std::wstring& hex) {
    const wchar_t* p = hex.c_str();
    if (*p == L'#') p++;
    unsigned v = 0;
    for (int i = 0; i < 6 && p[i]; i++) {
        wchar_t c = p[i];
        v <<= 4;
        if (c >= L'0' && c <= L'9') v |= (unsigned)(c - L'0');
        else if (c >= L'a' && c <= L'f') v |= (unsigned)(c - L'a' + 10);
        else if (c >= L'A' && c <= L'F') v |= (unsigned)(c - L'A' + 10);
    }
    return Gdiplus::Color(255, (BYTE)((v >> 16) & 0xFF), (BYTE)((v >> 8) & 0xFF), (BYTE)(v & 0xFF));
}

void round_path(Gdiplus::GraphicsPath& path, float x, float y, float w, float h, float r) {
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    if (r < 0) r = 0;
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

float measure_w(Gdiplus::Graphics& g, const std::wstring& s, float size, bool bold = false) {
    Gdiplus::FontFamily fam(L"Microsoft YaHei UI");
    Gdiplus::Font font(&fam, size, bold ? Gdiplus::FontStyleBold : Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::StringFormat fmt;
    fmt.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap | Gdiplus::StringFormatFlagsMeasureTrailingSpaces);
    Gdiplus::RectF box;
    g.MeasureString(s.c_str(), (INT)s.size(), &font, Gdiplus::PointF(0, 0), &fmt, &box);
    return box.Width;
}

void draw_text(Gdiplus::Graphics& g, const std::wstring& s, float x, float y, float size, const Gdiplus::Color& c, bool bold = false) {
    if (s.empty()) return;
    Gdiplus::FontFamily fam(L"Microsoft YaHei UI");
    Gdiplus::Font font(&fam, size, bold ? Gdiplus::FontStyleBold : Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::StringFormat fmt;
    fmt.SetAlignment(Gdiplus::StringAlignmentNear);
    fmt.SetLineAlignment(Gdiplus::StringAlignmentNear);
    fmt.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap | Gdiplus::StringFormatFlagsMeasureTrailingSpaces);
    Gdiplus::SolidBrush br(c);
    g.DrawString(s.c_str(), (INT)s.size(), &font, Gdiplus::PointF(x, y), &fmt, &br);
}

// 8 个白色小方块把手（黑描边）
void draw_handles(Gdiplus::Graphics& g, float x0, float y0, float x1, float y1) {
    float pts[8][2];
    handle_points(x0, y0, x1, y1, pts);
    Gdiplus::SolidBrush white(Gdiplus::Color(255, 255, 255, 255));
    Gdiplus::Pen edge(Gdiplus::Color(230, 20, 20, 20), 1.4f);
    for (int i = 0; i < 8; i++) {
        float hx = pts[i][0] - kHandleHalf, hy = pts[i][1] - kHandleHalf;
        float s = kHandleHalf * 2.0f;
        g.FillRectangle(&white, hx, hy, s, s);
        g.DrawRectangle(&edge, hx, hy, s, s);
    }
}

void paint() {
    if (!g_wnd) return;
    int W, H, L, T;
    std::map<std::string, Roi> roi;
    {
        std::lock_guard<std::mutex> lk(g_state_mu);
        W = g_W; H = g_H; L = g_L; T = g_T; roi = g_roi;
    }
    if (W <= 0 || H <= 0 || W > 8192 || H > 8192) return;

    Gdiplus::Bitmap bmp(W, H, PixelFormat32bppPARGB);
    {
        Gdiplus::Graphics g(&bmp);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAlias);
        g.Clear(Gdiplus::Color(0, 0, 0, 0));

        // 先画 5 个识别区域，最后再画顶部提示胶囊（避免文字被框线/把手/标签遮挡）

        for (const auto& nm : roi_keys()) {
            auto it = roi.find(nm);
            if (it == roi.end()) continue;
            const Roi& r = it->second;
            float x0 = (float)(r.x0 * W), y0 = (float)(r.y0 * H);
            float x1 = (float)(r.x1 * W), y1 = (float)(r.y1 * H);
            x0 = std::clamp(x0, 0.0f, (float)W);
            y0 = std::clamp(y0, 0.0f, (float)H);
            x1 = std::clamp(x1, 0.0f, (float)W);
            y1 = std::clamp(y1, 0.0f, (float)H);
            if (x1 <= x0 || y1 <= y0) continue;

            Gdiplus::Color col = parse_hex(roi_color_hex(nm));
            // 淡填充（alpha>0 才接收鼠标，用于「拖动方框=移动」）+ 2px 彩色描边
            Gdiplus::SolidBrush fill(Gdiplus::Color(26, col.GetR(), col.GetG(), col.GetB()));
            g.FillRectangle(&fill, x0, y0, std::max(1.0f, x1 - x0), std::max(1.0f, y1 - y0));
            Gdiplus::Pen pen(col, 2.0f);
            g.DrawRectangle(&pen, x0, y0, std::max(1.0f, x1 - x0), std::max(1.0f, y1 - y0));

            draw_handles(g, x0, y0, x1, y1);

            // 左上角标题标签（黑底 + 彩色描边 + 白字）
            std::wstring label = roi_label_cn(nm);
            float fs = 14.0f;
            float tw = measure_w(g, label, fs);
            float bh = 24.0f;
            float bx = x0;
            float by = y0 - bh - 3.0f;
            // 标签避让顶部居中提示胶囊，避免互相遮挡
            if (by < kTipH) by = kTipH + 3.0f;
            float bw = tw + 18.0f;
            if (bx + bw > (float)W) bx = std::max(2.0f, (float)W - bw - 2.0f);
            fill_round(g, bx, by, bw, bh, 4.0f, Gdiplus::Color(225, 14, 14, 14));
            stroke_round(g, bx, by, bw, bh, 4.0f, col, 1.5f);
            draw_text(g, label, bx + 9.0f, by + (bh - fs * 1.32f) / 2.0f, fs, Gdiplus::Color(255, 255, 255, 255), true);
        }

        // 顶部提示胶囊：标题居中、说明居中，绘制在最上层，文字不再被识别框遮挡
        {
            const std::wstring title = kTipTitle, hint = kTipHint;
            float f1 = 15.0f, f2 = 12.0f;
            float t1 = measure_w(g, title, f1, true);
            float t2 = measure_w(g, hint, f2, false);
            float bw = std::min((float)W - 8.0f, std::max(t1, t2) + 36.0f);
            if (bw < 80.0f) bw = std::min((float)W, 80.0f);
            float bx = ((float)W - bw) / 2.0f;
            g_tip_x = bx; g_tip_w = bw;
            fill_round(g, bx, 2.0f, bw, kTipH - 4.0f, 8.0f, Gdiplus::Color(240, 12, 12, 12));
            draw_text(g, title, ((float)W - t1) / 2.0f, 5.0f, f1,
                      Gdiplus::Color(255, 245, 245, 245), true);
            draw_text(g, hint, ((float)W - t2) / 2.0f, 24.0f, f2,
                      Gdiplus::Color(255, 200, 200, 200), false);
        }
    }

    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);
    HBITMAP hbmp = nullptr;
    bmp.GetHBITMAP(Gdiplus::Color(0, 0, 0, 0), &hbmp);
    HGDIOBJ old = SelectObject(mem, hbmp);
    POINT ptDst{ L, T }, ptSrc{ 0, 0 };
    SIZE sz{ W, H };
    BLENDFUNCTION bf{ AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    UpdateLayeredWindow(g_wnd, screen, &ptDst, &sz, mem, &ptSrc, 0, &bf, ULW_ALPHA);
    SelectObject(mem, old);
    DeleteObject(hbmp);
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
}

// ==================== 拖动逻辑 ====================

static double clamp_d(double v, double lo, double hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

// 按 base ROI 与归一化增量算出新 ROI（handle: -1 移动, 0..7 把手）
Roi apply_delta(const Roi& base, int handle, double dx, double dy) {
    Roi r = base;
    if (handle == -1) {
        double w = base.x1 - base.x0, h = base.y1 - base.y0;
        double nx0 = clamp_d(base.x0 + dx, 0.0, 1.0 - w);
        double ny0 = clamp_d(base.y0 + dy, 0.0, 1.0 - h);
        r.x0 = nx0; r.y0 = ny0; r.x1 = nx0 + w; r.y1 = ny0 + h;
    } else {
        switch (handle) {
            case 0: r.x0 = clamp_d(base.x0 + dx, 0.0, base.x1 - kMinSpan);
                    r.y0 = clamp_d(base.y0 + dy, 0.0, base.y1 - kMinSpan); break;
            case 1: r.y0 = clamp_d(base.y0 + dy, 0.0, base.y1 - kMinSpan); break;
            case 2: r.x1 = clamp_d(base.x1 + dx, base.x0 + kMinSpan, 1.0);
                    r.y0 = clamp_d(base.y0 + dy, 0.0, base.y1 - kMinSpan); break;
            case 3: r.x1 = clamp_d(base.x1 + dx, base.x0 + kMinSpan, 1.0); break;
            case 4: r.x1 = clamp_d(base.x1 + dx, base.x0 + kMinSpan, 1.0);
                    r.y1 = clamp_d(base.y1 + dy, base.y0 + kMinSpan, 1.0); break;
            case 5: r.y1 = clamp_d(base.y1 + dy, base.y0 + kMinSpan, 1.0); break;
            case 6: r.x0 = clamp_d(base.x0 + dx, 0.0, base.x1 - kMinSpan);
                    r.y1 = clamp_d(base.y1 + dy, base.y0 + kMinSpan, 1.0); break;
            case 7: r.x0 = clamp_d(base.x0 + dx, 0.0, base.x1 - kMinSpan); break;
            default: return base;
        }
    }
    return r;
}

// 调用方持有 g_state_mu
void set_roi_locked(const std::string& key, const Roi& r) {
    auto it = g_roi.find(key);
    if (it == g_roi.end()) return;
    if (r.x0 == it->second.x0 && r.y0 == it->second.y0 &&
        r.x1 == it->second.x1 && r.y1 == it->second.y1) return;
    it->second = r;
    g_edited = true;
    g_edit_seq++;
    g_dirty = true;
}

Hit hit_test(int px, int py) {
    Hit h;
    int W, H;
    std::map<std::string, Roi> roi;
    {
        std::lock_guard<std::mutex> lk(g_state_mu);
        W = g_W; H = g_H; roi = g_roi;
    }
    if (W <= 0 || H <= 0) return h;

    // 把手优先（避免与框内移动冲突）
    for (const auto& nm : roi_keys()) {
        auto it = roi.find(nm);
        if (it == roi.end()) continue;
        float x0 = (float)(it->second.x0 * W), y0 = (float)(it->second.y0 * H);
        float x1 = (float)(it->second.x1 * W), y1 = (float)(it->second.y1 * H);
        if (x1 <= x0 || y1 <= y0) continue;
        float pts[8][2];
        handle_points(x0, y0, x1, y1, pts);
        for (int i = 0; i < 8; i++) {
            if (std::fabs(px - pts[i][0]) <= kHandleHit && std::fabs(py - pts[i][1]) <= kHandleHit) {
                h.any = true; h.key = nm; h.handle = i; return h;
            }
        }
    }
    // 顶部提示胶囊空白区：点中不触发拖动（把手已在上面优先命中，两侧保持穿透）
    if (py >= 0 && py <= kTipH && px >= g_tip_x - 4 && px <= g_tip_x + g_tip_w + 4)
    { h.any = true; h.handle = -3; return h; }

    // 框内 → 整体移动（选面积最小、即最上层命中的框）
    double best = 1e300;
    for (const auto& nm : roi_keys()) {
        auto it = roi.find(nm);
        if (it == roi.end()) continue;
        float x0 = (float)(it->second.x0 * W), y0 = (float)(it->second.y0 * H);
        float x1 = (float)(it->second.x1 * W), y1 = (float)(it->second.y1 * H);
        if (x1 <= x0 || y1 <= y0) continue;
        if (px >= x0 - 4 && px <= x1 + 4 && py >= y0 - 4 && py <= y1 + 4) {
            double area = (double)(x1 - x0) * (y1 - y0);
            if (area < best) { best = area; h.any = true; h.key = nm; h.handle = -1; }
        }
    }
    return h;
}

void begin_drag(const Hit& hit, double px, double py) {
    if (!hit.any || hit.handle == -3 || hit.handle < -1 || hit.handle > 7) return;
    std::lock_guard<std::mutex> lk(g_state_mu);
    auto it = g_roi.find(hit.key);
    if (it == g_roi.end()) return;
    g_dragging = true;
    g_drag_key = hit.key;
    g_drag_handle = hit.handle;
    g_drag_base = it->second;
    g_drag_px = px;
    g_drag_py = py;
}

void move_drag(double px, double py) {
    if (!g_dragging) return;
    int W, H;
    {
        std::lock_guard<std::mutex> lk(g_state_mu);
        W = g_W; H = g_H;
    }
    if (W <= 0 || H <= 0) return;
    double dx = (px - g_drag_px) / (double)W;
    double dy = (py - g_drag_py) / (double)H;
    Roi r = apply_delta(g_drag_base, g_drag_handle, dx, dy);
    {
        std::lock_guard<std::mutex> lk(g_state_mu);
        set_roi_locked(g_drag_key, r);
    }
    // 拖动即时重绘（worker 线程，窗口线程亲和）
    paint();
}

void end_drag() {
    g_dragging = false;
    g_drag_key.clear();
    g_drag_handle = -2;
}

LRESULT CALLBACK ov_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_LBUTTONDOWN: {
            int px = (int)(short)LOWORD(lp), py = (int)(short)HIWORD(lp);
            Hit hit = hit_test(px, py);
            if (hit.any && hit.handle != -3) {
                begin_drag(hit, px, py);
                if (g_dragging) SetCapture(h);
            }
            return 0;
        }
        case WM_MOUSEMOVE: {
            int px = (int)(short)LOWORD(lp), py = (int)(short)HIWORD(lp);
            if (g_dragging) { move_drag(px, py); }
            else {
                Hit hit = hit_test(px, py);
                LPCWSTR cur = IDC_ARROW;
                if (hit.handle == -1) cur = IDC_SIZEALL;
                else if (hit.handle == 0 || hit.handle == 4) cur = IDC_SIZENWSE;
                else if (hit.handle == 2 || hit.handle == 6) cur = IDC_SIZENESW;
                else if (hit.handle == 1 || hit.handle == 5) cur = IDC_SIZENS;
                else if (hit.handle == 3 || hit.handle == 7) cur = IDC_SIZEWE;
                SetCursor(LoadCursorW(nullptr, cur));
            }
            return 0;
        }
        case WM_LBUTTONUP:
            if (g_dragging) { end_drag(); ReleaseCapture(); }
            return 0;
        case WM_CAPTURECHANGED:
            end_drag();
            return 0;
        default:
            return DefWindowProcW(h, msg, wp, lp);
    }
}

} // namespace

void start(HWND game, const std::map<std::string, Roi>& roi) {
    stop();
    if (!game) return;
    int L = 0, T = 0, W = 0, H = 0;
    if (!client_rect_screen(game, L, T, W, H) || W <= 0 || H <= 0) return;
    gdiplus_init();
    ensure_class();
    {
        std::lock_guard<std::mutex> lk(g_state_mu);
        g_game = game;
        g_roi = roi;
        g_L = L; g_T = T; g_W = W; g_H = H;
        g_edited = false;
        g_edit_seq = 0;
    }
    end_drag();
    // 注意：不能带 WS_EX_TRANSPARENT，否则 alpha=0 命中测试被忽略、鼠标无法命中把手
    g_wnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_NOACTIVATE,
                            kClass, L"", WS_POPUP, L, T, W, H,
                            nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!g_wnd) {
        std::lock_guard<std::mutex> lk(g_state_mu);
        g_game = nullptr;
        return;
    }
    ShowWindow(g_wnd, SW_SHOWNOACTIVATE);
    g_dirty = false;
    paint();
}

void update(const std::map<std::string, Roi>& roi) {
    {
        std::lock_guard<std::mutex> lk(g_state_mu);
        g_roi = roi;
        g_edited = false;
        g_edit_seq = 0;
    }
    end_drag();
    g_dirty = true;   // 由 tick()（UI 定时器 ~10Hz）统一重绘
}

void tick() {
    if (!g_wnd || !g_game) return;
    if (!is_window(g_game) || IsIconic(g_game) || !IsWindowVisible(g_game)) {
        if (IsWindowVisible(g_wnd)) ShowWindow(g_wnd, SW_HIDE);
        return;
    }
    int L = 0, T = 0, W = 0, H = 0;
    if (!client_rect_screen(g_game, L, T, W, H) || W <= 0 || H <= 0) return;
    bool moved = false;
    {
        std::lock_guard<std::mutex> lk(g_state_mu);
        if (L != g_L || T != g_T || W != g_W || H != g_H) {
            g_L = L; g_T = T; g_W = W; g_H = H;
            g_dirty = true;
            moved = true;
        }
    }
    if (moved) SetWindowPos(g_wnd, HWND_TOPMOST, L, T, W, H, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    if (g_dirty) {
        g_dirty = false;
        paint();
        if (!IsWindowVisible(g_wnd)) ShowWindow(g_wnd, SW_SHOWNOACTIVATE);
    } else if (!IsWindowVisible(g_wnd)) {
        ShowWindow(g_wnd, SW_SHOWNOACTIVATE);
    }
}

void stop() {
    if (g_wnd) {
        DestroyWindow(g_wnd);
        g_wnd = nullptr;
    }
    end_drag();
    std::lock_guard<std::mutex> lk(g_state_mu);
    g_game = nullptr;
    g_roi.clear();
    g_dirty = false;
    g_edited = false;
    g_edit_seq = 0;
}

bool active() { return g_wnd != nullptr; }

Snapshot snapshot() {
    Snapshot s;
    std::lock_guard<std::mutex> lk(g_state_mu);
    s.active = (g_wnd != nullptr);
    s.width = g_W;
    s.height = g_H;
    s.edited = g_edited;
    s.edit_seq = g_edit_seq;
    s.roi = g_roi;
    return s;
}

bool apply_drag(const std::string& key, int handle, double dx, double dy) {
    bool changed = false;
    {
        std::lock_guard<std::mutex> lk(g_state_mu);
        auto it = g_roi.find(key);
        if (it != g_roi.end()) {
            Roi before = it->second;
            Roi r = apply_delta(before, handle, dx, dy);
            set_roi_locked(key, r);
            changed = (r.x0 != before.x0 || r.y0 != before.y0 ||
                       r.x1 != before.x1 || r.y1 != before.y1);
        }
    }
    if (changed) {
        // 由 worker 的 tick() 重绘（apply_drag 可能在 HTTP 线程调用，不能直接 paint）
    }
    return changed;
}

} // namespace roi_overlay
