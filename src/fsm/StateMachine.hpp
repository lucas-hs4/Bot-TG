#pragma once

#include <atomic>
#include <string>
#include <unordered_map>
#include <unordered_set>

#include <opencv2/core/mat.hpp>

#include "fsm/RoutineDef.hpp"
#include "fsm/ICombatHandler.hpp"
#include "vision/IOcrEngine.hpp"
#include "vision/ScreenDetector.hpp"
namespace tgbot {

class AdbController;
class Randomizer;

class StateMachine {
public:
    StateMachine(AdbController& adb,
                 ScreenDetector& detector,
                 Randomizer& rng,
                 ICombatHandler* combatHandler = nullptr,
                 IOcrEngine* ocrEngine = nullptr);

    bool run(const RoutineDef& routine, int maxIterations = 0);
    void requestStop() noexcept;
    

private:
    enum class ExecStatus {
        NoAction,
        ActionExecuted,
        Finished
    };

    const StateDef* matchAnyState(const cv::Mat& frame,
                                  const std::vector<StateDef>& candidates,
                                  double defaultThreshold,
                                  cv::Rect& outMatchedBox) const;

    MatchResult detectPattern(const cv::Mat& frame,
                              const std::string& pattern,
                              double threshold,
                              const cv::Rect& roi) const;
    
    ExecStatus executeStateActions(const cv::Mat& frame,
                                   const StateDef& state,
                                   const cv::Rect& stateBox,
                                   double defaultThreshold,
                                   std::unordered_map<std::string, int>& actionRunCounts,
                                   std::unordered_set<std::string>& flags);

    bool waitForStableFrame(const cv::Rect& roi = cv::Rect(),
                            int maxWaitMs = 2500,
                            int pollIntervalMs = 180,
                            double maxMeanDiff = 2.5) const;

    bool waitUntilPattern(const std::string& pattern,
                          double threshold,
                          const cv::Rect& roi,
                          int timeoutMs,
                          int pollMs) const;
    
    AdbController& adb_;
    ScreenDetector& detector_;
    Randomizer& rng_;
    ICombatHandler* combatHandler_ = nullptr;
    IOcrEngine* ocrEngine_ = nullptr;
    std::atomic<bool> stopRequested_{false};
};

}