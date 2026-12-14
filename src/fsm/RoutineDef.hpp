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
    bool edgeMatch = false;

    std::string unlessTemplate;
    double unlessThreshold = -1.0;
    cv::Rect unlessRoi;

    std::string badgeTemplate;
    double badgeThreshold = -1.0;
    cv::Rect badgeOffsetRoi;

    std::string ifFlag;
    std::string unlessFlag;
    std::string setFlag;
    std::vector<std::string> clearFlags;
    std::vector<std::string> resetActionCountsForStates;
    std::string ifPrevState;

    ActionType type = ActionType::TapDetected;
    std::string label;
    std::string targetTemplate;
    double targetThreshold = -1.0;
    cv::Rect targetRoi;
    bool targetEdgeMatch = false;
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

    cv::Rect satRoi;
    double minSat = -1.0;
    double maxSat = -1.0;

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
    bool financialGuard = false;
    bool bypassFinancialGuard = false;

    std::vector<int> ifDays;
    std::vector<TimeWindow> ifTimeBetween;
    std::vector<std::string> expectedNextStates;
    std::optional<bool> expectWork;
    bool isExit = false;
};

struct StateDef {
    std::string id;
    std::string displayName;
    bool silentTelemetry = false;
    std::string detectTemplate;
    double threshold = -1.0;
    cv::Rect roi;
    bool edgeMatch = false;
    bool haltOnDimmedNav = false;
    bool isRoot = false;
    bool financialGuard = false;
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
    std::vector<std::string> financialGuardTemplates;
    double financialGuardThreshold = 0.85;
    int financialGuardMarginPx = 40;
    std::vector<std::string> financialGuardOcrKeywords;
    double financialGuardOcrMinConf = 0.65;
    cv::Rect anomalyNavDimRoi;
    double anomalyNavDimMaxLuma = 45.0;
    int anomalyUnknownTimeoutSec = 0;
    std::vector<StateDef> globalHandlers;
    std::vector<StateDef> states;
};

std::optional<RoutineDef> loadRoutineFromFile(const std::filesystem::path& path);

}