#pragma once

#include <string>

#include <opencv2/core/mat.hpp>
#include <opencv2/core/types.hpp>

namespace tgbot {

struct OcrResult {
    bool ok = false;
    std::string text;
    double confidence = 0.0;
};

class IOcrEngine {
public:
    virtual ~IOcrEngine() = default;

    virtual OcrResult readText(const cv::Mat& frame,
                               const cv::Rect& roi,
                               const std::string& whitelist = "") = 0;

    virtual OcrResult readTextPreprocessed(const cv::Mat& preprocessedGray,
                                           const std::string& whitelist = "") = 0;

    virtual OcrResult readTextPreprocessedBlock(const cv::Mat& preprocessedGray,
                                                const std::string& whitelist = "") {
        return readTextPreprocessed(preprocessedGray, whitelist);
    }
};

}
