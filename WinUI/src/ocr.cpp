#include "ocr.h"
#include "common.h"
#include <onnxruntime_cxx_api.h>
#include <array>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <algorithm>
#include <numeric>

namespace {

struct Pt { double x = 0, y = 0; };

inline double pdist(const Pt& a, const Pt& b) {
    double dx = a.x - b.x, dy = a.y - b.y;
    return std::sqrt(dx * dx + dy * dy);
}

inline int round32(int v) { return (int)py_round(v / 32.0) * 32; }

// ---------------- geometry ----------------

std::vector<Pt> convex_hull(std::vector<Pt> pts) {
    size_t n = pts.size();
    if (n <= 1) return pts;
    std::sort(pts.begin(), pts.end(), [](const Pt& a, const Pt& b) {
        if (a.x != b.x) return a.x < b.x;
        return a.y < b.y;
    });
    std::vector<Pt> h(2 * n);
    int k = 0;
    auto cross = [](const Pt& o, const Pt& a, const Pt& b) {
        return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x);
    };
    for (size_t i = 0; i < n; i++) {
        while (k >= 2 && cross(h[k - 2], h[k - 1], pts[i]) <= 0) k--;
        h[k++] = pts[i];
    }
    for (int i = (int)n - 2, t = k + 1; i >= 0; i--) {
        while (k >= t && cross(h[k - 2], h[k - 1], pts[i]) <= 0) k--;
        h[k++] = pts[i];
    }
    h.resize(k > 0 ? k - 1 : 0);
    return h;
}

struct Obb {
    Pt c;
    double w = 0, h = 0;
    double ux = 1, uy = 0; // direction of 'w'
};

Obb min_area_rect(const std::vector<Pt>& pts) {
    Obb out;
    if (pts.empty()) return out;
    if (pts.size() == 1) { out.c = pts[0]; return out; }
    std::vector<Pt> hull = convex_hull(pts);
    if (hull.size() == 1) { out.c = hull[0]; return out; }
    if (hull.size() == 2) {
        Pt a = hull[0], b = hull[1];
        out.c = { (a.x + b.x) / 2, (a.y + b.y) / 2 };
        double dx = b.x - a.x, dy = b.y - a.y;
        double len = std::hypot(dx, dy);
        out.w = len; out.h = 0;
        if (len > 1e-12) { out.ux = dx / len; out.uy = dy / len; }
        return out;
    }
    double best_area = 1e300;
    Obb best;
    size_t n = hull.size();
    for (size_t i = 0; i < n; i++) {
        const Pt& p = hull[i];
        const Pt& q = hull[(i + 1) % n];
        double ex = q.x - p.x, ey = q.y - p.y;
        double len = std::hypot(ex, ey);
        if (len < 1e-12) continue;
        double ux = ex / len, uy = ey / len;
        double nx = -uy, ny = ux;
        double umin = 1e300, umax = -1e300, nmin = 1e300, nmax = -1e300;
        for (const auto& pt : hull) {
            double a = pt.x * ux + pt.y * uy;
            double b = pt.x * nx + pt.y * ny;
            if (a < umin) umin = a;
            if (a > umax) umax = a;
            if (b < nmin) nmin = b;
            if (b > nmax) nmax = b;
        }
        double area = (umax - umin) * (nmax - nmin);
        if (area < best_area) {
            best_area = area;
            double ca = (umin + umax) / 2, cb = (nmin + nmax) / 2;
            best.c = { ux * ca + nx * cb, uy * ca + ny * cb };
            best.w = umax - umin;
            best.h = nmax - nmin;
            best.ux = ux; best.uy = uy;
        }
    }
    return best;
}

void obb_corners(const Obb& r, Pt out[4]) {
    double vx = -r.uy, vy = r.ux;
    double hw = r.w / 2, hh = r.h / 2;
    // order of corners does not matter for callers
    out[0] = { r.c.x + r.ux * hw + vx * hh, r.c.y + r.uy * hw + vy * hh };
    out[1] = { r.c.x - r.ux * hw + vx * hh, r.c.y - r.uy * hw + vy * hh };
    out[2] = { r.c.x - r.ux * hw - vx * hh, r.c.y - r.uy * hw - vy * hh };
    out[3] = { r.c.x + r.ux * hw - vx * hh, r.c.y + r.uy * hw - vy * hh };
}

