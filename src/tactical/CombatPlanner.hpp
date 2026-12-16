#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "tactical/BattleSimulator.hpp"
#include "tactical/GameState.hpp"
#include "tactical/KnowledgeBase.hpp"

namespace tgbot {

const char* toString(BattleObjective obj) noexcept;

struct PlannerConfig {
    int beamWidth = 24;
    int maxActionsPerTurn = 4;
    int topCandidatesForMc = 3;
    int monteCarloRollouts = 200;
    int maxRolloutTurns = 12;
    std::uint32_t baseSeed = 1337;
    BattleObjective objective = BattleObjective::WinAndSurvive;
};

struct MonteCarloReport {
    int rollouts = 0;
    int wins = 0;
    int losses = 0;
    int turnLimits = 0;
    double winRate = 0.0;
    double avgTurnsToEnd = 0.0;
    double avgAlliesAlive = 0.0;
    double avgTotalDamage = 0.0;
    double avgBestSingleHit = 0.0;
    double elapsedMs = 0.0;
};

struct PlannedTurn {
    std::vector<SimAction> actions;
    double heuristicScore = 0.0;
    double expectedTurnDamage = 0.0;
    double bestSingleHit = 0.0;
    int expectedKills = 0;
    int expectedMerges = 0;
    bool triggersPowerBurst = false;
    bool triggersWeakStun = false;
    MonteCarloReport monteCarlo;
    double elapsedMs = 0.0;
};

class CombatPlanner {
public:
    CombatPlanner(const KnowledgeBase& kb, const BattleSimulator& sim) noexcept;

    void hydrateStateForSimulation(BattleState& state,
                                   const std::string& modeId = "provacao_infinita") const;

    PlannedTurn planTurn(const BattleState& initialState,
                         const PlannerConfig& cfg = {}) const;

    MonteCarloReport evaluateMonteCarlo(const BattleState& initialState,
                                        const std::vector<SimAction>& firstTurnPlan,
                                        const PlannerConfig& cfg) const;

    static std::string resolveCharacterName(const KnowledgeBase* kb, int characterId);
    static std::string formatHandSummary(const BattleState& state, const KnowledgeBase* kb = nullptr);
    static std::string formatAction(const SimAction& act,
                                    const BattleState& stateBefore,
                                    const KnowledgeBase* kb = nullptr);

private:
    const KnowledgeBase& kb_;
    const BattleSimulator& sim_;

    double scoreTurnEndState(const BattleState& initialState,
                             const BattleState& afterPlayerTurn,
                             double turnDamage,
                             double bestSingleHit,
                             int kills,
                             int merges,
                             int blocksBroken,
                             int shieldsBroken,
                             bool powerBurst,
                             bool weakStun,
                             BattleObjective objective) const;

    SimAction pickGreedyRolloutAction(const BattleState& state,
                                      BattleObjective objective) const;
};

} // namespace tgbot
