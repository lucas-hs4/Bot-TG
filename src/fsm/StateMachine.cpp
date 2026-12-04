#include "fsm/StateMachine.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <thread>

#include <opencv2/core.hpp>
#include <opencv2/imgcodecs.hpp>
#include "core/AdbController.hpp"
#include "core/Logger.hpp"
#include "core/Randomizer.hpp"
#include "vision/ScreenDetector.hpp"
#include "fsm/ICombatHandler.hpp"

namespace tgbot {

namespace {

std::string formatLocalTimestamp() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t t = std::chrono::system_clock::to_time_t(now);
    std::tm tmBuf{};
    localtime_s(&tmBuf, &t);
    std::ostringstream oss;
    oss << std::put_time(&tmBuf, "%Y-%m-%d_%H-%M-%S");
    return oss.str();
}

}

StateMachine::StateMachine(AdbController& adb,
                           ScreenDetector& detector,
                           Randomizer& rng,
                           ICombatHandler* combatHandler,
                           IOcrEngine* ocrEngine)
    : adb_(adb),
      detector_(detector),
      rng_(rng),
      combatHandler_(combatHandler),
      ocrEngine_(ocrEngine) {}

void StateMachine::requestStop() noexcept {
    stopRequested_.store(true);
}

MatchResult StateMachine::detectPattern(const cv::Mat& frame,
                                        const std::string& pattern,
                                        double threshold,
                                        const cv::Rect& roi) const {
    if (pattern == "@red_alert") {
        return detector_.findRedAlert(frame, roi);
    }
    return detector_.findTemplate(frame, pattern, threshold, roi);
}

const StateDef* StateMachine::matchAnyState(const cv::Mat& frame,
                                            const std::vector<StateDef>& candidates,
                                            double defaultThreshold,
                                            cv::Rect& outMatchedBox) const {
    for (const auto& state : candidates) {
        if (state.detectTemplate.empty()) {
            continue;
        }
        const double threshold = (state.threshold >= 0.0) ? state.threshold : defaultThreshold;
        const MatchResult res = detectPattern(frame, state.detectTemplate, threshold, state.roi);
        if (res.found) {
            outMatchedBox = res.box;
            return &state;
        }
    }
    return nullptr;
}

