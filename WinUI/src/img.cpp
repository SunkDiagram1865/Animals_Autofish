#include "img.h"
#include "common.h"
#include <gdiplus.h>
#include <cmath>
#include <mutex>

#pragma comment(lib, "gdiplus.lib")

static ULONG_PTR g_gdiplus_token = 0;
static std::once_flag g_gdiplus_once;

void gdiplus_init() {
    std::call_once(g_gdiplus_once, []() {
        Gdiplus::GdiplusStartupInput input;
        Gdiplus::GdiplusStartup(&g_gdiplus_token, &input, nullptr);
    });
}

Image load_image_bgr(const std::wstring& path) {
    gdiplus_init();
    Image out;
    Gdiplus::Bitmap bmp(path.c_str());
    if (bmp.GetLastStatus() != Gdiplus::Ok) return out;
    int w = (int)bmp.GetWidth(), h = (int)bmp.GetHeight();
    if (w <= 0 || h <= 0) return out;
    Gdiplus::Rect rect(0, 0, w, h);
    Gdiplus::BitmapData data{};
    if (bmp.LockBits(&rect, Gdiplus::ImageLockModeRead, PixelFormat32bppARGB, &data) != Gdiplus::Ok)
        return out;
    out.create(w, h);
    for (int y = 0; y < h; y++) {
        const uint8_t* src = (const uint8_t*)data.Scan0 + (size_t)y * data.Stride;
        uint8_t* dst = out.row(y);
        for (int x = 0; x < w; x++) {
            dst[x * 3 + 0] = src[x * 4 + 0];
            dst[x * 3 + 1] = src[x * 4 + 1];
            dst[x * 3 + 2] = src[x * 4 + 2];
        }
    }
    bmp.UnlockBits(&data);
    return out;
}

bool save_image_png(const Image& img, const std::wstring& path) {
    if (img.empty() || path.empty()) return false;
    gdiplus_init();
    Gdiplus::Bitmap bmp(img.w, img.h, PixelFormat32bppARGB);
    if (bmp.GetLastStatus() != Gdiplus::Ok) return false;
    Gdiplus::Rect rect(0, 0, img.w, img.h);
    Gdiplus::BitmapData data{};
    if (bmp.LockBits(&rect, Gdiplus::ImageLockModeWrite, PixelFormat32bppARGB, &data) != Gdiplus::Ok)
        return false;
    for (int y = 0; y < img.h; y++) {
        uint8_t* dst = (uint8_t*)data.Scan0 + (size_t)y * data.Stride;
        const uint8_t* src = img.row(y);
        for (int x = 0; x < img.w; x++) {
            dst[x * 4 + 0] = src[x * 3 + 0];
            dst[x * 4 + 1] = src[x * 3 + 1];
            dst[x * 4 + 2] = src[x * 3 + 2];
            dst[x * 4 + 3] = 255;
        }
    }
    bmp.UnlockBits(&data);
    static const GUID png_clsid = {
        0x557cf406, 0x1a04, 0x11d3, { 0x9a, 0x73, 0x00, 0x00, 0xf8, 0x1e, 0xf3, 0x2e }
    };
    return bmp.Save(path.c_str(), &png_clsid, nullptr) == Gdiplus::Ok;
}

Image grab_screen_rect(int x, int y, int w, int h) {
    Image out;
    if (w <= 0 || h <= 0) return out;
    HDC screen = GetDC(nullptr);
    if (!screen) return out;
    HDC mem = CreateCompatibleDC(screen);
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP dib = CreateDIBSection(mem, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dib || !bits) {
        if (dib) DeleteObject(dib);
        DeleteDC(mem);
        ReleaseDC(nullptr, screen);
        return out;
    }
    HGDIOBJ old = SelectObject(mem, dib);
    BOOL ok = BitBlt(mem, 0, 0, w, h, screen, x, y, SRCCOPY | CAPTUREBLT);
    if (ok) {
        out.create(w, h);
        const uint8_t* src = (const uint8_t*)bits;
        for (int yy = 0; yy < h; yy++) {
            const uint8_t* s = src + (size_t)yy * w * 4;
            uint8_t* d = out.row(yy);
            for (int xx = 0; xx < w; xx++) {
                d[xx * 3 + 0] = s[xx * 4 + 0];
                d[xx * 3 + 1] = s[xx * 4 + 1];
                d[xx * 3 + 2] = s[xx * 4 + 2];
            }
        }
    }
    SelectObject(mem, old);
    DeleteObject(dib);
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
    return out;
}

Image make_sub(const Image& src, int x, int y, int w, int h) {
    Image out;
    if (src.empty() || w <= 0 || h <= 0) return out;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > src.w) w = src.w - x;
    if (y + h > src.h) h = src.h - y;
    if (w <= 0 || h <= 0) return out;
    out.create(w, h);
    for (int yy = 0; yy < h; yy++) {
        memcpy(out.row(yy), src.row(y + yy) + (size_t)x * 3, (size_t)w * 3);
    }
    return out;
}