// sort by x, left pair and right pair each sorted by y -> [tl, tr, br, bl]
void order_clockwise(const Pt in[4], Pt out[4]) {
    Pt p[4] = { in[0], in[1], in[2], in[3] };
    std::stable_sort(p, p + 4, [](const Pt& a, const Pt& b) { return a.x < b.x; });
    Pt l0 = p[0], l1 = p[1];
    if (l0.y > l1.y) std::swap(l0, l1);
    Pt r0 = p[2], r1 = p[3];
    if (r0.y > r1.y) std::swap(r0, r1);
    // l0 = tl, l1 = bl, r0 = tr, r1 = br
    out[0] = l0; out[1] = r0; out[2] = r1; out[3] = l1;
}

bool point_in_poly(double px, double py, const int pts[4][2]) {
    bool inside = false;
    for (int i = 0, j = 3; i < 4; j = i++) {
        double xi = pts[i][0], yi = pts[i][1];
        double xj = pts[j][0], yj = pts[j][1];
        if (((yi > py) != (yj > py)) &&
            (px < (xj - xi) * (py - yi) / (yj - yi) + xi))
            inside = !inside;
    }
    return inside;
}

float box_score_fast(const float* pred, int pw, int ph, const Pt box[4]) {
    double minx = box[0].x, maxx = box[0].x, miny = box[0].y, maxy = box[0].y;
    for (int i = 1; i < 4; i++) {
        minx = std::min(minx, box[i].x); maxx = std::max(maxx, box[i].x);
        miny = std::min(miny, box[i].y); maxy = std::max(maxy, box[i].y);
    }
    int xmin = clamp_i((int)std::floor(minx), 0, pw - 1);
    int xmax = clamp_i((int)std::ceil(maxx), 0, pw - 1);
    int ymin = clamp_i((int)std::floor(miny), 0, ph - 1);
    int ymax = clamp_i((int)std::ceil(maxy), 0, ph - 1);
    int mw = xmax - xmin + 1, mh = ymax - ymin + 1;
    if (mw <= 0 || mh <= 0) return 0.f;
    int ipts[4][2];
    for (int k = 0; k < 4; k++) {
        // numpy astype(int32) truncates toward zero
        ipts[k][0] = (int)(box[k].x - xmin);
        ipts[k][1] = (int)(box[k].y - ymin);
    }
    double sum = 0;
    int cnt = 0;
    for (int y = 0; y < mh; y++) {
        const float* row = pred + (size_t)(ymin + y) * pw + xmin;
        for (int x = 0; x < mw; x++) {
            if (point_in_poly(x + 0.5, y + 0.5, ipts)) {
                sum += row[x];
                cnt++;
            }
        }
    }
    return cnt > 0 ? (float)(sum / cnt) : 0.f;
}

// ---------- perspective crop with bicubic sampling (BORDER_REPLICATE) ----------
inline double cubic_w(double x, double a) {
    x = std::fabs(x);
    if (x <= 1.0) return (a + 2.0) * x * x * x - (a + 3.0) * x * x + 1.0;
    if (x < 2.0) return a * x * x * x - 5.0 * a * x * x + 8.0 * a * x - 4.0 * a;
    return 0.0;
}

inline int bidx(int i, int n) { return i < 0 ? 0 : (i >= n ? n - 1 : i); }

void sample_bicubic(const Image& img, double sx, double sy, uint8_t out[3]) {
    int ix = (int)std::floor(sx), iy = (int)std::floor(sy);
    double fx = sx - ix, fy = sy - iy;
    const double A = -0.75;
    double wx[4], wy[4];
    for (int k = 0; k < 4; k++) {
        wx[k] = cubic_w(fx - (k - 1), A);
        wy[k] = cubic_w(fy - (k - 1), A);
    }
    double acc[3] = { 0, 0, 0 };
    for (int ky = 0; ky < 4; ky++) {
        int yy = bidx(iy + ky - 1, img.h);
        const uint8_t* row = img.row(yy);
        for (int kx = 0; kx < 4; kx++) {
            int xx = bidx(ix + kx - 1, img.w);
            double w = wx[kx] * wy[ky];
            const uint8_t* p = row + (size_t)xx * 3;
            acc[0] += p[0] * w; acc[1] += p[1] * w; acc[2] += p[2] * w;
        }
    }
    for (int c = 0; c < 3; c++) out[c] = (uint8_t)clamp_i((int)std::lround(acc[c]), 0, 255);
}

