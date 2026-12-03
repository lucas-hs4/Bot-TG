#include "fsm/StateMachine.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <thread>

#include <opencv2/core.hpp>
#include <opencv2/imgcodecs.hpp>
#include "core/AdbController.hpp"
#include "core/Logger.hpp"
#include "core/Randomizer.hpp"
#include "vision/ScreenDetector.hpp"
#include "fsm/ICombatHandler.hpp"

namespace tgbot {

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
                                                           std::unordered_map<std::string, int>& actionRunCounts,
                                                           std::unordered_set<std::string>& flags) {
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

        Logger::instance().debug(
            "[" + state.id + "] action[" + std::to_string(idx) + "] -> " +
            (act.type == ActionType::TapDetected ? "tap" :
             act.type == ActionType::TapPoint    ? "tap_point" :
             act.type == ActionType::Swipe       ? "swipe" :
             act.type == ActionType::Wait        ? "wait" :
             act.type == ActionType::WaitUntil   ? "wait_until" :
             act.type == ActionType::KeyBack     ? "key_back" : "finish"));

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

bool StateMachine::run(const RoutineDef& routine, int maxIterations) {
    auto& log = Logger::instance();
    log.info("Iniciando FSM para rotina: " + routine.name);

    stopRequested_.store(false);
    int iteration = 0;
    int consecutiveCaptureFailures = 0;
    bool recoveryAttempted = false;

    std::string lastStateId = "NONE";
    auto lastProgressTime = std::chrono::steady_clock::now();
    std::unordered_map<std::string, int> actionRunCounts;
    std::unordered_set<std::string> flags;

    while (!stopRequested_.load()) {
        if (maxIterations > 0 && iteration >= maxIterations) {
            log.info("Limite de iteracoes de teste atigindo (" + std::to_string(maxIterations) + ").");
            return true;
        }
        ++iteration;

        const cv::Mat frame = adb_.captureScreen();
        if (frame.empty()) {
            ++consecutiveCaptureFailures;
            log.warn("Captura vazia (" + std::to_string(consecutiveCaptureFailures) + "/5).");
            if (consecutiveCaptureFailures >= 5) {
                log.error("Muitas falhas consecutivas de captura ADB. Abortando FSM.");
                return false;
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

        const std::string currentStateId = activeState ? activeState->id : "UNKNOWN";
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

        if (activeState != nullptr) {
            const ExecStatus status = executeStateActions(
                frame, *activeState, matchedBox, routine.defaultThreshold, actionRunCounts, flags);

            if (activeState != nullptr && combatHandler_ != nullptr &&
                activeState->id.rfind("BATTLE", 0) == 0) {
                combatHandler_->onBattleFrame(frame, adb_, detector_, rng_);
            }
            
            if (status == ExecStatus::Finished) {
                return true;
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
                log.error("Watchdog: bot travado no estado " + currentStateId + " mesmo apos recuperacao.");
                return false;
            }
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(routine.loopIntervalMs));
    }

    Logger::instance().info("FSM interrompida por solicitacao do usuario.");
    return true;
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