static inline int border_idx(int i, int n) {
    if (i < 0) return 0;
    if (i >= n) return n - 1;
    return i;
}

Image resize_linear(const Image& src, int nw, int nh) {
    Image out;
    if (src.empty() || nw <= 0 || nh <= 0) return out;
    out.create(nw, nh);
    double scale_x = (double)src.w / nw;
    double scale_y = (double)src.h / nh;
    std::vector<int> x0(nw), x1(nw);
    std::vector<float> fx(nw);
    for (int x = 0; x < nw; x++) {
        double sx = (x + 0.5) * scale_x - 0.5;
        int ix = (int)std::floor(sx);
        double f = sx - ix;
        if (ix < 0) { ix = 0; f = 0; }
        if (ix >= src.w - 1 && src.w > 1) { ix = src.w - 2; f = 1; }
        if (src.w == 1) { ix = 0; f = 0; }
        x0[x] = ix; x1[x] = std::min(ix + 1, src.w - 1); fx[x] = (float)f;
    }
    for (int y = 0; y < nh; y++) {
        double sy = (y + 0.5) * scale_y - 0.5;
        int iy = (int)std::floor(sy);
        double f = sy - iy;
        if (iy < 0) { iy = 0; f = 0; }
        if (iy >= src.h - 1 && src.h > 1) { iy = src.h - 2; f = 1; }
        if (src.h == 1) { iy = 0; f = 0; }
        int iy1 = std::min(iy + 1, src.h - 1);
        const uint8_t* r0 = src.row(iy);
        const uint8_t* r1 = src.row(iy1);
        uint8_t* d = out.row(y);
        float fy = (float)f;
        for (int x = 0; x < nw; x++) {
            const uint8_t* p00 = r0 + (size_t)x0[x] * 3;
            const uint8_t* p01 = r0 + (size_t)x1[x] * 3;
            const uint8_t* p10 = r1 + (size_t)x0[x] * 3;
            const uint8_t* p11 = r1 + (size_t)x1[x] * 3;
            float w00 = (1 - fx[x]) * (1 - fy), w01 = fx[x] * (1 - fy), w10 = (1 - fx[x]) * fy, w11 = fx[x] * fy;
            for (int c = 0; c < 3; c++) {
                float v = p00[c] * w00 + p01[c] * w01 + p10[c] * w10 + p11[c] * w11;
                d[x * 3 + c] = (uint8_t)clamp_i((int)std::lround(v), 0, 255);
            }
        }
    }
    return out;
}

// separable box average with fractional edge weights (approximation of INTER_AREA)
Image resize_area(const Image& src, int nw, int nh) {
    Image out;
    if (src.empty() || nw <= 0 || nh <= 0) return out;
    if (nw >= src.w && nh >= src.h) return resize_linear(src, nw, nh);
    // horizontal pass: src -> tmp (nw x src.h)
    Image tmp;
    tmp.create(nw, src.h);
    double sx = (double)src.w / nw;
    for (int y = 0; y < src.h; y++) {
        const uint8_t* s = src.row(y);
        uint8_t* d = tmp.row(y);
        for (int x = 0; x < nw; x++) {
            double a = x * sx, b = (x + 1) * sx;
            int i0 = (int)std::floor(a), i1 = (int)std::ceil(b);
            double acc[3] = { 0, 0, 0 }, wsum = 0;
            for (int i = i0; i < i1 && i < src.w; i++) {
                if (i < 0) continue;
                double lo = std::max(a, (double)i), hi = std::min(b, (double)(i + 1));
                double w = hi - lo;
                if (w <= 0) continue;
                wsum += w;
                for (int c = 0; c < 3; c++) acc[c] += s[i * 3 + c] * w;
            }
            if (wsum <= 0) wsum = 1;
            for (int c = 0; c < 3; c++) d[x * 3 + c] = (uint8_t)clamp_i((int)std::lround(acc[c] / wsum), 0, 255);
        }
    }
    // vertical pass: tmp -> out (nw x nh)
    out.create(nw, nh);
    double sy = (double)src.h / nh;
    for (int y = 0; y < nh; y++) {
        double a = y * sy, b = (y + 1) * sy;
        int j0 = (int)std::floor(a), j1 = (int)std::ceil(b);
        uint8_t* d = out.row(y);
        for (int x = 0; x < nw; x++) {
            double acc[3] = { 0, 0, 0 }, wsum = 0;
            for (int j = j0; j < j1 && j < src.h; j++) {
                if (j < 0) continue;
                double lo = std::max(a, (double)j), hi = std::min(b, (double)(j + 1));
                double w = hi - lo;
                if (w <= 0) continue;
                wsum += w;
                const uint8_t* p = tmp.row(j) + (size_t)x * 3;
                for (int c = 0; c < 3; c++) acc[c] += p[c] * w;
            }
            if (wsum <= 0) wsum = 1;
            for (int c = 0; c < 3; c++) d[x * 3 + c] = (uint8_t)clamp_i((int)std::lround(acc[c] / wsum), 0, 255);
        }
    }
    return out;
}

