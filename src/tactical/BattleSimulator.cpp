#include "tactical/BattleSimulator.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <string>

namespace tgbot {

namespace {

std::string toLowerCopy(std::string s) {
    for (char& ch : s) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return s;
}

bool containsToken(const std::string& haystackLower, const char* needle) {
    return haystackLower.find(needle) != std::string::npos;
}

double resolveUnitMaxHp(const UnitState& u) noexcept {
    if (u.hpMax.has_value() && *u.hpMax > 0) {
        return static_cast<double>(*u.hpMax);
    }
    return 10000.0;
}

double resolveUnitCurrentHp(const UnitState& u) noexcept {
    if (u.hpCurrent.has_value()) {
        return static_cast<double>(std::max(0, *u.hpCurrent));
    }
    return std::clamp(u.hpRatio, 0.0, 1.0) * resolveUnitMaxHp(u);
}

void setUnitHp(UnitState& u, double newHp) noexcept {
    const double maxHp = resolveUnitMaxHp(u);
    const double clamped = std::clamp(newHp, 0.0, maxHp);
    if (!u.hpMax.has_value()) {
        u.hpMax = static_cast<int>(std::lround(maxHp));
    }
    u.hpCurrent = static_cast<int>(std::lround(clamped));
    u.hpRatio = (maxHp > 0.0) ? (clamped / maxHp) : 0.0;
    u.alive = (*u.hpCurrent > 0);
}

void syncShieldRatio(UnitState& u) noexcept {
    const double maxHp = resolveUnitMaxHp(u);
    if (u.shieldHp < 0.0) {
        u.shieldHp = 0.0;
    }
    u.shieldRatio = (maxHp > 0.0) ? std::clamp(u.shieldHp / maxHp, 0.0, 1.0) : 0.0;
}

double resolveUnitAtk(const UnitState& u) noexcept {
    if (u.atkTotal.has_value() && *u.atkTotal > 0) {
        return static_cast<double>(*u.atkTotal);
    }
    return 1000.0;
}

double resolveUnitDef(const UnitState& u) noexcept {
    if (u.defTotal.has_value() && *u.defTotal >= 0) {
        return static_cast<double>(*u.defTotal);
    }
    return 500.0;
}

UnitState* findUnitBySlot(std::vector<UnitState>& units, int slotIdx) noexcept {
    if (slotIdx >= 0 && static_cast<std::size_t>(slotIdx) < units.size()) {
        if (units[static_cast<std::size_t>(slotIdx)].slotIndex == slotIdx ||
            units[static_cast<std::size_t>(slotIdx)].slotIndex < 0) {
            return &units[static_cast<std::size_t>(slotIdx)];
        }
    }
    for (auto& u : units) {
        if (u.slotIndex == slotIdx) {
            return &u;
        }
    }
    if (slotIdx >= 0 && static_cast<std::size_t>(slotIdx) < units.size()) {
        return &units[static_cast<std::size_t>(slotIdx)];
    }
    return nullptr;
}

UnitState* findAllyForCard(BattleState& state, const HandCard& card) noexcept {
    const bool hasExplicitOwner = (card.ownerUnitSlot >= 0) || (card.ownerCharacterId > 0);
    if (card.ownerUnitSlot >= 0) {
        if (UnitState* u = findUnitBySlot(state.allies, card.ownerUnitSlot)) {
            return u;
        }
    }
    if (card.ownerCharacterId > 0) {
        for (auto& u : state.allies) {
            if (u.characterId == card.ownerCharacterId) {
                return &u;
            }
        }
    }
    if (hasExplicitOwner) {
        return nullptr;
    }
    for (auto& u : state.allies) {
        if (u.isAlive() && !u.isBackup) {
            return &u;
        }
    }
    return nullptr;
}

const UnitState* findAllyForCardConst(const BattleState& state, const HandCard& card) noexcept {
    const bool hasExplicitOwner = (card.ownerUnitSlot >= 0) || (card.ownerCharacterId > 0);
    if (card.ownerUnitSlot >= 0) {
        if (static_cast<std::size_t>(card.ownerUnitSlot) < state.allies.size()) {
            const auto& u = state.allies[static_cast<std::size_t>(card.ownerUnitSlot)];
            if (u.slotIndex == card.ownerUnitSlot || u.slotIndex < 0) {
                return &u;
            }
        }
        for (const auto& u : state.allies) {
            if (u.slotIndex == card.ownerUnitSlot) {
                return &u;
            }
        }
    }
    if (card.ownerCharacterId > 0) {
        for (const auto& u : state.allies) {
            if (u.characterId == card.ownerCharacterId) {
                return &u;
            }
        }
    }
    if (hasExplicitOwner) {
        return nullptr;
    }
    for (const auto& u : state.allies) {
        if (u.isAlive() && !u.isBackup) {
            return &u;
        }
    }
    return nullptr;
}

int countLiving(const std::vector<UnitState>& units) noexcept {
    int count = 0;
    for (const auto& u : units) {
        if (u.isAlive() && !u.isBackup) {
            ++count;
        }
    }
    return count;
}

} // namespace

BattleSimulator::BattleSimulator(const KnowledgeBase& kb) noexcept : kb_(kb) {}

BattleOutcome BattleSimulator::evaluateOutcome(const BattleState& state) const noexcept {
    const int livingAllies = countLiving(state.allies);
    const int livingEnemies = countLiving(state.enemies);
    if (livingEnemies == 0 && !state.enemies.empty()) {
        return BattleOutcome::AllyVictory;
    }
    if (livingAllies == 0 && !state.allies.empty()) {
        return BattleOutcome::EnemyVictory;
    }
    if (state.maxTurns > 0 && state.turnNumber > state.maxTurns) {
        return BattleOutcome::TurnLimitReached;
    }
    return BattleOutcome::Ongoing;
}

bool BattleSimulator::isVictory(const BattleState& state) const noexcept {
    return evaluateOutcome(state) == BattleOutcome::AllyVictory;
}

bool BattleSimulator::isDefeat(const BattleState& state) const noexcept {
    return evaluateOutcome(state) == BattleOutcome::EnemyVictory;
}

void BattleSimulator::compactHand(BattleState& state) {
    std::array<HandCard, 7> compacted{};
    std::size_t count = 0;
    for (const auto& c : state.hand) {
        if (c.occupied) {
            ++count;
        }
    }
    const std::size_t startIdx = compacted.size() - count;
    for (std::size_t i = 0; i < startIdx; ++i) {
        compacted[i] = HandCard{};
        compacted[i].slotIndex = static_cast<int>(i);
        compacted[i].occupied = false;
    }
    std::size_t writeIdx = startIdx;
    for (std::size_t i = 0; i < state.hand.size(); ++i) {
        if (state.hand[i].occupied) {
            compacted[writeIdx] = state.hand[i];
            compacted[writeIdx].slotIndex = static_cast<int>(writeIdx);
            ++writeIdx;
        }
    }
    state.hand = compacted;
}

bool BattleSimulator::cardsCanMerge(const HandCard& a, const HandCard& b) noexcept {
    if (!a.occupied || !b.occupied) {
        return false;
    }
    if (a.starRank <= 0 || a.starRank >= 3 || a.starRank != b.starRank) {
        return false;
    }
    if (a.isEnergyCard != b.isEnergyCard) {
        return false;
    }
    if (a.isEnergyCard) {
        return true;
    }
    return a.ownerCharacterId > 0 && a.ownerCharacterId == b.ownerCharacterId;
}

void BattleSimulator::syncUniversalWeakOnHand(BattleState& state, int characterId, bool active) {
    if (characterId <= 0) {
        return;
    }
    for (auto& c : state.hand) {
        if (c.occupied && !c.isEnergyCard && c.ownerCharacterId == characterId) {
            c.hasUniversalWeak = active;
        }
    }
}

void BattleSimulator::addSupremeEnergy(BattleState& state, double energyPct, SimStepResult* result) const {
    if (energyPct <= 0.0) {
        return;
    }
    const double before = state.supremeGaugeRatio;
    state.supremeGaugeRatio = std::clamp(state.supremeGaugeRatio + (energyPct / 100.0), 0.0, 1.0);
    state.supremeSkillReady = (state.supremeGaugeRatio >= 1.0 - 1e-9);
    if (result != nullptr) {
        result->energyGained += (state.supremeGaugeRatio - before) * 100.0;
    }
}

void BattleSimulator::resolveHandMerges(BattleState& state, SimStepResult& result) const {
    compactHand(state);
    const auto& energyCfg = kb_.combatWeights().energy;

    bool mergedAny = true;
    while (mergedAny) {
        mergedAny = false;
        for (std::size_t i = 0; i + 1 < state.hand.size(); ++i) {
            if (!cardsCanMerge(state.hand[i], state.hand[i + 1])) {
                continue;
            }
            const int prevRank = state.hand[i].starRank;
            const bool isEnergy = state.hand[i].isEnergyCard;
            const int ownerId = state.hand[i].ownerCharacterId;

            state.hand[i].starRank = std::min(3, prevRank + 1);
            state.hand[i].hasWeakBadge = state.hand[i].hasWeakBadge || state.hand[i + 1].hasWeakBadge;
            state.hand[i].hasUniversalWeak = state.hand[i].hasUniversalWeak || state.hand[i + 1].hasUniversalWeak;
            state.hand[i + 1] = HandCard{};
            state.hand[i + 1].occupied = false;

            ++result.mergesTriggered;
            addSupremeEnergy(state, energyCfg.energyOnNaturalMerge, &result);

            // Regra rigida de dominio: SOMENTE fusao natural/movimento 2*+2*->3* de carta de personagem
            // dispara Liberação de Forca (Power Burst) e Weak universal.
            if (!isEnergy && prevRank == 2 && state.hand[i].starRank == 3) {
                state.hand[i].isPowerBurst = true;
                result.powerBurstTriggered = true;
                for (auto& ally : state.allies) {
                    if (ally.characterId == ownerId && ally.isAlive()) {
                        ally.universalWeakActive = true;
                    }
                }
                syncUniversalWeakOnHand(state, ownerId, true);
            }

            compactHand(state);
            mergedAny = true;
            break;
        }
    }
}

void BattleSimulator::applyRankUpToCard(BattleState& state, int slotIndex, int levels) const {
    if (slotIndex < 0 || static_cast<std::size_t>(slotIndex) >= state.hand.size() || levels <= 0) {
        return;
    }
    auto& card = state.hand[static_cast<std::size_t>(slotIndex)];
    if (!card.occupied || card.isEnergyCard) {
        return;
    }
    // Rank-Up por efeito de skill/passiva eleva estrelas SEM disparar Power Burst nem universalWeak.
    card.starRank = std::clamp(card.starRank + levels, 1, 3);
}

std::vector<SimAction> BattleSimulator::generateLegalActions(const BattleState& state) const {
    std::vector<SimAction> actions;
    if (state.remainingActionSlots() <= 0 || evaluateOutcome(state) != BattleOutcome::Ongoing) {
        return actions;
    }

    // Coleta inimigos vivos e verifica Provoke
    std::vector<int> livingEnemySlots;
    std::vector<int> provokingEnemySlots;
    for (std::size_t i = 0; i < state.enemies.size(); ++i) {
        const auto& e = state.enemies[i];
        if (!e.isAlive() || e.isBackup) {
            continue;
        }
        const int slot = (e.slotIndex >= 0) ? e.slotIndex : static_cast<int>(i);
        livingEnemySlots.push_back(slot);
        if (e.isProvoking) {
            provokingEnemySlots.push_back(slot);
        }
    }
    const std::vector<int>& validEnemyTargets =
        provokingEnemySlots.empty() ? livingEnemySlots : provokingEnemySlots;

    // 1. PlayCard
    for (std::size_t i = 0; i < state.hand.size(); ++i) {
        const auto& card = state.hand[i];
        if (!card.occupied || !card.isUsable) {
            continue;
        }
        const int slotIdx = static_cast<int>(i);
        if (card.isEnergyCard) {
            actions.push_back(SimAction{SimActionType::PlayCard, slotIdx, -1, -1});
            continue;
        }

        const UnitState* owner = findAllyForCardConst(state, card);
        if (owner == nullptr || !owner->isAlive() || owner->isStunned) {
            continue;
        }

        bool isSingleEnemyTarget = true;
        if (card.ownerCharacterId > 0) {
            if (const auto* ps = kb_.findParsedSkills(std::to_string(card.ownerCharacterId))) {
                const std::string t = toLowerCopy(ps->activeSkill.target);
                if (t == "all_enemies" || t == "all_allies" || t == "self") {
                    isSingleEnemyTarget = false;
                }
            }
        }

        if (isSingleEnemyTarget) {
            for (int targetSlot : validEnemyTargets) {
                actions.push_back(SimAction{SimActionType::PlayCard, slotIdx, targetSlot, -1});
            }
        } else {
            actions.push_back(SimAction{SimActionType::PlayCard, slotIdx, -1, -1});
        }
    }

    // 2. MoveCard: gera APENAS movimentos que resultem imediatamente em fusao (suporta mao com buracos)
    std::vector<int> occSlots;
    occSlots.reserve(state.hand.size());
    for (std::size_t i = 0; i < state.hand.size(); ++i) {
        if (state.hand[i].occupied) {
            occSlots.push_back(static_cast<int>(i));
        }
    }
    const int occupiedCount = static_cast<int>(occSlots.size());
    for (int a = 0; a < occupiedCount; ++a) {
        for (int b = 0; b < occupiedCount; ++b) {
            if (a == b) {
                continue;
            }
            // Simula reordenacao local sobre as cartas ocupadas para checar adjacencia fundivel
            std::vector<HandCard> temp;
            temp.reserve(static_cast<std::size_t>(occupiedCount));
            for (int slotIdx : occSlots) {
                temp.push_back(state.hand[static_cast<std::size_t>(slotIdx)]);
            }
            HandCard moved = temp[static_cast<std::size_t>(a)];
            temp.erase(temp.begin() + a);
            temp.insert(temp.begin() + b, moved);

            bool createsMerge = false;
            if (b > 0 && cardsCanMerge(temp[static_cast<std::size_t>(b - 1)], temp[static_cast<std::size_t>(b)])) {
                createsMerge = true;
            }
            if (b + 1 < occupiedCount &&
                cardsCanMerge(temp[static_cast<std::size_t>(b)], temp[static_cast<std::size_t>(b + 1)])) {
                createsMerge = true;
            }
            if (createsMerge) {
                actions.push_back(SimAction{SimActionType::MoveCard,
                                            occSlots[static_cast<std::size_t>(a)],
                                            -1,
                                            occSlots[static_cast<std::size_t>(b)]});
            }
        }
    }

    // 3. UseSupremeSkill
    if (state.supremeGaugeRatio >= 1.0 - 1e-9 && !state.supremeUsedThisTurn) {
        actions.push_back(SimAction{SimActionType::UseSupremeSkill, -1, -1, -1});
    }

    return actions;
}

double BattleSimulator::computeMitigatedDamage(double rawAtk,
                                               double rawDef,
                                               double skillMult,
                                               double attrMult,
                                               double modeMult,
                                               const UnitState& attacker,
                                               const UnitState& defender,
                                               std::mt19937* rng) const {
    const auto& dmgCfg = kb_.combatWeights().damage;
    const auto& mechCfg = kb_.combatWeights().mechanics;

    const double effAtk = std::max(1.0, rawAtk * (1.0 + attacker.atkBuffPct / 100.0));
    const double effDef = std::max(0.0, rawDef * (1.0 + defender.defBuffPct / 100.0));

    // Curva hiperbolica limpa: atk * atk / (atk + def_mitigation_k * def)
    // Protegida contra divisao por zero quando denom <= 0.
    const double denom = effAtk + dmgCfg.defMitigationK * effDef;
    const double baseDamage = (denom > 1e-9) ? ((effAtk * effAtk) / denom) : effAtk;

    double critFactor = 1.0 + dmgCfg.baseCritRate * (dmgCfg.baseCritMult - 1.0);
    double varianceFactor = 0.5 * (dmgCfg.varianceMin + dmgCfg.varianceMax);
    if (rng != nullptr) {
        std::uniform_real_distribution<double> u01(0.0, 1.0);
        critFactor = (u01(*rng) < dmgCfg.baseCritRate) ? dmgCfg.baseCritMult : 1.0;
        std::uniform_real_distribution<double> uVar(dmgCfg.varianceMin, dmgCfg.varianceMax);
        varianceFactor = uVar(*rng);
    }

    const double dmgBuffFactor = std::max(0.1, 1.0 + attacker.dmgBuffPct / 100.0);
    const double dmgRedFactor = std::clamp(1.0 - defender.dmgReductionPct / 100.0, 0.05, 2.0);
    const double vulnFactor = (defender.vulnerableTurns > 0)
                                  ? (1.0 + (defender.vulnerablePct > 0.0 ? defender.vulnerablePct
                                                                         : mechCfg.vulnerableDefaultPct) / 100.0)
                                  : 1.0;
    const double incapFactor = defender.isIncapacitated
                                   ? (1.0 + mechCfg.incapacitateBonusDmgPct / 100.0)
                                   : 1.0;

    const double finalDmg = baseDamage * skillMult * attrMult * modeMult *
                            dmgBuffFactor * dmgRedFactor * vulnFactor * incapFactor *
                            critFactor * varianceFactor;
    return std::max(dmgCfg.minDamageFloor, finalDmg);
}

void BattleSimulator::applyDamageToUnit(UnitState& target,
                                        double damage,
                                        bool appliesWeak,
                                        const UnitState* attacker,
                                        SimStepResult& result) const {
    if (!target.isAlive()) {
        return;
    }
    const auto& dmgCfg = kb_.combatWeights().damage;
    const auto& mechCfg = kb_.combatWeights().mechanics;

    double effectiveDmg = damage;
    if (target.blockStacks > 0) {
        effectiveDmg = std::max(dmgCfg.minDamageFloor, effectiveDmg * dmgCfg.blockDamageMult);
        --target.blockStacks;
        ++result.blocksBroken;
    }

    // Inicializa shieldHp a partir de shieldRatio (compatibilidade com BattlePerception)
    if (target.shieldHp <= 0.0 && target.shieldRatio > 0.0) {
        target.shieldHp = target.shieldRatio * resolveUnitMaxHp(target);
    }

    // Dano entra primeiro no escudo (shieldHp)
    if (target.shieldHp > 0.0) {
        if (effectiveDmg >= target.shieldHp) {
            const double overflow = effectiveDmg - target.shieldHp;
            target.shieldHp = 0.0;
            syncShieldRatio(target);
            ++result.shieldsBroken;

            // Gancho onShieldBreak (ex.: Potencial Smash)
            double breakBonus = 0.0;
            if (attacker != nullptr && attacker->hasSmashPotential && mechCfg.shieldBreakBonusDmgPct > 0.0) {
                breakBonus = effectiveDmg * (mechCfg.shieldBreakBonusDmgPct / 100.0);
            }
            const double hpBefore = resolveUnitCurrentHp(target);
            setUnitHp(target, hpBefore - (overflow + breakBonus));
            const double dealt = effectiveDmg + breakBonus;
            result.totalDamage += dealt;
            result.maxSingleHit = std::max(result.maxSingleHit, dealt);
        } else {
            target.shieldHp -= effectiveDmg;
            syncShieldRatio(target);
            result.totalDamage += effectiveDmg;
            result.maxSingleHit = std::max(result.maxSingleHit, effectiveDmg);
        }
    } else {
        const double hpBefore = resolveUnitCurrentHp(target);
        setUnitHp(target, hpBefore - effectiveDmg);
        result.totalDamage += effectiveDmg;
        result.maxSingleHit = std::max(result.maxSingleHit, effectiveDmg);
    }

    if (!target.isAlive()) {
        ++result.kills;
        return;
    }

    // Acumulo de Weak -> Atordoar (nao cancela stunned ao tomar dano)
    if (appliesWeak) {
        const int threshold = (target.weakMax > 0) ? target.weakMax : mechCfg.weakThresholdDefault;
        target.weakMax = threshold;
        ++target.weakCurrent;
        if (target.weakCurrent >= target.weakMax) {
            target.weakCurrent = 0;
            target.isStunned = true;
            target.stunTurns = std::max(target.stunTurns, mechCfg.weakStunTurns);
            result.weakStunTriggered = true;
        }
    }
}

void BattleSimulator::applyHealingToUnit(UnitState& target,
                                         double healAmount,
                                         SimStepResult& result) const {
    if (!target.isAlive() || healAmount <= 0.0) {
        return;
    }
    if (target.isLethal) {
        return;
    }
    const double hpBefore = resolveUnitCurrentHp(target);
    const double maxHp = resolveUnitMaxHp(target);
    const double actualHeal = std::min(healAmount, std::max(0.0, maxHp - hpBefore));
    setUnitHp(target, hpBefore + actualHeal);
    result.totalHealing += actualHeal;
}

void BattleSimulator::applyDispelToUnit(UnitState& target) const {
    target.isStunned = false;
    target.stunTurns = 0;
    target.isLethal = false;
    target.lethalTurns = 0;
    target.vulnerableTurns = 0;
    target.vulnerablePct = 0.0;
    if (target.defBuffPct < 0.0) {
        target.defBuffPct = 0.0;
    }
    target.buffs.erase(
        std::remove_if(target.buffs.begin(), target.buffs.end(),
                       [](const BuffInstance& b) { return b.isDebuff; }),
        target.buffs.end());
}

void BattleSimulator::applyParsedEffects(BattleState& state,
                                         UnitState& actor,
                                         UnitState* primaryTarget,
                                         const std::vector<ParsedEffectDef>& effects,
                                         SimStepResult& result) const {
    const auto& mechCfg = kb_.combatWeights().mechanics;

    for (const auto& ef : effects) {
        const std::string op = toLowerCopy(ef.op);
        const std::string eid = toLowerCopy(ef.effectId);
        const std::string tgt = toLowerCopy(ef.target);
        const int dur = (ef.durationTurns > 0) ? ef.durationTurns : 2;

        std::vector<UnitState*> targets;
        if (tgt == "self") {
            targets.push_back(&actor);
        } else if (tgt == "all_allies") {
            for (auto& a : state.allies) {
                if (a.isAlive() && !a.isBackup) {
                    targets.push_back(&a);
                }
            }
        } else if (tgt == "all_enemies") {
            for (auto& e : state.enemies) {
                if (e.isAlive() && !e.isBackup) {
                    targets.push_back(&e);
                }
            }
        } else if (primaryTarget != nullptr && primaryTarget->isAlive()) {
            targets.push_back(primaryTarget);
        }

        if (op == "modify_skill_level") {
            const int levels = (ef.value >= 1.0) ? static_cast<int>(std::lround(ef.value)) : 1;
            for (std::size_t i = 0; i < state.hand.size(); ++i) {
                if (state.hand[i].occupied && !state.hand[i].isEnergyCard && state.hand[i].starRank < 3) {
                    applyRankUpToCard(state, static_cast<int>(i), levels);
                    break;
                }
            }
            continue;
        }

        for (UnitState* u : targets) {
            if (u == nullptr || !u->isAlive()) {
                continue;
            }
            if (containsToken(eid, "dispel") || containsToken(eid, "cleanse") || op == "dispel") {
                applyDispelToUnit(*u);
            } else if (containsToken(eid, "lethal")) {
                u->isLethal = true;
                u->lethalTurns = std::max(u->lethalTurns, dur);
            } else if (containsToken(eid, "provoke") || containsToken(eid, "taunt")) {
                u->isProvoking = true;
                u->provokeTurns = std::max(u->provokeTurns, dur);
            } else if (containsToken(eid, "vuln") ||
                       (op == "modify_damage_taken" && ef.value > 0.0)) {
                u->vulnerableTurns = std::max(u->vulnerableTurns, dur);
                u->vulnerablePct = std::max(u->vulnerablePct,
                                            (ef.value > 0.0) ? ef.value : mechCfg.vulnerableDefaultPct);
            } else if (op == "modify_damage_taken" && ef.value < 0.0) {
                u->dmgReductionPct = std::clamp(u->dmgReductionPct + std::abs(ef.value), -50.0, 80.0);
                u->dmgReductionTurns = std::max(u->dmgReductionTurns, dur);
            } else if (op == "modify_damage_dealt" && ef.value != 0.0) {
                u->dmgBuffPct = std::clamp(u->dmgBuffPct + ef.value, -60.0, 150.0);
                u->dmgBuffTurns = std::max(u->dmgBuffTurns, dur);
            } else if (containsToken(eid, "def") && ef.value != 0.0) {
                u->defBuffPct = std::clamp(u->defBuffPct + ef.value, -70.0, 150.0);
                u->defBuffTurns = std::max(u->defBuffTurns, dur);
            } else if (containsToken(eid, "atk") || containsToken(eid, "boost") ||
                       containsToken(eid, "basic_stats")) {
                u->atkBuffPct = std::clamp(u->atkBuffPct + ((ef.value != 0.0) ? ef.value : 15.0), -60.0, 150.0);
                u->atkBuffTurns = std::max(u->atkBuffTurns, dur);
            } else if (op == "shield" || containsToken(eid, "shield") || containsToken(eid, "aegis")) {
                const double shieldGain = resolveUnitAtk(actor) * ((ef.value > 0.0) ? (ef.value / 100.0) : 1.0);
                u->shieldHp += shieldGain;
                syncShieldRatio(*u);
            } else if (op == "heal" || containsToken(eid, "heal") || containsToken(eid, "restore")) {
                const double healVal = resolveUnitAtk(actor) * ((ef.value > 0.0) ? (ef.value / 100.0) : 1.0);
                applyHealingToUnit(*u, healVal, result);
            }
        }
    }
}

SimStepResult BattleSimulator::step(BattleState& state, const SimAction& action, std::mt19937* rng) const {
    SimStepResult result;
    if (evaluateOutcome(state) != BattleOutcome::Ongoing) {
        return result;
    }

    const auto& dmgCfg = kb_.combatWeights().damage;
    const auto& energyCfg = kb_.combatWeights().energy;
    const ModeDamageMultiplier modeMults = kb_.combatWeights().getModeMultiplier(state.modeId);

    if (action.type == SimActionType::Pass) {
        result.applied = true;
        return result;
    }

    if (action.type == SimActionType::UseSupremeSkill) {
        if (state.supremeGaugeRatio < 1.0 - 1e-9 || state.supremeUsedThisTurn) {
            return result;
        }
        // Seleciona maior ATK aliado vivo
        const UnitState* bestAlly = nullptr;
        double maxAtk = 0.0;
        for (const auto& a : state.allies) {
            if (a.isAlive() && !a.isBackup) {
                const double atk = resolveUnitAtk(a);
                if (bestAlly == nullptr || atk > maxAtk) {
                    bestAlly = &a;
                    maxAtk = atk;
                }
            }
        }
        if (bestAlly == nullptr) {
            return result;
        }

        const SupremeSkillDef* sup = !state.supremeSkillId.empty()
                                         ? kb_.findSupremeSkill(state.supremeSkillId)
                                         : kb_.findSupremeSkill("kagune_strike");
        const double mult = (sup != nullptr && sup->atkMultiplierPct > 0)
                                ? (static_cast<double>(sup->atkMultiplierPct) / 100.0)
                                : 4.0;
        const bool isAoe = (sup != nullptr && toLowerCopy(sup->target) == "all_enemies");

        const double totalModeMult = modeMults.allyDmgMult * modeMults.enemyDmgTakenMult;
        if (isAoe) {
            for (auto& enemy : state.enemies) {
                if (!enemy.isAlive() || enemy.isBackup) {
                    continue;
                }
                const double dmg = computeMitigatedDamage(
                    maxAtk, resolveUnitDef(enemy), mult, dmgCfg.neutralMult,
                    totalModeMult, *bestAlly, enemy, rng);
                applyDamageToUnit(enemy, dmg, false, bestAlly, result);
            }
        } else {
            UnitState* target = (action.targetSlot >= 0) ? findUnitBySlot(state.enemies, action.targetSlot) : nullptr;
            if (target == nullptr || !target->isAlive()) {
                for (auto& e : state.enemies) {
                    if (e.isAlive() && !e.isBackup) {
                        target = &e;
                        break;
                    }
                }
            }
            if (target != nullptr) {
                const double dmg = computeMitigatedDamage(
                    maxAtk, resolveUnitDef(*target), mult, dmgCfg.neutralMult,
                    totalModeMult, *bestAlly, *target, rng);
                applyDamageToUnit(*target, dmg, false, bestAlly, result);
            }
        }

        state.supremeGaugeRatio = 0.0;
        state.supremeSkillReady = false;
        state.supremeUsedThisTurn = true;
        result.applied = true;
        return result;
    }

    if (state.remainingActionSlots() <= 0) {
        return result;
    }

    if (action.type == SimActionType::MoveCard) {
        if (action.cardSlot < 0 || action.cardSlot >= 7 || action.moveToSlot < 0 || action.moveToSlot >= 7 ||
            action.cardSlot == action.moveToSlot) {
            return result;
        }
        if (!state.hand[static_cast<std::size_t>(action.cardSlot)].occupied) {
            return result;
        }

        std::vector<HandCard> cards;
        std::vector<int> occSlots;
        for (std::size_t i = 0; i < state.hand.size(); ++i) {
            if (state.hand[i].occupied) {
                cards.push_back(state.hand[i]);
                occSlots.push_back(static_cast<int>(i));
            }
        }
        int fromIdx = -1;
        int toIdx = -1;
        for (std::size_t k = 0; k < occSlots.size(); ++k) {
            if (occSlots[k] == action.cardSlot) {
                fromIdx = static_cast<int>(k);
            }
            if (occSlots[k] == action.moveToSlot) {
                toIdx = static_cast<int>(k);
            }
        }
        if (fromIdx < 0) {
            return result;
        }
        if (toIdx < 0) {
            // Aceita moveToSlot como posicao destino compactada valida caso nao seja um slot ocupado
            if (action.moveToSlot < static_cast<int>(cards.size())) {
                toIdx = action.moveToSlot;
            } else {
                return result;
            }
        }
        if (fromIdx == toIdx) {
            return result;
        }

        HandCard moved = cards[static_cast<std::size_t>(fromIdx)];
        cards.erase(cards.begin() + fromIdx);
        cards.insert(cards.begin() + toIdx, moved);

        const std::size_t startIdx = state.hand.size() - cards.size();
        for (std::size_t i = 0; i < state.hand.size(); ++i) {
            if (i < startIdx) {
                state.hand[i] = HandCard{};
                state.hand[i].slotIndex = static_cast<int>(i);
                state.hand[i].occupied = false;
            } else {
                state.hand[i] = cards[i - startIdx];
                state.hand[i].slotIndex = static_cast<int>(i);
            }
        }

        ++state.usedActionSlots;
        resolveHandMerges(state, result);
        result.applied = true;
        return result;
    }

    if (action.type == SimActionType::PlayCard) {
        if (action.cardSlot < 0 || action.cardSlot >= 7) {
            return result;
        }
        const HandCard played = state.hand[static_cast<std::size_t>(action.cardSlot)];
        if (!played.occupied || !played.isUsable) {
            return result;
        }

        UnitState* actor = nullptr;
        if (!played.isEnergyCard) {
            actor = findAllyForCard(state, played);
            if (actor == nullptr || !actor->isAlive() || actor->isStunned) {
                return result;
            }
        }

        // Remove carta jogada da mao e consome 1 slot de acao
        state.hand[static_cast<std::size_t>(action.cardSlot)] = HandCard{};
        state.hand[static_cast<std::size_t>(action.cardSlot)].occupied = false;
        ++state.usedActionSlots;

        if (played.isEnergyCard) {
            double gain = energyCfg.energyCard1Star;
            if (played.starRank == 2) {
                gain = energyCfg.energyCard2Star;
            } else if (played.starRank >= 3) {
                gain = energyCfg.energyCard3Star;
            }
            addSupremeEnergy(state, gain, &result);
            resolveHandMerges(state, result);
            result.applied = true;
            return result;
        }

        addSupremeEnergy(state, energyCfg.energyOnCardPlay, &result);

        if (actor != nullptr && actor->isAlive()) {
            const int starIdx = std::clamp(played.starRank, 1, 3) - 1;
            const ParsedCharacterSkillsDef* ps =
                (played.ownerCharacterId > 0)
                    ? kb_.findParsedSkills(std::to_string(played.ownerCharacterId))
                    : nullptr;

            double skillMult = dmgCfg.fallbackSkillMultByStar[static_cast<std::size_t>(starIdx)];
            std::string targetMode = "single_enemy";
            std::string category = "atk";
            const ParsedActiveRankDef* matchedRank = nullptr;

            if (ps != nullptr) {
                targetMode = toLowerCopy(ps->activeSkill.target);
                category = toLowerCopy(ps->activeSkill.skillCategory);
                for (const auto& r : ps->activeSkill.ranks) {
                    if (r.stars == played.starRank) {
                        matchedRank = &r;
                        break;
                    }
                }
                if (matchedRank == nullptr && !ps->activeSkill.ranks.empty()) {
                    matchedRank = &ps->activeSkill.ranks[std::min<std::size_t>(
                        static_cast<std::size_t>(starIdx), ps->activeSkill.ranks.size() - 1)];
                }
                if (matchedRank != nullptr && matchedRank->multiplierMaxPct > 0.0) {
                    skillMult = matchedRank->multiplierMaxPct / 100.0;
                }
            }

            const bool useUniversalWeak = played.hasUniversalWeak || actor->universalWeakActive;
            const double totalModeMult = modeMults.allyDmgMult * modeMults.enemyDmgTakenMult;

            UnitState* primaryTarget = nullptr;
            if (targetMode == "single_enemy") {
                // Respeita Provoke tambem em step() para 100% de consistencia com generateLegalActions
                UnitState* provokingEnemy = nullptr;
                for (auto& e : state.enemies) {
                    if (e.isAlive() && !e.isBackup && e.isProvoking) {
                        provokingEnemy = &e;
                        break;
                    }
                }
                primaryTarget = findUnitBySlot(state.enemies, action.targetSlot);
                if (provokingEnemy != nullptr && (primaryTarget == nullptr || !primaryTarget->isAlive() || !primaryTarget->isProvoking)) {
                    primaryTarget = provokingEnemy;
                }
                if (primaryTarget == nullptr || !primaryTarget->isAlive()) {
                    for (auto& e : state.enemies) {
                        if (e.isAlive() && !e.isBackup) {
                            primaryTarget = &e;
                            break;
                        }
                    }
                }
            }

            const bool dealsDamage =
                (targetMode == "single_enemy" || targetMode == "all_enemies") &&
                (ps == nullptr || (matchedRank != nullptr && matchedRank->multiplierMaxPct > 0.0) || category == "atk");

            if (dealsDamage) {
                if (targetMode == "all_enemies") {
                    const double aoeFactor = (ps == nullptr) ? dmgCfg.aoeDefaultMultFactor : 1.0;
                    for (auto& enemy : state.enemies) {
                        if (!enemy.isAlive() || enemy.isBackup) {
                            continue;
                        }
                        const double attrMult = kb_.getAttributeMultiplier(actor->attribute, enemy.attribute);
                        const bool hasAdv = (attrMult > 1.0 + 1e-6);
                        const double dmg = computeMitigatedDamage(
                            resolveUnitAtk(*actor), resolveUnitDef(enemy),
                            skillMult * aoeFactor, attrMult, totalModeMult, *actor, enemy, rng);
                        applyDamageToUnit(enemy, dmg, hasAdv || useUniversalWeak, actor, result);
                    }
                } else if (primaryTarget != nullptr && primaryTarget->isAlive()) {
                    const double attrMult = kb_.getAttributeMultiplier(actor->attribute, primaryTarget->attribute);
                    const bool hasAdv = (attrMult > 1.0 + 1e-6);
                    const double dmg = computeMitigatedDamage(
                        resolveUnitAtk(*actor), resolveUnitDef(*primaryTarget),
                        skillMult, attrMult, totalModeMult, *actor, *primaryTarget, rng);
                    applyDamageToUnit(*primaryTarget, dmg, hasAdv || useUniversalWeak, actor, result);
                }
            }

            if (matchedRank != nullptr && !matchedRank->effects.empty()) {
                applyParsedEffects(state, *actor, primaryTarget, matchedRank->effects, result);
            }

            // Consome universalWeak na 1a carta usada pelo personagem
            if (useUniversalWeak) {
                actor->universalWeakActive = false;
                syncUniversalWeakOnHand(state, actor->characterId, false);
            }
        }

        resolveHandMerges(state, result);
        result.applied = true;
        return result;
    }

    return result;
}

void BattleSimulator::simulateEnemyTurn(BattleState& state, std::mt19937* rng) const {
    if (evaluateOutcome(state) != BattleOutcome::Ongoing) {
        return;
    }
    const auto& dmgCfg = kb_.combatWeights().damage;
    const auto& energyCfg = kb_.combatWeights().energy;
    const ModeDamageMultiplier modeMults = kb_.combatWeights().getModeMultiplier(state.modeId);

    for (auto& enemy : state.enemies) {
        if (!enemy.isAlive() || enemy.isBackup || enemy.isStunned) {
            continue;
        }
        // Seleciona alvo aliado (respeitando Provoke aliado)
        UnitState* target = nullptr;
        for (auto& a : state.allies) {
            if (a.isAlive() && !a.isBackup && a.isProvoking) {
                target = &a;
                break;
            }
        }
        if (target == nullptr) {
            for (auto& a : state.allies) {
                if (a.isAlive() && !a.isBackup) {
                    target = &a;
                    break;
                }
            }
        }
        if (target == nullptr) {
            break;
        }

        const double skillMult = (enemy.nextIntent == ActionIntentType::Ultimate)
                                     ? dmgCfg.enemyUltimateMult
                                     : 1.0;
        const double attrMult = kb_.getAttributeMultiplier(enemy.attribute, target->attribute);
        const double dmg = computeMitigatedDamage(
            resolveUnitAtk(enemy), resolveUnitDef(*target),
            skillMult, attrMult, modeMults.enemyDmgMult, enemy, *target, rng);

        SimStepResult dummy;
        applyDamageToUnit(*target, dmg, false, &enemy, dummy);
        addSupremeEnergy(state, energyCfg.energyOnHitTaken, nullptr);
    }
}

void BattleSimulator::startNextPlayerTurn(BattleState& state, std::mt19937* rng) const {
    const auto& mechCfg = kb_.combatWeights().mechanics;

    auto tickUnit = [&](UnitState& u) {
        if (!u.isAlive()) {
            return;
        }
        // Gancho onTurnEndWithShield
        if (u.shieldHp > 0.0 && u.cleansesWeakWithShield && mechCfg.shieldTurnEndWeakCleanse > 0) {
            u.weakCurrent = std::max(0, u.weakCurrent - mechCfg.shieldTurnEndWeakCleanse);
        }
        if (u.stunTurns > 0) {
            --u.stunTurns;
            if (u.stunTurns == 0) {
                u.isStunned = false;
            }
        }
        if (u.provokeTurns > 0) {
            --u.provokeTurns;
            if (u.provokeTurns == 0) {
                u.isProvoking = false;
            }
        }
        if (u.lethalTurns > 0) {
            --u.lethalTurns;
            if (u.lethalTurns == 0) {
                u.isLethal = false;
            }
        }
        if (u.vulnerableTurns > 0) {
            --u.vulnerableTurns;
            if (u.vulnerableTurns == 0) {
                u.vulnerablePct = 0.0;
            }
        }
        if (u.atkBuffTurns > 0) {
            --u.atkBuffTurns;
            if (u.atkBuffTurns == 0) {
                u.atkBuffPct = 0.0;
            }
        }
        if (u.defBuffTurns > 0) {
            --u.defBuffTurns;
            if (u.defBuffTurns == 0) {
                u.defBuffPct = 0.0;
            }
        }
        if (u.dmgBuffTurns > 0) {
            --u.dmgBuffTurns;
            if (u.dmgBuffTurns == 0) {
                u.dmgBuffPct = 0.0;
            }
        }
        if (u.dmgReductionTurns > 0) {
            --u.dmgReductionTurns;
            if (u.dmgReductionTurns == 0) {
                u.dmgReductionPct = 0.0;
            }
        }
    };

    for (auto& a : state.allies) {
        tickUnit(a);
    }
    for (auto& e : state.enemies) {
        tickUnit(e);
    }

    ++state.turnNumber;
    state.supremeUsedThisTurn = false;

    const int livingAllies = countLiving(state.allies);
    state.maxActionSlots = std::clamp(livingAllies, 1, 4);
    state.usedActionSlots = 0;

    // Coleta aliados vivos para reposicao de mao ate 7 cartas
    std::vector<const UnitState*> activeAllies;
    for (const auto& a : state.allies) {
        if (a.isAlive() && !a.isBackup) {
            activeAllies.push_back(&a);
        }
    }
    if (activeAllies.empty()) {
        return;
    }

    compactHand(state);
    std::size_t rrCursor = static_cast<std::size_t>(std::max(0, state.turnNumber));
    for (std::size_t i = 0; i < state.hand.size(); ++i) {
        if (state.hand[i].occupied) {
            continue;
        }
        HandCard drawn;
        drawn.slotIndex = static_cast<int>(i);
        drawn.occupied = true;
        drawn.starRank = 1;
        drawn.isUsable = true;

        if (rng != nullptr) {
            std::uniform_real_distribution<double> u01(0.0, 1.0);
            if (u01(*rng) < 0.10) {
                drawn.isEnergyCard = true;
            } else {
                std::uniform_int_distribution<std::size_t> pick(0, activeAllies.size() - 1);
                const UnitState* owner = activeAllies[pick(*rng)];
                drawn.ownerCharacterId = owner->characterId;
                drawn.ownerUnitSlot = owner->slotIndex;
                drawn.hasUniversalWeak = owner->universalWeakActive;
            }
        } else {
            const UnitState* owner = activeAllies[rrCursor % activeAllies.size()];
            ++rrCursor;
            drawn.ownerCharacterId = owner->characterId;
            drawn.ownerUnitSlot = owner->slotIndex;
            drawn.hasUniversalWeak = owner->universalWeakActive;
        }
        state.hand[i] = drawn;
    }

    // Fusao automatica natural ao comprar cartas de inicio de turno
    SimStepResult drawResult;
    resolveHandMerges(state, drawResult);
}

} // namespace tgbot
