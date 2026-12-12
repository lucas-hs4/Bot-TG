#include "vision/ScreenDetector.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

#include "core/Logger.hpp"

namespace tgbot {

namespace {

cv::Mat extractEdges(const cv::Mat& bgr) {
    cv::Mat gray;
    cv::cvtColor(bgr, gray, cv::COLOR_BGR2GRAY);
    cv::Mat blurred;
    cv::GaussianBlur(gray, blurred, cv::Size(3, 3), 0.0);
    cv::Mat edges;
    cv::Canny(blurred, edges, 60.0, 150.0);
    return edges;
}

}

bool ScreenDetector::loadTemplatesFromDir(const std::filesystem::path& rootDir) {
    templates_.clear();

    if (!std::filesystem::exists(rootDir)) {
        Logger::instance().warn("Diretorio de templates nao encontrado: " + rootDir.string());
        return false;
    }
    
    for (const auto& entry : std::filesystem::recursive_directory_iterator(rootDir)) {
        if (!entry.is_regular_file() || entry.path().extension() != ".png") {
            continue;
        }

        cv::Mat img = cv::imread(entry.path().string(), cv::IMREAD_UNCHANGED);
        if (img.empty()) {
            Logger::instance().warn("Falha ao carregar template PNG: " + entry.path().string());
            continue;
        }

        TemplateEntry templEntry;
        if (img.channels() == 4) {
            cv::cvtColor(img, templEntry.bgr, cv::COLOR_BGRA2BGR);
            cv::Mat alpha;
            cv::extractChannel(img, alpha, 3);
            cv::Mat mask;
            cv::threshold(alpha, mask, 127, 255, cv::THRESH_BINARY);

            const int nonZero = cv::countNonZero(mask);
            const int totalPixels = mask.rows * mask.cols;
            if (nonZero == 0) {
                Logger::instance().warn("Template PNG 100% transparente ignorado: " + entry.path().string());
                continue;
            }
            if (nonZero < totalPixels) {
                templEntry.mask = std::move(mask);
            }
        } else if (img.channels() == 1) {
            cv::cvtColor(img, templEntry.bgr, cv::COLOR_GRAY2BGR);
        } else {
            templEntry.bgr = std::move(img);
        }

        cv::Mat edges = extractEdges(templEntry.bgr);
        if (cv::countNonZero(edges) > 0) {
            templEntry.edges = std::move(edges);
        }

        const std::string key = std::filesystem::relative(entry.path(), rootDir).generic_string();
        templates_.emplace(key, std::move(templEntry));
    }

    Logger::instance().info("Templates carregados em cache RAM: " + std::to_string(templates_.size()));
    return true;
}

bool ScreenDetector::hasTemplate(const std::string& name) const {
    return templates_.find(name) != templates_.end();
}

std::vector<std::string> ScreenDetector::listTemplatesWithPrefix(const std::string& prefix) const {
    std::vector<std::string> keys;
    for (const auto& [k, _] : templates_) {
        if (k.rfind(prefix, 0) == 0) {
            keys.push_back(k);
        }
    }
    std::sort(keys.begin(), keys.end());
    return keys;
}

MatchResult ScreenDetector::findTemplate(const cv::Mat& frame,
                                         const std::string& templateName,
                                         double threshold,
                                         const cv::Rect& roi,
                                         bool useEdges) const {
    if (frame.empty()) {
        return {};
    }

    const auto it = templates_.find(templateName);
    if (it == templates_.end()) {
        Logger::instance().warn("Template nao encontrado no cache: " + templateName);
        return {};
    }

    const TemplateEntry& entry = it->second;
    const cv::Mat& templ = entry.bgr;
    if (useEdges && entry.edges.empty()) {
        return {};
    }
    const bool useMask = !entry.mask.empty();
    const cv::Rect frameBounds(0, 0, frame.cols, frame.rows);
    const cv::Rect safeRoi = (roi.width > 0 && roi.height > 0)
                                 ? (roi & frameBounds)
                                 : frameBounds;
    if (safeRoi.width < templ.cols || safeRoi.height < templ.rows) {
        return {};
    }

    const cv::Mat searchArea = frame(safeRoi);

    cv::Mat result;
    if (useEdges) {
        const cv::Mat searchEdges = extractEdges(searchArea);
        if (useMask) {
            cv::matchTemplate(searchEdges, entry.edges, result, cv::TM_CCOEFF_NORMED, entry.mask);
        } else {
            cv::matchTemplate(searchEdges, entry.edges, result, cv::TM_CCOEFF_NORMED);
        }
        cv::patchNaNs(result, 0.0);
    } else if (useMask) {
        cv::matchTemplate(searchArea, templ, result, cv::TM_CCOEFF_NORMED, entry.mask);
        cv::patchNaNs(result, 0.0);
    } else {
        cv::matchTemplate(searchArea, templ, result, cv::TM_CCOEFF_NORMED);
    }

    double maxVal = 0.0;
    cv::Point maxLoc;
    cv::minMaxLoc(result, nullptr, &maxVal, nullptr, &maxLoc);
    if (!std::isfinite(maxVal)) {
        maxVal = 0.0;
    }

    MatchResult match;
    match.confidence = maxVal;
    match.found = (maxVal >= threshold);
    match.box = cv::Rect(safeRoi.x + maxLoc.x, safeRoi.y + maxLoc.y, templ.cols, templ.rows);

    Logger::instance().debug("Match '" + templateName + "'" +
                             (useMask ? " [mask]" : "") +
                             (useEdges ? " [edges]" : "") +
                             " -> conf=" + std::to_string(match.confidence) +
                             " (th=" + std::to_string(threshold) + ")");
    return match;
}

MatchResult ScreenDetector::findRedAlert(const cv::Mat& frame, const cv::Rect& roi) const {
    if (frame.empty()) {
        return {};
    }

    const cv::Rect frameBounds(0, 0, frame.cols, frame.rows);
    const cv::Rect safeRoi = (roi.width > 0 && roi.height > 0)
                                 ? (roi & frameBounds)
                                 : frameBounds;
    if (safeRoi.empty()) {
        return {};
    }

    const cv::Mat searchArea = frame(safeRoi);
    cv::Mat hsv;
    cv::cvtColor(searchArea, hsv, cv::COLOR_BGR2HSV);

    cv::Mat maskLow;
    cv::Mat maskHigh;
    cv::Mat redMask;
    cv::inRange(hsv, cv::Scalar(0, 140, 140), cv::Scalar(10, 255, 255), maskLow);
    cv::inRange(hsv, cv::Scalar(170, 140, 140), cv::Scalar(180, 255, 255), maskHigh);
    cv::bitwise_or(maskLow, maskHigh, redMask);

    std::vector<std::vector<cv::Point>> contours;
    cv::findContours(redMask, contours, cv::RETR_EXTERNAL, cv::CHAIN_APPROX_SIMPLE);

    std::vector<cv::Rect> validBoxes;
    for (const auto& contour : contours) {
        const cv::Rect box = cv::boundingRect(contour);
        if (box.width < 12 || box.width > 34 || box.height < 12 || box.height > 34) {
            continue;
        }

        const double aspect = static_cast<double>(box.width) / static_cast<double>(box.height);
        if (aspect < 0.65 || aspect > 1.55) {
            continue;
        }

        if (cv::contourArea(contour) < 65.0) {
            continue;
        }

        const cv::Rect coreRect(
            box.x + box.width / 4,
            box.y + box.height / 6,
            std::max(1, box.width / 2),
            std::max(1, (box.height * 2) / 3)
        );
        const cv::Mat coreHsv = hsv(coreRect);
        cv::Mat whiteMask;
        cv::inRange(coreHsv, cv::Scalar(0, 0, 190), cv::Scalar(180, 70, 255), whiteMask);
        const double whiteRatio = static_cast<double>(cv::countNonZero(whiteMask)) /
                                  static_cast<double>(coreHsv.rows * coreHsv.cols);
        if (whiteRatio < 0.08 || whiteRatio > 0.65) {
            continue;
        }

        validBoxes.push_back(box);
    }

    if (validBoxes.empty()) {
        Logger::instance().debug("RedAlert candidatos=" + std::to_string(contours.size()) + " validos=0");
        return {};
    }

    std::sort(validBoxes.begin(), validBoxes.end(), [](const cv::Rect& a, const cv::Rect& b) {
        return (a.y != b.y) ? (a.y < b.y) : (a.x < b.x);
    });

    const cv::Rect& best = validBoxes.front();
    MatchResult match;
    match.found = true;
    match.confidence = 1.0;
    match.box = cv::Rect(safeRoi.x + best.x, safeRoi.y + best.y, best.width, best.height);

    Logger::instance().debug("RedAlert candidatos=" + std::to_string(contours.size()) +
                             " validos=" + std::to_string(validBoxes.size()) +
                             " box=(" + std::to_string(match.box.x) + "," +
                             std::to_string(match.box.y) + "," +
                             std::to_string(match.box.width) + "," +
                             std::to_string(match.box.height) + ")");
    return match;
}

double ScreenDetector::measureRegionLuma(const cv::Mat& frame,
                                         const cv::Rect& roi) const {
    if (frame.empty()) {
        return -1.0;
    }

    const cv::Rect frameBounds(0, 0, frame.cols, frame.rows);
    const cv::Rect safeRoi = (roi.width > 0 && roi.height > 0)
                                 ? (roi & frameBounds)
                                 : frameBounds;
    if (safeRoi.empty()) {
        return -1.0;
    }

    const cv::Scalar m = cv::mean(frame(safeRoi));
    return 0.114 * m[0] + 0.587 * m[1] + 0.299 * m[2];
}

double ScreenDetector::measureRegionSaturation(const cv::Mat& frame,
                                               const cv::Rect& roi) const {
    if (frame.empty()) {
        return -1.0;
    }

    const cv::Rect frameBounds(0, 0, frame.cols, frame.rows);
    const cv::Rect safeRoi = (roi.width > 0 && roi.height > 0)
                                 ? (roi & frameBounds)
                                 : frameBounds;
    if (safeRoi.empty()) {
        return -1.0;
    }

    cv::Mat hsv;
    cv::cvtColor(frame(safeRoi), hsv, cv::COLOR_BGR2HSV);
    return cv::mean(hsv)[1];
}

bool ScreenDetector::isRegionDimmed(const cv::Mat& frame,
                                    const cv::Rect& roi,
                                    double maxMeanLuma) const {
    const double luma = measureRegionLuma(frame, roi);
    if (luma < 0.0) {
        return false;
    }

    Logger::instance().debug("RegionDimmed luma=" + std::to_string(luma) +
                             " (max=" + std::to_string(maxMeanLuma) + ")");
    return luma <= maxMeanLuma;
}

}