#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include <opencv2/core/types.hpp>

namespace tgbot {

enum class ActionType {
    TapDetected,
    TapPoint,
    Swipe,
    Wait,
    WaitUntil,
    KeyBack,
    Finish,
};

struct TimeWindow {
    int startMin = 0;
    int endMin = 0;
};

struct ActionDef {
    std::string ifTemplate;
    double threshold = -1.0;
    cv::Rect roi;

    std::string unlessTemplate;
    double unlessThreshold = -1.0;
    cv::Rect unlessRoi;

    std::string badgeTemplate;
    double badgeThreshold = -1.0;
    cv::Rect badgeOffsetRoi;

    std::string ifFlag;
    std::string unlessFlag;
    std::string setFlag;
    std::string ifPrevState;

    ActionType type = ActionType::TapDetected;
    std::string targetTemplate;
    double targetThreshold = -1.0;
    cv::Rect targetRoi;
    cv::Point tapPoint;
    cv::Point tapOffset;
    cv::Point swipeFrom;
    cv::Point swipeTo;
    int swipeDurationMs = 350;

    int waitMinMs = 800;
    int waitMaxMs = 1400;
    int maxRuns = 0;
    bool perVisit = false;
    bool waitStable = false;
    cv::Rect waitStableRoi;

    std::string untilTemplate;
    double untilThreshold = -1.0;
    cv::Rect untilRoi;
    int timeoutMs = 3000;
    int pollMs = 200;

    cv::Rect dimRoi;
    double dimMaxLuma = 45.0;

    cv::Rect ocrRoi;
    std::string ocrContains;
    std::string ocrWhitelist;
    int ocrMinNumber = -1;
    int ocrMaxNumber = -1;
    double ocrMinConf = -1.0;

    bool verifyEffect = false;
    cv::Rect verifyRoi;
    double verifyMinDiff = 2.0;
    int verifyDelayMs = 400;
    int verifyRetries = 2;
    bool ignoreStagnation = false;

    std::vector<int> ifDays;
    std::vector<TimeWindow> ifTimeBetween;
};

struct StateDef {
    std::string id;
    std::string detectTemplate;
    double threshold = -1.0;
    cv::Rect roi;
    bool haltOnDimmedNav = false;
    bool isRoot = false;
    std::vector<std::string> expectedNext;
    std::vector<int> ifDays;
    std::vector<TimeWindow> ifTimeBetween;
    std::vector<ActionDef> actions;
};

struct RoutineDef {
    std::string name;
    double defaultThreshold = 0.85;
    double ocrMinConf = 0.75;
    int loopIntervalMs = 600;
    int stuckTimeoutSec = 45;
    int resetHour = 10;
    int stagnationMaxRepeats = 4;
    double stagnationMinDiff = 1.5;
    int stagnationMaxVerifyFailures = 2;
    cv::Rect anomalyNavDimRoi;
    double anomalyNavDimMaxLuma = 45.0;
    int anomalyUnknownTimeoutSec = 0;
    std::vector<StateDef> globalHandlers;
    std::vector<StateDef> states;
};

std::optional<RoutineDef> loadRoutineFromFile(const std::filesystem::path& path);

}