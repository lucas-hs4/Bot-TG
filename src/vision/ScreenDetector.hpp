#pragma once

#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

#include <opencv2/core.hpp>

namespace tgbot {

struct MatchResult {
    bool found= false;
    double confidence = 0.0;
    cv::Rect box;
};

class ScreenDetector {
public:
    bool loadTemplatesFromDir(const std::filesystem::path& rootDir);
    bool hasTemplate(const std::string& name) const;
    std::vector<std::string> listTemplatesWithPrefix(const std::string& prefix) const;
    std::size_t templateCount() const noexcept { return templates_.size(); }

    MatchResult findTemplate(const cv::Mat& frame,
                             const std::string& templateName,
                             double threshold = 0.85,
                             const cv::Rect& roi = cv::Rect(),
                             bool useEdges = false) const;

    MatchResult findRedAlert(const cv::Mat& frame,
                             const cv::Rect& roi = cv::Rect()) const;

    double measureRegionLuma(const cv::Mat& frame,
                             const cv::Rect& roi) const;

    double measureRegionSaturation(const cv::Mat& frame,
                                   const cv::Rect& roi) const;

    bool isRegionDimmed(const cv::Mat& frame,
                        const cv::Rect& roi,
                        double maxMeanLuma = 45.0) const;
private:
    struct TemplateEntry {
        cv::Mat bgr;
        cv::Mat mask;
        cv::Mat edges;
    };

    std::unordered_map<std::string, TemplateEntry> templates_;
};

}