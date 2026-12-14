#pragma once

#include <atomic>
#include <chrono>
#include <deque>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <unordered_set>

#include <opencv2/core/mat.hpp>

#include "core/RunAudit.hpp"
#include "fsm/RoutineDef.hpp"
#include "fsm/ICombatHandler.hpp"
#include "vision/IOcrEngine.hpp"
#include "vision/ScreenDetector.hpp"
namespace tgbot {

class AdbController;
class Randomizer;
class StatusTracker;

enum class RunResult {
    Success = 0,
    Error = 1,
    AnomalyHalt = 2
};

class StateMachine {
public:
    StateMachine(AdbController& adb,
                 ScreenDetector& detector,
                 Randomizer& rng,
                 ICombatHandler* combatHandler = nullptr,
                 IOcrEngine* ocrEngine = nullptr,
                 StatusTracker* statusTracker = nullptr);

    RunResult run(const RoutineDef& routine, int maxIterations = 0);
    void requestStop() noexcept;

    static bool inspectImage(const cv::Mat& frame,
                             const RoutineDef& routine,
                             const ScreenDetector& detector,
                             IOcrEngine* ocrEngine,
                             const std::filesystem::path& outPath,
                             const std::string& forcedStateId = "");
    

private:
    enum class ExecStatus {
        NoAction,
        ActionExecuted,
        Finished,
        FinancialBlocked
    };

    const StateDef* matchAnyState(const cv::Mat& frame,
                                  const std::vector<StateDef>& candidates,
                                  double defaultThreshold,
                                  int resetHour,
                                  cv::Rect& outMatchedBox) const;

    MatchResult detectPattern(const cv::Mat& frame,
                              const std::string& pattern,
                              double threshold,
                              const cv::Rect& roi,
                              bool useEdges = false) const;
    
    struct FrameSnapshot {
        cv::Mat frame;
        std::string timestamp;
        std::string stateId;
        std::string lastAction;
        std::string navTrail;
    };

    struct StateMetrics {
        double totalSec = 0.0;
        int actions = 0;
        int visits = 0;
    };

    struct RunStats {
        std::string routineName;
        std::chrono::steady_clock::time_point startedAt;
        int iterations = 0;
        int totalActions = 0;
        int verifyRetries = 0;
        int verifyFailures = 0;
        int ocrLowConfSkips = 0;
        int unexpectedTransitions = 0;
        int emptyVisitsAfterAlert = 0;
        int fastPathHits = 0;
        int fullScanFallbacks = 0;
        std::unordered_map<std::string, StateMetrics> byState;
        std::unordered_map<std::string, int> waitStableTimeouts;
        std::unordered_map<std::string, int> waitUntilTimeouts;
    };

    struct ActionExecMeta {
        std::string actionId;
        std::string actionLabel;
        int executedActionIdx = -1;
        const ActionDef* executedActionDef = nullptr;
        std::string blockReason;
        cv::Mat blockedFrame;
        bool blockedOnRetry = false;
        bool effectConfirmed = false;
        bool trackStagnation = false;
        bool verifyUsed = false;
        bool verifyFailed = false;
    };

    ExecStatus executeStateActions(const cv::Mat& frame,
                                   const RoutineDef& routine,
                                   const StateDef& state,
                                   const cv::Rect& stateBox,
                                   std::unordered_map<std::string, int>& actionRunCounts,
                                   std::unordered_set<std::string>& flags,
                                   const std::string& prevState,
                                   RunStats& stats,
                                   std::string& outExecutedAction,
                                   ActionExecMeta& outMeta,
                                   RunAudit* audit = nullptr,
                                   const std::deque<FrameSnapshot>* ringBuffer = nullptr);

    void dumpRingBuffer(const std::deque<FrameSnapshot>& ringBuffer,
                        const std::string& stateTag) const;

    void triggerAnomalyHalt(const cv::Mat& frame,
                            const RoutineDef& routine,
                            const std::deque<FrameSnapshot>& ringBuffer,
                            const std::string& reason,
                            const std::string& lastKnownState,
                            const std::string& lastAction,
                            const std::string& navTrail,
                            bool navDimmed,
                            double navLuma,
                            RunAudit* audit = nullptr) const;

    bool waitForStableFrame(const cv::Rect& roi = cv::Rect(),
                            int maxWaitMs = 2500,
                            int pollIntervalMs = 180,
                            double maxMeanDiff = 2.5) const;

    bool waitUntilPattern(const std::string& pattern,
                          double threshold,
                          const cv::Rect& roi,
                          int timeoutMs,
                          int pollMs) const;

    void sleepInterruptible(int totalMs) const;
    
    AdbController& adb_;
    ScreenDetector& detector_;
    Randomizer& rng_;
    ICombatHandler* combatHandler_ = nullptr;
    IOcrEngine* ocrEngine_ = nullptr;
    StatusTracker* statusTracker_ = nullptr;
    std::atomic<bool> stopRequested_{false};
};

}