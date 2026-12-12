#pragma once

#include <vector>

#include <opencv2/core.hpp>

namespace tgbot::img {

struct HsvRange {
    int hMin = 0;
    int hMax = 180;
    int sMin = 0;
    int sMax = 255;
    int vMin = 0;
    int vMax = 255;
};

cv::Rect clampRoi(const cv::Mat& frame, const cv::Rect& roi);

cv::Mat createHsvMask(const cv::Mat& bgrRoi, const HsvRange& range);

cv::Mat createHsvMaskMulti(const cv::Mat& bgrRoi, const std::vector<HsvRange>& ranges);

double computeMaskRatio(const cv::Mat& frame, const cv::Rect& roi, const HsvRange& range);

double computeMaskRatioMulti(const cv::Mat& frame,
                             const cv::Rect& roi,
                             const std::vector<HsvRange>& ranges);

cv::Scalar measureMeanHsv(const cv::Mat& frame, const cv::Rect& roi);

double measureHorizontalFillRatio(const cv::Mat& frame,
                                  const cv::Rect& roi,
                                  const HsvRange& range,
                                  double minColFillRatio = 0.25);

std::vector<cv::Rect> findColorBlobs(const cv::Mat& frame,
                                     const cv::Rect& roi,
                                     const HsvRange& range,
                                     int minWidth = 3,
                                     int minHeight = 3,
                                     double minArea = 9.0);

cv::Mat preprocessForColoredOcr(const cv::Mat& frame,
                                const cv::Rect& roi,
                                const HsvRange& textColorRange,
                                double scale = 3.0,
                                int borderPx = 12);

}
