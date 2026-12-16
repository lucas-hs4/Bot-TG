#include "tactical/BattleSimulator.hpp"
#include "tactical/CombatPlanner.hpp"
#include "tactical/KnowledgeBase.hpp"
#include "tactical/TeamOptimizer.hpp"

#include <cmath>
#include <iostream>
#include <string>
#include <unordered_set>

namespace {

int gOptFailures = 0;

void optCheck(bool cond, const std::string& msg) {
    if (!cond) {
        std::cerr << "[FAIL][TeamOptimizer] " << msg << '\n';
        ++gOptFailures;
    }
}

bool isFlexAttr(tgbot::AttributeId a) noexcept {
    return a == tgbot::AttributeId::Psyche ||
           a == tgbot::AttributeId::Wit ||
           a == tgbot::AttributeId::Dst;
}

void testModeProfileCatalog(const tgbot::KnowledgeBase& kb) {
    optCheck(kb.modeCount() == 13, "modes.json deve carregar todos os 13 perfis de modo");
    const auto rep = kb.validate();
    optCheck(rep.ok(), "KnowledgeBase::validate() deve aprovar os 13 perfis de modo");

    for (const char* arenaId : {"arena_atributo_for", "arena_atributo_hab", "arena_atributo_vel"}) {
        const auto* m = kb.findMode(arenaId);
        optCheck(m != nullptr && m->teamRules.maxFlexUnits == 2,
                 std::string(arenaId) + " deve existir e ter max_flex_units == 2");
    }
    for (const char* towerId : {"provacao_infinita_for", "provacao_infinita_hab", "provacao_infinita_vel"}) {
        const auto* m = kb.findMode(towerId);
        optCheck(m != nullptr && m->teamRules.maxFlexUnits == 0 && !m->teamRules.allowedBaseAttributes.empty(),
                 std::string(towerId) + " deve existir com atributo base e max_flex_units == 0");
    }
    const auto* frc = kb.findMode("frc_arena");
    optCheck(frc != nullptr && frc->teamRules.teamCount == 3 && frc->teamRules.uniqueAcrossTeams,
             "frc_arena deve ter team_count == 3 e unique_across_teams == true");
}

void testAttributeArenaStrictRules(const tgbot::KnowledgeBase& kb, const tgbot::TeamOptimizer& opt) {
    struct ArenaCase {
        const char* modeId;
        tgbot::AttributeId baseAttr;
    };
    const ArenaCase cases[] = {
        {"arena_atributo_for", tgbot::AttributeId::Strength},
        {"arena_atributo_hab", tgbot::AttributeId::Skill},
        {"arena_atributo_vel", tgbot::AttributeId::Speed},
    };

    for (const auto& ac : cases) {
        tgbot::TeamOptimizeRequest req;
        req.modeId = ac.modeId;
        req.topResults = 3;
        req.preRankCandidates = 6;
        req.monteCarloRollouts = 20;
        const auto resp = opt.optimize(req);
        optCheck(resp.errorMessage.empty() && !resp.recommendations.empty(),
                 std::string(ac.modeId) + " deve gerar recomendacoes validas");

        for (const auto& rec : resp.recommendations) {
            std::vector<int> allIds = rec.mainCharacterIds;
            if (rec.reinforcementCharacterId.has_value()) {
                allIds.push_back(*rec.reinforcementCharacterId);
            }
            int flexCount = 0;
            for (int id : allIds) {
                const auto* ch = kb.findCharacter(std::to_string(id));
                optCheck(ch != nullptr, "Personagem recomendado deve existir no catalogo");
                if (ch != nullptr) {
                    const bool okBase = (ch->attribute == ac.baseAttr);
                    const bool okFlex = isFlexAttr(ch->attribute);
                    optCheck(okBase || okFlex,
                             std::string(ac.modeId) + ": atributo proibido encontrado em #" + std::to_string(id));
                    if (okFlex) {
                        ++flexCount;
                    }
                }
            }
            optCheck(flexCount <= 2,
                     std::string(ac.modeId) + ": total de unidades flex (titulares+reforco) deve ser <= 2");
        }
    }
}

void testElementalAdvantageAndDeterminism(const tgbot::KnowledgeBase& kb, const tgbot::TeamOptimizer& opt) {
    tgbot::TeamOptimizeRequest req;
    req.modeId = "modo_livre";
    req.topResults = 2;
    req.preRankCandidates = 6;
    req.monteCarloRollouts = 40;
    req.baseSeed = 4242;
    for (int i = 0; i < 4; ++i) {
        tgbot::EnemySpec e;
        e.attribute = tgbot::AttributeId::Skill;
        e.name = "SkillEnemy";
        req.enemies.push_back(e);
    }

    const auto r1 = opt.optimize(req);
    const auto r2 = opt.optimize(req);
    optCheck(!r1.recommendations.empty(), "modo_livre contra 4 Skill deve retornar recomendacao");
    if (!r1.recommendations.empty() && !r2.recommendations.empty()) {
        int strOrDstCount = 0;
        for (int id : r1.recommendations[0].mainCharacterIds) {
            const auto* ch = kb.findCharacter(std::to_string(id));
            if (ch != nullptr && (ch->attribute == tgbot::AttributeId::Strength ||
                                  ch->attribute == tgbot::AttributeId::Dst)) {
                ++strOrDstCount;
            }
        }
        optCheck(strOrDstCount >= 1,
                 "Contra 4 inimigos Skill, time recomendado deve incluir atacantes com vantagem (Strength/DST)");
        optCheck(r1.recommendations[0].mainCharacterIds == r2.recommendations[0].mainCharacterIds &&
                 std::abs(r1.recommendations[0].monteCarlo.winRate - r2.recommendations[0].monteCarlo.winRate) < 1e-9,
                 "Duas chamadas com mesma baseSeed devem ser 100% deterministicas");
    }
}

void testFactionFilter(const tgbot::KnowledgeBase& kb, const tgbot::TeamOptimizer& opt) {
    tgbot::TeamOptimizeRequest req;
    req.modeId = "provacao_infinita";
    req.factionFilter = "aogiri";
    req.topResults = 2;
    req.preRankCandidates = 5;
    req.monteCarloRollouts = 20;
    const auto resp = opt.optimize(req);
    optCheck(resp.errorMessage.empty() && !resp.recommendations.empty(),
             "provacao_infinita com faction=aogiri deve retornar recomendacao");
    for (const auto& rec : resp.recommendations) {
        std::vector<int> allIds = rec.mainCharacterIds;
        if (rec.reinforcementCharacterId.has_value()) {
            allIds.push_back(*rec.reinforcementCharacterId);
        }
        for (int id : allIds) {
            const auto* ch = kb.findCharacter(std::to_string(id));
            optCheck(ch != nullptr && ch->organization == tgbot::OrganizationId::AogiriTree,
                     "Todos os personagens sugeridos devem pertencer a Aogiri Tree");
        }
    }
}

void testRequiredCharacter(const tgbot::TeamOptimizer& opt) {
    tgbot::TeamOptimizeRequest req;
    req.modeId = "confronto_dificil";
    req.requiredCharacterIds = {1001}; // Rize (presente no roster)
    req.topResults = 2;
    req.preRankCandidates = 5;
    req.monteCarloRollouts = 20;
    const auto resp = opt.optimize(req);
    optCheck(resp.errorMessage.empty() && !resp.recommendations.empty(),
             "confronto_dificil com requiredCharacterIds={1001} deve retornar recomendacao");
    for (const auto& rec : resp.recommendations) {
        bool found = false;
        for (int id : rec.mainCharacterIds) {
            if (id == 1001) found = true;
        }
        if (rec.reinforcementCharacterId.has_value() && *rec.reinforcementCharacterId == 1001) {
            found = true;
        }
        optCheck(found, "Personagem obrigatorio #1001 deve aparecer garantidamente na recomendacao");
    }
}

void testMultiTeamFrcArenaNoDuplicates(const tgbot::TeamOptimizer& opt) {
    tgbot::TeamOptimizeRequest req;
    req.modeId = "frc_arena";
    req.preRankCandidates = 5;
    req.monteCarloRollouts = 20;
    const auto resp = opt.optimize(req);
    optCheck(resp.errorMessage.empty(), "frc_arena nao deve retornar erro");
    optCheck(resp.multiTeamSolution.size() == 3, "frc_arena deve gerar 3 times completos");

    std::unordered_set<int> globalUsed;
    for (const auto& team : resp.multiTeamSolution) {
        optCheck(team.mainCharacterIds.size() == 4, "Cada time da FRC Arena deve ter 4 titulares");
        for (int id : team.mainCharacterIds) {
            optCheck(globalUsed.insert(id).second,
                     "FRC Arena nao pode repetir personagem #" + std::to_string(id) + " entre times");
        }
        if (team.reinforcementCharacterId.has_value()) {
            optCheck(globalUsed.insert(*team.reinforcementCharacterId).second,
                     "FRC Arena nao pode repetir reforco #" +
                         std::to_string(*team.reinforcementCharacterId) + " entre times");
        }
    }
}

void testReinforcementIntegrityAndPerf(const tgbot::TeamOptimizer& opt) {
    tgbot::TeamOptimizeRequest req;
    req.modeId = "modo_livre";
    req.topResults = 3;
    req.preRankCandidates = 6;
    req.monteCarloRollouts = 100;
    const auto resp = opt.optimize(req);
    optCheck(!resp.recommendations.empty(), "Otimizacao com 100 rollouts deve retornar recomendacoes");
    for (const auto& rec : resp.recommendations) {
        if (rec.reinforcementCharacterId.has_value()) {
            for (int id : rec.mainCharacterIds) {
                optCheck(id != *rec.reinforcementCharacterId, "Reforco nunca pode duplicar titular");
            }
        }
    }
    std::cout << "[INFO][TeamOptimizer] modo_livre (6 cands x 100 rollouts): " << resp.elapsedMs << " ms\n";
}

void testFlexLimitWithoutBaseAttrRestriction(const tgbot::KnowledgeBase& kb, const tgbot::TeamOptimizer& opt) {
    tgbot::ModeConfig customMode;
    customMode.id = "custom_flex_only";
    customMode.teamRules.mainSlots = 4;
    customMode.teamRules.reinforcementSlots = 1;
    customMode.teamRules.flexAttributes = {
        tgbot::AttributeId::Psyche, tgbot::AttributeId::Wit, tgbot::AttributeId::Dst};
    customMode.teamRules.maxFlexUnits = 2;

    // Coleta 3 IDs reais do catalogo com atributo flex (PSI/WIT/DST) e 1 nao-flex
    std::vector<int> flexIds;
    int nonFlexId = 0;
    for (const auto& u : kb.roster().ownedLv350) {
        const auto* ch = kb.findCharacter(u.id);
        if (ch == nullptr) continue;
        const int id = std::stoi(u.id);
        if (isFlexAttr(ch->attribute)) {
            if (flexIds.size() < 3) flexIds.push_back(id);
        } else if (nonFlexId == 0) {
            nonFlexId = id;
        }
    }
    optCheck(flexIds.size() == 3 && nonFlexId > 0, "Roster deve ter >=3 unidades flex e >=1 nao-flex");
    if (flexIds.size() == 3 && nonFlexId > 0) {
        const std::vector<int> illegal3Flex = {flexIds[0], flexIds[1], flexIds[2], nonFlexId};
        optCheck(!opt.isLineupLegal(customMode, illegal3Flex, std::nullopt, "", {}, {}),
                 "isLineupLegal deve rejeitar 3 unidades PSI/WIT/DST quando maxFlexUnits=2 e allowedBaseAttributes vazio");
    }
}

void testScreenPcAndScreenStatsInjection(const tgbot::TeamOptimizer& opt) {
    // 1) screen_pc + enemyAttributes
    tgbot::TeamOptimizeRequest reqPc;
    reqPc.modeId = "arena";
    reqPc.enemyTotalPc = 1286075;
    reqPc.enemyAttributes = {
        tgbot::AttributeId::Psyche,
        tgbot::AttributeId::Strength,
        tgbot::AttributeId::Wit,
        tgbot::AttributeId::Speed,
        tgbot::AttributeId::Skill
    };
    reqPc.topResults = 2;
    reqPc.preRankCandidates = 6;
    reqPc.monteCarloRollouts = 20;
    const auto respPc = opt.optimize(reqPc);
    optCheck(respPc.errorMessage.empty() && !respPc.recommendations.empty(),
             "optimize com enemyTotalPc + enemyAttributes deve retornar recomendacoes");
    optCheck(respPc.enemySource == "screen_pc",
             "enemySource deve ser 'screen_pc' quando enemyTotalPc e informado sem stats explicitos");

    // 2) screen_stats
    tgbot::TeamOptimizeRequest reqStats;
    reqStats.modeId = "provacao_infinita";
    tgbot::EnemySpec boss;
    boss.attribute = tgbot::AttributeId::Strength;
    boss.hpMax = 10026581;
    boss.atkTotal = 327965;
    boss.defTotal = 78614;
    reqStats.enemies.push_back(boss);
    reqStats.topResults = 2;
    reqStats.preRankCandidates = 6;
    reqStats.monteCarloRollouts = 20;
    const auto respStats = opt.optimize(reqStats);
    optCheck(respStats.errorMessage.empty() && !respStats.recommendations.empty(),
             "optimize com screen_stats deve retornar recomendacoes");
    optCheck(respStats.enemySource == "screen_stats",
             "enemySource deve ser 'screen_stats' quando hpMax/atkTotal/defTotal sao informados");

    // 3) Filtro das 5 torres ativas (EN + PT-BR) com log do poolSize real
    const std::pair<const char*, const char*> towers[] = {
        {"Aogiri Tree", "Árvore Aogiri"},
        {"Anteiku", "Anteiku"},
        {"CCG", "Investigador da CCG"},
        {"No Organization", "Sem Organização"},
        {":re", "Cafe :re"},
    };
    for (const auto& [enName, ptName] : towers) {
        tgbot::TeamOptimizeRequest reqEn;
        reqEn.modeId = "provacao_infinita";
        reqEn.factionFilter = enName;
        reqEn.topResults = 1;
        reqEn.preRankCandidates = 4;
        reqEn.monteCarloRollouts = 10;
        const auto rEn = opt.optimize(reqEn);

        tgbot::TeamOptimizeRequest reqPt = reqEn;
        reqPt.factionFilter = ptName;
        const auto rPt = opt.optimize(reqPt);

        std::cout << "[INFO][TeamOptimizer] Torre '" << enName << "': poolSize=" << rEn.poolSize << '\n';
        optCheck(rEn.poolSize > 0, std::string("Torre ") + enName + " deve ter poolSize > 0");
        optCheck(rEn.poolSize == rPt.poolSize,
                 std::string("Filtro EN e PT-BR devem produzir o mesmo poolSize para ") + enName);
    }
}

} // namespace

int runTeamOptimizerTests() {
    gOptFailures = 0;

    tgbot::KnowledgeBase kb;
    const bool loaded = kb.loadFromDir("config/knowledge");
    optCheck(loaded, "KnowledgeBase deve carregar config/knowledge");
    if (!loaded) {
        return 1;
    }

    tgbot::BattleSimulator sim(kb);
    tgbot::CombatPlanner planner(kb, sim);
    tgbot::TeamOptimizer opt(kb, sim, planner);

    testModeProfileCatalog(kb);
    testAttributeArenaStrictRules(kb, opt);
    testElementalAdvantageAndDeterminism(kb, opt);
    testFactionFilter(kb, opt);
    testRequiredCharacter(opt);
    testMultiTeamFrcArenaNoDuplicates(opt);
    testReinforcementIntegrityAndPerf(opt);
    testFlexLimitWithoutBaseAttrRestriction(kb, opt);
    testScreenPcAndScreenStatsInjection(opt);

    if (gOptFailures == 0) {
        std::cout << "[PASS] tgbot_tests: todos os testes de TeamOptimizer passaram!\n";
        return 0;
    }
    std::cerr << "[FAIL] tgbot_tests (TeamOptimizer): " << gOptFailures << " falha(s).\n";
    return 1;
}
