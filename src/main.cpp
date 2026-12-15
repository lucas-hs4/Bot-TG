#include <windows.h>

#include <atomic>
#include <csignal>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>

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
#include "tactical/KnowledgeBase.hpp"
#include "tactical/BattleSimulator.hpp"
#include "tactical/CombatPlanner.hpp"
#include "tactical/CombatRecorder.hpp"
#include "tactical/TeamOptimizer.hpp"
#include "vision/BattlePerception.hpp"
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

    if (!cliOpt->simulateBattlePath.empty()) {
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

        tgbot::BattleState preview = battleState;
        for (std::size_t i = 0; i < plan.actions.size(); ++i) {
            log.info("  Step " + std::to_string(i + 1) + ": " +
                     tgbot::CombatPlanner::formatAction(plan.actions[i], preview));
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
                log.info("Sessao de combate salva em: " + savedPath->generic_string());
            } else {
                log.error("Falha ao salvar sessao de combate em: " + cliOpt->sessionsDir);
                return 1;
            }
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