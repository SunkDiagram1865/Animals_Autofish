#pragma once
#include <string>
#include <vector>
#include <memory>
#include "img.h"

struct OcrItem {
    std::string text;
    float box[4][2] = {};   // 4 points in original image coordinates
    float score = 0.0f;
};

struct OcrResult {
    std::string text;             // joined raw texts (space separated)
    std::vector<OcrItem> items;   // text, 4-pt box, score
    double ms = 0.0;
};

// RapidOCR-compatible CPU engine (ch_PP-OCRv4 det + rec, no cls).
// All settings mirror rapidocr_onnxruntime with kwargs:
//   det_limit_type='max', use_cls=False, intra_op_num_threads=4
class RapidOcr {
public:
    RapidOcr();
    ~RapidOcr();

    bool load(const std::wstring& det_model, const std::wstring& rec_model, std::string* err = nullptr);
    bool loaded() const { return loaded_; }

    // Throws std::runtime_error on inference errors.
    OcrResult run(const Image& img);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    bool loaded_ = false;
};