StateMachine::ExecStatus StateMachine::executeStateActions(const cv::Mat& frame,
                                                           const StateDef& state,
                                                           const cv::Rect& stateBox,
                                                           double defaultThreshold,
                                                           double defaultOcrMinConf,
                                                           std::unordered_map<std::string, int>& actionRunCounts,
                                                           std::unordered_set<std::string>& flags,
                                                           std::string& outExecutedAction) {
    for (std::size_t idx = 0; idx < state.actions.size(); ++idx) {
        const auto& act = state.actions[idx];
        const std::string actionKey = (act.perVisit ? "visit#" : "") + state.id + "#" + std::to_string(idx);
        if (act.maxRuns > 0 && actionRunCounts[actionKey] >= act.maxRuns) {
            continue;
        }
        if (!act.ifFlag.empty() && !flags.contains(act.ifFlag)) {
            continue;
        }
        if (!act.unlessFlag.empty() && flags.contains(act.unlessFlag)) {
            continue;
        }
        if (!act.dimRoi.empty() && detector_.isRegionDimmed(frame, act.dimRoi, act.dimMaxLuma)) {
            continue;
        }
        if (!act.ocrRoi.empty() &&
            (!act.ocrContains.empty() || act.ocrMinNumber >= 0 || act.ocrMaxNumber >= 0)) {
            if (ocrEngine_ == nullptr) {
                Logger::instance().debug("[" + state.id + "] action[" + std::to_string(idx) +
                                         "] ignorada: ocrEngine_ nao configurado.");
                continue;
            }
            const OcrResult ocr = ocrEngine_->readText(frame, act.ocrRoi, act.ocrWhitelist);
            if (!ocr.ok) {
                continue;
            }
            const double minConf = (act.ocrMinConf >= 0.0) ? act.ocrMinConf : defaultOcrMinConf;
            if (ocr.confidence < minConf) {
                Logger::instance().debug("[" + state.id + "] action[" + std::to_string(idx) +
                                         "] ignorada: OCR conf baixa (" +
                                         std::to_string(ocr.confidence) + " < " +
                                         std::to_string(minConf) + ", text='" + ocr.text + "').");
                continue;
            }
            if (!act.ocrContains.empty() && ocr.text.find(act.ocrContains) == std::string::npos) {
                continue;
            }
            if (act.ocrMinNumber >= 0 || act.ocrMaxNumber >= 0) {
                int parsed = -1;
                bool inDigits = false;
                for (unsigned char ch : ocr.text) {
                    if (std::isdigit(ch)) {
                        parsed = (inDigits ? parsed * 10 : 0) + (ch - '0');
                        inDigits = true;
                    } else if (inDigits) {
                        break;
                    }
                }
                if (!inDigits) {
                    continue;
                }
                if (act.ocrMinNumber >= 0 && parsed < act.ocrMinNumber) {
                    continue;
                }
                if (act.ocrMaxNumber >= 0 && parsed > act.ocrMaxNumber) {
                    continue;
                }
            }
        }

        cv::Rect actionBox = stateBox;

        if (!act.ifTemplate.empty()) {
            const double th = (act.threshold >= 0.0) ? act.threshold : defaultThreshold;
            const MatchResult cond = detectPattern(frame, act.ifTemplate, th, act.roi);
            if (!cond.found) {
                continue;
            }
            actionBox = cond.box;
        }

        if (!act.badgeTemplate.empty()) {
            const cv::Rect frameBounds(0, 0, frame.cols, frame.rows);
            const cv::Rect badgeRoi = cv::Rect(
                actionBox.x + act.badgeOffsetRoi.x,
                actionBox.y + act.badgeOffsetRoi.y,
                act.badgeOffsetRoi.width,
                act.badgeOffsetRoi.height
            ) & frameBounds;

            if (badgeRoi.empty()) {
                continue;
            }

            const double th = (act.badgeThreshold >= 0.0)
                ? act.badgeThreshold
                : ((act.threshold >= 0.0) ? act.threshold : defaultThreshold);
            const MatchResult badge = detectPattern(frame, act.badgeTemplate, th, badgeRoi);
            if (!badge.found) {
                continue;
            }
        }

        if (!act.unlessTemplate.empty()) {
            const double th = (act.unlessThreshold >= 0.0)
                ? act.unlessThreshold
                : ((act.threshold >= 0.0) ? act.threshold : defaultThreshold);
            const MatchResult neg = detectPattern(frame, act.unlessTemplate, th, act.unlessRoi);
            if (neg.found) {
                continue;
            }
        }

        if (act.type == ActionType::TapDetected && !act.targetTemplate.empty()) {
            const double th = (act.targetThreshold >= 0.0)
                ? act.targetThreshold
                : ((act.threshold >= 0.0) ? act.threshold : defaultThreshold);
            const cv::Rect& roi = !act.targetRoi.empty() ? act.targetRoi : act.roi;
            const MatchResult target = detectPattern(frame, act.targetTemplate, th, roi);
            if (!target.found) {
                continue;
            }
            actionBox = target.box;
        }

        ++actionRunCounts[actionKey];
        if (!act.setFlag.empty()) {
            flags.insert(act.setFlag);
        }

        const std::string actionTypeStr =
            (act.type == ActionType::TapDetected ? "tap" :
             act.type == ActionType::TapPoint    ? "tap_point" :
             act.type == ActionType::Swipe       ? "swipe" :
             act.type == ActionType::Wait        ? "wait" :
             act.type == ActionType::WaitUntil   ? "wait_until" :
             act.type == ActionType::KeyBack     ? "key_back" : "finish");

        outExecutedAction = "[" + state.id + "] action[" + std::to_string(idx) + "] -> " + actionTypeStr;
        Logger::instance().debug(outExecutedAction);

        switch (act.type) {
            case ActionType::TapDetected: {
                const cv::Rect shiftedBox = actionBox + act.tapOffset;
                const cv::Rect frameBounds(0, 0, frame.cols, frame.rows);
                cv::Rect clampedBox = shiftedBox & frameBounds;
                if (clampedBox.empty()) {
                    const int cx = std::clamp(shiftedBox.x + shiftedBox.width / 2, 0, frame.cols - 1);
                    const int cy = std::clamp(shiftedBox.y + shiftedBox.height / 2, 0, frame.rows - 1);
                    clampedBox = cv::Rect(cx, cy, 1, 1);
                }
                adb_.tapInBox(clampedBox, rng_);
                break;
            }
            case ActionType::TapPoint: {
                const cv::Rect safeBox(act.tapPoint.x - 5, act.tapPoint.y - 5, 10, 10);
                adb_.tapInBox(safeBox, rng_);
                break;
            }
            case ActionType::Swipe:
                adb_.swipe(act.swipeFrom, act.swipeTo, act.swipeDurationMs);
                break;
            case ActionType::Wait:
                break;
            case ActionType::WaitUntil: {
                if (!act.untilTemplate.empty()) {
                    const double th = (act.untilThreshold >= 0.0)
                        ? act.untilThreshold
                        : ((act.threshold >= 0.0) ? act.threshold : defaultThreshold);
                    const cv::Rect& roi = !act.untilRoi.empty() ? act.untilRoi : act.roi;
                    waitUntilPattern(act.untilTemplate, th, roi, act.timeoutMs, act.pollMs);
                }
                break;
            }
            case ActionType::KeyBack:
                adb_.keyEvent(4);
                break;
            case ActionType::Finish:
                Logger::instance().info("Acao 'finish' alcancada no estado: " + state.id);
                return ExecStatus::Finished;
        }

        std::this_thread::sleep_for(rng_.sleepDuration(act.waitMinMs, act.waitMaxMs));
        if (act.waitStable) {
            waitForStableFrame(act.waitStableRoi);
        }
        return ExecStatus::ActionExecuted;
    }

    return ExecStatus::NoAction;
}

