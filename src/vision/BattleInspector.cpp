#include "vision/BattleInspector.hpp"

#include <chrono>
#include <thread>

namespace tgbot {

namespace {

void sleepMs(int ms) {
    std::this_thread::sleep_for(std::chrono::milliseconds(ms));
}

}

CharacterDetailsSnapshot BattleInspector::inspectUnitAtTrunk(AdbController& adb,
                                                             const ScreenDetector& detector,
                                                             IOcrEngine* ocr,
                                                             Randomizer& rng,
                                                             const BattlePerception& perception,
                                                             const UnitState& unit,
                                                             bool autoCatalogUnknownBuffs) const {
    CharacterDetailsSnapshot snap;
    const cv::Point trunkPt = perception.computeTrunkLongPressPoint(unit);
    if (trunkPt.x < 0 || trunkPt.y < 0) {
        return snap;
    }

    auto tryOpenAt = [&](cv::Point pt) -> cv::Mat {
        const cv::Point jittered(pt.x + rng.rangeInt(-3, 3), pt.y + rng.rangeInt(-3, 3));
        adb.swipe(jittered, jittered, 800);
        sleepMs(550);
        return adb.captureScreen();
    };

    cv::Mat frame = tryOpenAt(trunkPt);
    if (!frame.empty()) {
        snap = perception.analyzeCharacterDetailsModal(frame, detector, ocr);
    }

    // 1 retry respeitando o teto seguro acima das cartas da mão (kCardY - 12)
    if (!snap.modalOpen) {
        const int maxSafeY = BattleLayout::kCardY - 12;
        const int retryY = (trunkPt.y >= BattleLayout::kCardY - 18)
                               ? (trunkPt.y - 18)
                               : std::min(trunkPt.y + 25, maxSafeY);
        const cv::Point retryPt(trunkPt.x, retryY);
        frame = tryOpenAt(retryPt);
        if (!frame.empty()) {
            snap = perception.analyzeCharacterDetailsModal(frame, detector, ocr);
        }
    }

    if (!snap.modalOpen) {
        return snap;
    }

    if (autoCatalogUnknownBuffs) {
        for (const auto& buff : snap.detectedBuffs) {
            if (!buff.matchedBuffId.empty()) {
                continue;
            }
            const int tapX = BattleLayout::kModalBuffX0 + buff.slotIndex * BattleLayout::kModalBuffStepX + 13;
            const int tapY = BattleLayout::kModalBuffY0 + 13;
            adb.tapInBox(cv::Rect(tapX - 4, tapY - 4, 8, 8), rng);
            sleepMs(350);

            const cv::Mat tipFrame = adb.captureScreen();
            if (tipFrame.empty()) {
                continue;
            }
            const CharacterDetailsSnapshot tipSnap =
                perception.analyzeCharacterDetailsModal(tipFrame, detector, ocr);
            if (tipSnap.tooltipOpen) {
                perception.catalogUnknownBuff(
                    tipFrame, buff.slotIndex, buff, tipSnap.tooltipTitle, tipSnap.tooltipBody);
            }
        }
    }

    // Fecha o modal clicando no X vermelho
    adb.tapInBox(BattleLayout::kModalCloseBtnRoi, rng);
    sleepMs(250);

    return snap;
}

}
