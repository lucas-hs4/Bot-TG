#include "core/ConfigLoader.hpp"
#include "tactical/BattleSimulator.hpp"
#include "tactical/CombatPlanner.hpp"
#include "tactical/CombatRecorder.hpp"
#include "tactical/GameState.hpp"
#include "tactical/KnowledgeBase.hpp"

#include <cmath>
#include <filesystem>
#include <iostream>
#include <string>

namespace {

int gRecFailures = 0;

void recCheck(bool cond, const std::string& msg) {
    if (!cond) {
        std::cerr << "[FAIL][CombatRecorder] " << msg << '\n';
        ++gRecFailures;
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

void testFullCycleAndJsonRoundTrip(const tgbot::KnowledgeBase& kb,
                                   const tgbot::BattleSimulator& sim,
                                   const std::filesystem::path& tmpDir) {
    tgbot::CombatPlanner planner(kb, sim);
    tgbot::BattleState initial;
    initial.modeId = "provacao_infinita";
    initial.turnNumber = 1;
    initial.maxActionSlots = 2;
    initial.allies.push_back(makeUnit(tgbot::TeamSide::Ally, 0, 1001, tgbot::AttributeId::Strength, 50000, 5000, 1000));
    initial.enemies.push_back(makeUnit(tgbot::TeamSide::Enemy, 0, 8881, tgbot::AttributeId::Skill, 40000, 1500, 800));
    initial.hand[0] = makeCard(0, 1001, 0, 1);
    initial.hand[1] = makeCard(1, 1001, 0, 2);

    tgbot::PlannerConfig cfg;
    cfg.monteCarloRollouts = 40;
    const auto plan = planner.planTurn(initial, cfg);

    tgbot::BattleState predicted = initial;
    for (const auto& act : plan.actions) {
        sim.step(predicted, act, nullptr);
    }
    sim.simulateEnemyTurn(predicted, nullptr);

    // Estado real observado com queda de PV inimigo diferente da prevista
    tgbot::BattleState actual = predicted;
    actual.enemies[0].hpCurrent = 12000;
    actual.enemies[0].hpRatio = 0.30;
    actual.enemies[0].alive = true;

    tgbot::CombatRecorder recorder;
    recorder.beginSession(initial, "provacao_infinita", tgbot::BattleObjective::WinAndSurvive,
                          kb.combatWeights().version, "andar_41", "live");
    recorder.recordTurnPlan(initial, plan, predicted, &sim);
    const bool updated = recorder.recordTurnActual(1, actual);
    recCheck(updated, "recordTurnActual(1) deve retornar true");
    recorder.finishSession("victory", &actual, "teste_ciclo_completo");

    const auto savedPath = recorder.saveToDir(tmpDir);
    recCheck(savedPath.has_value() && std::filesystem::exists(*savedPath),
             "saveToDir deve gravar JSON em disco");
    if (!savedPath.has_value()) {
        return;
    }

    const auto loadedOpt = tgbot::ConfigLoader::loadJsonFile(*savedPath);
    recCheck(loadedOpt.has_value(), "JSON salvo deve ser legivel via ConfigLoader::loadJsonFile");
    if (!loadedOpt.has_value()) {
        return;
    }
    const auto& j = *loadedOpt;
    recCheck(j.at("schema_version").get<int>() == 1, "schema_version deve ser 1");
    recCheck(j.at("mode_id").get<std::string>() == "provacao_infinita", "mode_id deve bater");
    recCheck(j.at("combat_weights_version").get<int>() == kb.combatWeights().version,
             "combat_weights_version deve bater");
    recCheck(j.at("initial_prediction").at("rollouts").get<int>() == 40,
             "initial_prediction.rollouts deve ser 40");
    recCheck(j.at("turns").size() == 1, "turns.size() deve ser 1");
    recCheck(j.at("turns")[0].at("planned_actions").size() == plan.actions.size(),
             "planned_actions deve refletir todas as acoes planejadas");
    recCheck(j.at("turns")[0].at("has_actual_observation").get<bool>(),
             "has_actual_observation deve ser true");
    const double predDrop = j.at("turns")[0].at("predicted_enemy_hp_drop_sum").get<double>();
    const double actDrop = j.at("turns")[0].at("actual_enemy_hp_drop_sum").get<double>();
    recCheck(std::abs(predDrop - actDrop) > 1e-4,
             "predicted_enemy_hp_drop_sum vs actual_enemy_hp_drop_sum deve registrar diferenca mensuravel");
    recCheck(j.at("outcome").get<std::string>() == "victory", "outcome deve ser victory");
}

void testRecordTurnActualMissingTurn(const tgbot::KnowledgeBase& kb) {
    tgbot::BattleState st;
    st.modeId = "default";
    st.turnNumber = 1;
    st.allies.push_back(makeUnit(tgbot::TeamSide::Ally, 0, 1001, tgbot::AttributeId::Strength, 10000, 2000, 500));
    st.enemies.push_back(makeUnit(tgbot::TeamSide::Enemy, 0, 8881, tgbot::AttributeId::Speed, 10000, 1000, 500));

    tgbot::CombatRecorder recorder;
    recorder.beginSession(st, "default", tgbot::BattleObjective::WinAndSurvive, kb.combatWeights().version);
    const bool ok = recorder.recordTurnActual(99, st);
    recCheck(!ok, "recordTurnActual em turno inexistente deve retornar false sem crash");
    recCheck(recorder.session().turns.empty(), "Nenhum turno deve ser alterado/criado");
}

void testSanitizeFilenameAndNoPathTraversal(const tgbot::KnowledgeBase& kb,
                                            const std::filesystem::path& tmpDir) {
    tgbot::BattleState st;
    st.modeId = "../provacao:41*?\"<>|";
    st.turnNumber = 1;
    st.allies.push_back(makeUnit(tgbot::TeamSide::Ally, 0, 1001, tgbot::AttributeId::Strength, 10000, 2000, 500));
    st.enemies.push_back(makeUnit(tgbot::TeamSide::Enemy, 0, 8881, tgbot::AttributeId::Speed, 10000, 1000, 500));

    tgbot::CombatRecorder recorder;
    recorder.beginSession(st, "../provacao:41*?\"<>|", tgbot::BattleObjective::WinAndSurvive,
                          kb.combatWeights().version, "../stage:bad*");
    recorder.finishSession("aborted", &st);
    const auto saved = recorder.saveToDir(tmpDir);
    recCheck(saved.has_value() && std::filesystem::exists(*saved),
             "Nome sanitizado deve salvar arquivo valido");
    if (saved.has_value()) {
        recCheck(saved->parent_path() == tmpDir,
                 "Arquivo salvo deve permanecer estritamente dentro de outputDir (sem path traversal)");
    }
}

void testUniqueSessionIdsInSameSecond(const tgbot::KnowledgeBase& kb,
                                      const std::filesystem::path& tmpDir) {
    tgbot::BattleState st;
    st.modeId = "provacao_infinita";
    st.turnNumber = 1;
    st.allies.push_back(makeUnit(tgbot::TeamSide::Ally, 0, 1001, tgbot::AttributeId::Strength, 10000, 2000, 500));
    st.enemies.push_back(makeUnit(tgbot::TeamSide::Enemy, 0, 8881, tgbot::AttributeId::Speed, 10000, 1000, 500));

    tgbot::CombatRecorder r1;
    r1.beginSession(st, "provacao_infinita", tgbot::BattleObjective::WinAndSurvive, kb.combatWeights().version);
    r1.finishSession("victory", &st);
    const auto p1 = r1.saveToDir(tmpDir);

    tgbot::CombatRecorder r2;
    r2.beginSession(st, "provacao_infinita", tgbot::BattleObjective::WinAndSurvive, kb.combatWeights().version);
    r2.finishSession("defeat", &st);
    const auto p2 = r2.saveToDir(tmpDir);

    recCheck(p1.has_value() && p2.has_value(), "Ambas as sessoes devem ser salvas");
    recCheck(r1.session().sessionId != r2.session().sessionId,
             "Duas sessoes no mesmo segundo devem ter session_id distintos");
    if (p1.has_value() && p2.has_value()) {
        recCheck(*p1 != *p2 && std::filesystem::exists(*p1) && std::filesystem::exists(*p2),
                 "2a sessao nao pode sobrescrever o arquivo da 1a");
    }
}

void testMultiActionCompactionLabels(const tgbot::KnowledgeBase& kb,
                                     const tgbot::BattleSimulator& sim) {
    tgbot::CombatPlanner planner(kb, sim);
    tgbot::BattleState st;
    st.modeId = "default";
    st.turnNumber = 1;
    st.maxActionSlots = 2;
    st.allies.push_back(makeUnit(tgbot::TeamSide::Ally, 0, 1001, tgbot::AttributeId::Strength, 20000, 3000, 800));
    st.enemies.push_back(makeUnit(tgbot::TeamSide::Enemy, 0, 8881, tgbot::AttributeId::Speed, 50000, 1000, 800));
    st.hand[0] = makeCard(0, 1001, 0, 3);
    st.hand[1] = makeCard(1, 1001, 0, 1);

    tgbot::PlannerConfig cfg;
    cfg.monteCarloRollouts = 0;
    const auto plan = planner.planTurn(st, cfg);

    tgbot::BattleState after = st;
    for (const auto& a : plan.actions) {
        sim.step(after, a, nullptr);
    }

    tgbot::CombatRecorder recorder;
    recorder.beginSession(st, "default", tgbot::BattleObjective::WinAndSurvive, kb.combatWeights().version);
    recorder.recordTurnPlan(st, plan, after, &sim);

    recCheck(recorder.session().turns.size() == 1, "Deve registrar 1 turno");
    const auto& acts = recorder.session().turns[0].plannedActions;
    recCheck(acts.size() == 2, "Deve registrar 2 acoes planejadas");
    if (acts.size() == 2) {
        recCheck(acts[0].starRank == 1 && !acts[0].label.empty(),
                 "1a acao deve registrar 1* e label nao vazio");
        recCheck(acts[1].starRank == 3 && !acts[1].label.empty(),
                 "2a acao apos compactacao de mao deve registrar 3* e label nao vazio");
    }
}

} // namespace

int runCombatRecorderTests() {
    gRecFailures = 0;

    tgbot::KnowledgeBase kb;
    const bool loaded = kb.loadFromDir("config/knowledge");
    recCheck(loaded, "KnowledgeBase deve carregar config/knowledge");
    if (!loaded) {
        return 1;
    }
    tgbot::BattleSimulator sim(kb);

    const auto tmpDir = std::filesystem::temp_directory_path() / "tgbot_test_combat_recorder";
    std::error_code ec;
    std::filesystem::remove_all(tmpDir, ec);

    testFullCycleAndJsonRoundTrip(kb, sim, tmpDir / "case1");
    testRecordTurnActualMissingTurn(kb);
    testSanitizeFilenameAndNoPathTraversal(kb, tmpDir / "case3");
    testUniqueSessionIdsInSameSecond(kb, tmpDir / "case4");
    testMultiActionCompactionLabels(kb, sim);

    std::filesystem::remove_all(tmpDir, ec);

    if (gRecFailures == 0) {
        std::cout << "[PASS] tgbot_tests: todos os testes de CombatRecorder passaram!\n";
        return 0;
    }
    std::cerr << "[FAIL] tgbot_tests (CombatRecorder): " << gRecFailures << " falha(s).\n";
    return 1;
}
