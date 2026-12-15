#pragma once

#include <atomic>
#include <optional>
#include <string>

#include "fsm/ICombatHandler.hpp"
#include "tactical/BattleSimulator.hpp"
#include "tactical/CombatPlanner.hpp"
#include "tactical/CombatRecorder.hpp"
#include "tactical/KnowledgeBase.hpp"
#include "tactical/TacticalGeometry.hpp"

namespace tgbot {

class IOcrEngine;

struct TacticalBattleConfig {
    std::string modeId = "provacao_infinita";
    int teamSlot = 0;
    BattleObjective objective = BattleObjective::WinAndSurvive;
    int mcRollouts = 200;
    bool dryRun = false;
    bool recordSession = true;
    std::string sessionsDir = "data/combat_sessions";
    std::string stageLabel;
    int maxLoopIterations = 40;
    int pollIntervalMs = 1200;
    int postActionDelayMs = 450;
};

struct TacticalBattleSummary {
    std::string outcome = "unknown";
    int turnsPlanned = 0;
    int actionsExecuted = 0;
    double lastPredictedWinRate = 0.0;
    std::string sessionPath;
};

class TacticalCombatHandler final : public ICombatHandler {
public:
    TacticalCombatHandler(const KnowledgeBase& kb,
                          TacticalBattleConfig cfg = {},
                          IOcrEngine* ocr = nullptr);

    void onBattleFrame(const cv::Mat& frame,
                       AdbController& adb,
                       ScreenDetector& detector,
                       Randomizer& rng) override;

    TacticalBattleSummary runStandaloneBattle(AdbController& adb,
                                              ScreenDetector& detector,
                                              IOcrEngine* ocr,
                                              Randomizer& rng,
                                              const std::atomic<bool>* stopFlag = nullptr);

    static ScreenBox computeCardTapBox(int cardSlot) noexcept {
        return TacticalGeometry::computeCardTapBox(cardSlot);
    }
    static ScreenBox computeEnemyTapBox(const UnitState& enemy) noexcept {
        return TacticalGeometry::computeEnemyTapBox(enemy);
    }
    static ScreenBox computeSupremeOrbTapBox() noexcept {
        return TacticalGeometry::computeSupremeOrbTapBox();
    }
    static std::pair<ScreenBox, ScreenBox> computeMoveCardGesture(int fromSlot, int toSlot) noexcept {
        return TacticalGeometry::computeMoveCardGesture(fromSlot, toSlot);
    }

private:
    const KnowledgeBase& kb_;
    TacticalBattleConfig cfg_;
    IOcrEngine* ocr_ = nullptr;
    BattleSimulator sim_;
    CombatPlanner planner_;

    static void sleepInterruptible(int totalMs, const std::atomic<bool>* stopFlag);
    int executePlan(const PlannedTurn& plan,
                    const BattleState& stateBefore,
                    AdbController& adb,
                    Randomizer& rng,
                    const std::atomic<bool>* stopFlag) const;
};

} // namespace tgbot
