#pragma once

#include <chrono>
#include <string>

#include <opencv2/core/types.hpp>

#include "fsm/ICombatHandler.hpp"

namespace tgbot {

class AutoCombatHandler final : public ICombatHandler {
public:
    AutoCombatHandler(std::string autoOffTemplate = "battle/auto_off.png",
                      double threshold = 0.85,
                      cv::Rect roi = cv::Rect());

    void onBattleFrame(const cv::Mat& frame,
                       AdbController& adb,
                       ScreenDetector& detector,
                       Randomizer& rng) override;

private:
    std::string autoOffTemplate_;
    double threshold_;
    cv::Rect roi_;
    std::chrono::steady_clock::time_point lastToggleTime_{};
};

}