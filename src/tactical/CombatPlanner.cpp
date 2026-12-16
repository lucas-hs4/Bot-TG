#include "tactical/CombatPlanner.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <random>
#include <sstream>
#include <unordered_map>

namespace tgbot {

namespace {

struct BeamNode {
    BattleState state;
    std::vector<SimAction> actions;
    double turnDamage = 0.0;
    double bestSingleHit = 0.0;
    int kills = 0;
    int merges = 0;
    int blocksBroken = 0;
    int shieldsBroken = 0;
    bool powerBurst = false;
    bool weakStun = false;
    double score = -1e18;
};

int countLivingUnits(const std::vector<UnitState>& units) noexcept {
    int count = 0;
    for (const auto& u : units) {
        if (u.isAlive() && !u.isBackup) {
            ++count;
        }
    }
    return count;
}

double sumHpRatio(const std::vector<UnitState>& units) noexcept {
    double sum = 0.0;
    for (const auto& u : units) {
        if (u.isAlive() && !u.isBackup) {
            sum += std::clamp(u.hpRatio, 0.0, 1.0);
        }
    }
    return sum;
}

std::uint64_t computeStateSignature(const BattleState& st) noexcept {
    std::uint64_t h = 14695981039346656037ULL;
    auto mix = [&](std::uint64_t v) noexcept {
        h ^= v;
        h *= 1099511628211ULL;
    };
    mix(static_cast<std::uint64_t>(st.usedActionSlots));
    mix(static_cast<std::uint64_t>(st.supremeUsedThisTurn ? 1 : 0));
    mix(static_cast<std::uint64_t>(std::lround(st.supremeGaugeRatio * 100.0)));
    for (const auto& e : st.enemies) {
        mix(static_cast<std::uint64_t>(e.isAlive() ? 1 : 0));
        mix(static_cast<std::uint64_t>(std::lround(e.hpRatio * 1000.0)));
        mix(static_cast<std::uint64_t>(e.blockStacks));
        mix(static_cast<std::uint64_t>(e.isStunned ? 1 : 0));
        mix(static_cast<std::uint64_t>(e.vulnerableTurns));
        mix(static_cast<std::uint64_t>(e.weakCurrent));
        mix(static_cast<std::uint64_t>(std::lround(e.shieldHp)));
        mix(static_cast<std::uint64_t>(std::lround(e.defBuffPct)));
    }
    for (const auto& a : st.allies) {
        mix(static_cast<std::uint64_t>(a.isAlive() ? 1 : 0));
        mix(static_cast<std::uint64_t>(std::lround(a.hpRatio * 1000.0)));
        mix(static_cast<std::uint64_t>(std::lround(a.shieldHp)));
        mix(static_cast<std::uint64_t>(std::lround(a.atkBuffPct)));
        mix(static_cast<std::uint64_t>(a.universalWeakActive ? 1 : 0));
    }
    for (const auto& c : st.hand) {
        if (!c.occupied) {
            mix(0ULL);
        } else {
            mix(static_cast<std::uint64_t>(c.ownerCharacterId * 32 + c.starRank * 4 +
                                           (c.isEnergyCard ? 2 : 0) + (c.hasUniversalWeak ? 1 : 0)));
        }
    }
    return h;
}

} // namespace

const char* toString(BattleObjective obj) noexcept {
    switch (obj) {
        case BattleObjective::WinAndSurvive:    return "WinAndSurvive";
        case BattleObjective::StarConditions:   return "StarConditions";
        case BattleObjective::MaxSingleHitNuke: return "MaxSingleHitNuke";
        case BattleObjective::Unknown:
        default:                                return "Unknown";
    }
}

CombatPlanner::CombatPlanner(const KnowledgeBase& kb, const BattleSimulator& sim) noexcept
    : kb_(kb), sim_(sim) {}

void CombatPlanner::hydrateStateForSimulation(BattleState& state,
                                              const std::string& modeId) const {
    if (state.modeId.empty()) {
        state.modeId = modeId.empty() ? "provacao_infinita" : modeId;
    }
    if (state.turnNumber <= 0) {
        state.turnNumber = 1;
    }
    if (state.maxTurns <= 0) {
        if (const auto* modeCfg = kb_.findMode(state.modeId)) {
            if (modeCfg->turnLimit.has_value() && *modeCfg->turnLimit > 0) {
                state.maxTurns = *modeCfg->turnLimit;
            }
        }
    }

    const int defaultWeakMax = kb_.combatWeights().mechanics.weakThresholdDefault;

    auto hydrateUnit = [&](UnitState& u, bool isAlly) {
        if (u.characterId > 0) {
            if (const auto* ch = kb_.findCharacter(std::to_string(u.characterId))) {
                if (u.name.empty()) {
                    u.name = ch->name;
                }
                if (u.attribute == AttributeId::Unknown) {
                    u.attribute = ch->attribute;
                }
            }
        }
        if (!u.hpMax.has_value() || *u.hpMax <= 0) {
            u.hpMax = 100000;
        }
        if (!u.hpCurrent.has_value()) {
            if (u.alive) {
                const int cur = static_cast<int>(std::lround(std::clamp(u.hpRatio, 0.0, 1.0) * (*u.hpMax)));
                u.hpCurrent = std::max(1, cur);
            } else {
                u.hpCurrent = 0;
            }
        }
        if (!u.atkTotal.has_value() || *u.atkTotal <= 0) {
            u.atkTotal = isAlly ? 15000 : 12000;
        }
        if (!u.defTotal.has_value() || *u.defTotal < 0) {
            u.defTotal = isAlly ? 5000 : 4500;
        }
        if (u.weakMax <= 0) {
            u.weakMax = defaultWeakMax;
        }
        if (u.shieldHp <= 0.0 && u.shieldRatio > 0.0) {
            u.shieldHp = u.shieldRatio * static_cast<double>(*u.hpMax);
        }
    };

    for (auto& a : state.allies) {
        hydrateUnit(a, true);
    }
    for (auto& e : state.enemies) {
        hydrateUnit(e, false);
    }
}

double CombatPlanner::scoreTurnEndState(const BattleState& initialState,
                                        const BattleState& afterPlayerTurn,
                                        double turnDamage,
                                        double bestSingleHit,
                                        int kills,
                                        int merges,
                                        int blocksBroken,
                                        int shieldsBroken,
                                        bool powerBurst,
                                        bool weakStun,
                                        BattleObjective objective) const {
    const BattleOutcome outcomeNow = sim_.evaluateOutcome(afterPlayerTurn);
    if (outcomeNow == BattleOutcome::AllyVictory) {
        double winBonus = 100000.0 + static_cast<double>(countLivingUnits(afterPlayerTurn.allies)) * 5000.0;
        if (objective == BattleObjective::MaxSingleHitNuke) {
            winBonus += bestSingleHit * 5.0 + turnDamage * 2.0;
        }
        return winBonus;
    }
    if (outcomeNow == BattleOutcome::EnemyVictory) {
        return -100000.0;
    }

    // Simula 1 resposta deterministica inimiga para medir sobrevivencia real
    BattleState probe = afterPlayerTurn;
    sim_.simulateEnemyTurn(probe, nullptr);

    const int initAllies = countLivingUnits(initialState.allies);
    const int afterAllies = countLivingUnits(probe.allies);
    const int allyDeaths = std::max(0, initAllies - afterAllies);

    const double initEnemyHpRatio = sumHpRatio(initialState.enemies);
    const double afterEnemyHpRatio = sumHpRatio(afterPlayerTurn.enemies);
    const double enemyHpDrop = std::max(0.0, initEnemyHpRatio - afterEnemyHpRatio);
    const double allyHpRemaining = sumHpRatio(probe.allies);

    // Bonus por neutralizar (abater ou atordoar) inimigos com Ultimate iminente
    double ultNeutralizedBonus = 0.0;
    for (std::size_t i = 0; i < initialState.enemies.size() && i < afterPlayerTurn.enemies.size(); ++i) {
        if (initialState.enemies[i].isAlive() &&
            initialState.enemies[i].nextIntent == ActionIntentType::Ultimate) {
            if (!afterPlayerTurn.enemies[i].isAlive() || afterPlayerTurn.enemies[i].isStunned) {
                ultNeutralizedBonus += 4500.0;
            }
        }
    }

    if (objective == BattleObjective::MaxSingleHitNuke) {
        // Alinhado a formula oficial do Desafio Semanal (0.004 total + 0.005 bestHit)
        double score = (turnDamage * 0.40) + (bestSingleHit * 1.25) +
                       static_cast<double>(kills) * 1500.0 +
                       static_cast<double>(merges) * 600.0 +
                       (powerBurst ? 1200.0 : 0.0) -
                       static_cast<double>(allyDeaths) * 4000.0;
        return score;
    }

    const double deathPenalty = (objective == BattleObjective::StarConditions) ? 25000.0 : 12000.0;
    double score = 0.0;
    score += static_cast<double>(kills) * 6000.0;
    score += enemyHpDrop * 8000.0;
    score += turnDamage * 0.05;
    score += ultNeutralizedBonus;
    score += static_cast<double>(blocksBroken) * 450.0;
    score += static_cast<double>(shieldsBroken) * 600.0;
    score += static_cast<double>(merges) * 750.0;
    score += powerBurst ? 1500.0 : 0.0;
    score += weakStun ? 2500.0 : 0.0;
    score += allyHpRemaining * 2000.0;
    score -= static_cast<double>(allyDeaths) * deathPenalty;
    if (sim_.evaluateOutcome(probe) == BattleOutcome::EnemyVictory) {
        score -= 50000.0;
    }
    return score;
}

SimAction CombatPlanner::pickGreedyRolloutAction(const BattleState& state,
                                                 BattleObjective objective) const {
    const auto legal = sim_.generateLegalActions(state);
    if (legal.empty()) {
        return SimAction{SimActionType::Pass, -1, -1, -1};
    }

    SimAction best = legal.front();
    double bestVal = -std::numeric_limits<double>::infinity();

    for (const auto& act : legal) {
        BattleState next = state;
        const SimStepResult res = sim_.step(next, act, nullptr);
        if (!res.applied) {
            continue;
        }
        double val = res.totalDamage * 0.1 +
                     static_cast<double>(res.kills) * 5000.0 +
                     static_cast<double>(res.mergesTriggered) * 600.0 +
                     (res.powerBurstTriggered ? 1200.0 : 0.0) +
                     (res.weakStunTriggered ? 2000.0 : 0.0) +
                     res.energyGained * 10.0;
        if (objective == BattleObjective::MaxSingleHitNuke) {
            val += res.totalDamage * 1.5;
        }
        if (act.type == SimActionType::UseSupremeSkill) {
            val += 1500.0;
        }
        if (val > bestVal) {
            bestVal = val;
            best = act;
        }
    }
    return best;
}

MonteCarloReport CombatPlanner::evaluateMonteCarlo(const BattleState& initialState,
                                                   const std::vector<SimAction>& firstTurnPlan,
                                                   const PlannerConfig& cfg) const {
    const auto t0 = std::chrono::steady_clock::now();
    MonteCarloReport rep;
    if (cfg.monteCarloRollouts <= 0) {
        return rep;
    }

    rep.rollouts = cfg.monteCarloRollouts;
    double sumTurns = 0.0;
    double sumAlliesAlive = 0.0;
    double sumTotalDamage = 0.0;
    double sumBestHit = 0.0;

    for (int r = 0; r < cfg.monteCarloRollouts; ++r) {
        std::mt19937 rng(cfg.baseSeed + static_cast<std::uint32_t>(r));
        BattleState st = initialState;
        double rolloutDmg = 0.0;
        double rolloutBestHit = 0.0;
        int turnsPlayed = 1;

        // 1. Executa o plano candidato no turno atual
        for (const auto& act : firstTurnPlan) {
            if (sim_.evaluateOutcome(st) != BattleOutcome::Ongoing) {
                break;
            }
            const SimStepResult res = sim_.step(st, act, &rng);
            rolloutDmg += res.totalDamage;
            rolloutBestHit = std::max(rolloutBestHit, res.maxSingleHit);
        }

        // 2. Continua o rollout com politica rapida 1-ply ate o desfecho ou maxRolloutTurns
        while (sim_.evaluateOutcome(st) == BattleOutcome::Ongoing &&
               turnsPlayed < cfg.maxRolloutTurns) {
            sim_.simulateEnemyTurn(st, &rng);
            if (sim_.evaluateOutcome(st) != BattleOutcome::Ongoing) {
                break;
            }
            sim_.startNextPlayerTurn(st, &rng);
            ++turnsPlayed;
            if (sim_.evaluateOutcome(st) != BattleOutcome::Ongoing) {
                break;
            }

            int safety = 0;
            while (st.remainingActionSlots() > 0 &&
                   sim_.evaluateOutcome(st) == BattleOutcome::Ongoing &&
                   safety < 6) {
                ++safety;
                const SimAction act = pickGreedyRolloutAction(st, cfg.objective);
                if (act.type == SimActionType::Pass) {
                    break;
                }
                const SimStepResult res = sim_.step(st, act, &rng);
                if (!res.applied) {
                    break;
                }
                rolloutDmg += res.totalDamage;
                rolloutBestHit = std::max(rolloutBestHit, res.maxSingleHit);
            }
        }

        const BattleOutcome out = sim_.evaluateOutcome(st);
        if (out == BattleOutcome::AllyVictory) {
            ++rep.wins;
        } else if (out == BattleOutcome::EnemyVictory) {
            ++rep.losses;
        } else {
            ++rep.turnLimits;
        }

        sumTurns += static_cast<double>(turnsPlayed);
        sumAlliesAlive += static_cast<double>(countLivingUnits(st.allies));
        sumTotalDamage += rolloutDmg;
        sumBestHit += rolloutBestHit;
    }

    const double denom = static_cast<double>(rep.rollouts);
    rep.winRate = static_cast<double>(rep.wins) / denom;
    rep.avgTurnsToEnd = sumTurns / denom;
    rep.avgAlliesAlive = sumAlliesAlive / denom;
    rep.avgTotalDamage = sumTotalDamage / denom;
    rep.avgBestSingleHit = sumBestHit / denom;

    const auto t1 = std::chrono::steady_clock::now();
    rep.elapsedMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
    return rep;
}

PlannedTurn CombatPlanner::planTurn(const BattleState& initialState,
                                    const PlannerConfig& cfg) const {
    const auto t0 = std::chrono::steady_clock::now();
    PlannedTurn bestPlan;

    const int maxDepth = std::min(cfg.maxActionsPerTurn, initialState.remainingActionSlots());
    if (maxDepth <= 0 || sim_.evaluateOutcome(initialState) != BattleOutcome::Ongoing) {
        return bestPlan;
    }

    BeamNode root;
    root.state = initialState;
    root.score = scoreTurnEndState(initialState, initialState, 0.0, 0.0, 0, 0, 0, 0, false, false, cfg.objective);

    std::vector<BeamNode> beam;
    beam.push_back(std::move(root));

    std::vector<BeamNode> completed;

    // Permite ate maxDepth + 1 passos para acomodar UseSupremeSkill (que nao consome slot)
    for (int depth = 0; depth < maxDepth + 1; ++depth) {
        std::vector<BeamNode> nextBeam;
        std::unordered_map<std::uint64_t, std::size_t> seenIdx;

        for (const auto& node : beam) {
            if (sim_.evaluateOutcome(node.state) != BattleOutcome::Ongoing) {
                completed.push_back(node);
                continue;
            }
            const int slotsUsedByPlan = node.state.usedActionSlots - initialState.usedActionSlots;
            if (slotsUsedByPlan >= maxDepth &&
                !(node.state.supremeGaugeRatio >= 1.0 - 1e-9 && !node.state.supremeUsedThisTurn)) {
                completed.push_back(node);
                continue;
            }

            const auto legal = sim_.generateLegalActions(node.state);
            if (legal.empty()) {
                completed.push_back(node);
                continue;
            }

            for (const auto& act : legal) {
                if (slotsUsedByPlan >= maxDepth && act.type != SimActionType::UseSupremeSkill) {
                    continue;
                }
                BeamNode child = node;
                const SimStepResult res = sim_.step(child.state, act, nullptr);
                if (!res.applied) {
                    continue;
                }
                child.actions.push_back(act);
                child.turnDamage += res.totalDamage;
                child.bestSingleHit = std::max(child.bestSingleHit, res.maxSingleHit);
                child.kills += res.kills;
                child.merges += res.mergesTriggered;
                child.blocksBroken += res.blocksBroken;
                child.shieldsBroken += res.shieldsBroken;
                child.powerBurst = child.powerBurst || res.powerBurstTriggered;
                child.weakStun = child.weakStun || res.weakStunTriggered;

                child.score = scoreTurnEndState(
                    initialState, child.state, child.turnDamage, child.bestSingleHit,
                    child.kills, child.merges, child.blocksBroken, child.shieldsBroken,
                    child.powerBurst, child.weakStun, cfg.objective);

                const std::uint64_t sig = computeStateSignature(child.state);
                const auto it = seenIdx.find(sig);
                if (it == seenIdx.end()) {
                    seenIdx.emplace(sig, nextBeam.size());
                    nextBeam.push_back(std::move(child));
                } else if (child.score > nextBeam[it->second].score) {
                    nextBeam[it->second] = std::move(child);
                }
            }
        }

        if (nextBeam.empty()) {
            break;
        }

        std::sort(nextBeam.begin(), nextBeam.end(),
                  [](const BeamNode& a, const BeamNode& b) { return a.score > b.score; });
        if (static_cast<int>(nextBeam.size()) > cfg.beamWidth) {
            nextBeam.resize(static_cast<std::size_t>(cfg.beamWidth));
        }
        beam = std::move(nextBeam);
    }

    for (auto& n : beam) {
        if (!n.actions.empty()) {
            completed.push_back(std::move(n));
        }
    }
    if (completed.empty()) {
        return bestPlan;
    }

    std::sort(completed.begin(), completed.end(),
              [](const BeamNode& a, const BeamNode& b) { return a.score > b.score; });

    const int mcCandidates = (cfg.monteCarloRollouts > 0)
                                 ? std::min<int>(std::max(1, cfg.topCandidatesForMc),
                                                 static_cast<int>(completed.size()))
                                 : 1;

    int winnerIdx = 0;
    MonteCarloReport winnerMc;
    double bestCombined = -std::numeric_limits<double>::infinity();

    for (int i = 0; i < mcCandidates; ++i) {
        MonteCarloReport mc;
        if (cfg.monteCarloRollouts > 0) {
            mc = evaluateMonteCarlo(initialState, completed[static_cast<std::size_t>(i)].actions, cfg);
        }
        double combined = completed[static_cast<std::size_t>(i)].score;
        if (cfg.monteCarloRollouts > 0) {
            if (cfg.objective == BattleObjective::MaxSingleHitNuke) {
                combined = mc.avgBestSingleHit * 1.5 + mc.avgTotalDamage * 0.3 +
                           completed[static_cast<std::size_t>(i)].score * 0.1;
            } else {
                combined = mc.winRate * 100000.0 + mc.avgAlliesAlive * 2000.0 +
                           completed[static_cast<std::size_t>(i)].score * 0.01;
            }
        }
        if (combined > bestCombined) {
            bestCombined = combined;
            winnerIdx = i;
            winnerMc = mc;
        }
    }

    const BeamNode& winNode = completed[static_cast<std::size_t>(winnerIdx)];
    bestPlan.actions = winNode.actions;
    bestPlan.heuristicScore = winNode.score;
    bestPlan.expectedTurnDamage = winNode.turnDamage;
    bestPlan.bestSingleHit = winNode.bestSingleHit;
    bestPlan.expectedKills = winNode.kills;
    bestPlan.expectedMerges = winNode.merges;
    bestPlan.triggersPowerBurst = winNode.powerBurst;
    bestPlan.triggersWeakStun = winNode.weakStun;
    bestPlan.monteCarlo = winnerMc;

    const auto t1 = std::chrono::steady_clock::now();
    bestPlan.elapsedMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
    return bestPlan;
}

std::string CombatPlanner::resolveCharacterName(const KnowledgeBase* kb, int characterId) {
    if (kb != nullptr && characterId > 0) {
        if (const auto* ch = kb->findCharacter(std::to_string(characterId))) {
            if (!ch->name.empty()) {
                return ch->name;
            }
        }
    }
    return "char#" + std::to_string(characterId);
}

std::string CombatPlanner::formatHandSummary(const BattleState& state, const KnowledgeBase* kb) {
    std::ostringstream oss;
    oss << "Mao:";
    bool any = false;
    for (std::size_t i = 0; i < state.hand.size(); ++i) {
        const auto& c = state.hand[i];
        if (!c.occupied) {
            continue;
        }
        any = true;
        oss << " [" << i << ":";
        if (c.isEnergyCard) {
            oss << "Carta de Energia " << c.starRank << "*";
        } else {
            oss << resolveCharacterName(kb, c.ownerCharacterId) << " " << c.starRank << "*";
        }
        if (c.hasUniversalWeak || c.hasWeakBadge) {
            oss << " WEAK";
        }
        oss << "]";
    }
    if (!any) {
        oss << " (vazia)";
    }
    return oss.str();
}

std::string CombatPlanner::formatAction(const SimAction& act,
                                        const BattleState& stateBefore,
                                        const KnowledgeBase* kb) {
    auto formatCardTag = [&](int slot) -> std::string {
        if (slot < 0 || slot >= 7 || !stateBefore.hand[static_cast<std::size_t>(slot)].occupied) {
            return {};
        }
        const auto& c = stateBefore.hand[static_cast<std::size_t>(slot)];
        std::ostringstream tag;
        tag << "[";
        if (c.isEnergyCard) {
            tag << "Carta de Energia " << c.starRank << "*";
        } else {
            tag << resolveCharacterName(kb, c.ownerCharacterId) << " " << c.starRank << "*";
        }
        if (c.hasUniversalWeak || c.hasWeakBadge) {
            tag << " WEAK";
        }
        tag << "]";
        return tag.str();
    };

    std::ostringstream oss;
    switch (act.type) {
        case SimActionType::PlayCard: {
            oss << "Jogar slot " << act.cardSlot;
            const std::string tag = formatCardTag(act.cardSlot);
            if (!tag.empty()) {
                oss << " " << tag;
            }
            if (act.targetSlot >= 0) {
                oss << " -> inimigo " << act.targetSlot;
            } else {
                oss << " -> time/AoE";
            }
            break;
        }
        case SimActionType::MoveCard: {
            oss << "Mover slot " << act.cardSlot;
            const std::string tag = formatCardTag(act.cardSlot);
            if (!tag.empty()) {
                oss << " " << tag;
            }
            oss << " -> slot " << act.moveToSlot;
            break;
        }
        case SimActionType::UseSupremeSkill:
            oss << "Usar Suprema ("
                << (stateBefore.supremeSkillId.empty() ? "default" : stateBefore.supremeSkillId) << ")";
            break;
        case SimActionType::Pass:
        default:
            oss << "Passar";
            break;
    }
    return oss.str();
}

} // namespace tgbot
