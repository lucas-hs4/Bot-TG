#include <windows.h>

#include <atomic>
#include <csignal>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>

#include <nlohmann/json.hpp>
#include <opencv2/imgcodecs.hpp>

#include "core/AdbController.hpp"
#include "core/CliOptions.hpp"
#include "core/ConfigLoader.hpp"
#include "core/Logger.hpp"
#include "core/Randomizer.hpp"
#include "core/StatusTracker.hpp"
#include "fsm/RoutineDef.hpp"
#include "fsm/StateMachine.hpp"
#include "fsm/AutoCombatHandler.hpp"
#include "fsm/TacticalCombatHandler.hpp"
#include "tactical/KnowledgeBase.hpp"
#include "tactical/BattleSimulator.hpp"
#include "tactical/CombatPlanner.hpp"
#include "tactical/CombatRecorder.hpp"
#include "tactical/TeamOptimizer.hpp"
#include "vision/BattlePerception.hpp"
#include "vision/ScreenReader.hpp"
#include "vision/ScreenDetector.hpp"
#include "vision/TesseractOcrEngine.hpp"

namespace {
tgbot::StateMachine* g_activeFsm = nullptr;
std::atomic<HANDLE> g_stopEventHandle{nullptr};

void handleSignal(int) {
    if (g_activeFsm != nullptr) {
        g_activeFsm->requestStop();
    }
    if (HANDLE h = g_stopEventHandle.load(); h != nullptr) {
        SetEvent(h);
    }
}

struct StopEventWatcherGuard {
    HANDLE hEvent = nullptr;
    std::atomic<bool> shuttingDown{false};
    std::jthread watcher;

    explicit StopEventWatcherGuard(tgbot::StateMachine& fsm) {
        const std::wstring evName = L"Local\\TgBotStop_" + std::to_wstring(GetCurrentProcessId());
        hEvent = CreateEventW(nullptr, TRUE, FALSE, evName.c_str());
        if (hEvent != nullptr) {
            g_stopEventHandle.store(hEvent);
            watcher = std::jthread([this, &fsm]() {
                WaitForSingleObject(hEvent, INFINITE);
                if (!shuttingDown.load()) {
                    tgbot::Logger::instance().info("Sinal de parada limpa recebido (evento Win32).");
                    fsm.requestStop();
                }
            });
        }
    }

    ~StopEventWatcherGuard() {
        shuttingDown.store(true);
        g_stopEventHandle.store(nullptr);
        if (hEvent != nullptr) {
            SetEvent(hEvent);
            if (watcher.joinable()) {
                watcher.join();
            }
            CloseHandle(hEvent);
            hEvent = nullptr;
        }
    }
};
}

