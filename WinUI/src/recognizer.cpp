#include "recognizer.h"
#include "common.h"
#include <cmath>
#include <cstring>
#include <stdexcept>

std::string normalize_text(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    size_t i = 0;
    while (i < s.size()) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x80) {
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v') { i++; continue; }
            out += (char)c;
            i++;
            continue;
        }
        static const char* from[9] = {
            "\xEF\xBC\x8C", "\xEF\xBC\x9A", "\xEF\xBC\x81", "\xEF\xBC\x9F", "\xEF\xBC\x88",
            "\xEF\xBC\x89", "\xE3\x80\x90", "\xE3\x80\x91", "\xEF\xBC\x9B"
        };
        static const char to[9] = { ',', ':', '!', '?', '(', ')', '[', ']', ';' };
        bool done = false;
        if (i + 3 <= s.size()) {
            for (int m = 0; m < 9; m++) {
                if (memcmp(s.data() + i, from[m], 3) == 0) {
                    out += to[m];
                    i += 3;
                    done = true;
                    break;
                }
            }
        }
        if (done) continue;
        if (i + 3 <= s.size() && memcmp(s.data() + i, "\xE3\x80\x80", 3) == 0) { i += 3; continue; }
        if (i + 2 <= s.size() && memcmp(s.data() + i, "\xC2\xA0", 2) == 0) { i += 2; continue; }
        if (i + 3 <= s.size() && memcmp(s.data() + i, "\xE2\x80", 2) == 0) {
            unsigned char c2 = (unsigned char)s[i + 2];
            if ((c2 >= 0x80 && c2 <= 0x8A) || c2 == 0xA8 || c2 == 0xA9 || c2 == 0xAF) { i += 3; continue; }
        }
        if (i + 3 <= s.size() && memcmp(s.data() + i, "\xEF\xBB\xBF", 3) == 0) { i += 3; continue; }
        int len = 1;
        if ((c & 0xE0) == 0xC0) len = 2;
        else if ((c & 0xF0) == 0xE0) len = 3;
        else if ((c & 0xF8) == 0xF0) len = 4;
        if (i + len > s.size()) len = 1;
        out.append(s, i, len);
        i += len;
    }
    return out;
}

void roi_to_px(const Roi& roi, int w, int h, int ox, int oy, int& x0, int& y0, int& x1, int& y1) {
    x0 = (int)py_round(roi.x0 * w) - ox;
    y0 = (int)py_round(roi.y0 * h) - oy;
    x1 = (int)py_round(roi.x1 * w) - ox;
    y1 = (int)py_round(roi.y1 * h) - oy;
    int nx0 = std::max(0, std::min(x0, w - 1));
    int nx1 = std::max(x0 + 1, std::min(x1, w));
    int ny0 = std::max(0, std::min(y0, h - 1));
    int ny1 = std::max(y0 + 1, std::min(y1, h));
    x0 = nx0; x1 = nx1; y0 = ny0; y1 = ny1;
}

Recognizer::Recognizer(const std::map<std::string, std::vector<std::string>>& keywords) : keywords_(keywords) {}

void Recognizer::set_keywords(const std::map<std::string, std::vector<std::string>>& keywords) {
    std::lock_guard<std::recursive_mutex> g(kw_mu_);
    keywords_ = keywords;
}

std::vector<std::string> Recognizer::kws_of(const std::string& key) const {
    auto it = keywords_.find(key);
    if (it == keywords_.end()) return {};
    return it->second;
}

bool Recognizer::match_unlocked(const std::string& text, const std::string& key) const {
    auto kws = kws_of(key);
    std::string t = normalize_text(text);
    for (auto& k : kws) {
        if (k.empty()) continue;
        std::string nk = normalize_text(k);
        if (!nk.empty() && t.find(nk) != std::string::npos) return true;
    }
    return false;
}

bool Recognizer::match(const std::string& text, const std::string& key) const {
    std::lock_guard<std::recursive_mutex> g(kw_mu_);
    return match_unlocked(text, key);
}

