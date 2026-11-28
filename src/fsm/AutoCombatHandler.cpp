#include "fsm/AutoCombatHandler.hpp"

#include <utility>

#include "core/AdbController.hpp"
#include "core/Logger.hpp"
#include "vision/ScreenDetector.hpp"

namespace tgbot {

AutoCombatHandler::AutoCombatHandler(std::string autoOffTemplate, double threshold, cv::Rect roi)
    : autoOffTemplate_(std::move(autoOffTemplate)), threshold_(threshold), roi_(roi) {}

void AutoCombatHandler::onBattleFrame(const cv::Mat& frame,
                                     AdbController& adb,
                                     ScreenDetector& detector,
                                     Randomizer& rng) {
    if (!detector.hasTemplate(autoOffTemplate_)){
        return;
    }

    const auto now = std::chrono::steady_clock::now();
    if (now - lastToggleTime_ < std::chrono::seconds(2)) {
        return;
    }

    const MatchResult res = detector.findTemplate(frame, autoOffTemplate_, threshold_, roi_);
    if (res.found) {
        Logger::instance().info("Batalha detectada com Auto desligado. Ativando Auto...");
        adb.tapInBox(res.box, rng);
        lastToggleTime_ = now;
    }
}

}