RunResult StateMachine::run(const RoutineDef& routine, int maxIterations) {
    auto& log = Logger::instance();
    log.info("Iniciando FSM para rotina: " + routine.name);

    stopRequested_.store(false);
    int iteration = 0;
    int consecutiveCaptureFailures = 0;
    bool recoveryAttempted = false;

    std::string lastStateId = "NONE";
    std::string lastKnownStateId = "NONE";
    std::string lastActionDesc = "NONE";
    auto lastProgressTime = std::chrono::steady_clock::now();
    auto unknownSinceTime = std::chrono::steady_clock::now();
    bool inUnknown = false;

    std::unordered_map<std::string, int> actionRunCounts;
    std::unordered_set<std::string> flags;
    std::deque<FrameSnapshot> ringBuffer;
    constexpr std::size_t kRingBufferCapacity = 10;

    while (!stopRequested_.load()) {
        if (maxIterations > 0 && iteration >= maxIterations) {
            log.info("Limite de iteracoes de teste atigindo (" + std::to_string(maxIterations) + ").");
            return RunResult::Success;
        }
        ++iteration;

        const cv::Mat frame = adb_.captureScreen();
        if (frame.empty()) {
            ++consecutiveCaptureFailures;
            log.warn("Captura vazia (" + std::to_string(consecutiveCaptureFailures) + "/5).");
            if (consecutiveCaptureFailures >= 5) {
                log.error("Muitas falhas consecutivas de captura ADB. Abortando FSM.");
                return RunResult::Error;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1000));
            continue;
        }
        consecutiveCaptureFailures = 0;

        cv::Rect matchedBox;
        const StateDef* activeState = matchAnyState(frame, routine.globalHandlers, routine.defaultThreshold, matchedBox);
        if (activeState == nullptr) {
            activeState = matchAnyState(frame, routine.states, routine.defaultThreshold, matchedBox);
        }

        // Gatilho A — Overlay desconhecido escurecendo a barra de navegacao
        const bool shouldCheckNavDim = (activeState == nullptr) || activeState->haltOnDimmedNav;
        if (shouldCheckNavDim && !routine.anomalyNavDimRoi.empty()) {
            const double navLuma = detector_.measureRegionLuma(frame, routine.anomalyNavDimRoi);
            if (navLuma >= 0.0 && navLuma <= routine.anomalyNavDimMaxLuma) {
                log.debug("Possivel overlay desconhecido detectado (luma=" + std::to_string(navLuma) +
                          " <= " + std::to_string(routine.anomalyNavDimMaxLuma) +
                          "). Aguardando janela anti-banner...");

                bool persisted = true;
                double finalLuma = navLuma;
                cv::Mat finalFrame = frame;

                for (int check = 0; check < 3; ++check) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(900));
                    if (stopRequested_.load()) {
                        log.info("FSM interrompida por solicitacao do usuario.");
                        return RunResult::Success;
                    }
                    const cv::Mat recheckFrame = adb_.captureScreen();
                    if (recheckFrame.empty()) {
                        continue;
                    }
                    finalFrame = recheckFrame;
                    cv::Rect recheckBox;
                    if (matchAnyState(recheckFrame, routine.globalHandlers, routine.defaultThreshold, recheckBox) != nullptr) {
                        persisted = false;
                        break;
                    }
                    const StateDef* recheckState = matchAnyState(recheckFrame, routine.states, routine.defaultThreshold, recheckBox);
                    if (recheckState != nullptr && !recheckState->haltOnDimmedNav) {
                        persisted = false;
                        break;
                    }
                    finalLuma = detector_.measureRegionLuma(recheckFrame, routine.anomalyNavDimRoi);
                    if (finalLuma < 0.0 || finalLuma > routine.anomalyNavDimMaxLuma) {
                        persisted = false;
                        break;
                    }
                }

                if (!persisted) {
                    continue;
                }

                if (ringBuffer.size() >= kRingBufferCapacity) {
                    ringBuffer.pop_front();
                }
                ringBuffer.push_back(FrameSnapshot{finalFrame.clone(), formatLocalTimestamp(), "ANOMALY_DIM", lastActionDesc});

                triggerAnomalyHalt(finalFrame, routine, ringBuffer,
                                   "Overlay desconhecido escurecendo barra de navegacao",
                                   lastKnownStateId, lastActionDesc, true, finalLuma);
                return RunResult::AnomalyHalt;
            }
        }

        const std::string currentStateId = activeState ? activeState->id : "UNKNOWN";

        if (ringBuffer.size() >= kRingBufferCapacity) {
            ringBuffer.pop_front();
        }
        ringBuffer.push_back(FrameSnapshot{frame.clone(), formatLocalTimestamp(), currentStateId, lastActionDesc});

        if (currentStateId != "UNKNOWN") {
            lastKnownStateId = currentStateId;
            inUnknown = false;
        } else if (!inUnknown) {
            inUnknown = true;
            unknownSinceTime = std::chrono::steady_clock::now();
        }

        if (currentStateId != lastStateId) {
            const std::string visitPrefix = "visit#" + lastStateId + "#";
            for (auto it = actionRunCounts.begin(); it != actionRunCounts.end();) {
                if (it->first.rfind(visitPrefix, 0) == 0) {
                    it = actionRunCounts.erase(it);
                } else {
                    ++it;
                }
            }
            log.info("Estado: " + lastStateId + " -> " + currentStateId);
            lastStateId = currentStateId;
            lastProgressTime = std::chrono::steady_clock::now();
            recoveryAttempted = false;
        }

        // Gatilho B — UNKNOWN persistente
        if (inUnknown && routine.anomalyUnknownTimeoutSec > 0) {
            const auto unknownSec = std::chrono::duration_cast<std::chrono::seconds>(
                std::chrono::steady_clock::now() - unknownSinceTime).count();
            if (unknownSec >= routine.anomalyUnknownTimeoutSec) {
                const double navLuma = !routine.anomalyNavDimRoi.empty()
                    ? detector_.measureRegionLuma(frame, routine.anomalyNavDimRoi)
                    : -1.0;
                const bool navDimmed = (navLuma >= 0.0 && navLuma <= routine.anomalyNavDimMaxLuma);
                triggerAnomalyHalt(frame, routine, ringBuffer,
                                   "Estado UNKNOWN persistente por " + std::to_string(unknownSec) + "s",
                                   lastKnownStateId, lastActionDesc, navDimmed, navLuma);
                return RunResult::AnomalyHalt;
            }
        }

        if (activeState != nullptr) {
            std::string executedAction;
            const ExecStatus status = executeStateActions(
                frame, *activeState, matchedBox, routine.defaultThreshold, routine.ocrMinConf,
                actionRunCounts, flags, executedAction);

            if (!executedAction.empty()) {
                lastActionDesc = executedAction;
            }

            if (activeState != nullptr && combatHandler_ != nullptr &&
                activeState->id.rfind("BATTLE", 0) == 0) {
                combatHandler_->onBattleFrame(frame, adb_, detector_, rng_);
            }
            
            if (status == ExecStatus::Finished) {
                return RunResult::Success;
            }
            if (status == ExecStatus::ActionExecuted) {
                lastProgressTime = std::chrono::steady_clock::now();
                recoveryAttempted = false;
                continue;
            }
        }

        const auto stuckSec = std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::steady_clock::now() - lastProgressTime).count();
        
        if (stuckSec >= routine.stuckTimeoutSec) {
            if (!recoveryAttempted) {
                log.warn("Watchdog: sem progresso ha " + std::to_string(stuckSec) + 
                         "s no estado " + currentStateId + ". Tentando KEYCODE_BACK.");
                adb_.keyEvent(4);
                recoveryAttempted = true;
                lastProgressTime = std::chrono::steady_clock::now();
            } else {
                std::error_code ec;
                std::filesystem::create_directories("debug", ec);
                const std::string dumpPath = "debug/watchdog_" + currentStateId + ".png";
                if (cv::imwrite(dumpPath, frame)) {
                    log.error("Watchdog: screenshot salva em " + dumpPath);
                }
                dumpRingBuffer(ringBuffer, currentStateId);
                log.error("Watchdog: bot travado no estado " + currentStateId + " mesmo apos recuperacao.");
                return RunResult::Error;
            }
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(routine.loopIntervalMs));
    }

    Logger::instance().info("FSM interrompida por solicitacao do usuario.");
    return RunResult::Success;
}