bool solve8(double A[8][9], double x[8]) {
    for (int col = 0; col < 8; col++) {
        int piv = col;
        for (int r = col + 1; r < 8; r++) if (std::fabs(A[r][col]) > std::fabs(A[piv][col])) piv = r;
        if (std::fabs(A[piv][col]) < 1e-12) return false;
        if (piv != col) for (int c = col; c < 9; c++) std::swap(A[col][c], A[piv][c]);
        double d = A[col][col];
        for (int c = col; c < 9; c++) A[col][c] /= d;
        for (int r = 0; r < 8; r++) {
            if (r == col) continue;
            double f = A[r][col];
            if (f == 0) continue;
            for (int c = col; c < 9; c++) A[r][c] -= f * A[col][c];
        }
    }
    for (int i = 0; i < 8; i++) x[i] = A[i][8];
    return true;
}

Image warp_crop(const Image& img, const Pt pts[4], int cw, int ch) {
    Image out;
    if (img.empty() || cw <= 0 || ch <= 0) return out;
    double dst[4][2] = { { 0, 0 }, { (double)cw, 0 }, { (double)cw, (double)ch }, { 0, (double)ch } };
    double A[8][9] = {};
    for (int i = 0; i < 4; i++) {
        double X = dst[i][0], Y = dst[i][1];
        double x = pts[i].x, y = pts[i].y;
        // row 2i: aX+bY+c - gXx - hYx = x
        A[2 * i][0] = X; A[2 * i][1] = Y; A[2 * i][2] = 1;
        A[2 * i][6] = -X * x; A[2 * i][7] = -Y * x; A[2 * i][8] = x;
        // row 2i+1: dX+eY+f - gXy - hYy = y
        A[2 * i + 1][3] = X; A[2 * i + 1][4] = Y; A[2 * i + 1][5] = 1;
        A[2 * i + 1][6] = -X * y; A[2 * i + 1][7] = -Y * y; A[2 * i + 1][8] = y;
    }
    double h[8];
    if (!solve8(A, h)) return out;
    double a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], k = h[7];
    out.create(cw, ch);
    for (int y = 0; y < ch; y++) {
        uint8_t* row = out.row(y);
        for (int x = 0; x < cw; x++) {
            double den = g * x + k * y + 1.0;
            if (std::fabs(den) < 1e-12) den = 1e-12;
            double sx = (a * x + b * y + c) / den;
            double sy = (d * x + e * y + f) / den;
            sample_bicubic(img, sx, sy, row + (size_t)x * 3);
        }
    }
    return out;
}

struct Box {
    Pt p[4];
};

