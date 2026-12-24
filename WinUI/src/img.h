#pragma once
#include <windows.h>
#include <string>
#include <vector>
#include <cstdint>

// 8-bit 3-channel BGR image (same channel order as the Python/OpenCV code).
struct Image {
    int w = 0, h = 0;
    std::vector<uint8_t> bgr;
    bool empty() const { return w <= 0 || h <= 0 || bgr.empty(); }
    uint8_t* row(int y) { return bgr.data() + (size_t)y * w * 3; }
    const uint8_t* row(int y) const { return bgr.data() + (size_t)y * w * 3; }
    void create(int W, int H) { w = W; h = H; bgr.assign((size_t)W * H * 3, 0); }
};

void gdiplus_init();

Image load_image_bgr(const std::wstring& path);
bool save_image_png(const Image& img, const std::wstring& path);
Image grab_screen_rect(int x, int y, int w, int h);
Image make_sub(const Image& src, int x, int y, int w, int h); // crop (no clamp; caller ensures bounds)

Image resize_linear(const Image& src, int nw, int nh);
Image resize_area(const Image& src, int nw, int nh);
Image resize_cubic(const Image& src, int nw, int nh);

Image pad_image(const Image& src, int top, int bottom, int left, int right);
Image rot90_ccw(const Image& src);
Image hsv_from_bgr(const Image& src);