bool Recognizer::looks_like_extend(const std::string& text) const {
    std::lock_guard<std::recursive_mutex> g(kw_mu_);
    std::string t = normalize_text(text);
    if (t.empty()) return false;
    static const char* SELF_UI_WORDS[] = {
        "打开日志文件夹", "延续次数", "保存设置", "检测到游戏窗口", "已发送测试通知",
        "开始脚本", "识别区域", "手机通知", "发送测试通知", "运行日志"
    };
    for (auto w : SELF_UI_WORDS) {
        std::string nw = normalize_text(w);
        if (!nw.empty() && t.find(nw) != std::string::npos) return false;
    }
    if (t.find("是否延长") != std::string::npos) return true;
    bool a = t.find("本局游戏") != std::string::npos;
    bool b = t.find("将在") != std::string::npos && t.find("延长") != std::string::npos && t.find("分钟") != std::string::npos;
    return a || b;
}

bool Recognizer::find_box_center(const std::vector<RecItem>& items,
                                 const std::vector<std::string>& kws, double& cx, double& cy) {
    bool found = false;
    std::string best_t;
    float best_pts[4][2] = {};
    for (const auto& it : items) {
        std::string t = normalize_text(it.text);
        for (const auto& k : kws) {
            if (k.empty()) continue;
            std::string nk = normalize_text(k);
            if (nk.empty()) continue;
            if (t.find(nk) != std::string::npos) {
                if (!found || t.size() < best_t.size()) {
                    found = true;
                    best_t = t;
                    memcpy(best_pts, it.pts, sizeof(best_pts));
                }
                break;
            }
        }
    }
    if (!found) return false;
    double sx = 0, sy = 0;
    for (int k = 0; k < 4; k++) { sx += best_pts[k][0]; sy += best_pts[k][1]; }
    cx = sx / 4.0;
    cy = sy / 4.0;
    return true;
}

std::string Recognizer::classify_hint(const std::string& text) const {
    std::string t = normalize_text(text);
    if (t.empty()) return "unknown";
    if (match(t, "hint_charge")) return "charge";
    if (match(t, "hint_reel")) return "reel";
    if (match(t, "hint_collect") && t.find("鱼竿") != std::string::npos) return "collect";
    if (match(t, "hint_casting")) return "casting";
    return "unknown";
}

void Recognizer::parse_fish(const std::string& text, std::string* name, std::string* weight) {
    if (name) name->clear();
    if (weight) weight->clear();
    std::string t = normalize_text(text);
    // 两种渔获横幅：普通「钓到了<鱼名>」与首次捕获「首次捕获:<鱼名>」
    size_t start = std::string::npos;
    size_t p = t.find("钓到了");
    if (p != std::string::npos) {
        start = p + std::string("钓到了").size();
    } else {
        p = t.find("首次捕获");
        if (p != std::string::npos) {
            start = p + std::string("首次捕获").size();
            // normalize_text 已将全角「：」转成半角 ':'
            if (start < t.size() && t[start] == ':') start++;
        }
    }
    if (start != std::string::npos && name && start < t.size()) {
        static const char* kws[] = { "标准", "非凡", "稀有", "史诗", "传奇", "重量", "千克" };
        size_t best_pos = std::string::npos;
        std::string best_kw;
        for (auto kw : kws) {
            size_t q = t.find(kw, start + 1);
            if (q != std::string::npos && (best_pos == std::string::npos || q < best_pos)) {
                best_pos = q;
                best_kw = kw;
            }
        }
        std::string nm;
        std::string quality;
        if (best_pos != std::string::npos) {
            nm = t.substr(start, best_pos - start);
            if (best_kw == "标准" || best_kw == "非凡" || best_kw == "稀有" || best_kw == "史诗" || best_kw == "传奇")
                quality = best_kw;
        } else {
            nm = t.substr(start);
        }
        if (!quality.empty()) *name = quality + " " + nm;
        else *name = nm;
        // 去掉 OCR 误识别的星标符号（★ / ☆）：鱼名只保留纯文字
        static const char* kMarks[] = { "\xE2\x98\x85", "\xE2\x98\x86" };
        for (const char* m : kMarks) {
            std::string mm(m);
            for (size_t pos = name->find(mm); pos != std::string::npos; pos = name->find(mm, pos))
                name->erase(pos, mm.size());
        }
    }
    if (weight) {
        size_t kp = t.find("千克");
        while (kp != std::string::npos) {
            size_t b = kp;
            while (b > 0 && t[b - 1] >= '0' && t[b - 1] <= '9') b--;
            if (b < kp) {
                size_t a = b;
                if (b > 0 && t[b - 1] == '.') {
                    size_t d = b - 1;
                    if (d > 0 && t[d - 1] >= '0' && t[d - 1] <= '9') {
                        size_t a2 = d;
                        while (a2 > 0 && t[a2 - 1] >= '0' && t[a2 - 1] <= '9') a2--;
                        a = a2;
                    }
                }
                *weight = t.substr(a, kp - a);
                break;
            }
            kp = t.find("千克", kp + 1);
        }
    }
}

