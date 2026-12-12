#include "vision/ImageUtils.hpp"

#include <algorithm>
#include <cmath>

#include <opencv2/imgproc.hpp>

namespace tgbot::img {

namespace {

bool isValidBgrFrame(const cv::Mat& frame) noexcept {
    return !frame.empty() && frame.type() == CV_8UC3;
}

cv::Mat maskFromHsvMat(const cv::Mat& hsv, const HsvRange& range) {
    cv::Mat mask;
    if (range.hMin <= range.hMax) {
        cv::inRange(
            hsv,
            cv::Scalar(range.hMin, range.sMin, range.vMin),
            cv::Scalar(range.hMax, range.sMax, range.vMax),
            mask);
    } else {
        cv::Mat maskHigh;
        cv::Mat maskLow;
        cv::inRange(
            hsv,
            cv::Scalar(range.hMin, range.sMin, range.vMin),
            cv::Scalar(180, range.sMax, range.vMax),
            maskHigh);
        cv::inRange(
            hsv,
            cv::Scalar(0, range.sMin, range.vMin),
            cv::Scalar(range.hMax, range.sMax, range.vMax),
            maskLow);
        cv::bitwise_or(maskHigh, maskLow, mask);
    }
    return mask;
}

}

cv::Rect clampRoi(const cv::Mat& frame, const cv::Rect& roi) {
    if (frame.empty()) {
        return {};
    }
    const cv::Rect bounds(0, 0, frame.cols, frame.rows);
    if (roi.width <= 0 || roi.height <= 0) {
        return bounds;
    }
    return roi & bounds;
}

cv::Mat createHsvMask(const cv::Mat& bgrRoi, const HsvRange& range) {
    if (!isValidBgrFrame(bgrRoi)) {
        return {};
    }
    cv::Mat hsv;
    cv::cvtColor(bgrRoi, hsv, cv::COLOR_BGR2HSV);
    return maskFromHsvMat(hsv, range);
}

cv::Mat createHsvMaskMulti(const cv::Mat& bgrRoi, const std::vector<HsvRange>& ranges) {
    if (!isValidBgrFrame(bgrRoi) || ranges.empty()) {
        return {};
    }
    cv::Mat hsv;
    cv::cvtColor(bgrRoi, hsv, cv::COLOR_BGR2HSV);

    cv::Mat combined = cv::Mat::zeros(hsv.size(), CV_8UC1);
    for (const auto& range : ranges) {
        const cv::Mat part = maskFromHsvMat(hsv, range);
        cv::bitwise_or(combined, part, combined);
    }
    return combined;
}

double computeMaskRatio(const cv::Mat& frame, const cv::Rect& roi, const HsvRange& range) {
    if (!isValidBgrFrame(frame)) {
        return -1.0;
    }
    const cv::Rect safeRoi = clampRoi(frame, roi);
    if (safeRoi.width <= 0 || safeRoi.height <= 0) {
        return -1.0;
    }
    const cv::Mat mask = createHsvMask(frame(safeRoi), range);
    if (mask.empty()) {
        return -1.0;
    }
    const double totalPixels = static_cast<double>(safeRoi.width) * static_cast<double>(safeRoi.height);
    return static_cast<double>(cv::countNonZero(mask)) / totalPixels;
}

double computeMaskRatioMulti(const cv::Mat& frame,
                             const cv::Rect& roi,
                             const std::vector<HsvRange>& ranges) {
    if (!isValidBgrFrame(frame) || ranges.empty()) {
        return -1.0;
    }
    const cv::Rect safeRoi = clampRoi(frame, roi);
    if (safeRoi.width <= 0 || safeRoi.height <= 0) {
        return -1.0;
    }
    const cv::Mat mask = createHsvMaskMulti(frame(safeRoi), ranges);
    if (mask.empty()) {
        return -1.0;
    }
    const double totalPixels = static_cast<double>(safeRoi.width) * static_cast<double>(safeRoi.height);
    return static_cast<double>(cv::countNonZero(mask)) / totalPixels;
}

cv::Scalar measureMeanHsv(const cv::Mat& frame, const cv::Rect& roi) {
    if (!isValidBgrFrame(frame)) {
        return cv::Scalar(-1.0, -1.0, -1.0);
    }
    const cv::Rect safeRoi = clampRoi(frame, roi);
    if (safeRoi.width <= 0 || safeRoi.height <= 0) {
        return cv::Scalar(-1.0, -1.0, -1.0);
    }
    cv::Mat hsv;
    cv::cvtColor(frame(safeRoi), hsv, cv::COLOR_BGR2HSV);
    return cv::mean(hsv);
}

double measureHorizontalFillRatio(const cv::Mat& frame,
                                  const cv::Rect& roi,
                                  const HsvRange& range,
                                  double minColFillRatio) {
    if (!isValidBgrFrame(frame)) {
        return -1.0;
    }
    const cv::Rect safeRoi = clampRoi(frame, roi);
    if (safeRoi.width <= 0 || safeRoi.height <= 0) {
        return -1.0;
    }

    const cv::Mat mask = createHsvMask(frame(safeRoi), range);
    if (mask.empty()) {
        return -1.0;
    }

    const int w = mask.cols;
    const int h = mask.rows;
    const double hDouble = static_cast<double>(h);

    std::vector<bool> active(static_cast<std::size_t>(w), false);
    for (int x = 0; x < w; ++x) {
        const int nonZero = cv::countNonZero(mask.col(x));
        if ((static_cast<double>(nonZero) / hDouble) >= minColFillRatio) {
            active[static_cast<std::size_t>(x)] = true;
        }
    }

    int rightmost = -1;
    if (w >= 6) {
        for (int x = w - 1; x >= 0; --x) {
            const auto ux = static_cast<std::size_t>(x);
            if (!active[ux]) {
                continue;
            }
            const bool hasLeft = (x > 0) && active[ux - 1];
            const bool hasRight = (x + 1 < w) && active[ux + 1];
            if (hasLeft || hasRight) {
                rightmost = x;
                break;
            }
        }
    } else {
        for (int x = w - 1; x >= 0; --x) {
            if (active[static_cast<std::size_t>(x)]) {
                rightmost = x;
                break;
            }
        }
    }

    if (rightmost < 0) {
        return 0.0;
    }
    return static_cast<double>(rightmost + 1) / static_cast<double>(w);
}

std::vector<cv::Rect> findColorBlobs(const cv::Mat& frame,
                                     const cv::Rect& roi,
                                     const HsvRange& range,
                                     int minWidth,
                                     int minHeight,
                                     double minArea) {
    std::vector<cv::Rect> result;
    if (!isValidBgrFrame(frame)) {
        return result;
    }
    const cv::Rect safeRoi = clampRoi(frame, roi);
    if (safeRoi.width <= 0 || safeRoi.height <= 0) {
        return result;
    }

    const cv::Mat mask = createHsvMask(frame(safeRoi), range);
    if (mask.empty()) {
        return result;
    }

    std::vector<std::vector<cv::Point>> contours;
    cv::findContours(mask, contours, cv::RETR_EXTERNAL, cv::CHAIN_APPROX_SIMPLE);

    for (const auto& contour : contours) {
        const double area = cv::contourArea(contour);
        if (area < minArea) {
            continue;
        }
        const cv::Rect box = cv::boundingRect(contour);
        if (box.width < minWidth || box.height < minHeight) {
            continue;
        }
        result.emplace_back(safeRoi.x + box.x, safeRoi.y + box.y, box.width, box.height);
    }

    std::sort(result.begin(), result.end(), [](const cv::Rect& a, const cv::Rect& b) {
        if (a.x != b.x) {
            return a.x < b.x;
        }
        return a.y < b.y;
    });

    return result;
}

cv::Mat preprocessForColoredOcr(const cv::Mat& frame,
                                const cv::Rect& roi,
                                const HsvRange& textColorRange,
                                double scale,
                                int borderPx) {
    if (!isValidBgrFrame(frame)) {
        return {};
    }
    const cv::Rect safeRoi = clampRoi(frame, roi);
    if (safeRoi.width <= 0 || safeRoi.height <= 0) {
        return {};
    }

    cv::Mat working = frame(safeRoi);
    if (scale > 1.0) {
        cv::Mat resized;
        cv::resize(working, resized, cv::Size(), scale, scale, cv::INTER_CUBIC);
        working = std::move(resized);
    }

    const cv::Mat mask = createHsvMask(working, textColorRange);
    if (mask.empty()) {
        return {};
    }

    cv::Mat inverted;
    cv::bitwise_not(mask, inverted);

    if (borderPx > 0) {
        cv::Mat padded;
        cv::copyMakeBorder(
            inverted,
            padded,
            borderPx,
            borderPx,
            borderPx,
            borderPx,
            cv::BORDER_CONSTANT,
            cv::Scalar(255));
        return padded;
    }

    return inverted;
}

}
