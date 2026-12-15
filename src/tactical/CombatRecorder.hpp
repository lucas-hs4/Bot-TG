#pragma once

#include <chrono>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "tactical/BattleSimulator.hpp"
#include "tactical/CombatPlanner.hpp"
#include "tactical/GameState.hpp"

namespace tgbot {

struct RecordedUnitSnapshot {
    TeamSide side = TeamSide::Ally;
    int slotIndex = -1;
    int characterId = 0;
    std::string name;
    std::string attribute;
    bool isBackup = false;
    bool alive = true;
    double hpRatio = 1.0;
    std::optional<int> hpCurrent;
    std::optional<int> hpMax;
    std::optional<int> atkTotal;
    std::optional<int> defTotal;
    int weakCurrent = 0;
    int weakMax = 0;
};

struct RecordedAction {
    std::string type;
    int cardSlot = -1;
    int targetSlot = -1;
    int moveToSlot = -1;
    int ownerCharacterId = 0;
    int starRank = 0;
    bool isEnergyCard = false;
    std::string label;
};

struct RecordedUnitDelta {
    TeamSide side = TeamSide::Ally;
    int slotIndex = -1;
    int characterId = 0;
    double hpRatioBefore = 1.0;
    double hpRatioPredicted = 1.0;
    std::optional<double> hpRatioActual;
    std::optional<int> hpCurrentBefore;
    std::optional<int> hpCurrentPredicted;
    std::optional<int> hpCurrentActual;
    double predictedHpDropRatio = 0.0;
    std::optional<double> actualHpDropRatio;
};

struct RecordedTurn {
    int turnNumber = 1;
    int waveCurrent = 1;
    int waveTotal = 1;
    int actionSlotsAvailable = 0;
    double predictedWinRate = 0.0;
    double heuristicScore = 0.0;
    double predictedTurnDamage = 0.0;
    double predictedBestSingleHit = 0.0;
    int predictedKills = 0;
    int predictedMerges = 0;
    bool triggersPowerBurst = false;
    bool triggersWeakStun = false;
    double planElapsedMs = 0.0;
    double mcElapsedMs = 0.0;
    std::vector<RecordedAction> plannedActions;
    std::vector<RecordedUnitDelta> unitDeltas;
    double predictedEnemyHpDropSum = 0.0;
    double predictedAllyHpDropSum = 0.0;
    bool hasActualObservation = false;
    std::optional<double> actualEnemyHpDropSum;
    std::optional<double> actualAllyHpDropSum;
};

struct CombatSessionRecord {
    int schemaVersion = 1;
    std::string sessionId;
    std::string startedAtIso;
    std::string finishedAtIso;
    std::string modeId;
    std::string stageLabel;
    std::string objective;
    std::string source = "live";
    int combatWeightsVersion = 1;
    std::vector<RecordedUnitSnapshot> initialAllies;
    std::vector<RecordedUnitSnapshot> initialEnemies;
    MonteCarloReport initialPrediction;
    std::vector<RecordedTurn> turns;
    std::string outcome = "unknown";
    int totalTurns = 0;
    int finalAlliesAlive = 0;
    int finalEnemiesAlive = 0;
    double durationMs = 0.0;
    std::string notes;
};

class CombatRecorder {
public:
    void beginSession(const BattleState& initialState,
                      const std::string& modeId,
                      BattleObjective objective,
                      int combatWeightsVersion = 1,
                      const std::string& stageLabel = "",
                      const std::string& source = "live");

    void recordTurnPlan(const BattleState& stateBefore,
                        const PlannedTurn& plan,
                        const BattleState& predictedStateAfterTurn,
                        const BattleSimulator* sim = nullptr);

    bool recordTurnActual(int turnNumber, const BattleState& actualStateAfterTurn);

    void finishSession(const std::string& outcome,
                       const BattleState* finalState = nullptr,
                       const std::string& notes = "");

    std::optional<std::filesystem::path> saveToDir(
        const std::filesystem::path& outputDir = "data/combat_sessions") const;

    bool isActive() const noexcept { return active_; }
    const CombatSessionRecord& session() const noexcept { return session_; }

    static std::string sanitizeFilenameToken(const std::string& raw);

private:
    bool active_ = false;
    bool finished_ = false;
    std::chrono::steady_clock::time_point startClock_{};
    CombatSessionRecord session_;
};

} // namespace tgbot
