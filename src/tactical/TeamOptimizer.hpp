#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "tactical/BattleSimulator.hpp"
#include "tactical/CombatPlanner.hpp"
#include "tactical/GameState.hpp"
#include "tactical/KnowledgeBase.hpp"

namespace tgbot {

struct EnemySpec {
    int characterId = 0;
    AttributeId attribute = AttributeId::Unknown;
    std::string name;
    std::optional<int> hpMax;
    std::optional<int> atkTotal;
    std::optional<int> defTotal;
    double hpRatio = 1.0;
};

struct TeamOptimizeRequest {
    std::string modeId = "modo_livre";
    std::vector<EnemySpec> enemies;
    std::optional<int> enemyTotalPc;
    std::vector<AttributeId> enemyAttributes;
    std::string factionFilter;
    std::vector<int> requiredCharacterIds;
    std::vector<int> excludedCharacterIds;
    std::optional<BattleObjective> objectiveOverride;
    int topResults = 3;
    int preRankCandidates = 10;
    int monteCarloRollouts = 120;
    std::uint32_t baseSeed = 1337;
};

struct TeamCandidateResult {
    std::vector<int> mainCharacterIds;
    std::optional<int> reinforcementCharacterId;
    std::string supremeSkillId;
    double heuristicScore = 0.0;
    MonteCarloReport monteCarlo;
    double finalRankScore = 0.0;
    std::string rationale;
};

struct TeamOptimizeResponse {
    std::string modeId;
    BattleObjective objective = BattleObjective::WinAndSurvive;
    std::string enemySource = "generic_fallback";
    int poolSize = 0;
    int candidatesEvaluated = 0;
    std::vector<TeamCandidateResult> recommendations;
    std::vector<TeamCandidateResult> multiTeamSolution;
    double elapsedMs = 0.0;
    std::string errorMessage;
};

class TeamOptimizer {
public:
    TeamOptimizer(const KnowledgeBase& kb,
                  const BattleSimulator& sim,
                  const CombatPlanner& planner) noexcept;

    TeamOptimizeResponse optimize(const TeamOptimizeRequest& request) const;

    bool isLineupLegal(const ModeConfig& mode,
                       const std::vector<int>& mainIds,
                       const std::optional<int>& reinforcementId,
                       const std::string& factionFilter,
                       const std::vector<int>& requiredIds,
                       const std::vector<int>& excludedIds) const;

private:
    struct AccountUnitInfo {
        int characterId = 0;
        const CharacterDef* ch = nullptr;
        const ParsedCharacterSkillsDef* parsed = nullptr;
        int level = 300;
        int stars = 0;
        double individualScore = 0.0;
    };

    const KnowledgeBase& kb_;
    const BattleSimulator& sim_;
    const CombatPlanner& planner_;

    bool matchesFaction(const CharacterDef& ch, const std::string& filter) const;
    std::vector<AccountUnitInfo> buildEligiblePool(const ModeConfig& mode,
                                                   const TeamOptimizeRequest& req,
                                                   const std::vector<EnemySpec>& enemies) const;
    BattleState buildInitialBattleState(const ModeConfig& mode,
                                        const std::vector<int>& mainIds,
                                        const std::optional<int>& reinforcementId,
                                        const std::string& supremeSkillId,
                                        const std::vector<EnemySpec>& enemies,
                                        const std::unordered_map<int, AccountUnitInfo>& poolMap) const;
    TeamOptimizeResponse optimizeSingleTeam(const ModeConfig& mode,
                                            const TeamOptimizeRequest& req,
                                            const std::vector<EnemySpec>& enemies) const;
};

} // namespace tgbot
