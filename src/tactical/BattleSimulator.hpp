#pragma once

#include <random>
#include <vector>

#include "tactical/GameState.hpp"
#include "tactical/KnowledgeBase.hpp"

namespace tgbot {

enum class SimActionType {
    PlayCard,
    MoveCard,
    UseSupremeSkill,
    Pass
};

struct SimAction {
    SimActionType type = SimActionType::Pass;
    int cardSlot = -1;
    int targetSlot = -1;
    int moveToSlot = -1;
};

enum class BattleOutcome {
    Ongoing,
    AllyVictory,
    EnemyVictory,
    TurnLimitReached
};

struct SimStepResult {
    bool applied = false;
    double totalDamage = 0.0;
    double maxSingleHit = 0.0;
    double totalHealing = 0.0;
    int kills = 0;
    int blocksBroken = 0;
    int shieldsBroken = 0;
    int mergesTriggered = 0;
    bool powerBurstTriggered = false;
    bool weakStunTriggered = false;
    double energyGained = 0.0;
};

class BattleSimulator {
public:
    explicit BattleSimulator(const KnowledgeBase& kb) noexcept;

    std::vector<SimAction> generateLegalActions(const BattleState& state) const;
    SimStepResult step(BattleState& state, const SimAction& action, std::mt19937* rng = nullptr) const;
    void simulateEnemyTurn(BattleState& state, std::mt19937* rng = nullptr) const;
    void startNextPlayerTurn(BattleState& state, std::mt19937* rng = nullptr) const;

    BattleOutcome evaluateOutcome(const BattleState& state) const noexcept;
    bool isVictory(const BattleState& state) const noexcept;
    bool isDefeat(const BattleState& state) const noexcept;

    // Eleva estrelas de uma carta na mao via Rank-Up de skill/passiva.
    // Regra de dominio: Rank-Up NUNCA ativa Power Burst nem universalWeak.
    void applyRankUpToCard(BattleState& state, int slotIndex, int levels = 1) const;

    // Utilitarios de efeito (tambem testaveis diretamente em testes unitarios).
    void applyHealingToUnit(UnitState& target,
                            double healAmount,
                            SimStepResult& result) const;
    void applyDispelToUnit(UnitState& target) const;

private:
    const KnowledgeBase& kb_;

    static void compactHand(BattleState& state);
    static bool cardsCanMerge(const HandCard& a, const HandCard& b) noexcept;
    static void syncUniversalWeakOnHand(BattleState& state, int characterId, bool active);
    void addSupremeEnergy(BattleState& state, double energyPct, SimStepResult* result) const;
    void resolveHandMerges(BattleState& state, SimStepResult& result) const;

    double computeMitigatedDamage(double rawAtk,
                                  double rawDef,
                                  double skillMult,
                                  double attrMult,
                                  double modeMult,
                                  const UnitState& attacker,
                                  const UnitState& defender,
                                  std::mt19937* rng) const;

    void applyDamageToUnit(UnitState& target,
                           double damage,
                           bool appliesWeak,
                           const UnitState* attacker,
                           SimStepResult& result) const;

    void applyParsedEffects(BattleState& state,
                            UnitState& actor,
                            UnitState* primaryTarget,
                            const std::vector<ParsedEffectDef>& effects,
                            SimStepResult& result) const;
};

} // namespace tgbot