void StateMachine::dumpRingBuffer(const std::deque<FrameSnapshot>& ringBuffer,
                                  const std::string& stateTag) const {
    if (ringBuffer.empty()) {
        return;
    }

    std::error_code ec;
    const std::filesystem::path dir =
        std::filesystem::path("debug") / "crash_dump" / (formatLocalTimestamp() + "_" + stateTag);
    std::filesystem::create_directories(dir, ec);

    std::ofstream meta(dir / "meta.txt");
    for (std::size_t i = 0; i < ringBuffer.size(); ++i) {
        const auto& snap = ringBuffer[i];
        std::ostringstream fname;
        fname << std::setw(2) << std::setfill('0') << i << "_" << snap.stateId << ".png";
        cv::imwrite((dir / fname.str()).string(), snap.frame);
        if (meta.is_open()) {
            meta << fname.str() << " | ts=" << snap.timestamp
                 << " | state=" << snap.stateId
                 << " | last_action=" << snap.lastAction << "\n";
        }
    }

    Logger::instance().warn("Caixa-preta (" + std::to_string(ringBuffer.size()) +
                            " frames) salva em: " + dir.generic_string());
}

void StateMachine::triggerAnomalyHalt(const cv::Mat& frame,
                                      const RoutineDef& routine,
                                      const std::deque<FrameSnapshot>& ringBuffer,
                                      const std::string& reason,
                                      const std::string& lastKnownState,
                                      const std::string& lastAction,
                                      bool navDimmed,
                                      double navLuma) const {
    auto& log = Logger::instance();

    std::error_code ec;
    const std::filesystem::path anomalyDir = std::filesystem::path("debug") / "anomalies";
    std::filesystem::create_directories(anomalyDir, ec);
    const std::filesystem::path anomalyPath =
        anomalyDir / (formatLocalTimestamp() + "_" + lastKnownState + ".png");
    if (cv::imwrite(anomalyPath.string(), frame)) {
        log.warn("ANOMALY_HALT: frame intacto salvo em " + anomalyPath.generic_string());
    }

    dumpRingBuffer(ringBuffer, lastKnownState);

    struct CandidateScore {
        std::string label;
        double conf = 0.0;
    };
    std::vector<CandidateScore> scores;
    auto evalList = [&](const std::vector<StateDef>& list) {
        for (const auto& st : list) {
            if (st.detectTemplate.empty() || st.detectTemplate == "@red_alert") {
                continue;
            }
            const MatchResult r = detector_.findTemplate(frame, st.detectTemplate, 2.0, st.roi);
            scores.push_back(CandidateScore{st.id + " (" + st.detectTemplate + ")", r.confidence});
        }
    };
    evalList(routine.globalHandlers);
    evalList(routine.states);

    std::sort(scores.begin(), scores.end(), [](const CandidateScore& a, const CandidateScore& b) {
        return a.conf > b.conf;
    });

    std::ostringstream top3;
    const std::size_t limit = std::min<std::size_t>(3, scores.size());
    for (std::size_t i = 0; i < limit; ++i) {
        if (i > 0) top3 << ", ";
        top3 << scores[i].label << "=" << std::fixed << std::setprecision(3) << scores[i].conf;
    }

    log.error("=== ANOMALY_HALT: parada segura por tela/popup desconhecido ===");
    log.error("Motivo: " + reason);
    log.error("Nav escurecida (btn_home/<): " + std::string(navDimmed ? "SIM" : "NAO") +
              " (luma=" + std::to_string(navLuma) + ")");
    log.error("Ultimo estado conhecido: " + lastKnownState + " | Ultima acao: " + lastAction);
    log.error("Top-3 templates mais proximos: " + (limit > 0 ? top3.str() : std::string("nenhum")));
}