std::vector<Box> db_postprocess(const float* pred, int ph, int pw, int dest_w, int dest_h) {
    const float thresh = 0.3f;
    const float box_thresh = 0.5f;
    const double unclip_ratio = 1.6;
    const int min_size = 3;
    const int max_candidates = 1000;

    // 1. segmentation = pred > thresh, then dilate with 2x2 kernel [[1,1],[1,1]] anchor (1,1)
    std::vector<uint8_t> seg((size_t)ph * pw);
    for (size_t i = 0; i < seg.size(); i++) seg[i] = pred[i] > thresh ? 1 : 0;
    std::vector<uint8_t> mask((size_t)ph * pw, 0);
    for (int y = 0; y < ph; y++) {
        for (int x = 0; x < pw; x++) {
            uint8_t v = 0;
            if (seg[(size_t)y * pw + x]) v = 1;
            else if (x > 0 && seg[(size_t)y * pw + x - 1]) v = 1;
            else if (y > 0 && seg[(size_t)(y - 1) * pw + x]) v = 1;
            else if (x > 0 && y > 0 && seg[(size_t)(y - 1) * pw + x - 1]) v = 1;
            mask[(size_t)y * pw + x] = v;
        }
    }

    // 2. connected components (8-connectivity); collect pixel points per component
    std::vector<int32_t> labels((size_t)ph * pw, 0);
    std::vector<std::vector<Pt>> comps;
    std::vector<int> stackx, stacky;
    int label = 0;
    for (int y = 0; y < ph; y++) {
        for (int x = 0; x < pw; x++) {
            size_t idx = (size_t)y * pw + x;
            if (!mask[idx] || labels[idx]) continue;
            label++;
            if (label > max_candidates) break;
            std::vector<Pt> pts;
            stackx.clear(); stacky.clear();
            stackx.push_back(x); stacky.push_back(y);
            labels[idx] = label;
            while (!stackx.empty()) {
                int cx = stackx.back(); stackx.pop_back();
                int cy = stacky.back(); stacky.pop_back();
                pts.push_back({ (double)cx, (double)cy });
                for (int dy = -1; dy <= 1; dy++) {
                    for (int dx = -1; dx <= 1; dx++) {
                        if (!dx && !dy) continue;
                        int nx = cx + dx, ny = cy + dy;
                        if (nx < 0 || ny < 0 || nx >= pw || ny >= ph) continue;
                        size_t ni = (size_t)ny * pw + nx;
                        if (mask[ni] && !labels[ni]) {
                            labels[ni] = label;
                            stackx.push_back(nx); stacky.push_back(ny);
                        }
                    }
                }
            }
            comps.push_back(std::move(pts));
        }
        if (label > max_candidates) break;
    }

    // 3. per component: minAreaRect -> score -> unclip -> scale
    std::vector<Box> boxes;
    for (auto& pts : comps) {
        Obb r = min_area_rect(pts);
        double sside = std::min(r.w, r.h);
        if (sside < min_size) continue;
        Pt corners[4];
        obb_corners(r, corners);
        float score = box_score_fast(pred, pw, ph, corners);
        if (box_thresh > score) continue;

        // unclip: expand rectangle by distance = area * ratio / perimeter
        double perim = 2.0 * (r.w + r.h);
        if (perim <= 1e-9) continue;
        double d = (r.w * r.h) * unclip_ratio / perim;
        Obb r2 = r;
        r2.w = r.w + 2.0 * d;
        r2.h = r.h + 2.0 * d;
        if (std::min(r2.w, r2.h) < (double)(min_size + 2)) continue;
        Pt c2[4];
        obb_corners(r2, c2);
        Box b;
        for (int k = 0; k < 4; k++) {
            double nx = c2[k].x / pw * dest_w;
            double ny = c2[k].y / ph * dest_h;
            double rx = clamp_d(py_round(nx), 0.0, (double)dest_w);
            double ry = clamp_d(py_round(ny), 0.0, (double)dest_h);
            b.p[k] = { rx, ry };
        }
        boxes.push_back(b);
    }
    return boxes;
}

std::vector<Box> filter_det_boxes(const std::vector<Box>& in, int img_h, int img_w) {
    std::vector<Box> out;
    for (const auto& b : in) {
        Pt ob[4];
        order_clockwise(b.p, ob);
        for (int k = 0; k < 4; k++) {
            // np clip then int() cast
            double x = clamp_d(ob[k].x, 0.0, (double)(img_w - 1));
            double y = clamp_d(ob[k].y, 0.0, (double)(img_h - 1));
            ob[k].x = (double)(int)x;
            ob[k].y = (double)(int)y;
        }
        int rect_w = (int)pdist(ob[0], ob[1]);
        int rect_h = (int)pdist(ob[0], ob[3]);
        if (rect_w <= 3 || rect_h <= 3) continue;
        Box nb;
        for (int k = 0; k < 4; k++) nb.p[k] = ob[k];
        out.push_back(nb);
    }
    return out;
}

std::vector<Box> sort_boxes(std::vector<Box> boxes) {
    std::stable_sort(boxes.begin(), boxes.end(), [](const Box& a, const Box& b) {
        if (a.p[0].y != b.p[0].y) return a.p[0].y < b.p[0].y;
        return a.p[0].x < b.p[0].x;
    });
    int n = (int)boxes.size();
    for (int i = 0; i < n - 1; i++) {
        for (int j = i; j >= 0; j--) {
            if (std::fabs(boxes[j + 1].p[0].y - boxes[j].p[0].y) < 10 &&
                boxes[j + 1].p[0].x < boxes[j].p[0].x) {
                std::swap(boxes[j], boxes[j + 1]);
            } else break;
        }
    }
    return boxes;
}

} // namespace