void Recognizer::warmup() {
    try {
        std::lock_guard<std::mutex> g(engine_mu_);
        if (!engine_) engine_ = std::make_unique<RapidOcr>();
        if (!engine_->loaded()) {
            std::string err;
            std::wstring det = resource_path(L"models\\ch_PP-OCRv4_det_infer.onnx");
            std::wstring rec = resource_path(L"models\\ch_PP-OCRv4_rec_infer.onnx");
            if (!engine_->load(det, rec, &err)) engine_.reset();
        }
    } catch (...) {
    }
}

bool Recognizer::ready() const {
    return engine_ && engine_->loaded();
}

ExclaimResult Recognizer::detect_exclaim(const Image& crop, int fullW, int fullH, int ox, int oy) {
    ExclaimResult res;
    if (crop.empty()) return res;
    int H = fullH > 0 ? fullH : crop.h;
    int cw = crop.w, ch = crop.h;
    (void)fullW;
    Image hsv = hsv_from_bgr(crop);
    std::vector<uint8_t> mask((size_t)cw * ch);
    for (size_t i = 0; i < (size_t)cw * ch; i++) {
        int h = hsv.bgr[i * 3 + 0], s = hsv.bgr[i * 3 + 1], v = hsv.bgr[i * 3 + 2];
        mask[i] = (h >= 15 && h <= 33 && s >= 110 && s <= 255 && v >= 235 && v <= 255) ? 1 : 0;
    }
    int k = std::max(3, (int)py_round(H * 0.015) | 1);
    std::vector<uint8_t> m2((size_t)cw * ch, 0);
    int kh = k / 2;
    for (int y = 0; y < ch; y++) {
        for (int x = 0; x < cw; x++) {
            uint8_t any = 0;
            for (int ky = 0; ky < k; ky++) {
                int yy = y + ky - kh;
                if (yy < 0 || yy >= ch) continue;
                if (mask[(size_t)yy * cw + x]) { any = 1; break; }
            }
            m2[(size_t)y * cw + x] = any;
        }
    }
    // erode 3x3 (ignore outside)
    std::vector<uint8_t> er((size_t)cw * ch, 0);
    for (int y = 0; y < ch; y++) {
        for (int x = 0; x < cw; x++) {
            uint8_t v = 1;
            for (int dy = -1; dy <= 1 && v; dy++) {
                int yy = y + dy;
                if (yy < 0 || yy >= ch) continue;
                for (int dx = -1; dx <= 1; dx++) {
                    int xx = x + dx;
                    if (xx < 0 || xx >= cw) continue;
                    if (!m2[(size_t)yy * cw + xx]) { v = 0; break; }
                }
            }
            er[(size_t)y * cw + x] = v;
        }
    }
    // dilate 3x3 (outside = 0)
    std::vector<uint8_t> op((size_t)cw * ch, 0);
    for (int y = 0; y < ch; y++) {
        for (int x = 0; x < cw; x++) {
            uint8_t v = 0;
            for (int dy = -1; dy <= 1 && !v; dy++) {
                int yy = y + dy;
                if (yy < 0 || yy >= ch) continue;
                for (int dx = -1; dx <= 1; dx++) {
                    int xx = x + dx;
                    if (xx < 0 || xx >= cw) continue;
                    if (er[(size_t)yy * cw + xx]) { v = 1; break; }
                }
            }
            op[(size_t)y * cw + x] = v;
        }
    }
    // connected components with stats (8-connectivity)
    std::vector<int32_t> labels((size_t)cw * ch, 0);
    std::vector<int> sx, sy;
    bool has_best = false;
    int bx = 0, by = 0, bw = 0, bh = 0;
    int label = 0;
    for (int y = 0; y < ch; y++) {
        for (int x = 0; x < cw; x++) {
            size_t idx = (size_t)y * cw + x;
            if (!op[idx] || labels[idx]) continue;
            label++;
            sx.clear(); sy.clear();
            sx.push_back(x); sy.push_back(y);
            labels[idx] = label;
            int minx = x, maxx = x, miny = y, maxy = y, area = 0;
            while (!sx.empty()) {
                int cx0 = sx.back(); sx.pop_back();
                int cy0 = sy.back(); sy.pop_back();
                area++;
                if (cx0 < minx) minx = cx0;
                if (cx0 > maxx) maxx = cx0;
                if (cy0 < miny) miny = cy0;
                if (cy0 > maxy) maxy = cy0;
                for (int dy = -1; dy <= 1; dy++) {
                    for (int dx = -1; dx <= 1; dx++) {
                        if (!dx && !dy) continue;
                        int nx = cx0 + dx, ny = cy0 + dy;
                        if (nx < 0 || ny < 0 || nx >= cw || ny >= ch) continue;
                        size_t ni = (size_t)ny * cw + nx;
                        if (op[ni] && !labels[ni]) {
                            labels[ni] = label;
                            sx.push_back(nx); sy.push_back(ny);
                        }
                    }
                }
            }
            int w = maxx - minx + 1, h = maxy - miny + 1;
            // filter: h >= H*0.05, h >= 2.5*w, w <= 0.032*H, area >= 0.25*w*h
            if (h < H * 0.05) continue;
            if (h < 2.5 * w) continue;
            if (w > 0.032 * H) continue;
            if (area < 0.25 * w * h) continue;
            if (!has_best || h > bh) {
                has_best = true;
                bx = minx + ox; by = miny + oy; bw = w; bh = h;
            }
        }
    }
    if (has_best) {
        res.hit = true;
        res.x = bx; res.y = by; res.w = bw; res.h = bh;
    }
    return res;
}

