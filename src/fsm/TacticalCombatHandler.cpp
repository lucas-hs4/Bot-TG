#include "fsm/TacticalCombatHandler.hpp"

#include <algorithm>
#include <chrono>
#include <iomanip>
#include <sstream>
#include <thread>

#include "core/AdbController.hpp"
#include "core/Logger.hpp"
#include "core/Randomizer.hpp"
#include "vision/BattlePerception.hpp"
#include "vision/IOcrEngine.hpp"
#include "vision/ScreenDetector.hpp"

namespace tgbot {

namespace {

cv::Rect toCvRect(const ScreenBox& b) noexcept {
    return cv::Rect(b.x, b.y, b.w, b.h);
}

BattlePerceptionOptions buildPerceptionOptions(const KnowledgeBase& kb,
                                               int teamSlot,
                                               const std::string& modeId) {
    BattlePerceptionOptions opts;
    opts.modeId = modeId;
    if (teamSlot > 0) {
        for (const auto& team : kb.roster().teams) {
            if (team.slot == teamSlot) {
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
    return opts;
}

} // namespace

TacticalCombatHandler::TacticalCombatHandler(const KnowledgeBase& kb,
                                             TacticalBattleConfig cfg,
                                             IOcrEngine* ocr)
    : kb_(kb),
      cfg_(std::move(cfg)),
      ocr_(ocr),
      sim_(kb_),
      planner_(kb_, sim_) {}

void TacticalCombatHandler::sleepInterruptible(int totalMs, const std::atomic<bool>* stopFlag) {
    int remaining = totalMs;
    while (remaining > 0) {
        if (stopFlag != nullptr && stopFlag->load()) {
            return;
        }
        const int slice = std::min(50, remaining);
        std::this_thread::sleep_for(std::chrono::milliseconds(slice));
        remaining -= slice;
    }
}

int TacticalCombatHandler::executePlan(const PlannedTurn& plan,
                                       const BattleState& stateBefore,
                                       AdbController& adb,
                                       Randomizer& rng,
                                       const std::atomic<bool>* stopFlag) const {
    auto& log = Logger::instance();
    int executed = 0;
    BattleState preview = stateBefore;

    for (std::size_t i = 0; i < plan.actions.size(); ++i) {
        if (stopFlag != nullptr && stopFlag->load()) {
            break;
        }
        const auto& act = plan.actions[i];
        const std::string desc = CombatPlanner::formatAction(act, preview, &kb_);

        if (act.type == SimActionType::PlayCard) {
            const ScreenBox cardBox = computeCardTapBox(act.cardSlot);
            if (!cardBox.valid()) {
                log.warn("[Tactical] Card box invalida para slot=" + std::to_string(act.cardSlot));
                continue;
            }
            if (act.targetSlot >= 0) {
                for (const auto& e : preview.enemies) {
                    if (e.slotIndex == act.targetSlot && e.isAlive()) {
                        const ScreenBox enemyBox = computeEnemyTapBox(e);
                        if (enemyBox.valid()) {
                            if (cfg_.dryRun) {
                                log.info("[Tactical][DRY-RUN] Selecionar alvo " + desc +
                                         " em (" + std::to_string(enemyBox.centerX()) + "," +
                                         std::to_string(enemyBox.centerY()) + ")");
                            } else {
                                adb.tapInBox(toCvRect(enemyBox), rng);
                                sleepInterruptible(220, stopFlag);
                            }
                        }
                        break;
                    }
                }
            }
            if (cfg_.dryRun) {
                log.info("[Tactical][DRY-RUN] " + desc + " tap carta (" +
                         std::to_string(cardBox.centerX()) + "," + std::to_string(cardBox.centerY()) + ")");
            } else {
                adb.tapInBox(toCvRect(cardBox), rng);
                sleepInterruptible(cfg_.postActionDelayMs, stopFlag);
            }
            ++executed;
        } else if (act.type == SimActionType::MoveCard) {
            const auto [fromBox, toBox] = computeMoveCardGesture(act.cardSlot, act.moveToSlot);
            if (fromBox.valid() && toBox.valid()) {
                if (cfg_.dryRun) {
                    log.info("[Tactical][DRY-RUN] " + desc + " swipe (" +
                             std::to_string(fromBox.centerX()) + "," + std::to_string(fromBox.centerY()) +
                             ") -> (" + std::to_string(toBox.centerX()) + "," + std::to_string(toBox.centerY()) + ")");
                } else {
                    adb.swipe(cv::Point(fromBox.centerX(), fromBox.centerY()),
                              cv::Point(toBox.centerX(), toBox.centerY()), 320);
                    sleepInterruptible(cfg_.postActionDelayMs, stopFlag);
                }
                ++executed;
            }
        } else if (act.type == SimActionType::UseSupremeSkill) {
            const ScreenBox orbBox = computeSupremeOrbTapBox();
            if (orbBox.valid()) {
                if (cfg_.dryRun) {
                    log.info("[Tactical][DRY-RUN] " + desc + " tap orbe (" +
                             std::to_string(orbBox.centerX()) + "," + std::to_string(orbBox.centerY()) + ")");
                } else {
                    adb.tapInBox(toCvRect(orbBox), rng);
                    sleepInterruptible(cfg_.postActionDelayMs, stopFlag);
                }
                ++executed;
            }
        }

        sim_.step(preview, act, nullptr);
    }
    return executed;
}

void TacticalCombatHandler::onBattleFrame(const cv::Mat& frame,
                                          AdbController& adb,
                                          ScreenDetector& detector,
                                          Randomizer& rng) {
    if (frame.empty()) {
        return;
    }
    BattlePerception perception;
    const auto opts = buildPerceptionOptions(kb_, cfg_.teamSlot, cfg_.modeId);
    BattleState state = perception.analyzeBattleFrame(frame, detector, ocr_, &kb_, opts);
    if (state.phase != BattlePhase::Planning || state.actionSlotsOccluded ||
        state.remainingActionSlots() <= 0) {
        return;
    }

    planner_.hydrateStateForSimulation(state, cfg_.modeId);
    PlannerConfig pCfg;
    pCfg.objective = cfg_.objective;
    pCfg.monteCarloRollouts = std::max(0, cfg_.mcRollouts);
    const PlannedTurn plan = planner_.planTurn(state, pCfg);
    if (!plan.actions.empty()) {
        executePlan(plan, state, adb, rng, nullptr);
    }
}

TacticalBattleSummary TacticalCombatHandler::runStandaloneBattle(
    AdbController& adb,
    ScreenDetector& detector,
    IOcrEngine* ocr,
    Randomizer& rng,
    const std::atomic<bool>* stopFlag) {
    auto& log = Logger::instance();
    TacticalBattleSummary summary;
    BattlePerception perception;
    const auto opts = buildPerceptionOptions(kb_, cfg_.teamSlot, cfg_.modeId);

    CombatRecorder recorder;
    bool sessionStarted = false;
    int pendingTurnNumber = 0;
    int liveTurnCounter = 0;
    int idleStreak = 0;
    BattleState lastKnownState;

    for (int iter = 0; iter < cfg_.maxLoopIterations; ++iter) {
        if (stopFlag != nullptr && stopFlag->load()) {
            log.info("[Tactical] Parada solicitada pelo usuario.");
            summary.outcome = "aborted";
            break;
        }

        const cv::Mat frame = adb.captureScreen();
        if (frame.empty()) {
            log.warn("[Tactical] Falha ao capturar tela via ADB; encerrando com seguranca.");
            summary.outcome = "aborted";
            break;
        }

        BattleState state = perception.analyzeBattleFrame(frame, detector, ocr, &kb_, opts);
        lastKnownState = state;

        if (state.phase == BattlePhase::Victory) {
            summary.outcome = "victory";
            break;
        }
        if (state.phase == BattlePhase::Defeat) {
            summary.outcome = "defeat";
            break;
        }

        if (state.phase == BattlePhase::Planning && !state.actionSlotsOccluded &&
            state.remainingActionSlots() > 0) {
            idleStreak = 0;
            ++liveTurnCounter;
            BattleState simState = state;
            if (simState.turnNumber <= 0) {
                simState.turnNumber = liveTurnCounter;
            }
            planner_.hydrateStateForSimulation(simState, cfg_.modeId);

            if (!sessionStarted) {
                recorder.beginSession(simState, simState.modeId, cfg_.objective,
                                      kb_.combatWeights().version, cfg_.stageLabel,
                                      cfg_.dryRun ? "dry_run" : "live");
                sessionStarted = true;
            } else if (pendingTurnNumber > 0) {
                recorder.recordTurnActual(pendingTurnNumber, simState);
                pendingTurnNumber = 0;
            }

            PlannerConfig pCfg;
            pCfg.objective = cfg_.objective;
            pCfg.monteCarloRollouts = std::max(0, cfg_.mcRollouts);
            log.info("[Tactical] " + CombatPlanner::formatHandSummary(simState, &kb_));
            const PlannedTurn plan = planner_.planTurn(simState, pCfg);
            ++summary.turnsPlanned;
            summary.lastPredictedWinRate = plan.monteCarlo.winRate;

            std::ostringstream oss;
            oss << std::fixed << std::setprecision(1)
                << "[Tactical] Turno " << simState.turnNumber
                << " | actions=" << plan.actions.size()
                << " | dmg=" << plan.expectedTurnDamage
                << " | winRate=" << (plan.monteCarlo.winRate * 100.0) << "%";
            log.info(oss.str());

            BattleState predictedAfter = simState;
            for (const auto& act : plan.actions) {
                sim_.step(predictedAfter, act, nullptr);
            }
            sim_.simulateEnemyTurn(predictedAfter, nullptr);
            recorder.recordTurnPlan(simState, plan, predictedAfter, &sim_);
            pendingTurnNumber = simState.turnNumber;

            summary.actionsExecuted += executePlan(plan, simState, adb, rng, stopFlag);

            if (cfg_.dryRun) {
                log.info("[Tactical][DRY-RUN] 1 turno planejado com sucesso; encerrando sem enviar toques.");
                summary.outcome = "unknown";
                break;
            }

            sleepInterruptible(std::max(cfg_.pollIntervalMs, 2200), stopFlag);
        } else {
            ++idleStreak;
            if (idleStreak >= 15) {
                log.warn("[Tactical] Tempo excessivo sem fase Planning/Victory/Defeat; encerrando.");
                summary.outcome = "aborted";
                break;
            }
            sleepInterruptible(std::max(cfg_.pollIntervalMs, 2200), stopFlag);
        }
    }

    if (sessionStarted) {
        recorder.finishSession(summary.outcome, &lastKnownState,
                               cfg_.dryRun ? "tactical_battle_dry_run" : "tactical_battle_live");
        if (cfg_.recordSession && !cfg_.dryRun) {
            const auto saved = recorder.saveToDir(cfg_.sessionsDir);
            if (saved.has_value()) {
                summary.sessionPath = saved->generic_string();
                log.info("[Tactical] Sessao salva em: " + summary.sessionPath);
            }
        }
    }

    return summary;
}

} // namespace tgbot