// ============================ RapidOcr ============================

struct RapidOcr::Impl {
    Ort::Env env;
    Ort::SessionOptions opts;
    std::unique_ptr<Ort::Session> det;
    std::unique_ptr<Ort::Session> rec;
    std::string det_in, det_out, rec_in, rec_out;
    std::vector<std::string> chars;
    Ort::MemoryInfo mem;

    Impl()
        : env(ORT_LOGGING_LEVEL_ERROR, "autofish_ocr"),
          mem(Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault)) {}

    void init_opts() {
        opts.SetIntraOpNumThreads(4);
        opts.SetInterOpNumThreads(1);
        opts.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
        opts.SetLogSeverityLevel(4);
        opts.DisableCpuMemArena();
    }

    void run_det(const float* data, int H, int W, std::vector<float>& out, int& ph, int& pw) {
        std::array<int64_t, 4> shape = { 1, 3, H, W };
        Ort::Value input = Ort::Value::CreateTensor<float>(mem, (float*)data, (size_t)3 * H * W, shape.data(), 4);
        const char* in_names[] = { det_in.c_str() };
        const char* out_names[] = { det_out.c_str() };
        auto outputs = det->Run(Ort::RunOptions{ nullptr }, in_names, &input, 1, out_names, 1);
        auto info = outputs[0].GetTensorTypeAndShapeInfo();
        auto os = info.GetShape();
        if (os.size() < 4) throw std::runtime_error("det output rank < 4");
        ph = (int)os[2];
        pw = (int)os[3];
        size_t n = (size_t)ph * pw;
        const float* p = outputs[0].GetTensorData<float>();
        out.assign(p, p + n);
    }

    void run_rec(const float* data, int B, int H, int W, std::vector<float>& out, int& T, int& C) {
        std::array<int64_t, 4> shape = { B, 3, H, W };
        Ort::Value input = Ort::Value::CreateTensor<float>(mem, (float*)data, (size_t)B * 3 * H * W, shape.data(), 4);
        const char* in_names[] = { rec_in.c_str() };
        const char* out_names[] = { rec_out.c_str() };
        auto outputs = rec->Run(Ort::RunOptions{ nullptr }, in_names, &input, 1, out_names, 1);
        auto info = outputs[0].GetTensorTypeAndShapeInfo();
        auto os = info.GetShape();
        if (os.size() < 3) throw std::runtime_error("rec output rank < 3");
        T = (int)os[1];
        C = (int)os[2];
        size_t n = (size_t)B * T * C;
        const float* p = outputs[0].GetTensorData<float>();
        out.assign(p, p + n);
    }

    OcrResult run(const Image& in) {
        if (!det || !rec) throw std::runtime_error("OCR not loaded");
        OcrResult result;
        if (in.empty()) return result;
        const int raw_h = in.h, raw_w = in.w;
        double ratio_h = 1.0, ratio_w = 1.0;

        // ---- preprocess ----
        Image img = in;
        {
            int h = img.h, w = img.w;
            if (std::max(h, w) > 2000) {
                double ratio = 2000.0 / (double)std::max(h, w);
                int rh = round32((int)(h * ratio));
                int rw = round32((int)(w * ratio));
                if (rh <= 0 || rw <= 0) return result;
                img = resize_linear(img, rw, rh);
                ratio_h = (double)h / rh;
                ratio_w = (double)w / rw;
            }
            h = img.h; w = img.w;
            if (std::min(h, w) < 30) {
                double ratio = 30.0 / (double)std::min(h, w);
                int rh = round32((int)(h * ratio));
                int rw = round32((int)(w * ratio));
                if (rh <= 0 || rw <= 0) return result;
                img = resize_linear(img, rw, rh);
                ratio_h = (double)h / rh;
                ratio_w = (double)w / rw;
            }
        }

        // ---- maybe_add_letterbox ----
        int top_pad = 0, left_pad = 0;
        {
            bool use_limit_ratio = (double)img.w / (double)img.h > 8.0;
            if (img.h <= 30 || use_limit_ratio) {
                int new_h = std::max((int)((double)img.w / 8.0), 30) * 2;
                int padding_h = (int)(std::abs((double)(new_h - img.h)) / 2.0);
                img = pad_image(img, padding_h, padding_h, 0, 0);
                top_pad = padding_h;
            }
        }

        // ---- detector preprocess ----
        int m = std::max(img.h, img.w);
        int limit = m < 960 ? 960 : (m < 1500 ? 1500 : 2000);
        int dh = img.h, dw = img.w;
        double dratio = 1.0;
        if (m > limit) dratio = (double)limit / (double)(img.h > img.w ? img.h : img.w);
        int rh = round32((int)(dh * dratio));
        int rw = round32((int)(dw * dratio));
        if (rh <= 0 || rw <= 0) return result;
        Image small_img = resize_linear(img, rw, rh);
        std::vector<float> det_in_data((size_t)3 * rw * rh);
        size_t plane = (size_t)rw * rh;
        for (int y = 0; y < rh; y++) {
            const uint8_t* row = small_img.row(y);
            for (int x = 0; x < rw; x++) {
                size_t idx = (size_t)y * rw + x;
                for (int c = 0; c < 3; c++) {
                    float v = (float)row[x * 3 + c] / 255.0f;
                    det_in_data[(size_t)c * plane + idx] = (v - 0.5f) / 0.5f;
                }
            }
        }
        std::vector<float> pred;
        int ph = 0, pw = 0;
        run_det(det_in_data.data(), rh, rw, pred, ph, pw);

        // ---- DB postprocess ----
        auto boxes = db_postprocess(pred.data(), ph, pw, img.w, img.h);
        boxes = filter_det_boxes(boxes, img.h, img.w);
        if (boxes.empty()) return result;
        boxes = sort_boxes(boxes);

        // ---- crop ----
        std::vector<Image> crops;
        crops.reserve(boxes.size());
        for (const auto& b : boxes) {
            int cw = (int)std::max(pdist(b.p[0], b.p[1]), pdist(b.p[2], b.p[3]));
            int ch = (int)std::max(pdist(b.p[0], b.p[3]), pdist(b.p[1], b.p[2]));
            Image crop = warp_crop(img, b.p, cw, ch);
            if (!crop.empty() && (double)crop.h / (double)crop.w >= 1.5) crop = rot90_ccw(crop);
            crops.push_back(std::move(crop));
        }

        // ---- rec ----
        int n = (int)crops.size();
        std::vector<std::pair<std::string, float>> rec_res(n, { "", 0.0f });
        std::vector<int> order(n);
        std::iota(order.begin(), order.end(), 0);
        std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
            double ra = crops[a].empty() ? 1.0 : (double)crops[a].w / (double)crops[a].h;
            double rb = crops[b].empty() ? 1.0 : (double)crops[b].w / (double)crops[b].h;
            return ra < rb;
        });
        const int batch_num = 6;
        for (int beg = 0; beg < n; beg += batch_num) {
            int end = std::min(n, beg + batch_num);
            double max_wh_ratio = 320.0 / 48.0;
            for (int ino = beg; ino < end; ino++) {
                const Image& c = crops[order[ino]];
                if (c.empty()) continue;
                double whr = (double)c.w / (double)c.h;
                if (whr > max_wh_ratio) max_wh_ratio = whr;
            }
            int imgW = (int)(48.0 * max_wh_ratio);
            if (imgW <= 0) continue;
            int B = end - beg;
            std::vector<float> batch((size_t)B * 3 * 48 * imgW, 0.0f);
            for (int b = 0; b < B; b++) {
                const Image& c = crops[order[beg + b]];
                if (c.empty()) continue;
                double ratio = (double)c.w / (double)c.h;
                double cw_ceil = std::ceil(48.0 * ratio);
                int resized_w = (cw_ceil > (double)imgW) ? imgW : (int)cw_ceil;
                if (resized_w < 1) resized_w = 1;
                Image rs = resize_linear(c, resized_w, 48);
                for (int y = 0; y < 48; y++) {
                    const uint8_t* row = rs.row(y);
                    for (int x = 0; x < resized_w; x++) {
                        for (int cc = 0; cc < 3; cc++) {
                            float v = (float)row[x * 3 + cc] / 255.0f;
                            batch[((size_t)(b * 3 + cc) * 48 + y) * imgW + x] = (v - 0.5f) / 0.5f;
                        }
                    }
                }
            }
            std::vector<float> out;
            int T = 0, C = 0;
            run_rec(batch.data(), B, 48, imgW, out, T, C);
            for (int b = 0; b < B; b++) {
                const float* base = out.data() + (size_t)b * T * C;
                std::string text;
                int prev = -1;
                double conf_sum = 0;
                int conf_cnt = 0;
                for (int t = 0; t < T; t++) {
                    const float* p = base + (size_t)t * C;
                    int best = 0;
                    float bp = p[0];
                    for (int c = 1; c < C; c++) {
                        if (p[c] > bp) { bp = p[c]; best = c; }
                    }
                    int idx = best;
                    if (t == 0 || idx != prev) {
                        if (idx != 0) {
                            if (idx >= 0 && idx < (int)chars.size()) text += chars[idx];
                            else text += " ";
                            conf_sum += bp;
                            conf_cnt++;
                        }
                    }
                    prev = idx;
                }
                float conf = conf_cnt > 0 ? (float)(conf_sum / conf_cnt) : 0.0f;
                rec_res[order[beg + b]] = { text, conf };
            }
        }

        // ---- filter by score & map boxes back to original coordinates ----
        std::string joined;
        for (int i = 0; i < n; i++) {
            if (rec_res[i].second < 0.5f) continue;
            const auto& b = boxes[i];
            OcrItem item;
            item.text = rec_res[i].first;
            item.score = rec_res[i].second;
            for (int k = 0; k < 4; k++) {
                double x = b.p[k].x, y = b.p[k].y;
                y -= top_pad;
                x -= left_pad;
                x *= ratio_w;
                y *= ratio_h;
                if (x < 0) x = 0;
                if (y < 0) y = 0;
                if (x > raw_w) x = raw_w;
                if (y > raw_h) y = raw_h;
                item.box[k][0] = (float)x;
                item.box[k][1] = (float)y;
            }
            if (!joined.empty()) joined += " ";
            joined += item.text;
            result.items.push_back(item);
        }
        result.text = joined;
        return result;
    }
};