OcrOut Recognizer::ocr(const Image& crop_in, int fullW, int fullH, int ox, int oy, int min_h_for_upscale) {
    (void)fullW; (void)fullH;
    double t0 = now_monotonic();
    OcrOut out;
    if (crop_in.empty()) return out;
    Image crop = crop_in;
    double scale = 1.0;
    if (crop.h < min_h_for_upscale) {
        scale = 2.0;
        int nw = (int)py_round(crop.w * 2.0), nh = (int)py_round(crop.h * 2.0);
        if (nw > 0 && nh > 0) crop = resize_cubic(crop, nw, nh);
    } else if (crop.h > 400) {
        scale = 0.75;
        int nw = (int)py_round(crop.w * 0.75), nh = (int)py_round(crop.h * 0.75);
        if (nw > 0 && nh > 0) crop = resize_area(crop, nw, nh);
    }
    OcrResult res;
    bool ok = false;
    try {
        std::lock_guard<std::mutex> g(engine_mu_);
        if (!engine_) engine_ = std::make_unique<RapidOcr>();
        if (!engine_->loaded()) {
            std::string err;
            std::wstring det = resource_path(L"models\\ch_PP-OCRv4_det_infer.onnx");
            std::wstring rec = resource_path(L"models\\ch_PP-OCRv4_rec_infer.onnx");
            if (!engine_->load(det, rec, &err)) engine_.reset();
            else ok = true;
        } else ok = true;
        if (ok) res = engine_->run(crop);
    } catch (...) {
        ok = false;
    }
    if (ok) {
        for (const auto& it : res.items) {
            RecItem ri;
            ri.text = it.text;
            ri.score = it.score;
            for (int k = 0; k < 4; k++) {
                ri.pts[k][0] = it.box[k][0] / (float)scale + (float)ox;
                ri.pts[k][1] = it.box[k][1] / (float)scale + (float)oy;
            }
            out.items.push_back(ri);
        }
    }
    out.ms = (now_monotonic() - t0) * 1000.0;
    last_ocr_ms = out.ms;
    std::string joined;
    for (size_t i = 0; i < out.items.size(); i++) {
        if (i) joined += " ";
        joined += out.items[i].text;
    }
    out.text = normalize_text(joined);
    return out;
}
