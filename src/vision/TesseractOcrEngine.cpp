#include "vision/TesseractOcrEngine.hpp"

#include <algorithm>
#include <cctype>
#include <memory>

#include <opencv2/imgproc.hpp>
#include <tesseract/baseapi.h>

#include "core/Logger.hpp"

namespace tgbot {

TesseractOcrEngine::TesseractOcrEngine()
    : api_(std::make_unique<tesseract::TessBaseAPI>()) {}

TesseractOcrEngine::~TesseractOcrEngine() {
    if (api_) {
        api_->End();
    }
}

bool TesseractOcrEngine::init(const std::string& tessdataDir, const std::string& lang) {
    if (!api_) {
        return false;
    }
    const char* dataPath = tessdataDir.empty() ? nullptr : tessdataDir.c_str();
    if (api_->Init(dataPath, lang.c_str()) != 0) {
        Logger::instance().warn("Falha ao inicializar Tesseract (tessdata='" + tessdataDir + "').");
        initialized_ = false;
        return false;
    }
    api_->SetPageSegMode(tesseract::PSM_SINGLE_LINE);
    initialized_ = true;
    Logger::instance().info("TesseractOcrEngine inicializado (" + lang + ").");
    return true;
}

OcrResult TesseractOcrEngine::readText(const cv::Mat& frame,
                                       const cv::Rect& roi,
                                       const std::string& whitelist) {
    if (!initialized_ || frame.empty()) {
        return {};
    }

    const cv::Rect frameBounds(0, 0, frame.cols, frame.rows);
    const cv::Rect safeRoi = (roi.width > 0 && roi.height > 0)
                                 ? (roi & frameBounds)
                                 : frameBounds;
    if (safeRoi.empty()) {
        return {};
    }

    cv::Mat gray;
    cv::cvtColor(frame(safeRoi), gray, cv::COLOR_BGR2GRAY);
    if (gray.rows < 120) {
        const double scale = (gray.rows < 45) ? 3.0 : 2.0;
        cv::resize(gray, gray, cv::Size(), scale, scale, cv::INTER_CUBIC);
    }

    cv::Mat bin;
    cv::threshold(gray, bin, 0, 255, cv::THRESH_BINARY | cv::THRESH_OTSU);
    if (cv::mean(bin)[0] < 127.0) {
        cv::bitwise_not(bin, bin);
    }
    cv::copyMakeBorder(bin, bin, 12, 12, 12, 12, cv::BORDER_CONSTANT, cv::Scalar(255));

    return readTextPreprocessed(bin, whitelist);
}

OcrResult TesseractOcrEngine::readTextPreprocessed(const cv::Mat& preprocessedGray,
                                                   const std::string& whitelist) {
    if (!initialized_ || preprocessedGray.empty() || preprocessedGray.type() != CV_8UC1) {
        return {};
    }

    api_->SetVariable("tessedit_char_whitelist", whitelist.c_str());
    api_->SetImage(
        preprocessedGray.data,
        preprocessedGray.cols,
        preprocessedGray.rows,
        1,
        static_cast<int>(preprocessedGray.step));
    api_->SetSourceResolution(300);

    std::unique_ptr<char[]> rawText(api_->GetUTF8Text());
    if (!rawText) {
        return {};
    }

    std::string text(rawText.get());
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) {
        text.pop_back();
    }
    const auto firstNonSpace = std::find_if_not(text.begin(), text.end(), [](unsigned char c) {
        return std::isspace(c) != 0;
    });
    text.erase(text.begin(), firstNonSpace);

    OcrResult res;
    res.ok = !text.empty();
    res.text = std::move(text);
    res.confidence = static_cast<double>(api_->MeanTextConf()) / 100.0;

    Logger::instance().debug("OCR -> '" + res.text + "' (conf=" + std::to_string(res.confidence) + ")");
    return res;
}

OcrResult TesseractOcrEngine::readTextPreprocessedBlock(const cv::Mat& preprocessedGray,
                                                        const std::string& whitelist) {
    if (!initialized_ || preprocessedGray.empty() || preprocessedGray.type() != CV_8UC1) {
        return {};
    }
    api_->SetPageSegMode(tesseract::PSM_SINGLE_BLOCK);
    const OcrResult res = readTextPreprocessed(preprocessedGray, whitelist);
    api_->SetPageSegMode(tesseract::PSM_SINGLE_LINE);
    return res;
}

}
