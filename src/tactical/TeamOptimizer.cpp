#include "tactical/TeamOptimizer.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <set>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace tgbot {

namespace {

std::string toLowerCopy(std::string s) {
    for (char& ch : s) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return s;
}

std::string orgToString(OrganizationId org) {
    switch (org) {
        case OrganizationId::Ccg:            return "ccg";
        case OrganizationId::Anteiku:        return "anteiku";
        case OrganizationId::AogiriTree:     return "aogiri";
        case OrganizationId::NoOrganization: return "no_organization";
        case OrganizationId::Unknown:
        default:                             return "";
    }
}

bool containsAttr(const std::vector<AttributeId>& list, AttributeId attr) noexcept {
    return std::find(list.begin(), list.end(), attr) != list.end();
}

int parseIntId(const std::string& idStr) {
    try {
        return std::stoi(idStr);
    } catch (...) {
        return 0;
    }
}

double tierPowerBonus(TierRank rank) noexcept {
    switch (rank) {
        case TierRank::SP:  return 1.25;
        case TierRank::UR:  return 1.15;
        case TierRank::SSR: return 1.00;
        case TierRank::SR:  return 0.85;
        default:            return 0.75;
    }
}

std::string canonicalTeamKey(const std::vector<int>& mainIds, const std::optional<int>& reinf) {
    std::vector<int> sorted = mainIds;
    std::sort(sorted.begin(), sorted.end());
    std::ostringstream oss;
    for (std::size_t i = 0; i < sorted.size(); ++i) {
        if (i > 0) oss << ',';
        oss << sorted[i];
    }
    oss << '|';
    if (reinf.has_value()) {
        oss << *reinf;
    }
    return oss.str();
}

} // namespace

TeamOptimizer::TeamOptimizer(const KnowledgeBase& kb,
                             const BattleSimulator& sim,
                             const CombatPlanner& planner) noexcept
    : kb_(kb), sim_(sim), planner_(planner) {}

bool TeamOptimizer::matchesFaction(const CharacterDef& ch, const std::string& filter) const {
    if (filter.empty()) {
        return true;
    }
    const std::string needle = toLowerCopy(filter);
    const std::string orgStr = orgToString(ch.organization);

    auto hasTagExact = [&](const char* exact) {
        for (const auto& tag : ch.factionTags) {
            if (toLowerCopy(tag) == exact) {
                return true;
            }
        }
        return false;
    };

    // 5 torres ativas da Provacao Infinita (aceita EN e PT-BR)
    if (needle.find("aogir") != std::string::npos) {
        return ch.organization == OrganizationId::AogiriTree || hasTagExact("aogiri_tree");
    }
    if (needle.find("anteiku") != std::string::npos) {
        return ch.organization == OrganizationId::Anteiku || hasTagExact("anteiku");
    }
    if (needle.find("ccg") != std::string::npos ||
        needle.find("investigador") != std::string::npos ||
        needle.find("investigator") != std::string::npos) {
        return ch.organization == OrganizationId::Ccg ||
               hasTagExact("ccg_higher") || hasTagExact("ccg_lower");
    }
    if (needle.find("no_org") != std::string::npos ||
        needle.find("no org") != std::string::npos ||
        needle.find("sem org") != std::string::npos) {
        return ch.organization == OrganizationId::NoOrganization || hasTagExact("no_organization");
    }
    if (needle == ":re" || needle == "re" || needle.find(":re") != std::string::npos) {
        return hasTagExact("re");
    }

    if (!orgStr.empty() && orgStr.find(needle) != std::string::npos) {
        return true;
    }
    for (const auto& tag : ch.factionTags) {
        if (toLowerCopy(tag).find(needle) != std::string::npos) {
            return true;
        }
    }
    return false;
}

