#pragma once

#include <atomic>
#include <string>
#include <unordered_map>
#include <unordered_set>

#include <opencv2/core/mat.hpp>

#include "fsm/RoutineDef.hpp"
#include "fsm/ICombatHandler.hpp"
namespace tgbot {

class AdbController;
class Randomizer;
class ScreenDetector;

class StateMachine {
public:
    StateMachine(AdbController& adb,
                 ScreenDetector& detector,
                 Randomizer& rng,
                 ICombatHandler* combatHandler = nullptr);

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
    
    ExecStatus executeStateActions(const cv::Mat& frame,
                                   const StateDef& state,
                                   const cv::Rect& stateBox,
                                   double defaultThreshold,
                                   std::unordered_map<std::string, int>& actionRunCounts,
                                   std::unordered_set<std::string>& flags);
    
    AdbController& adb_;
    ScreenDetector& detector_;
    Randomizer& rng_;
    ICombatHandler* combatHandler_ = nullptr;
    std::atomic<bool> stopRequested_{false};
};

}