#pragma once
#include <string>
#include <vector>
#include <map>
#include <memory>
#include <mutex>
#include "img.h"
#include "ocr.h"
#include "config.h"

struct RecItem {
    std::string text;
    float pts[4][2] = {};
    float score = 0.0f;
};

struct OcrOut {
    std::string text;
    std::vector<RecItem> items;
    double ms = 0.0;
};

struct ExclaimResult {
    bool hit = false;
    int x = 0, y = 0, w = 0, h = 0; // bbox in full-frame coordinates
};

std::string normalize_text(const std::string& s);
void roi_to_px(const Roi& roi, int w, int h, int ox, int oy, int& x0, int& y0, int& x1, int& y1);

class Recognizer {
public:
    explicit Recognizer(const std::map<std::string, std::vector<std::string>>& keywords);

    void set_keywords(const std::map<std::string, std::vector<std::string>>& keywords);
    void warmup();
    bool ready() const;

    // frame / crop are already cropped to the ROI; (ox,oy) is the ROI origin in the full frame.
    ExclaimResult detect_exclaim(const Image& crop, int fullW, int fullH, int ox, int oy);
    OcrOut ocr(const Image& crop, int fullW, int fullH, int ox, int oy, int min_h_for_upscale = 80);

    bool match(const std::string& text, const std::string& key) const;
    bool looks_like_extend(const std::string& text) const;
    static bool find_box_center(const std::vector<RecItem>& items,
                                const std::vector<std::string>& kws, double& cx, double& cy);
    std::string classify_hint(const std::string& text) const;
    // v6.4: returns "(quality name)" as name; weight text without unit
    static void parse_fish(const std::string& text, std::string* name, std::string* weight);

    double last_ocr_ms = 0.0;
    double last_grab_ms = 0.0;

private:
    void ensure_engine_locked();
    bool match_unlocked(const std::string& text, const std::string& key) const;
    std::vector<std::string> kws_of(const std::string& key) const;

    mutable std::recursive_mutex kw_mu_;
    std::map<std::string, std::vector<std::string>> keywords_;
    std::mutex engine_mu_;
    std::unique_ptr<RapidOcr> engine_;
};