bool TeamOptimizer::isLineupLegal(const ModeConfig& mode,
                                  const std::vector<int>& mainIds,
                                  const std::optional<int>& reinforcementId,
                                  const std::string& factionFilter,
                                  const std::vector<int>& requiredIds,
                                  const std::vector<int>& excludedIds) const {
    const auto& rules = mode.teamRules;
    if (mainIds.empty() || static_cast<int>(mainIds.size()) > rules.mainSlots) {
        return false;
    }
    if (reinforcementId.has_value() && rules.reinforcementSlots <= 0) {
        return false;
    }

    std::unordered_set<int> excludedSet(excludedIds.begin(), excludedIds.end());
    std::unordered_set<int> usedIds;
    std::vector<int> allIds = mainIds;
    if (reinforcementId.has_value()) {
        allIds.push_back(*reinforcementId);
    }

    int flexCount = 0;
    for (int id : allIds) {
        if (id <= 0 || excludedSet.count(id) > 0 || !usedIds.insert(id).second) {
            return false;
        }
        const CharacterDef* ch = kb_.findCharacter(std::to_string(id));
        if (ch == nullptr) {
            return false;
        }
        if (!factionFilter.empty() && !matchesFaction(*ch, factionFilter)) {
            return false;
        }
        if (!rules.allowedFactions.empty()) {
            bool okFac = false;
            for (const auto& af : rules.allowedFactions) {
                if (matchesFaction(*ch, af)) {
                    okFac = true;
                    break;
                }
            }
            if (!okFac) {
                return false;
            }
        }
        const bool inBase = containsAttr(rules.allowedBaseAttributes, ch->attribute);
        const bool inFlex = containsAttr(rules.flexAttributes, ch->attribute);
        if (!rules.allowedBaseAttributes.empty() && !inBase && !inFlex) {
            return false;
        }
        if (!rules.flexAttributes.empty() && inFlex && !inBase) {
            ++flexCount;
        }
    }

    if (rules.maxFlexUnits >= 0 && flexCount > rules.maxFlexUnits) {
        return false;
    }

    for (int reqId : requiredIds) {
        if (usedIds.count(reqId) == 0) {
            return false;
        }
    }

    return true;
}

