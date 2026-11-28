#pragma once

#include <opencv2/core/mat.hpp>

namespace tgbot {

class AdbController;
class Randomizer;
class ScreenDetector;

class ICombatHandler {
public:
    virtual ~ICombatHandler() = default;

    virtual void onBattleFrame(const cv::Mat& frame,
                               AdbController& adb,
                               ScreenDetector& detector,
                               Randomizer& rng) = 0;
};

}