static inline double cubic_w(double x, double a) {
    x = std::fabs(x);
    if (x <= 1.0) return (a + 2.0) * x * x * x - (a + 3.0) * x * x + 1.0;
    if (x < 2.0) return a * x * x * x - 5.0 * a * x * x + 8.0 * a * x - 4.0 * a;
    return 0.0;
}

Image resize_cubic(const Image& src, int nw, int nh) {
    Image out;
    if (src.empty() || nw <= 0 || nh <= 0) return out;
    out.create(nw, nh);
    const double A = -0.75;
    double scale_x = (double)src.w / nw;
    double scale_y = (double)src.h / nh;
    for (int y = 0; y < nh; y++) {
        double sy = (y + 0.5) * scale_y - 0.5;
        int iy = (int)std::floor(sy);
        double fy = sy - iy;
        double wy[4];
        for (int k = 0; k < 4; k++) wy[k] = cubic_w(fy - (k - 1), A);
        uint8_t* d = out.row(y);
        for (int x = 0; x < nw; x++) {
            double sx = (x + 0.5) * scale_x - 0.5;
            int ix = (int)std::floor(sx);
            double fx = sx - ix;
            double wx[4];
            for (int k = 0; k < 4; k++) wx[k] = cubic_w(fx - (k - 1), A);
            double acc[3] = { 0, 0, 0 };
            double wsum = 0;
            for (int ky = 0; ky < 4; ky++) {
                int yy = border_idx(iy + ky - 1, src.h);
                const uint8_t* r = src.row(yy);
                for (int kx = 0; kx < 4; kx++) {
                    int xx = border_idx(ix + kx - 1, src.w);
                    double w = wx[kx] * wy[ky];
                    wsum += w;
                    for (int c = 0; c < 3; c++) acc[c] += r[xx * 3 + c] * w;
                }
            }
            if (std::fabs(wsum) < 1e-9) wsum = 1;
            for (int c = 0; c < 3; c++) d[x * 3 + c] = (uint8_t)clamp_i((int)std::lround(acc[c] / wsum), 0, 255);
        }
    }
    return out;
}

Image pad_image(const Image& src, int top, int bottom, int left, int right) {
    Image out;
    if (src.empty()) return out;
    int nw = src.w + left + right;
    int nh = src.h + top + bottom;
    out.create(nw, nh);
    for (int y = 0; y < src.h; y++) {
        memcpy(out.row(y + top) + (size_t)left * 3, src.row(y), (size_t)src.w * 3);
    }
    return out;
}

Image rot90_ccw(const Image& src) {
    Image out;
    if (src.empty()) return out;
    // np.rot90: dst has shape (src.w, src.h); dst[i][j] = src[j][src.w - 1 - i]
    out.create(src.h, src.w);
    for (int i = 0; i < src.w; i++) {         // dst row
        uint8_t* d = out.row(i);
        for (int j = 0; j < src.h; j++) {     // dst col
            const uint8_t* s = src.row(j) + (size_t)(src.w - 1 - i) * 3;
            d[j * 3 + 0] = s[0];
            d[j * 3 + 1] = s[1];
            d[j * 3 + 2] = s[2];
        }
    }
    return out;
}

Image hsv_from_bgr(const Image& src) {
    Image out;
    if (src.empty()) return out;
    out.create(src.w, src.h);
    for (int y = 0; y < src.h; y++) {
        const uint8_t* s = src.row(y);
        uint8_t* d = out.row(y);
        for (int x = 0; x < src.w; x++) {
            int b = s[x * 3 + 0], g = s[x * 3 + 1], r = s[x * 3 + 2];
            int vmax = std::max(r, std::max(g, b));
            int vmin = std::min(r, std::min(g, b));
            int diff = vmax - vmin;
            int v = vmax;
            int sat = (vmax == 0) ? 0 : (int)std::lround(255.0 * diff / vmax);
            int h = 0;
            if (diff != 0) {
                double hd;
                if (vmax == r) hd = (double)(g - b) / diff;
                else if (vmax == g) hd = 2.0 + (double)(b - r) / diff;
                else hd = 4.0 + (double)(r - g) / diff;
                hd *= 60.0;
                if (hd < 0) hd += 360.0;
                h = (int)std::lround(hd / 2.0);
                if (h >= 180) h -= 180;
            }
            d[x * 3 + 0] = (uint8_t)clamp_i(h, 0, 179);
            d[x * 3 + 1] = (uint8_t)clamp_i(sat, 0, 255);
            d[x * 3 + 2] = (uint8_t)clamp_i(v, 0, 255);
        }
    }
    return out;
}
