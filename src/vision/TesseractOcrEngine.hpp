#pragma once

#include <memory>
#include <string>

#include "vision/IOcrEngine.hpp"

namespace tesseract {
class TessBaseAPI;
}

namespace tgbot {

class TesseractOcrEngine final : public IOcrEngine {
public:
    TesseractOcrEngine();
    ~TesseractOcrEngine() override;

    TesseractOcrEngine(const TesseractOcrEngine&) = delete;
    TesseractOcrEngine& operator=(const TesseractOcrEngine&) = delete;

    bool init(const std::string& tessdataDir = "assets/tessdata",
              const std::string& lang = "eng");

    OcrResult readText(const cv::Mat& frame,
                       const cv::Rect& roi,
                       const std::string& whitelist = "") override;

    OcrResult readTextPreprocessed(const cv::Mat& preprocessedGray,
                                   const std::string& whitelist = "") override;

    OcrResult readTextPreprocessedBlock(const cv::Mat& preprocessedGray,
                                        const std::string& whitelist = "") override;

private:
    std::unique_ptr<tesseract::TessBaseAPI> api_;
    bool initialized_ = false;
};

}