std::vector<TeamOptimizer::AccountUnitInfo> TeamOptimizer::buildEligiblePool(
    const ModeConfig& mode,
    const TeamOptimizeRequest& req,
    const std::vector<EnemySpec>& enemies) const {
    std::unordered_map<int, AccountUnitInfo> byId;
    const auto& roster = kb_.roster();

    auto ingestEntry = [&](const RosterUnitEntry& e, int defaultLv) {
        const int id = parseIntId(e.id);
        if (id <= 0) {
            return;
        }
        const CharacterDef* ch = kb_.findCharacter(e.id);
        if (ch == nullptr) {
            return;
        }
        const int lv = e.level.value_or(defaultLv);
        const int st = e.stars.value_or(0);
        auto it = byId.find(id);
        if (it == byId.end()) {
            AccountUnitInfo info;
            info.characterId = id;
            info.ch = ch;
            info.parsed = kb_.findParsedSkills(e.id);
            info.level = lv;
            info.stars = st;
            byId.emplace(id, info);
        } else {
            it->second.level = std::max(it->second.level, lv);
            it->second.stars = std::max(it->second.stars, st);
        }
    };

    for (const auto& u : roster.ownedLv350) {
        ingestEntry(u, 350);
    }
    for (const auto& u : roster.ownedNotableLv300) {
        ingestEntry(u, 300);
    }
    for (const auto& team : roster.teams) {
        for (const auto& u : team.mainLineup) {
            ingestEntry(u, 350);
        }
        if (team.reinforcement.has_value()) {
            ingestEntry(*team.reinforcement, 350);
        }
    }

    std::unordered_set<int> excludedSet(req.excludedCharacterIds.begin(), req.excludedCharacterIds.end());
    const auto& rules = mode.teamRules;

    std::vector<AccountUnitInfo> pool;
    for (auto& [id, info] : byId) {
        if (excludedSet.count(id) > 0) {
            continue;
        }
        if (!req.factionFilter.empty() && !matchesFaction(*info.ch, req.factionFilter)) {
            continue;
        }
        if (!rules.allowedFactions.empty()) {
            bool okFac = false;
            for (const auto& af : rules.allowedFactions) {
                if (matchesFaction(*info.ch, af)) {
                    okFac = true;
                    break;
                }
            }
            if (!okFac) {
                continue;
            }
        }
        if (!rules.allowedBaseAttributes.empty()) {
            const bool inBase = containsAttr(rules.allowedBaseAttributes, info.ch->attribute);
            const bool inFlex = containsAttr(rules.flexAttributes, info.ch->attribute);
            if (!inBase && !inFlex) {
                continue;
            }
        }

        // Pontuacao individual: nivel/tier/estrelas + vantagem elemental media + parsed skill
        double score = static_cast<double>(info.level) * 2.0 +
                       tierPowerBonus(info.ch->tierRank) * 400.0 +
                       static_cast<double>(info.stars) * 25.0;
        if (info.parsed != nullptr) {
            score += 180.0;
            if (toLowerCopy(info.parsed->activeSkill.target) == "all_enemies") {
                score += 90.0;
            }
        }
        if (!enemies.empty()) {
            double attrSum = 0.0;
            for (const auto& e : enemies) {
                attrSum += kb_.getAttributeMultiplier(info.ch->attribute, e.attribute);
            }
            const double avgMult = attrSum / static_cast<double>(enemies.size());
            score += (avgMult - 1.0) * 1500.0;
        }
        info.individualScore = score;
        pool.push_back(info);
    }

    std::sort(pool.begin(), pool.end(),
              [](const AccountUnitInfo& a, const AccountUnitInfo& b) {
                  if (std::abs(a.individualScore - b.individualScore) > 1e-6) {
                      return a.individualScore > b.individualScore;
                  }
                  return a.characterId < b.characterId;
              });
    return pool;
}

BattleState TeamOptimizer::buildInitialBattleState(
    const ModeConfig& mode,
    const std::vector<int>& mainIds,
    const std::optional<int>& reinforcementId,
    const std::string& supremeSkillId,
    const std::vector<EnemySpec>& enemies,
    const std::unordered_map<int, AccountUnitInfo>& poolMap) const {
    BattleState st;
    st.modeId = mode.id;
    st.phase = BattlePhase::Planning;
    st.turnNumber = 1;
    st.maxTurns = mode.turnLimit.value_or(0);
    st.maxActionSlots = std::clamp(static_cast<int>(mainIds.size()), 1, 4);
    st.usedActionSlots = 0;
    st.supremeSkillId = supremeSkillId;

    for (std::size_t i = 0; i < mainIds.size(); ++i) {
        UnitState u;
        u.side = TeamSide::Ally;
        u.slotIndex = static_cast<int>(i);
        u.characterId = mainIds[i];
        u.alive = true;
        u.hpRatio = 1.0;

        double scale = 1.0;
        if (const auto it = poolMap.find(mainIds[i]); it != poolMap.end()) {
            const auto& info = it->second;
            scale = (static_cast<double>(info.level) / 350.0) * tierPowerBonus(info.ch->tierRank);
            u.name = info.ch->name;
            u.attribute = info.ch->attribute;
        }
        u.hpMax = static_cast<int>(std::lround(100000.0 * scale));
        u.hpCurrent = *u.hpMax;
        u.atkTotal = static_cast<int>(std::lround(15000.0 * scale));
        u.defTotal = static_cast<int>(std::lround(5000.0 * scale));
        st.allies.push_back(std::move(u));
    }

    if (reinforcementId.has_value()) {
        UnitState r;
        r.side = TeamSide::Ally;
        r.slotIndex = static_cast<int>(mainIds.size());
        r.isBackup = true;
        r.characterId = *reinforcementId;
        r.alive = true;
        r.hpRatio = 1.0;
        if (const auto it = poolMap.find(*reinforcementId); it != poolMap.end()) {
            r.name = it->second.ch->name;
            r.attribute = it->second.ch->attribute;
        }
        st.allies.push_back(std::move(r));
    }

    for (std::size_t i = 0; i < enemies.size(); ++i) {
        UnitState e;
        e.side = TeamSide::Enemy;
        e.slotIndex = static_cast<int>(i);
        e.isBackup = (i >= 4);
        e.characterId = enemies[i].characterId;
        e.name = enemies[i].name;
        e.attribute = enemies[i].attribute;
        e.alive = true;
        e.hpRatio = std::clamp(enemies[i].hpRatio, 0.01, 1.0);
        e.hpMax = enemies[i].hpMax.value_or(110000);
        e.hpCurrent = std::max(1, static_cast<int>(std::lround(e.hpRatio * (*e.hpMax))));
        e.atkTotal = enemies[i].atkTotal.value_or(13500);
        e.defTotal = enemies[i].defTotal.value_or(4800);
        st.enemies.push_back(std::move(e));
    }

    // Mao inicial deterministica de 7 cartas baseada nos titulares
    if (!mainIds.empty()) {
        for (int i = 0; i < 7; ++i) {
            const std::size_t idx = static_cast<std::size_t>(i) % mainIds.size();
            HandCard c;
            c.slotIndex = i;
            c.occupied = true;
            c.ownerCharacterId = mainIds[idx];
            c.ownerUnitSlot = static_cast<int>(idx);
            c.starRank = 1;
            c.isUsable = true;
            st.hand[static_cast<std::size_t>(i)] = c;
        }
    }

    planner_.hydrateStateForSimulation(st, mode.id);
    return st;
}