int main(int argc, char* argv[]) {
    auto& log = tgbot::Logger::instance();

    const auto cliOpt = tgbot::parseCliArgs(argc, argv);
    if (!cliOpt.has_value()) {
        tgbot::printCliHelp();
        return 1;
    }
    if (cliOpt->showHelp) {
        tgbot::printCliHelp();
        return 0;
    }
    if (cliOpt->debug) {
        log.setLevel(tgbot::LogLevel::Debug);
    }
    if (cliOpt->checkKnowledge) {
        tgbot::KnowledgeBase kb;
        if (!kb.loadFromDir(cliOpt->knowledgeDir)) {
            log.error("Falha ao carregar KnowledgeBase em: " + cliOpt->knowledgeDir);
            return 1;
        }

        const tgbot::KnowledgeValidationReport report = kb.validate();
        for (const auto& w : report.warnings) {
            log.warn("[Knowledge] " + w);
        }
        for (const auto& e : report.errors) {
            log.error("[Knowledge] " + e);
        }

        log.info("Knowledge check (" + cliOpt->knowledgeDir + "): " +
                 std::to_string(kb.characterCount()) + " personagens, " +
                 std::to_string(kb.supremeSkillCount()) + " supremas, " +
                 std::to_string(kb.roster().teams.size()) + " times, " +
                 std::to_string(kb.potentialSetCount()) + " sets, " +
                 std::to_string(kb.modeCount()) + " modos, " +
                 std::to_string(kb.strategicItemCount()) + " itens estrategicos, " +
                 std::to_string(kb.specialCellCount()) + " celulas especiais, " +
                 std::to_string(kb.parsedSkillCount()) + " skills parseadas, " +
                 std::to_string(kb.combatWeights().modeMultipliers.size()) + " mode_multipliers (combat_weights v" +
                 std::to_string(kb.combatWeights().version) + ") | " +
                 "erros=" + std::to_string(report.errors.size()) +
                 " | avisos=" + std::to_string(report.warnings.size()));
        return report.ok() ? 0 : 1;
    }

    if (cliOpt->suggestTeam) {
        if (cliOpt->jsonOutput) {
            log.setLevel(tgbot::LogLevel::Error);
        }
        tgbot::KnowledgeBase kb;
        if (!kb.loadFromDir(cliOpt->knowledgeDir)) {
            log.error("Falha ao carregar KnowledgeBase em: " + cliOpt->knowledgeDir);
            return 1;
        }

        tgbot::TeamOptimizeRequest req;
        req.modeId = cliOpt->battleModeId.empty() ? "modo_livre" : cliOpt->battleModeId;
        req.factionFilter = cliOpt->factionFilter;
        req.topResults = std::max(1, cliOpt->suggestTop);
        req.monteCarloRollouts = std::max(0, cliOpt->mcRollouts);

        if (cliOpt->battleObjective == "stars") {
            req.objectiveOverride = tgbot::BattleObjective::StarConditions;
        } else if (cliOpt->battleObjective == "nuke") {
            req.objectiveOverride = tgbot::BattleObjective::MaxSingleHitNuke;
        }

        // Parse --require-chars
        if (!cliOpt->requiredCharsSpec.empty()) {
            std::stringstream ss(cliOpt->requiredCharsSpec);
            std::string tok;
            while (std::getline(ss, tok, ',')) {
                if (tok.empty()) continue;
                try {
                    req.requiredCharacterIds.push_back(std::stoi(tok));
                } catch (...) {
                    log.warn("ID invalido em --require-chars: " + tok);
                }
            }
        }

        // Parse --enemies-from-battle (se informado)
        if (!cliOpt->enemiesFromBattleImage.empty()) {
            const cv::Mat frame = cv::imread(cliOpt->enemiesFromBattleImage, cv::IMREAD_COLOR);
            if (frame.empty()) {
                log.error("Falha ao abrir imagem para --enemies-from-battle: " + cliOpt->enemiesFromBattleImage);
                return 1;
            }
            tgbot::ScreenDetector detector;
            detector.loadTemplatesFromDir("assets/templates");
            tgbot::TesseractOcrEngine ocrEngine;
            const bool ocrReady = ocrEngine.init("assets/tessdata", "eng");
            tgbot::BattlePerception perception;
            const tgbot::BattleState st = perception.analyzeBattleFrame(
                frame, detector, ocrReady ? &ocrEngine : nullptr, &kb, {});
            for (const auto& e : st.enemies) {
                if (!e.isAlive() || e.isBackup) continue;
                tgbot::EnemySpec spec;
                spec.characterId = e.characterId;
                spec.attribute = e.attribute;
                spec.name = e.name;
                spec.hpRatio = e.hpRatio;
                req.enemies.push_back(std::move(spec));
            }
        }

        // Parse --enemies (atributos ou IDs separados por virgula)
        if (!cliOpt->enemiesSpec.empty()) {
            std::stringstream ss(cliOpt->enemiesSpec);
            std::string tok;
            while (std::getline(ss, tok, ',')) {
                if (tok.empty()) continue;
                tgbot::EnemySpec spec;
                bool isNum = true;
                for (unsigned char c : tok) {
                    if (!std::isdigit(c)) {
                        isNum = false;
                        break;
                    }
                }
                if (isNum) {
                    spec.characterId = std::stoi(tok);
                    if (const auto* ch = kb.findCharacter(tok)) {
                        spec.attribute = ch->attribute;
                        spec.name = ch->name;
                    }
                } else {
                    spec.attribute = tgbot::KnowledgeBase::parseAttribute(tok);
                    spec.name = tok;
                }
                req.enemies.push_back(std::move(spec));
            }
        }

        // Parse --enemy-attrs e --enemy-pc e --enemy-stats
        if (!cliOpt->enemyAttrsSpec.empty()) {
            std::stringstream ss(cliOpt->enemyAttrsSpec);
            std::string tok;
            while (std::getline(ss, tok, ',')) {
                if (tok.empty()) continue;
                req.enemyAttributes.push_back(tgbot::KnowledgeBase::parseAttribute(tok));
            }
        }
        if (cliOpt->enemyPc > 0) {
            req.enemyTotalPc = cliOpt->enemyPc;
        }
        if (!cliOpt->enemyStatsSpec.empty()) {
            std::vector<int> vals;
            std::stringstream ss(cliOpt->enemyStatsSpec);
            std::string tok;
            while (std::getline(ss, tok, ',')) {
                try {
                    vals.push_back(std::stoi(tok));
                } catch (...) {
                }
            }
            if (vals.size() == 3 && vals[0] > 0) {
                const int count = !req.enemyAttributes.empty()
                                      ? std::clamp(static_cast<int>(req.enemyAttributes.size()), 1, 5)
                                      : 4;
                if (req.enemies.empty()) {
                    for (int i = 0; i < count; ++i) {
                        tgbot::EnemySpec spec;
                        spec.name = "StageEnemy#" + std::to_string(i);
                        spec.hpMax = vals[0];
                        spec.atkTotal = vals[1];
                        spec.defTotal = vals[2];
                        if (static_cast<std::size_t>(i) < req.enemyAttributes.size()) {
                            spec.attribute = req.enemyAttributes[static_cast<std::size_t>(i)];
                        }
                        req.enemies.push_back(std::move(spec));
                    }
                } else {
                    for (auto& spec : req.enemies) {
                        spec.hpMax = vals[0];
                        spec.atkTotal = vals[1];
                        spec.defTotal = vals[2];
                    }
                }
            }
        }

        tgbot::BattleSimulator sim(kb);
        tgbot::CombatPlanner planner(kb, sim);
        tgbot::TeamOptimizer optimizer(kb, sim, planner);
        const tgbot::TeamOptimizeResponse resp = optimizer.optimize(req);

        if (!resp.errorMessage.empty()) {
            log.error("[SuggestTeam] " + resp.errorMessage);
            return 1;
        }

        auto fmtChar = [&](int id) -> std::string {
            if (const auto* ch = kb.findCharacter(std::to_string(id))) {
                return ch->name + " (#" + std::to_string(id) + ")";
            }
            return "char#" + std::to_string(id);
        };

        auto printCandidate = [&](const std::string& prefix, const tgbot::TeamCandidateResult& c) {
            std::ostringstream line;
            line << prefix << " [";
            for (std::size_t i = 0; i < c.mainCharacterIds.size(); ++i) {
                if (i > 0) line << ", ";
                line << fmtChar(c.mainCharacterIds[i]);
            }
            line << "]";
            if (c.reinforcementCharacterId.has_value()) {
                line << " + Reforco: " << fmtChar(*c.reinforcementCharacterId);
            }
            line << " | Suprema: " << c.supremeSkillId
                 << " | " << c.rationale;
            log.info(line.str());
        };

        if (cliOpt->jsonOutput) {
            auto attrToStr = [](tgbot::AttributeId a) -> const char* {
                switch (a) {
                    case tgbot::AttributeId::Strength: return "strength";
                    case tgbot::AttributeId::Skill:    return "skill";
                    case tgbot::AttributeId::Speed:    return "speed";
                    case tgbot::AttributeId::Psyche:   return "psyche";
                    case tgbot::AttributeId::Wit:      return "wit";
                    case tgbot::AttributeId::Dst:      return "dst";
                    default:                           return "unknown";
                }
            };
            auto charToJson = [&](int id) -> nlohmann::json {
                const auto* ch = kb.findCharacter(std::to_string(id));
                return nlohmann::json{
                    {"id", id},
                    {"name", ch ? ch->name : ("char#" + std::to_string(id))},
                    {"attribute", ch ? attrToStr(ch->attribute) : "unknown"}
                };
            };
            auto candToJson = [&](const tgbot::TeamCandidateResult& c) -> nlohmann::json {
                nlohmann::json mains = nlohmann::json::array();
                for (int id : c.mainCharacterIds) {
                    mains.push_back(charToJson(id));
                }
                return nlohmann::json{
                    {"main_characters", std::move(mains)},
                    {"reinforcement", c.reinforcementCharacterId.has_value()
                                          ? charToJson(*c.reinforcementCharacterId)
                                          : nlohmann::json(nullptr)},
                    {"supreme_skill_id", c.supremeSkillId},
                    {"win_rate", c.monteCarlo.winRate},
                    {"wins", c.monteCarlo.wins},
                    {"rollouts", c.monteCarlo.rollouts},
                    {"avg_allies_alive", c.monteCarlo.avgAlliesAlive},
                    {"avg_turns_to_end", c.monteCarlo.avgTurnsToEnd},
                    {"rationale", c.rationale}
                };
            };
            nlohmann::json recs = nlohmann::json::array();
            for (const auto& c : resp.recommendations) recs.push_back(candToJson(c));
            nlohmann::json multi = nlohmann::json::array();
            for (const auto& c : resp.multiTeamSolution) multi.push_back(candToJson(c));
            nlohmann::json out{
                {"mode_id", resp.modeId},
                {"objective", tgbot::toString(resp.objective)},
                {"enemy_source", resp.enemySource},
                {"pool_size", resp.poolSize},
                {"candidates_evaluated", resp.candidatesEvaluated},
                {"elapsed_ms", resp.elapsedMs},
                {"recommendations", std::move(recs)},
                {"multi_team_solution", std::move(multi)}
            };
            std::cout << out.dump(2) << '\n';
            return 0;
        }

        std::ostringstream hdr;
        hdr << std::fixed << std::setprecision(1)
            << "=== Suggest Team | mode=" << resp.modeId
            << " | objective=" << tgbot::toString(resp.objective)
            << " | pool=" << resp.poolSize
            << " | evaluated=" << resp.candidatesEvaluated
            << " | elapsed=" << resp.elapsedMs << "ms ===";
        log.info(hdr.str());

        if (!resp.multiTeamSolution.empty()) {
            for (std::size_t i = 0; i < resp.multiTeamSolution.size(); ++i) {
                printCandidate("  Time " + std::to_string(i + 1) + ":", resp.multiTeamSolution[i]);
            }
        } else {
            for (std::size_t i = 0; i < resp.recommendations.size(); ++i) {
                printCandidate("  #" + std::to_string(i + 1) + ":", resp.recommendations[i]);
            }
        }
        return 0;
    }

    if (cliOpt->readScreen) {
        if (cliOpt->jsonOutput) {
            log.setLevel(tgbot::LogLevel::Error);
        }
        cv::Mat frame;
        if (!cliOpt->readScreenImage.empty()) {
            frame = cv::imread(cliOpt->readScreenImage, cv::IMREAD_COLOR);
            if (frame.empty()) {
                if (cliOpt->jsonOutput) {
                    nlohmann::json err{{"ok", false}, {"screen_type", "unknown"}, {"message", "Falha ao abrir imagem: " + cliOpt->readScreenImage}};
                    std::cout << err.dump(2) << '\n';
                } else {
                    log.error("Falha ao abrir imagem: " + cliOpt->readScreenImage);
                }
                return 1;
            }
        } else {
            const auto devCfgOpt = tgbot::ConfigLoader::loadDeviceConfig(cliOpt->configPath);
            if (!devCfgOpt) {
                if (cliOpt->jsonOutput) {
                    nlohmann::json err{{"ok", false}, {"screen_type", "unknown"}, {"message", "Falha ao carregar device.json"}};
                    std::cout << err.dump(2) << '\n';
                }
                return 1;
            }
            tgbot::DeviceConfig devCfg = *devCfgOpt;
            if (!cliOpt->deviceOverride.empty()) {
                devCfg.deviceId = cliOpt->deviceOverride;
            }
            tgbot::AdbController adb(devCfg.adbPath, devCfg.deviceId);
            if (!adb.checkConnection()) {
                if (cliOpt->jsonOutput) {
                    nlohmann::json err{{"ok", false}, {"screen_type", "unknown"}, {"message", "Dispositivo ADB desconectado."}};
                    std::cout << err.dump(2) << '\n';
                } else {
                    log.error("Dispositivo ADB desconectado.");
                }
                return 1;
            }
            frame = adb.captureScreen();
            if (frame.empty()) {
                if (cliOpt->jsonOutput) {
                    nlohmann::json err{{"ok", false}, {"screen_type", "unknown"}, {"message", "Falha ao capturar tela via ADB."}};
                    std::cout << err.dump(2) << '\n';
                }
                return 1;
            }
        }

        tgbot::TesseractOcrEngine ocrEngine;
        const bool ocrReady = ocrEngine.init("assets/tessdata", "eng");

        tgbot::ScreenDetector detector;
        detector.loadTemplatesFromDir("assets/templates");

        tgbot::KnowledgeBase kb;
        const bool kbReady = kb.loadFromDir(cliOpt->knowledgeDir);

        tgbot::ScreenReader reader;
        const tgbot::ScreenReadResult res = reader.readScreen(
            frame, ocrReady ? &ocrEngine : nullptr, &detector, kbReady ? &kb : nullptr);

        if (cliOpt->jsonOutput) {
            nlohmann::json opps = nlohmann::json::array();
            for (const auto& o : res.opponents) {
                opps.push_back(nlohmann::json{{"slot", o.slot}, {"pc", o.pc}});
            }
            nlohmann::json out{
                {"ok", res.ok},
                {"screen_type", res.screenType},
                {"suggested_mode", res.suggestedMode},
                {"detected_faction", res.detectedFaction},
                {"special_rules_text", res.specialRulesText},
                {"is_arena_formation", res.isArenaFormation},
                {"assistants_locked", res.assistantsLocked},
                {"our_pc", res.ourPc.has_value() ? nlohmann::json(*res.ourPc) : nlohmann::json(nullptr)},
                {"enemy_total_pc", res.enemyTotalPc.has_value() ? nlohmann::json(*res.enemyTotalPc) : nlohmann::json(nullptr)},
                {"enemy_count", res.enemyCount},
                {"attribute", res.selectedEnemyAttribute},
                {"atk", res.selectedEnemyAtk.has_value() ? nlohmann::json(*res.selectedEnemyAtk) : nlohmann::json(nullptr)},
                {"def", res.selectedEnemyDef.has_value() ? nlohmann::json(*res.selectedEnemyDef) : nlohmann::json(nullptr)},
                {"hp", res.selectedEnemyHp.has_value() ? nlohmann::json(*res.selectedEnemyHp) : nlohmann::json(nullptr)},
                {"enemy_attributes", res.enemyAttributes},
                {"opponents", std::move(opps)},
                {"wave_current", res.waveCurrent},
                {"wave_total", res.waveTotal},
                {"enemies_alive", res.enemiesAlive},
                {"hand_summary", res.handSummary},
                {"message", res.message}
            };
            std::cout << out.dump(2) << '\n';
        } else {
            log.info("[ReadScreen] type=" + res.screenType + " | mode=" + res.suggestedMode +
                     " | faction=" + res.detectedFaction + " | msg=" + res.message);
        }
        return res.ok ? 0 : 1;
    }

    if (!cliOpt->simulateBattlePath.empty()) {
        if (cliOpt->jsonOutput) {
            log.setLevel(tgbot::LogLevel::Error);
        }
        const cv::Mat frame = cv::imread(cliOpt->simulateBattlePath, cv::IMREAD_COLOR);
        if (frame.empty()) {
            log.error("Falha ao abrir imagem para --simulate-battle: " + cliOpt->simulateBattlePath);
            return 1;
        }

        tgbot::ScreenDetector detector;
        detector.loadTemplatesFromDir("assets/templates");

        tgbot::TesseractOcrEngine ocrEngine;
        const bool ocrReady = ocrEngine.init("assets/tessdata", "eng");

        tgbot::KnowledgeBase kb;
        if (!kb.loadFromDir(cliOpt->knowledgeDir)) {
            log.error("Falha ao carregar KnowledgeBase em: " + cliOpt->knowledgeDir);
            return 1;
        }

        tgbot::BattlePerceptionOptions opts;
        if (cliOpt->inspectBattleTeam > 0) {
            for (const auto& team : kb.roster().teams) {
                if (team.slot == cliOpt->inspectBattleTeam) {
                    opts.supremeSkillId = team.awakenedPowerId;
                    for (const auto& u : team.mainLineup) {
                        try {
                            opts.allowedAllyIds.push_back(std::stoi(u.id));
                        } catch (...) {
                        }
                    }
                    if (team.reinforcement.has_value()) {
                        try {
                            opts.allowedAllyIds.push_back(std::stoi(team.reinforcement->id));
                        } catch (...) {
                        }
                    }
                    break;
                }
            }
        }

        tgbot::BattlePerception perception;
        tgbot::BattleState battleState = perception.analyzeBattleFrame(
            frame, detector, ocrReady ? &ocrEngine : nullptr, &kb, opts);

        tgbot::BattleSimulator sim(kb);
        tgbot::CombatPlanner planner(kb, sim);
        const std::string simModeId = cliOpt->battleModeId.empty() ? "provacao_infinita" : cliOpt->battleModeId;
        planner.hydrateStateForSimulation(battleState, simModeId);

        tgbot::PlannerConfig cfg;
        cfg.monteCarloRollouts = std::max(0, cliOpt->mcRollouts);
        if (cliOpt->battleObjective == "stars") {
            cfg.objective = tgbot::BattleObjective::StarConditions;
        } else if (cliOpt->battleObjective == "nuke") {
            cfg.objective = tgbot::BattleObjective::MaxSingleHitNuke;
        } else {
            if (cliOpt->battleObjective != "win") {
                log.warn("Objetivo desconhecido '" + cliOpt->battleObjective + "', usando WinAndSurvive.");
            }
            cfg.objective = tgbot::BattleObjective::WinAndSurvive;
        }

        const tgbot::PlannedTurn plan = planner.planTurn(battleState, cfg);

        log.info("=== Simulate Battle (" + cliOpt->simulateBattlePath + ") ===");
        log.info("Mode: " + battleState.modeId +
                 " | Objective: " + std::string(tgbot::toString(cfg.objective)) +
                 " | Slots: " + std::to_string(battleState.remainingActionSlots()) +
                 " | Allies: " + std::to_string(battleState.allies.size()) +
                 " | Enemies: " + std::to_string(battleState.enemies.size()));
        log.info(tgbot::CombatPlanner::formatHandSummary(battleState, &kb));

        tgbot::BattleState preview = battleState;
        for (std::size_t i = 0; i < plan.actions.size(); ++i) {
            log.info("  Step " + std::to_string(i + 1) + ": " +
                     tgbot::CombatPlanner::formatAction(plan.actions[i], preview, &kb));
            sim.step(preview, plan.actions[i], nullptr);
        }

        std::ostringstream metrics;
        metrics << std::fixed << std::setprecision(1)
                << "Turn Metrics: dmg=" << plan.expectedTurnDamage
                << " | bestHit=" << plan.bestSingleHit
                << " | kills=" << plan.expectedKills
                << " | merges=" << plan.expectedMerges
                << " | powerBurst=" << (plan.triggersPowerBurst ? "true" : "false")
                << " | weakStun=" << (plan.triggersWeakStun ? "true" : "false")
                << " | planMs=" << plan.elapsedMs << "ms";
        log.info(metrics.str());

        std::ostringstream mcOut;
        mcOut << std::fixed << std::setprecision(1)
              << "Monte Carlo (" << plan.monteCarlo.rollouts << " rollouts): winRate="
              << (plan.monteCarlo.winRate * 100.0) << "% (W=" << plan.monteCarlo.wins
              << " L=" << plan.monteCarlo.losses << " T=" << plan.monteCarlo.turnLimits
              << ") | avgTurns=" << plan.monteCarlo.avgTurnsToEnd
              << " | avgAlliesAlive=" << plan.monteCarlo.avgAlliesAlive
              << " | mcMs=" << plan.monteCarlo.elapsedMs << "ms";
        log.info(mcOut.str());

        std::string savedSessionStr;
        if (cliOpt->recordSession) {
            tgbot::CombatRecorder recorder;
            recorder.beginSession(battleState, battleState.modeId, cfg.objective,
                                  kb.combatWeights().version, cliOpt->simulateBattlePath, "offline_sim");
            tgbot::BattleState predictedAfter = battleState;
            for (const auto& act : plan.actions) {
                sim.step(predictedAfter, act, nullptr);
            }
            sim.simulateEnemyTurn(predictedAfter, nullptr);
            recorder.recordTurnPlan(battleState, plan, predictedAfter, &sim);
            recorder.finishSession("unknown", &predictedAfter, "offline_simulate_battle");
            const auto savedPath = recorder.saveToDir(cliOpt->sessionsDir);
            if (savedPath.has_value()) {
                savedSessionStr = savedPath->generic_string();
                if (!cliOpt->jsonOutput) {
                    log.info("Sessao de combate salva em: " + savedSessionStr);
                }
            } else {
                log.error("Falha ao salvar sessao de combate em: " + cliOpt->sessionsDir);
                return 1;
            }
        }

        if (cliOpt->jsonOutput) {
            nlohmann::json actsJson = nlohmann::json::array();
            tgbot::BattleState prevJson = battleState;
            for (const auto& act : plan.actions) {
                actsJson.push_back(nlohmann::json{
                    {"card_slot", act.cardSlot},
                    {"target_slot", act.targetSlot},
                    {"move_to_slot", act.moveToSlot},
                    {"label", tgbot::CombatPlanner::formatAction(act, prevJson)}
                });
                sim.step(prevJson, act, nullptr);
            }
            nlohmann::json out{
                {"image", cliOpt->simulateBattlePath},
                {"mode_id", battleState.modeId},
                {"objective", tgbot::toString(cfg.objective)},
                {"slots", battleState.remainingActionSlots()},
                {"actions", std::move(actsJson)},
                {"turn_metrics", nlohmann::json{
                    {"expected_turn_damage", plan.expectedTurnDamage},
                    {"best_single_hit", plan.bestSingleHit},
                    {"expected_kills", plan.expectedKills},
                    {"expected_merges", plan.expectedMerges},
                    {"power_burst", plan.triggersPowerBurst},
                    {"weak_stun", plan.triggersWeakStun},
                    {"plan_ms", plan.elapsedMs}
                }},
                {"monte_carlo", nlohmann::json{
                    {"rollouts", plan.monteCarlo.rollouts},
                    {"wins", plan.monteCarlo.wins},
                    {"losses", plan.monteCarlo.losses},
                    {"turn_limits", plan.monteCarlo.turnLimits},
                    {"win_rate", plan.monteCarlo.winRate},
                    {"avg_turns_to_end", plan.monteCarlo.avgTurnsToEnd},
                    {"avg_allies_alive", plan.monteCarlo.avgAlliesAlive},
                    {"mc_ms", plan.monteCarlo.elapsedMs}
                }},
                {"session_path", savedSessionStr}
            };
            std::cout << out.dump(2) << '\n';
            return 0;
        }
        return 0;
    }

    if (!cliOpt->inspectBattleImage.empty()) {
        const cv::Mat frame = cv::imread(cliOpt->inspectBattleImage, cv::IMREAD_COLOR);
        if (frame.empty()) {
            log.error("Falha ao abrir imagem para --inspect-battle: " + cliOpt->inspectBattleImage);
            return 1;
        }

        tgbot::ScreenDetector detector;
        detector.loadTemplatesFromDir("assets/templates");

        tgbot::TesseractOcrEngine ocrEngine;
        const bool ocrReady = ocrEngine.init("assets/tessdata", "eng");

        tgbot::KnowledgeBase kb;
        const bool kbLoaded = kb.loadFromDir(cliOpt->knowledgeDir);

        tgbot::BattlePerceptionOptions opts;
        if (kbLoaded && cliOpt->inspectBattleTeam > 0) {
            for (const auto& team : kb.roster().teams) {
                if (team.slot == cliOpt->inspectBattleTeam) {
                    opts.supremeSkillId = team.awakenedPowerId;
                    for (const auto& u : team.mainLineup) {
                        try {
                            opts.allowedAllyIds.push_back(std::stoi(u.id));
                        } catch (...) {
                        }
                    }
                    if (team.reinforcement.has_value()) {
                        try {
                            opts.allowedAllyIds.push_back(std::stoi(team.reinforcement->id));
                        } catch (...) {
                        }
                    }
                    break;
                }
            }
        }

        tgbot::BattlePerception perception;
        const tgbot::BattleState state = perception.analyzeBattleFrame(
            frame, detector, ocrReady ? &ocrEngine : nullptr, kbLoaded ? &kb : nullptr, opts);
        const tgbot::CharacterDetailsSnapshot modal = perception.analyzeCharacterDetailsModal(
            frame, detector, ocrReady ? &ocrEngine : nullptr);

        std::cout << state.debugSummary();
        if (modal.modalOpen) {
            std::cout << "=== CharacterDetailsModal ===\n"
                      << "  Title conf: " << modal.modalConfidence << "\n"
                      << "  Weak: " << modal.weakCurrent << "/" << modal.weakMax << "\n"
                      << "  ATK: " << (modal.atkTotal ? std::to_string(*modal.atkTotal) : "<none>")
                      << " (raw='" << modal.rawAtkText << "')\n"
                      << "  DEF: " << (modal.defTotal ? std::to_string(*modal.defTotal) : "<none>")
                      << " (raw='" << modal.rawDefText << "')\n"
                      << "  HP: " << (modal.hpCurrent ? std::to_string(*modal.hpCurrent) : "<none>")
                      << "/" << (modal.hpMax ? std::to_string(*modal.hpMax) : "<none>")
                      << " (raw='" << modal.rawHpText << "')\n"
                      << "  Buff slots occupied: " << modal.occupiedBuffSlots << "/8 [";
            for (std::size_t i = 0; i < modal.occupiedBuffIndices.size(); ++i) {
                if (i > 0) std::cout << ",";
                std::cout << modal.occupiedBuffIndices[i];
            }
            std::cout << "]\n";
            for (const auto& b : modal.detectedBuffs) {
                std::cout << "    buff[" << b.slotIndex << "]: ";
                if (!b.matchedBuffId.empty()) {
                    std::cout << b.matchedBuffId << " (conf=" << b.matchConfidence << ")";
                } else {
                    std::cout << "unknown:" << b.iconHash;
                }
                std::cout << "\n";
            }
            if (modal.tooltipOpen) {
                std::cout << "  Tooltip Title: '" << modal.tooltipTitle << "'\n"
                          << "  Tooltip Body:  '" << modal.tooltipBody << "'\n";
            }
            if (cliOpt->catalogBuffs && !modal.detectedBuffs.empty()) {
                const auto& firstUnknown = modal.detectedBuffs.front();
                if (firstUnknown.matchedBuffId.empty()) {
                    const bool saved = perception.catalogUnknownBuff(
                        frame, firstUnknown.slotIndex, firstUnknown, modal.tooltipTitle, modal.tooltipBody);
                    log.info("Catalogacao offline buff[0] (" + firstUnknown.iconHash + "): " +
                             (saved ? "OK" : "FALHA"));
                }
            }
        }

        std::filesystem::path outPath;
        if (!cliOpt->inspectOut.empty()) {
            outPath = std::filesystem::path(cliOpt->inspectOut);
        } else {
            const std::filesystem::path inPath(cliOpt->inspectBattleImage);
            outPath = std::filesystem::path("debug") / ("inspect_battle_" + inPath.stem().string() + ".png");
        }
        if (outPath.has_parent_path()) {
            std::error_code ec;
            std::filesystem::create_directories(outPath.parent_path(), ec);
        }
        const cv::Mat overlay = perception.renderBattleDebugOverlay(frame, state, modal);
        if (!cv::imwrite(outPath.string(), overlay)) {
            log.error("Falha ao salvar overlay em: " + outPath.string());
            return 1;
        }
        log.info("Overlay salvo em: " + outPath.string());
        return 0;
    }

    auto cfgOpt = tgbot::ConfigLoader::loadDeviceConfig(cliOpt->configPath);
    if (!cfgOpt.has_value()) {
        return 1;
    }
    if (!cliOpt->deviceOverride.empty()) {
        cfgOpt->deviceId = cliOpt->deviceOverride;
    }

    if (!cliOpt->inspectImage.empty()) {
        const auto routineOpt = tgbot::loadRoutineFromFile(cliOpt->routinePath);
        if (!routineOpt.has_value()) {
            return 1;
        }

        const cv::Mat frame = cv::imread(cliOpt->inspectImage, cv::IMREAD_COLOR);
        if (frame.empty()) {
            log.error("Falha ao abrir imagem para --inspect: " + cliOpt->inspectImage);
            return 1;
        }

        tgbot::ScreenDetector detector;
        detector.loadTemplatesFromDir(cfgOpt->templatesDir);

        tgbot::TesseractOcrEngine ocrEngine;
        const bool ocrReady = ocrEngine.init("assets/tessdata", "eng");

        std::filesystem::path outPath;
        if (!cliOpt->inspectOut.empty()) {
            outPath = std::filesystem::path(cliOpt->inspectOut);
        } else {
            const std::filesystem::path inPath(cliOpt->inspectImage);
            outPath = std::filesystem::path("debug") / ("inspect_" + inPath.stem().string() + ".png");
        }
        if (outPath.has_parent_path()) {
            std::error_code ec;
            std::filesystem::create_directories(outPath.parent_path(), ec);
        }

        const bool ok = tgbot::StateMachine::inspectImage(
            frame, *routineOpt, detector, ocrReady ? &ocrEngine : nullptr,
            outPath, cliOpt->inspectState);
        return ok ? 0 : 1;
    }

    tgbot::AdbController adb(cfgOpt->adbPath, cfgOpt->deviceId);
    if (!adb.checkConnection()) {
        log.error("Emulador nao conectado: " + cfgOpt->deviceId);
        return 1;
    }

    if (!cliOpt->screenshotOut.empty()) {
        const cv::Mat frame = adb.captureScreen();
        if (frame.empty()) {
            log.error("Falha ao capturar tela para screenshot");
            return 1;
        }
        const std::filesystem::path outPath(cliOpt->screenshotOut);
        if (outPath.has_parent_path()) {
            std::filesystem::create_directories(outPath.parent_path());
        }
        if (!cv::imwrite(outPath.string(), frame)) {
            log.error("Falha ao salvar imagem em: " + outPath.string());
            return 1;
        }
        log.info("Screenshot salva (" + std::to_string(frame.cols) + "x" +
                 std::to_string(frame.rows) + "): " + outPath.string());
        return 0;
    }

    if (cliOpt->tacticalBattle) {
        tgbot::KnowledgeBase kb;
        if (!kb.loadFromDir(cliOpt->knowledgeDir)) {
            log.error("Falha ao carregar KnowledgeBase em: " + cliOpt->knowledgeDir);
            return 1;
        }
        tgbot::ScreenDetector detector;
        detector.loadTemplatesFromDir(cfgOpt->templatesDir);
        tgbot::TesseractOcrEngine ocrEngine;
        const bool ocrReady = ocrEngine.init("assets/tessdata", "eng");
        tgbot::Randomizer rng;

        tgbot::TacticalBattleConfig tCfg;
        tCfg.modeId = cliOpt->battleModeId.empty() ? "provacao_infinita" : cliOpt->battleModeId;
        tCfg.teamSlot = cliOpt->inspectBattleTeam;
        tCfg.mcRollouts = std::max(0, cliOpt->mcRollouts);
        tCfg.dryRun = cliOpt->dryRun;
        tCfg.recordSession = true;
        tCfg.sessionsDir = cliOpt->sessionsDir;
        tCfg.stageLabel = cliOpt->stageLabel;
        tCfg.maxLoopIterations = std::max(1, cliOpt->maxLoopIterations);
        if (cliOpt->battleObjective == "stars") {
            tCfg.objective = tgbot::BattleObjective::StarConditions;
        } else if (cliOpt->battleObjective == "nuke") {
            tCfg.objective = tgbot::BattleObjective::MaxSingleHitNuke;
        } else {
            tCfg.objective = tgbot::BattleObjective::WinAndSurvive;
        }

        std::atomic<bool> stopFlag{false};
        const std::wstring evName = L"Local\\TgBotStop_" + std::to_wstring(GetCurrentProcessId());
        HANDLE hStopEv = CreateEventW(nullptr, TRUE, FALSE, evName.c_str());
        std::jthread watcher([hStopEv, &stopFlag](std::stop_token st) {
            if (hStopEv == nullptr) return;
            while (!st.stop_requested()) {
                if (WaitForSingleObject(hStopEv, 100) == WAIT_OBJECT_0) {
                    stopFlag.store(true);
                    break;
                }
            }
        });

        tgbot::TacticalCombatHandler handler(kb, tCfg, ocrReady ? &ocrEngine : nullptr);
        const tgbot::TacticalBattleSummary summary = handler.runStandaloneBattle(
            adb, detector, ocrReady ? &ocrEngine : nullptr, rng, &stopFlag);

        watcher.request_stop();
        if (hStopEv != nullptr) {
            SetEvent(hStopEv);
            watcher.join();
            CloseHandle(hStopEv);
        }

        log.info("=== Tactical Battle Finalizado | outcome=" + summary.outcome +
                 " | turns_planned=" + std::to_string(summary.turnsPlanned) +
                 " | actions=" + std::to_string(summary.actionsExecuted) +
                 (summary.sessionPath.empty() ? "" : (" | session=" + summary.sessionPath)) + " ===");
        return 0;
    }

    log.enableFileOutput("logs/latest.log", true);

    const auto routineOpt = tgbot::loadRoutineFromFile(cliOpt->routinePath);
    if (!routineOpt.has_value()) {
        return 1;
    }

    tgbot::ScreenDetector detector;
    detector.loadTemplatesFromDir(cfgOpt->templatesDir);

    tgbot::Randomizer rng;
    tgbot::AutoCombatHandler autoCombat("battle/auto_off.png");
    tgbot::TesseractOcrEngine ocrEngine;
    const bool ocrReady = ocrEngine.init("assets/tessdata", "eng");
    tgbot::StatusTracker statusTracker(
        cfgOpt->telemetryUrl, cfgOpt->telemetryToken, cfgOpt->telemetryHeartbeatSec);
    tgbot::StateMachine fsm(
        adb, detector, rng, &autoCombat, ocrReady ? &ocrEngine : nullptr,
        statusTracker.isEnabled() ? &statusTracker : nullptr);

    g_activeFsm = &fsm;
    StopEventWatcherGuard stopGuard(fsm);
    std::signal(SIGINT, handleSignal);

    const tgbot::RunResult result = fsm.run(*routineOpt, 0);
    g_activeFsm = nullptr;
    statusTracker.shutdown();

    return static_cast<int>(result);

}