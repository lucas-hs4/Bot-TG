#include "tactical/BattleSimulator.hpp"
#include "tactical/CombatPlanner.hpp"
#include "tactical/GameState.hpp"
#include "tactical/KnowledgeBase.hpp"

#include <cmath>
#include <iostream>
#include <string>

namespace {

int gPlannerFailures = 0;

void planCheck(bool cond, const std::string& msg) {
    if (!cond) {
        std::cerr << "[FAIL][CombatPlanner] " << msg << '\n';
        ++gPlannerFailures;
    }
}

tgbot::UnitState makeUnit(tgbot::TeamSide side, int slot, int charId,
                          tgbot::AttributeId attr, int hp, int atk, int def) {
    tgbot::UnitState u;
    u.side = side;
    u.slotIndex = slot;
    u.characterId = charId;
    u.attribute = attr;
    u.alive = true;
    u.hpCurrent = hp;
    u.hpMax = hp;
    u.hpRatio = 1.0;
    u.atkTotal = atk;
    u.defTotal = def;
    u.weakMax = 4;
    return u;
}

tgbot::HandCard makeCard(int slot, int charId, int unitSlot, int stars, bool energy = false) {
    tgbot::HandCard c;
    c.slotIndex = slot;
    c.occupied = true;
    c.ownerCharacterId = energy ? 0 : charId;
    c.ownerUnitSlot = energy ? -1 : unitSlot;
    c.starRank = stars;
    c.isEnergyCard = energy;
    c.isUsable = true;
    return c;
}

void testOrderAgainstBlockStacks(const tgbot::KnowledgeBase& kb, const tgbot::BattleSimulator& sim) {
    tgbot::CombatPlanner planner(kb, sim);
    tgbot::BattleState st;
    st.modeId = "default";
    st.turnNumber = 1;
    st.maxActionSlots = 2;
    st.allies.push_back(makeUnit(tgbot::TeamSide::Ally, 0, 9991, tgbot::AttributeId::Strength, 20000, 3000, 800));
    st.enemies.push_back(makeUnit(tgbot::TeamSide::Enemy, 0, 8881, tgbot::AttributeId::Speed, 50000, 1000, 800));
    st.enemies[0].blockStacks = 1;
    // Slot 0 = 3*, Slot 1 = 1*
    st.hand[0] = makeCard(0, 9991, 0, 3);
    st.hand[1] = makeCard(1, 9991, 0, 1);

    tgbot::PlannerConfig cfg;
    cfg.monteCarloRollouts = 0;
    const auto plan = planner.planTurn(st, cfg);

    planCheck(plan.actions.size() == 2, "Deve planejar 2 acoes contra chefe com blockStacks=1");
    if (plan.actions.size() == 2) {
        planCheck(plan.actions[0].cardSlot == 1,
                  "Deve jogar 1* (slot 1) primeiro para quebrar Block antes da 3* (slot 0)");
    }
}

void testFreeNaturalMergeOverWastedSlot(const tgbot::KnowledgeBase& kb, const tgbot::BattleSimulator& sim) {
    tgbot::CombatPlanner planner(kb, sim);
    tgbot::BattleState st;
    st.modeId = "default";
    st.turnNumber = 1;
    st.maxActionSlots = 2;
    st.allies.push_back(makeUnit(tgbot::TeamSide::Ally, 0, 9991, tgbot::AttributeId::Strength, 20000, 3000, 800));
    st.allies.push_back(makeUnit(tgbot::TeamSide::Ally, 1, 9992, tgbot::AttributeId::Strength, 20000, 2800, 800));
    st.enemies.push_back(makeUnit(tgbot::TeamSide::Enemy, 0, 8881, tgbot::AttributeId::Speed, 50000, 1000, 800));
    // Mao: [9991 1*, 9992 1*, 9991 1*]
    st.hand[0] = makeCard(0, 9991, 0, 1);
    st.hand[1] = makeCard(1, 9992, 1, 1);
    st.hand[2] = makeCard(2, 9991, 0, 1);

    tgbot::PlannerConfig cfg;
    cfg.monteCarloRollouts = 0;
    const auto plan = planner.planTurn(st, cfg);

    planCheck(plan.actions.size() == 2, "Deve planejar 2 acoes");
    planCheck(plan.expectedMerges >= 1, "Planner deve aproveitar fusao natural gratis");
    if (!plan.actions.empty()) {
        planCheck(plan.actions[0].type == tgbot::SimActionType::PlayCard && plan.actions[0].cardSlot == 1,
                  "Primeira acao deve ser jogar carta do meio (slot 1) para fundir 9991 1*+1*->2* gratis");
    }
}

void testDebuffOrBuffBeforeDps(const tgbot::KnowledgeBase& kb, const tgbot::BattleSimulator& sim) {
    tgbot::CombatPlanner planner(kb, sim);
    tgbot::BattleState st;
    st.modeId = "default";
    st.turnNumber = 1;
    st.maxActionSlots = 2;
    // Rize (1001) aplica boost de ATK em si mesma apos hit -> jogar 1* antes de 3* (ou boost antes de 3*)
    st.allies.push_back(makeUnit(tgbot::TeamSide::Ally, 0, 1001, tgbot::AttributeId::Strength, 20000, 3000, 800));
    st.enemies.push_back(makeUnit(tgbot::TeamSide::Enemy, 0, 8881, tgbot::AttributeId::Speed, 50000, 1000, 800));
    // Slot 0 = Rize 3*, Slot 1 = Rize 1*
    st.hand[0] = makeCard(0, 1001, 0, 3);
    st.hand[1] = makeCard(1, 1001, 0, 1);

    tgbot::PlannerConfig cfg;
    cfg.monteCarloRollouts = 0;
    const auto plan = planner.planTurn(st, cfg);

    planCheck(plan.actions.size() == 2, "Deve planejar 2 acoes com Rize");
    if (plan.actions.size() == 2) {
        planCheck(plan.actions[0].cardSlot == 1,
                  "Deve jogar Rize 1* primeiro (para ganhar boost de ATK) e Rize 3* depois para maior dano total");
    }
}

void testPrioritizeUltimateThreatKill(const tgbot::KnowledgeBase& kb, const tgbot::BattleSimulator& sim) {
    tgbot::CombatPlanner planner(kb, sim);
    tgbot::BattleState st;
    st.modeId = "default";
    st.turnNumber = 1;
    st.maxActionSlots = 1;
    st.allies.push_back(makeUnit(tgbot::TeamSide::Ally, 0, 9991, tgbot::AttributeId::Strength, 4000, 4000, 500));
    // Inimigo 0: vida cheia, ataque normal
    st.enemies.push_back(makeUnit(tgbot::TeamSide::Enemy, 0, 8881, tgbot::AttributeId::Speed, 50000, 1000, 800));
    st.enemies[0].nextIntent = tgbot::ActionIntentType::Attack;
    // Inimigo 1: vida baixa, Ultimate pronta para matar aliado
    st.enemies.push_back(makeUnit(tgbot::TeamSide::Enemy, 1, 8882, tgbot::AttributeId::Speed, 2500, 5000, 500));
    st.enemies[1].nextIntent = tgbot::ActionIntentType::Ultimate;
    st.hand[0] = makeCard(0, 9991, 0, 1);

    tgbot::PlannerConfig cfg;
    cfg.monteCarloRollouts = 0;
    cfg.objective = tgbot::BattleObjective::WinAndSurvive;
    const auto plan = planner.planTurn(st, cfg);

    planCheck(plan.actions.size() == 1, "Deve planejar 1 acao");
    if (!plan.actions.empty()) {
        planCheck(plan.actions[0].targetSlot == 1,
                  "Deve priorizar abater inimigo[1] com Ultimate iminente");
    }
}

void testMaxSingleHitNukeObjective(const tgbot::KnowledgeBase& kb, const tgbot::BattleSimulator& sim) {
    tgbot::CombatPlanner planner(kb, sim);
    tgbot::BattleState st;
    st.modeId = "desafio_semanal_organizacao";
    st.turnNumber = 1;
    st.maxTurns = 6;
    st.maxActionSlots = 2;
    st.allies.push_back(makeUnit(tgbot::TeamSide::Ally, 0, 9991, tgbot::AttributeId::Strength, 30000, 4000, 800));
    st.allies.push_back(makeUnit(tgbot::TeamSide::Ally, 1, 9992, tgbot::AttributeId::Strength, 30000, 2000, 800));
    st.enemies.push_back(makeUnit(tgbot::TeamSide::Enemy, 0, 8881, tgbot::AttributeId::Skill, 500000, 1000, 800));
    // Mao: [9991 2*, 9992 1*, 9991 2*] -> jogar 9992 funde 9991 para 3* e da maior golpe unico
    st.hand[0] = makeCard(0, 9991, 0, 2);
    st.hand[1] = makeCard(1, 9992, 1, 1);
    st.hand[2] = makeCard(2, 9991, 0, 2);

    tgbot::PlannerConfig cfg;
    cfg.monteCarloRollouts = 0;
    cfg.objective = tgbot::BattleObjective::MaxSingleHitNuke;
    const auto plan = planner.planTurn(st, cfg);

    planCheck(plan.triggersPowerBurst, "MaxSingleHitNuke deve priorizar fusao 2*+2*->3* para pico de dano");
    planCheck(plan.bestSingleHit > 5000.0, "bestSingleHit deve refletir o golpe 3*");
}

void testMonteCarloWinLossDeterminismAndPerf(const tgbot::KnowledgeBase& kb, const tgbot::BattleSimulator& sim) {
    tgbot::CombatPlanner planner(kb, sim);

    // 1) Cenario claramente ganho
    tgbot::BattleState stWin;
    stWin.modeId = "provacao_infinita";
    stWin.turnNumber = 1;
    stWin.maxActionSlots = 2;
    stWin.allies.push_back(makeUnit(tgbot::TeamSide::Ally, 0, 9991, tgbot::AttributeId::Strength, 50000, 8000, 2000));
    stWin.enemies.push_back(makeUnit(tgbot::TeamSide::Enemy, 0, 8881, tgbot::AttributeId::Skill, 2000, 500, 200));
    stWin.hand[0] = makeCard(0, 9991, 0, 2);

    tgbot::PlannerConfig cfg;
    cfg.monteCarloRollouts = 200;
    cfg.baseSeed = 1337;

    const auto mcWin1 = planner.evaluateMonteCarlo(stWin, {{tgbot::SimActionType::PlayCard, 0, 0, -1}}, cfg);
    const auto mcWin2 = planner.evaluateMonteCarlo(stWin, {{tgbot::SimActionType::PlayCard, 0, 0, -1}}, cfg);
    planCheck(mcWin1.winRate >= 0.90, "Cenario claramente ganho deve ter winRate >= 0.90");
    planCheck(mcWin1.wins == mcWin2.wins && std::abs(mcWin1.avgTotalDamage - mcWin2.avgTotalDamage) < 1e-9,
              "Monte Carlo com mesma baseSeed deve ser 100% deterministico");
    std::cout << "[INFO][CombatPlanner] 200 rollouts (win case): " << mcWin1.elapsedMs << " ms\n";

    // 2) Cenario claramente perdido
    tgbot::BattleState stLose;
    stLose.modeId = "provacao_infinita";
    stLose.turnNumber = 1;
    stLose.maxActionSlots = 1;
    stLose.allies.push_back(makeUnit(tgbot::TeamSide::Ally, 0, 9991, tgbot::AttributeId::Strength, 500, 200, 100));
    for (int i = 0; i < 4; ++i) {
        stLose.enemies.push_back(makeUnit(tgbot::TeamSide::Enemy, i, 8881 + i, tgbot::AttributeId::Speed, 100000, 10000, 5000));
    }
    stLose.hand[0] = makeCard(0, 9991, 0, 1);

    const auto mcLose = planner.evaluateMonteCarlo(stLose, {{tgbot::SimActionType::PlayCard, 0, 0, -1}}, cfg);
    planCheck(mcLose.winRate <= 0.10, "Cenario claramente perdido deve ter winRate <= 0.10");
}

void testHydrationFromPartialPerceptionState(const tgbot::KnowledgeBase& kb, const tgbot::BattleSimulator& sim) {
    tgbot::CombatPlanner planner(kb, sim);
    tgbot::BattleState st;
    st.phase = tgbot::BattlePhase::Planning;
    st.maxActionSlots = 2;

    tgbot::UnitState ally;
    ally.side = tgbot::TeamSide::Ally;
    ally.slotIndex = 0;
    ally.characterId = 1001;
    ally.alive = true;
    ally.hpRatio = 0.85;
    st.allies.push_back(ally);

    tgbot::UnitState enemy;
    enemy.side = tgbot::TeamSide::Enemy;
    enemy.slotIndex = 0;
    enemy.alive = true;
    enemy.hpRatio = 0.448;
    st.enemies.push_back(enemy);

    st.hand[0] = makeCard(0, 1001, 0, 1);
    st.hand[1] = makeCard(1, 1001, 0, 2);

    planner.hydrateStateForSimulation(st, "provacao_infinita");
    planCheck(st.modeId == "provacao_infinita", "Hidratacao deve preencher modeId");
    planCheck(st.turnNumber == 1, "Hidratacao deve inicializar turnNumber=1");
    planCheck(st.allies[0].hpMax.has_value() && st.allies[0].hpCurrent.has_value(),
              "Hidratacao deve preencher hpMax e hpCurrent");
    planCheck(std::abs(st.enemies[0].hpRatio - 0.448) < 1e-6 &&
              *st.enemies[0].hpCurrent == 44800,
              "Hidratacao deve preservar hpRatio exato do print (44.8% -> 44800/100000)");

    tgbot::PlannerConfig cfg;
    cfg.monteCarloRollouts = 50;
    const auto plan = planner.planTurn(st, cfg);
    planCheck(!plan.actions.empty(), "Estado hidratado deve rodar planTurn + Monte Carlo sem falhas");
    planCheck(plan.monteCarlo.rollouts == 50, "Monte Carlo deve completar todos os 50 rollouts");
}

void testAoeMaxSingleHitVsTotalDamage(const tgbot::BattleSimulator& sim) {
    tgbot::BattleState st;
    st.modeId = "default";
    st.turnNumber = 1;
    st.maxActionSlots = 1;
    // 1147 tem active_skill AoE (all_enemies) em skills_parsed.json
    st.allies.push_back(makeUnit(tgbot::TeamSide::Ally, 0, 1147, tgbot::AttributeId::Strength, 30000, 4000, 800));
    st.enemies.push_back(makeUnit(tgbot::TeamSide::Enemy, 0, 8881, tgbot::AttributeId::Speed, 50000, 1000, 800));
    st.enemies.push_back(makeUnit(tgbot::TeamSide::Enemy, 1, 8882, tgbot::AttributeId::Speed, 50000, 1000, 800));
    st.hand[0] = makeCard(0, 1147, 0, 1);

    const auto res = sim.step(st, {tgbot::SimActionType::PlayCard, 0, -1, -1}, nullptr);
    planCheck(res.applied && res.maxSingleHit > 0.0, "AoE deve registrar maxSingleHit > 0");
    planCheck(res.maxSingleHit < res.totalDamage,
              "Em AoE contra 2+ inimigos, maxSingleHit deve ser estritamente menor que totalDamage");
}

} // namespace

int runCombatPlannerTests() {
    gPlannerFailures = 0;

    tgbot::KnowledgeBase kb;
    const bool loaded = kb.loadFromDir("config/knowledge");
    planCheck(loaded, "KnowledgeBase deve carregar config/knowledge");
    if (!loaded) {
        return 1;
    }
    tgbot::BattleSimulator sim(kb);

    testOrderAgainstBlockStacks(kb, sim);
    testFreeNaturalMergeOverWastedSlot(kb, sim);
    testDebuffOrBuffBeforeDps(kb, sim);
    testPrioritizeUltimateThreatKill(kb, sim);
    testMaxSingleHitNukeObjective(kb, sim);
    testMonteCarloWinLossDeterminismAndPerf(kb, sim);
    testHydrationFromPartialPerceptionState(kb, sim);
    testAoeMaxSingleHitVsTotalDamage(sim);

    if (gPlannerFailures == 0) {
        std::cout << "[PASS] tgbot_tests: todos os testes de CombatPlanner passaram!\n";
        return 0;
    }
    std::cerr << "[FAIL] tgbot_tests (CombatPlanner): " << gPlannerFailures << " falha(s).\n";
    return 1;
}