TeamOptimizeResponse TeamOptimizer::optimizeSingleTeam(
    const ModeConfig& mode,
    const TeamOptimizeRequest& req,
    const std::vector<EnemySpec>& enemies) const {
    TeamOptimizeResponse resp;
    resp.modeId = mode.id;
    resp.objective = req.objectiveOverride.value_or(
        mode.objective != BattleObjective::Unknown ? mode.objective : BattleObjective::WinAndSurvive);

    const auto pool = buildEligiblePool(mode, req, enemies);
    resp.poolSize = static_cast<int>(pool.size());
    if (pool.empty()) {
        resp.errorMessage = "Nenhum personagem elegivel encontrado para o modo/filtros.";
        return resp;
    }

    std::unordered_map<int, AccountUnitInfo> poolMap;
    for (const auto& info : pool) {
        poolMap.emplace(info.characterId, info);
    }

    // Valida se todos os requiredCharacterIds existem no pool
    for (int reqId : req.requiredCharacterIds) {
        if (poolMap.find(reqId) == poolMap.end()) {
            resp.errorMessage = "Personagem obrigatorio #" + std::to_string(reqId) +
                                " nao esta disponivel no pool elegivel.";
            return resp;
        }
    }

    const int mainSlots = std::min(mode.teamRules.mainSlots, static_cast<int>(pool.size()));
    const std::string bestSupreme =
        kb_.findSupremeSkill("cooperation") != nullptr ? "cooperation" : "kagune_strike";

    auto pickBestReinforcement = [&](const std::vector<int>& mainIds) -> std::optional<int> {
        if (mode.teamRules.reinforcementSlots <= 0) {
            return std::nullopt;
        }
        std::unordered_set<int> used(mainIds.begin(), mainIds.end());
        std::optional<int> bestId;
        double bestScore = -1e18;
        for (const auto& info : pool) {
            if (used.count(info.characterId) > 0) {
                continue;
            }
            if (!isLineupLegal(mode, mainIds, info.characterId, req.factionFilter,
                               req.requiredCharacterIds, req.excludedCharacterIds)) {
                continue;
            }
            double s = info.individualScore;
            if (info.parsed != nullptr) {
                for (const auto& p : info.parsed->passives) {
                    if (p.worksInBackup) {
                        s += 250.0;
                    }
                }
            }
            if (s > bestScore) {
                bestScore = s;
                bestId = info.characterId;
            }
        }
        return bestId;
    };

    struct Stage1Cand {
        std::vector<int> mainIds;
        std::optional<int> reinfId;
        std::string supremeId;
        double heuristicScore = 0.0;
    };
    std::vector<Stage1Cand> stage1;
    std::unordered_set<std::string> seenKeys;

    auto tryAddCandidate = [&](const std::vector<int>& mainIds, const std::optional<int>& explicitReinf,
                               const std::string& supId) {
        std::optional<int> reinf = explicitReinf.has_value() ? explicitReinf : pickBestReinforcement(mainIds);
        if (!isLineupLegal(mode, mainIds, reinf, req.factionFilter,
                           req.requiredCharacterIds, req.excludedCharacterIds)) {
            if (explicitReinf.has_value()) {
                reinf = pickBestReinforcement(mainIds);
                if (!isLineupLegal(mode, mainIds, reinf, req.factionFilter,
                                   req.requiredCharacterIds, req.excludedCharacterIds)) {
                    return;
                }
            } else {
                return;
            }
        }
        const std::string key = canonicalTeamKey(mainIds, reinf);
        if (!seenKeys.insert(key).second) {
            return;
        }
        double hScore = 0.0;
        for (int id : mainIds) {
            hScore += poolMap.at(id).individualScore;
        }
        if (reinf.has_value()) {
            hScore += poolMap.at(*reinf).individualScore * 0.20;
        }
        stage1.push_back(Stage1Cand{mainIds, reinf, supId.empty() ? bestSupreme : supId, hScore});
    };

    // 1. Inclui times salvos em roster.json como baselines legais
    for (const auto& t : kb_.roster().teams) {
        std::vector<int> mIds;
        for (const auto& u : t.mainLineup) {
            const int id = parseIntId(u.id);
            if (id > 0 && poolMap.find(id) != poolMap.end()) {
                mIds.push_back(id);
            }
        }
        if (static_cast<int>(mIds.size()) == mainSlots) {
            std::optional<int> rId;
            if (t.reinforcement.has_value()) {
                const int rid = parseIntId(t.reinforcement->id);
                if (rid > 0 && poolMap.find(rid) != poolMap.end()) {
                    rId = rid;
                }
            }
            tryAddCandidate(mIds, rId, t.awakenedPowerId);
        }
    }

    // 2. Gera combinacoes dos top ~14 personagens do pool (fixando requiredCharacterIds)
    std::vector<int> baseFixed = req.requiredCharacterIds;
    std::unordered_set<int> fixedSet(baseFixed.begin(), baseFixed.end());
    std::vector<int> topFree;
    for (const auto& info : pool) {
        if (fixedSet.count(info.characterId) == 0) {
            topFree.push_back(info.characterId);
            if (topFree.size() >= 14) {
                break;
            }
        }
    }

    const int need = std::max(0, mainSlots - static_cast<int>(baseFixed.size()));
    std::vector<int> cur = baseFixed;
    auto dfs = [&](auto&& self, std::size_t startIdx, int remaining) -> void {
        if (remaining == 0) {
            tryAddCandidate(cur, std::nullopt, bestSupreme);
            return;
        }
        for (std::size_t i = startIdx; i + static_cast<std::size_t>(remaining) <= topFree.size(); ++i) {
            cur.push_back(topFree[i]);
            self(self, i + 1, remaining - 1);
            cur.pop_back();
        }
    };
    if (need <= static_cast<int>(topFree.size())) {
        dfs(dfs, 0, need);
    }

    if (stage1.empty()) {
        resp.errorMessage = "Nenhuma formacao legal encontrada para as restricoes do modo.";
        return resp;
    }

    std::sort(stage1.begin(), stage1.end(),
              [](const Stage1Cand& a, const Stage1Cand& b) { return a.heuristicScore > b.heuristicScore; });
    const int evalCount = std::min<int>(std::max(1, req.preRankCandidates), static_cast<int>(stage1.size()));
    stage1.resize(static_cast<std::size_t>(evalCount));
    resp.candidatesEvaluated = evalCount;

    // Estagio 2: Simulacao Monte Carlo pre-batalha
    std::vector<TeamCandidateResult> results;
    results.reserve(stage1.size());
    for (std::size_t i = 0; i < stage1.size(); ++i) {
        const auto& c = stage1[i];
        BattleState st = buildInitialBattleState(mode, c.mainIds, c.reinfId, c.supremeId, enemies, poolMap);

        PlannerConfig pCfg;
        pCfg.beamWidth = 12;
        pCfg.topCandidatesForMc = 1;
        pCfg.monteCarloRollouts = 0;
        pCfg.objective = resp.objective;
        const PlannedTurn firstTurn = planner_.planTurn(st, pCfg);

        PlannerConfig mcCfg = pCfg;
        mcCfg.monteCarloRollouts = std::max(0, req.monteCarloRollouts);
        mcCfg.baseSeed = req.baseSeed + static_cast<std::uint32_t>(i * 1009U);
        const MonteCarloReport mc = planner_.evaluateMonteCarlo(st, firstTurn.actions, mcCfg);

        double rankScore = c.heuristicScore;
        if (mc.rollouts > 0) {
            if (resp.objective == BattleObjective::MaxSingleHitNuke) {
                rankScore = mc.avgBestSingleHit * 1.25 + mc.avgTotalDamage * 0.40 + c.heuristicScore * 0.1;
            } else if (resp.objective == BattleObjective::StarConditions) {
                rankScore = mc.winRate * 100000.0 + mc.avgAlliesAlive * 6000.0 -
                            mc.avgTurnsToEnd * 300.0 + c.heuristicScore * 0.05;
            } else {
                rankScore = mc.winRate * 100000.0 + mc.avgAlliesAlive * 2500.0 -
                            mc.avgTurnsToEnd * 250.0 + c.heuristicScore * 0.05;
            }
        }

        std::ostringstream rat;
        rat << "MC " << std::lround(mc.winRate * 100.0) << "% (" << mc.wins << "/" << mc.rollouts
            << "), avgAllies=" << std::lround(mc.avgAlliesAlive * 10.0) / 10.0
            << ", avgTurns=" << std::lround(mc.avgTurnsToEnd * 10.0) / 10.0;

        TeamCandidateResult res;
        res.mainCharacterIds = c.mainIds;
        res.reinforcementCharacterId = c.reinfId;
        res.supremeSkillId = c.supremeId;
        res.heuristicScore = c.heuristicScore;
        res.monteCarlo = mc;
        res.finalRankScore = rankScore;
        res.rationale = rat.str();
        results.push_back(std::move(res));
    }

    std::sort(results.begin(), results.end(),
              [](const TeamCandidateResult& a, const TeamCandidateResult& b) {
                  return a.finalRankScore > b.finalRankScore;
              });
    if (static_cast<int>(results.size()) > req.topResults) {
        results.resize(static_cast<std::size_t>(std::max(1, req.topResults)));
    }
    resp.recommendations = std::move(results);
    return resp;
}