RapidOcr::RapidOcr() {}

RapidOcr::~RapidOcr() = default;

bool RapidOcr::load(const std::wstring& det_model, const std::wstring& rec_model, std::string* err) {
    try {
        impl_ = std::make_unique<Impl>();
        impl_->init_opts();
        impl_->det = std::make_unique<Ort::Session>(impl_->env, det_model.c_str(), impl_->opts);
        impl_->rec = std::make_unique<Ort::Session>(impl_->env, rec_model.c_str(), impl_->opts);
        Ort::AllocatorWithDefaultOptions alloc;
        {
            auto n = impl_->det->GetInputNameAllocated(0, alloc);
            impl_->det_in = n.get();
            auto o = impl_->det->GetOutputNameAllocated(0, alloc);
            impl_->det_out = o.get();
        }
        {
            auto n = impl_->rec->GetInputNameAllocated(0, alloc);
            impl_->rec_in = n.get();
            auto o = impl_->rec->GetOutputNameAllocated(0, alloc);
            impl_->rec_out = o.get();
        }
        // character dictionary from model metadata
        auto meta = impl_->rec->GetModelMetadata();
        auto val = meta.LookupCustomMetadataMapAllocated("character", alloc);
        if (!val.get()) {
            if (err) *err = "rec model metadata missing 'character'";
            return false;
        }
        std::string raw(val.get());
        std::vector<std::string> chars;
        // splitlines()
        size_t i = 0;
        while (i < raw.size()) {
            size_t j = i;
            while (j < raw.size() && raw[j] != '\n' && raw[j] != '\r') j++;
            chars.push_back(raw.substr(i, j - i));
            if (j < raw.size() && raw[j] == '\r' && j + 1 < raw.size() && raw[j + 1] == '\n') j += 2;
            else if (j < raw.size()) j += 1;
            i = j;
        }
        chars.push_back(" ");
        chars.insert(chars.begin(), "blank");
        impl_->chars = std::move(chars);
        loaded_ = true;
        return true;
    } catch (const std::exception& e) {
        if (err) *err = e.what();
        impl_.reset();
        loaded_ = false;
        return false;
    }
}

OcrResult RapidOcr::run(const Image& img) {
    if (!impl_) throw std::runtime_error("OCR not loaded");
    return impl_->run(img);
}