bool StateMachine::waitForStableFrame(const cv::Rect& roi, int maxWaitMs, int pollIntervalMs, double maxMeanDiff) const {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(maxWaitMs);
    cv::Mat prevFrame = adb_.captureScreen();
    if (prevFrame.empty()) {
        return false;
    }

    cv::Mat diff;
    int stableStreak = 0;

    while (!stopRequested_.load() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(pollIntervalMs));
        if (stopRequested_.load()) {
            return false;
        }

        const cv::Mat currFrame = adb_.captureScreen();
        if (currFrame.empty() || currFrame.size() != prevFrame.size() || currFrame.type() != prevFrame.type()) {
            prevFrame = currFrame;
            stableStreak = 0;
            continue;
        }

        const cv::Rect frameBounds(0, 0, currFrame.cols, currFrame.rows);
        const cv::Rect safeRoi = (roi.width > 0 && roi.height > 0)
                                     ? (roi & frameBounds)
                                     : frameBounds;
        if (safeRoi.empty()) {
            return false;
        }

        cv::absdiff(prevFrame(safeRoi), currFrame(safeRoi), diff);
        const cv::Scalar channelMeans = cv::mean(diff);
        const double meanDiff = (channelMeans[0] + channelMeans[1] + channelMeans[2]) / 3.0;

        if (meanDiff <= maxMeanDiff) {
            ++stableStreak;
            if (stableStreak >= 2) {
                Logger::instance().debug("Tela estabilizada (meanDiff=" + std::to_string(meanDiff) + ").");
                return true;
            }
        } else {
            stableStreak = 0;
        }

        prevFrame = currFrame;
    }

    Logger::instance().debug("waitForStableFrame atingiu timeout (" + std::to_string(maxWaitMs) + " ms).");
    return false;
}

bool StateMachine::waitUntilPattern(const std::string& pattern,
                                    double threshold,
                                    const cv::Rect& roi,
                                    int timeoutMs,
                                    int pollMs) const {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    const int interval = std::max(50, pollMs);

    while (!stopRequested_.load() && std::chrono::steady_clock::now() < deadline) {
        const cv::Mat polledFrame = adb_.captureScreen();
        if (!polledFrame.empty()) {
            const MatchResult res = detectPattern(polledFrame, pattern, threshold, roi);
            if (res.found) {
                Logger::instance().debug("wait_until satisfeito para '" + pattern + "'.");
                return true;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(interval));
    }

    Logger::instance().debug("wait_until atingiu timeout (" + std::to_string(timeoutMs) +
                             " ms) para '" + pattern + "'.");
    return false;
}

}