TeamOptimizeResponse TeamOptimizer::optimize(const TeamOptimizeRequest& request) const {
    const auto t0 = std::chrono::steady_clock::now();
    TeamOptimizeResponse resp;
    resp.modeId = request.modeId;

    const ModeConfig* mode = kb_.findMode(request.modeId);
    if (mode == nullptr) {
        resp.errorMessage = "Modo desconhecido em modes.json: " + request.modeId;
        return resp;
    }

    std::vector<EnemySpec> enemies = request.enemies;
    std::string enemySource = "generic_fallback";
    bool hasExplicitStats = false;
    bool hasExplicitIds = false;
    for (const auto& e : enemies) {
        if (e.hpMax.has_value() || e.atkTotal.has_value() || e.defTotal.has_value()) {
            hasExplicitStats = true;
        }
        if (e.characterId > 0) {
            hasExplicitIds = true;
        }
    }

    if (hasExplicitStats) {
        enemySource = "screen_stats";
    } else if (hasExplicitIds) {
        enemySource = "explicit_ids";
    } else if (request.enemyTotalPc.has_value() && *request.enemyTotalPc > 0) {
        enemySource = "screen_pc";
    } else if (!enemies.empty() || !request.enemyAttributes.empty()) {
        enemySource = "explicit_ids";
    }

    if (enemies.empty()) {
        const int count = !request.enemyAttributes.empty()
                              ? std::clamp(static_cast<int>(request.enemyAttributes.size()), 1, 5)
                              : 4;
        for (int i = 0; i < count; ++i) {
            EnemySpec e;
            e.attribute = (static_cast<std::size_t>(i) < request.enemyAttributes.size())
                              ? request.enemyAttributes[static_cast<std::size_t>(i)]
                              : AttributeId::Unknown;
            e.name = "Enemy#" + std::to_string(i);
            enemies.push_back(std::move(e));
        }
    } else if (!request.enemyAttributes.empty()) {
        for (std::size_t i = 0; i < enemies.size() && i < request.enemyAttributes.size(); ++i) {
            if (enemies[i].attribute == AttributeId::Unknown) {
                enemies[i].attribute = request.enemyAttributes[i];
            }
        }
    }

    // Escala proporcional pelo enemyTotalPc (referencia: 1.0M PC total = 110k HP / 13.5k ATK / 4.8k DEF por inimigo)
    if (request.enemyTotalPc.has_value() && *request.enemyTotalPc > 0) {
        const double pcScale = std::clamp(static_cast<double>(*request.enemyTotalPc) / 1000000.0, 0.15, 20.0);
        for (auto& e : enemies) {
            if (!e.hpMax.has_value()) {
                e.hpMax = static_cast<int>(std::lround(110000.0 * pcScale));
            }
            if (!e.atkTotal.has_value()) {
                e.atkTotal = static_cast<int>(std::lround(13500.0 * pcScale));
            }
            if (!e.defTotal.has_value()) {
                e.defTotal = static_cast<int>(std::lround(4800.0 * pcScale));
            }
        }
    }

    if (mode->teamRules.teamCount <= 1 || !mode->teamRules.uniqueAcrossTeams) {
        resp = optimizeSingleTeam(*mode, request, enemies);
    } else {
        resp.objective = request.objectiveOverride.value_or(
            mode->objective != BattleObjective::Unknown ? mode->objective : BattleObjective::WinAndSurvive);
        TeamOptimizeRequest stepReq = request;
        stepReq.topResults = 1;
        for (int t = 0; t < mode->teamRules.teamCount; ++t) {
            stepReq.baseSeed = request.baseSeed + static_cast<std::uint32_t>(t * 10007U);
            const auto sub = optimizeSingleTeam(*mode, stepReq, enemies);
            if (t == 0) {
                resp.poolSize = sub.poolSize;
            }
            resp.candidatesEvaluated += sub.candidatesEvaluated;
            if (sub.recommendations.empty()) {
                break;
            }
            const auto& chosen = sub.recommendations.front();
            resp.multiTeamSolution.push_back(chosen);
            for (int id : chosen.mainCharacterIds) {
                stepReq.excludedCharacterIds.push_back(id);
            }
            if (chosen.reinforcementCharacterId.has_value()) {
                stepReq.excludedCharacterIds.push_back(*chosen.reinforcementCharacterId);
            }
        }
    }

    resp.enemySource = enemySource;
    const auto t1 = std::chrono::steady_clock::now();
    resp.elapsedMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
    return resp;
}

} // namespace tgbot
