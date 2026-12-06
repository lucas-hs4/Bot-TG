#include "fsm/StateMachine.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <optional>
#include <sstream>
#include <thread>

#include <opencv2/core.hpp>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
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

std::optional<int> parseOcrNumber(const std::string& text) {
    const std::size_t slashPos = text.find('/');
    if (slashPos != std::string::npos) {
        std::size_t pos = slashPos;
        while (pos > 0 && std::isspace(static_cast<unsigned char>(text[pos - 1])) != 0) {
            --pos;
        }
        const std::size_t endDigits = pos;
        while (pos > 0 && std::isdigit(static_cast<unsigned char>(text[pos - 1])) != 0) {
            --pos;
        }
        if (pos == endDigits) {
            return std::nullopt;
        }
        int parsed = 0;
        for (std::size_t i = pos; i < endDigits; ++i) {
            parsed = parsed * 10 + (text[i] - '0');
        }
        return parsed;
    }

    int parsed = 0;
    bool inDigits = false;
    for (char ch : text) {
        const unsigned char uch = static_cast<unsigned char>(ch);
        if (std::isdigit(uch) != 0) {
            parsed = (inDigits ? parsed * 10 : 0) + (ch - '0');
            inDigits = true;
        } else if (inDigits) {
            break;
        }
    }
    return inDigits ? std::optional<int>(parsed) : std::nullopt;
}

std::string formatTimeoutMap(const std::unordered_map<std::string, int>& counts) {
    if (counts.empty()) {
        return "0";
    }
    std::vector<std::pair<std::string, int>> items(counts.begin(), counts.end());
    std::sort(items.begin(), items.end(), [](const auto& a, const auto& b) {
        return (a.second != b.second) ? (a.second > b.second) : (a.first < b.first);
    });
    std::ostringstream oss;
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (i > 0) oss << ", ";
        oss << items[i].first << ": " << items[i].second;
    }
    return oss.str();
}

double computeFrameDiff(const cv::Mat& a, const cv::Mat& b, const cv::Rect& roi) {
    if (a.empty() || b.empty() || a.size() != b.size() || a.type() != b.type()) {
        return -1.0;
    }
    const cv::Rect frameBounds(0, 0, a.cols, a.rows);
    const cv::Rect safeRoi = (roi.width > 0 && roi.height > 0)
                                 ? (roi & frameBounds)
                                 : frameBounds;
    if (safeRoi.empty()) {
        return -1.0;
    }

    cv::Mat grayA;
    cv::Mat grayB;
    if (a.channels() == 1) {
        grayA = a(safeRoi);
        grayB = b(safeRoi);
    } else {
        cv::cvtColor(a(safeRoi), grayA, cv::COLOR_BGR2GRAY);
        cv::cvtColor(b(safeRoi), grayB, cv::COLOR_BGR2GRAY);
    }

    cv::Mat diff;
    cv::absdiff(grayA, grayB, diff);
    return cv::mean(diff)[0];
}

std::string formatNavStack(const std::vector<std::string>& navStack) {
    if (navStack.empty()) {
        return "NONE";
    }
    std::ostringstream oss;
    for (std::size_t i = 0; i < navStack.size(); ++i) {
        if (i > 0) oss << " -> ";
        oss << navStack[i];
    }
    return oss.str();
}

const char* dayIndexToName(int wday) {
    static constexpr const char* kNames[7] = {"sun", "mon", "tue", "wed", "thu", "fri", "sat"};
    return (wday >= 0 && wday < 7) ? kNames[wday] : "unk";
}

struct ScheduleClock {
    int logicalWday = 0;
    int localMinutes = 0;
    int localHour = 0;
    int localMin = 0;
};

ScheduleClock getScheduleClock(int resetHour) {
    const auto now = std::chrono::system_clock::now();
    const std::time_t localT = std::chrono::system_clock::to_time_t(now);
    std::tm localTm{};
    localtime_s(&localTm, &localT);

    const auto logicalNow = now - std::chrono::hours(std::clamp(resetHour, 0, 23));
    const std::time_t logicalT = std::chrono::system_clock::to_time_t(logicalNow);
    std::tm logicalTm{};
    localtime_s(&logicalTm, &logicalT);

    return ScheduleClock{
        logicalTm.tm_wday,
        localTm.tm_hour * 60 + localTm.tm_min,
        localTm.tm_hour,
        localTm.tm_min
    };
}

bool matchesSchedule(const std::vector<int>& ifDays,
                     const std::vector<TimeWindow>& ifTimeBetween,
                     int resetHour) {
    if (ifDays.empty() && ifTimeBetween.empty()) {
        return true;
    }
    const ScheduleClock clk = getScheduleClock(resetHour);
    if (!ifDays.empty()) {
        if (std::find(ifDays.begin(), ifDays.end(), clk.logicalWday) == ifDays.end()) {
            return false;
        }
    }
    if (!ifTimeBetween.empty()) {
        bool inAnyWindow = false;
        for (const auto& w : ifTimeBetween) {
            const bool inside = (w.startMin <= w.endMin)
                ? (clk.localMinutes >= w.startMin && clk.localMinutes <= w.endMin)
                : (clk.localMinutes >= w.startMin || clk.localMinutes <= w.endMin);
            if (inside) {
                inAnyWindow = true;
                break;
            }
        }
        if (!inAnyWindow) {
            return false;
        }
    }
    return true;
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
                                            int resetHour,
                                            cv::Rect& outMatchedBox) const {
    for (const auto& state : candidates) {
        if (state.detectTemplate.empty()) {
            continue;
        }
        if (!matchesSchedule(state.ifDays, state.ifTimeBetween, resetHour)) {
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
                                                           int resetHour,
                                                           std::unordered_map<std::string, int>& actionRunCounts,
                                                           std::unordered_set<std::string>& flags,
                                                           const std::string& prevState,
                                                           RunStats& stats,
                                                           std::string& outExecutedAction,
                                                           ActionExecMeta& outMeta) {
    outMeta = ActionExecMeta{};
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
        if (!act.ifPrevState.empty() && act.ifPrevState != prevState) {
            continue;
        }
        if (!matchesSchedule(act.ifDays, act.ifTimeBetween, resetHour)) {
            continue;
        }
        if (!act.dimRoi.empty() && detector_.isRegionDimmed(frame, act.dimRoi, act.dimMaxLuma)) {
            continue;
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
                const std::optional<int> parsedOpt = parseOcrNumber(ocr.text);
                Logger::instance().debug("[" + state.id + "] action[" + std::to_string(idx) +
                                         "] OCR text='" + ocr.text + "' parsed=" +
                                         (parsedOpt.has_value() ? std::to_string(*parsedOpt) : std::string("none")));
                if (!parsedOpt.has_value()) {
                    continue;
                }
                if (act.ocrMinNumber >= 0 && *parsedOpt < act.ocrMinNumber) {
                    continue;
                }
                if (act.ocrMaxNumber >= 0 && *parsedOpt > act.ocrMaxNumber) {
                    continue;
                }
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
        ++stats.totalActions;
        ++stats.byState[state.id].actions;

        outMeta.actionId = state.id + "#" + std::to_string(idx);
        const bool isNonStagnantType =
            (act.type == ActionType::Wait ||
             act.type == ActionType::WaitUntil ||
             act.type == ActionType::Finish ||
             (act.type == ActionType::Swipe && act.maxRuns > 0));
        outMeta.trackStagnation = !act.ignoreStagnation && !isNonStagnantType;

        const std::string actionTypeStr =
            (act.type == ActionType::TapDetected ? "tap" :
             act.type == ActionType::TapPoint    ? "tap_point" :
             act.type == ActionType::Swipe       ? "swipe" :
             act.type == ActionType::Wait        ? "wait" :
             act.type == ActionType::WaitUntil   ? "wait_until" :
             act.type == ActionType::KeyBack     ? "key_back" : "finish");

        outExecutedAction = "[" + state.id + "] action[" + std::to_string(idx) + "] -> " + actionTypeStr;
        Logger::instance().debug(outExecutedAction);

        const bool supportsVerify =
            (act.type == ActionType::TapDetected ||
             act.type == ActionType::TapPoint ||
             act.type == ActionType::Swipe);

        bool effectConfirmed = true;
        auto lastTapAt = std::chrono::steady_clock::now();

        if (act.verifyEffect && supportsVerify) {
            outMeta.verifyUsed = true;
            auto performInput = [&]() {
                if (act.type == ActionType::TapDetected) {
                    const cv::Rect shiftedBox = actionBox + act.tapOffset;
                    const cv::Rect frameBounds(0, 0, frame.cols, frame.rows);
                    cv::Rect clampedBox = shiftedBox & frameBounds;
                    if (clampedBox.empty()) {
                        const int cx = std::clamp(shiftedBox.x + shiftedBox.width / 2, 0, frame.cols - 1);
                        const int cy = std::clamp(shiftedBox.y + shiftedBox.height / 2, 0, frame.rows - 1);
                        clampedBox = cv::Rect(cx, cy, 1, 1);
                    }
                    adb_.tapInBox(clampedBox, rng_);
                } else if (act.type == ActionType::TapPoint) {
                    const cv::Rect safeBox(act.tapPoint.x - 5, act.tapPoint.y - 5, 10, 10);
                    adb_.tapInBox(safeBox, rng_);
                } else if (act.type == ActionType::Swipe) {
                    adb_.swipe(act.swipeFrom, act.swipeTo, act.swipeDurationMs);
                }
            };

            effectConfirmed = false;
            const int maxAttempts = 1 + std::max(0, act.verifyRetries);
            const int delayMs = std::max(0, act.verifyDelayMs);

            for (int attempt = 0; attempt < maxAttempts; ++attempt) {
                lastTapAt = std::chrono::steady_clock::now();
                performInput();

                int remaining = delayMs;
                while (remaining > 0 && !stopRequested_.load()) {
                    const int step = std::min(remaining, 50);
                    std::this_thread::sleep_for(std::chrono::milliseconds(step));
                    remaining -= step;
                }
                if (stopRequested_.load()) {
                    return ExecStatus::NoAction;
                }

                const cv::Mat afterFrame = adb_.captureScreen();
                const double diff = afterFrame.empty()
                    ? -1.0
                    : computeFrameDiff(frame, afterFrame, act.verifyRoi);

                if (diff >= act.verifyMinDiff) {
                    effectConfirmed = true;
                    if (attempt > 0) {
                        ++stats.verifyRetries;
                    }
                    break;
                }

                Logger::instance().warn(
                    "[" + state.id + "] action[" + std::to_string(idx) +
                    "] sem efeito (diff=" + std::to_string(diff) +
                    " < " + std::to_string(act.verifyMinDiff) +
                    "), tentativa " + std::to_string(attempt + 1) + "/" + std::to_string(maxAttempts));
            }

            if (!effectConfirmed) {
                outMeta.verifyFailed = true;
                ++stats.verifyFailures;
                Logger::instance().warn(
                    "[" + state.id + "] action[" + std::to_string(idx) +
                    "] esgotou tentativas de verify_effect sem mudanca na tela.");
                return ExecStatus::ActionExecuted;
            }
        } else {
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
                        if (!waitUntilPattern(act.untilTemplate, th, roi, act.timeoutMs, act.pollMs) &&
                            !stopRequested_.load()) {
                            ++stats.waitUntilTimeouts[state.id];
                        }
                    }
                    break;
                }
                case ActionType::KeyBack:
                    adb_.keyEvent(4);
                    break;
                case ActionType::Finish:
                    if (!act.setFlag.empty()) {
                        flags.insert(act.setFlag);
                    }
                    Logger::instance().info("Acao 'finish' alcancada no estado: " + state.id);
                    return ExecStatus::Finished;
            }
        }

        if (effectConfirmed && !act.setFlag.empty()) {
            flags.insert(act.setFlag);
        }

        const auto targetWait = rng_.sleepDuration(act.waitMinMs, act.waitMaxMs);
        if (act.verifyEffect && supportsVerify) {
            const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - lastTapAt);
            if (targetWait > elapsed) {
                std::this_thread::sleep_for(targetWait - elapsed);
            }
        } else {
            std::this_thread::sleep_for(targetWait);
        }

        if (act.waitStable) {
            if (!waitForStableFrame(act.waitStableRoi) && !stopRequested_.load()) {
                ++stats.waitStableTimeouts[state.id];
            }
        }
        return ExecStatus::ActionExecuted;
    }

    return ExecStatus::NoAction;
}

RunResult StateMachine::run(const RoutineDef& routine, int maxIterations) {
    auto& log = Logger::instance();
    log.info("Iniciando FSM para rotina: " + routine.name);
    {
        const ScheduleClock clk = getScheduleClock(routine.resetHour);
        std::ostringstream clkMsg;
        clkMsg << "Relogio logico: dia=" << dayIndexToName(clk.logicalWday)
               << " (reset_hour=" << routine.resetHour << ") | hora_local="
               << std::setw(2) << std::setfill('0') << clk.localHour << ":"
               << std::setw(2) << std::setfill('0') << clk.localMin;
        log.info(clkMsg.str());
    }

    stopRequested_.store(false);
    int iteration = 0;
    int consecutiveCaptureFailures = 0;
    bool recoveryAttempted = false;

    std::string lastStateId = "NONE";
    std::string lastKnownStateId = "NONE";
    std::string lastActionDesc = "NONE";
    std::string lastStagnantActionId;
    cv::Mat lastActionFrame;
    int stagnantStreak = 0;
    int consecutiveVerifyFailuresInState = 0;
    auto lastProgressTime = std::chrono::steady_clock::now();
    auto stateEnteredTime = std::chrono::steady_clock::now();
    auto unknownSinceTime = std::chrono::steady_clock::now();
    bool inUnknown = false;

    std::unordered_map<std::string, int> actionRunCounts;
    std::unordered_set<std::string> flags;
    std::deque<FrameSnapshot> ringBuffer;
    constexpr std::size_t kRingBufferCapacity = 10;

    std::unordered_map<std::string, std::size_t> stateIndexById;
    bool anyExplicitRoot = false;
    for (std::size_t i = 0; i < routine.states.size(); ++i) {
        stateIndexById[routine.states[i].id] = i;
        if (routine.states[i].isRoot) {
            anyExplicitRoot = true;
        }
    }

    std::vector<std::vector<std::size_t>> fastCandidates(routine.states.size());
    for (std::size_t i = 0; i < routine.states.size(); ++i) {
        const auto& st = routine.states[i];
        if (st.expectedNext.empty()) {
            continue;
        }
        auto& cand = fastCandidates[i];
        cand.push_back(i);
        for (const auto& nextId : st.expectedNext) {
            const auto it = stateIndexById.find(nextId);
            if (it == stateIndexById.end()) {
                log.warn("State '" + st.id + "': expected_next '" + nextId +
                         "' nao existe em states (ignorado).");
                continue;
            }
            cand.push_back(it->second);
        }
        std::sort(cand.begin(), cand.end());
        cand.erase(std::unique(cand.begin(), cand.end()), cand.end());
    }

    std::optional<std::size_t> lastNormalStateIdx;
    std::vector<std::string> navStack;
    constexpr std::size_t kMaxNavStackDepth = 16;

    RunStats stats;
    stats.routineName = routine.name;
    stats.startedAt = std::chrono::steady_clock::now();
    std::string endReason = "Error";

    struct SummaryGuard {
        RunStats& stats;
        std::string& endReason;
        std::string& lastStateId;
        std::chrono::steady_clock::time_point& stateEnteredTime;
        ~SummaryGuard() {
            const auto now = std::chrono::steady_clock::now();
            if (lastStateId != "NONE") {
                stats.byState[lastStateId].totalSec +=
                    std::chrono::duration<double>(now - stateEnteredTime).count();
            }
            const double totalRunSec =
                std::chrono::duration<double>(now - stats.startedAt).count();

            auto& out = Logger::instance();
            std::ostringstream hdr;
            hdr << std::fixed << std::setprecision(1)
                << "Motivo: " << endReason
                << " | Duracao: " << totalRunSec << "s"
                << " | Iteracoes: " << stats.iterations
                << " | Acoes: " << stats.totalActions;

            out.info("=== Resumo da Run (" + stats.routineName + ") ===");
            out.info(hdr.str());
            out.info("Top 5 estados por tempo:");

            std::vector<std::pair<std::string, StateMetrics>> ranked(
                stats.byState.begin(), stats.byState.end());
            std::sort(ranked.begin(), ranked.end(), [](const auto& a, const auto& b) {
                return a.second.totalSec > b.second.totalSec;
            });
            const std::size_t topN = std::min<std::size_t>(5, ranked.size());
            for (std::size_t i = 0; i < topN; ++i) {
                const auto& [stId, m] = ranked[i];
                const double pct = (totalRunSec > 0.0) ? (100.0 * m.totalSec / totalRunSec) : 0.0;
                std::ostringstream line;
                line << "  " << (i + 1) << ". " << stId << ": "
                     << std::fixed << std::setprecision(1) << m.totalSec << "s ("
                     << pct << "%) | visitas=" << m.visits << " acoes=" << m.actions;
                out.info(line.str());
            }

            out.info("Timeouts wait_stable: " + formatTimeoutMap(stats.waitStableTimeouts));
            out.info("Timeouts wait_until: " + formatTimeoutMap(stats.waitUntilTimeouts));
            out.info("Verify effect: retries=" + std::to_string(stats.verifyRetries) +
                     " | falhas=" + std::to_string(stats.verifyFailures));
            const int totalDet = stats.fastPathHits + stats.fullScanFallbacks;
            const double fastPct = (totalDet > 0) ? (100.0 * stats.fastPathHits / totalDet) : 0.0;
            std::ostringstream detLine;
            detLine << "Deteccao: fast_path=" << stats.fastPathHits
                    << " | full_scan=" << stats.fullScanFallbacks
                    << " (" << std::fixed << std::setprecision(1) << fastPct << "%)";
            out.info(detLine.str());
            out.info("===============================");
        }
    } summaryGuard{stats, endReason, lastStateId, stateEnteredTime};

    while (!stopRequested_.load()) {
        if (maxIterations > 0 && iteration >= maxIterations) {
            log.info("Limite de iteracoes de teste atingido (" + std::to_string(maxIterations) + ").");
            endReason = "Success";
            return RunResult::Success;
        }
        ++iteration;
        ++stats.iterations;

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
        bool matchedFromGlobal = false;
        const StateDef* activeState = matchAnyState(frame, routine.globalHandlers, routine.defaultThreshold, routine.resetHour, matchedBox);
        if (activeState != nullptr) {
            matchedFromGlobal = true;
        } else {
            bool usedFastPath = false;
            const std::vector<std::size_t>* testedFast = nullptr;

            if (lastNormalStateIdx.has_value() && !fastCandidates[*lastNormalStateIdx].empty()) {
                usedFastPath = true;
                testedFast = &fastCandidates[*lastNormalStateIdx];
                for (std::size_t idx : *testedFast) {
                    const auto& st = routine.states[idx];
                    if (st.detectTemplate.empty()) {
                        continue;
                    }
                    if (!matchesSchedule(st.ifDays, st.ifTimeBetween, routine.resetHour)) {
                        continue;
                    }
                    const double th = (st.threshold >= 0.0) ? st.threshold : routine.defaultThreshold;
                    const MatchResult res = detectPattern(frame, st.detectTemplate, th, st.roi);
                    if (res.found) {
                        matchedBox = res.box;
                        activeState = &st;
                        lastNormalStateIdx = idx;
                        ++stats.fastPathHits;
                        break;
                    }
                }
            }

            if (activeState == nullptr) {
                for (std::size_t idx = 0; idx < routine.states.size(); ++idx) {
                    if (testedFast != nullptr &&
                        std::binary_search(testedFast->begin(), testedFast->end(), idx)) {
                        continue;
                    }
                    const auto& st = routine.states[idx];
                    if (st.detectTemplate.empty()) {
                        continue;
                    }
                    if (!matchesSchedule(st.ifDays, st.ifTimeBetween, routine.resetHour)) {
                        continue;
                    }
                    const double th = (st.threshold >= 0.0) ? st.threshold : routine.defaultThreshold;
                    const MatchResult res = detectPattern(frame, st.detectTemplate, th, st.roi);
                    if (res.found) {
                        matchedBox = res.box;
                        activeState = &st;
                        if (usedFastPath && lastNormalStateIdx.has_value()) {
                            log.debug("Transicao fora do grafo: " +
                                      routine.states[*lastNormalStateIdx].id + " -> " + st.id);
                        }
                        lastNormalStateIdx = idx;
                        ++stats.fullScanFallbacks;
                        break;
                    }
                }
            }
        }

        if (activeState != nullptr && !matchedFromGlobal) {
            const bool isRootState = activeState->isRoot || (!anyExplicitRoot && activeState->id == "LOBBY");
            if (isRootState) {
                navStack.clear();
                navStack.push_back(activeState->id);
            } else {
                const auto it = std::find(navStack.begin(), navStack.end(), activeState->id);
                if (it != navStack.end()) {
                    navStack.erase(it + 1, navStack.end());
                } else {
                    if (navStack.size() >= kMaxNavStackDepth) {
                        navStack.erase(navStack.begin() + 1);
                    }
                    navStack.push_back(activeState->id);
                }
            }
        }

        const std::string navTrail = formatNavStack(navStack);

        const bool inBattleContext = !navStack.empty() &&
            (navStack.back().rfind("BATTLE", 0) == 0 || navStack.back() == "FORMATION_SCREEN");
        const bool shouldCheckNavDim = ((activeState == nullptr) && !inBattleContext) ||
                                       (activeState != nullptr && activeState->haltOnDimmedNav);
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
                        endReason = "Stopped";
                        return RunResult::Success;
                    }
                    const cv::Mat recheckFrame = adb_.captureScreen();
                    if (recheckFrame.empty()) {
                        continue;
                    }
                    finalFrame = recheckFrame;
                    cv::Rect recheckBox;
                    if (matchAnyState(recheckFrame, routine.globalHandlers, routine.defaultThreshold, routine.resetHour, recheckBox) != nullptr) {
                        persisted = false;
                        break;
                    }
                    const StateDef* recheckState = matchAnyState(recheckFrame, routine.states, routine.defaultThreshold, routine.resetHour, recheckBox);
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
                ringBuffer.push_back(FrameSnapshot{finalFrame.clone(), formatLocalTimestamp(), "ANOMALY_DIM", lastActionDesc, navTrail});

                triggerAnomalyHalt(finalFrame, routine, ringBuffer,
                                   "Overlay desconhecido escurecendo barra de navegacao",
                                   lastKnownStateId, lastActionDesc, navTrail, true, finalLuma);
                endReason = "AnomalyHalt";
                return RunResult::AnomalyHalt;
            }
        }

        const std::string currentStateId = activeState ? activeState->id : "UNKNOWN";

        if (ringBuffer.size() >= kRingBufferCapacity) {
            ringBuffer.pop_front();
        }
        ringBuffer.push_back(FrameSnapshot{frame.clone(), formatLocalTimestamp(), currentStateId, lastActionDesc, navTrail});

        if (currentStateId != "UNKNOWN") {
            lastKnownStateId = currentStateId;
            inUnknown = false;
        } else if (!inUnknown) {
            inUnknown = true;
            unknownSinceTime = std::chrono::steady_clock::now();
        }

        if (currentStateId != lastStateId) {
            const auto now = std::chrono::steady_clock::now();
            if (lastStateId != "NONE") {
                stats.byState[lastStateId].totalSec +=
                    std::chrono::duration<double>(now - stateEnteredTime).count();
            }
            stateEnteredTime = now;
            ++stats.byState[currentStateId].visits;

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
            lastProgressTime = now;
            recoveryAttempted = false;
            stagnantStreak = 0;
            lastStagnantActionId.clear();
            lastActionFrame.release();
            consecutiveVerifyFailuresInState = 0;
        }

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
                                   lastKnownStateId, lastActionDesc, navTrail, navDimmed, navLuma);
                endReason = "AnomalyHalt";
                return RunResult::AnomalyHalt;
            }
        }

        if (activeState != nullptr) {
            std::string prevState;
            if (matchedFromGlobal) {
                if (!navStack.empty()) {
                    prevState = navStack.back();
                }
            } else if (navStack.size() >= 2) {
                prevState = navStack[navStack.size() - 2];
            }

            std::string executedAction;
            ActionExecMeta execMeta;
            const ExecStatus status = executeStateActions(
                frame, *activeState, matchedBox, routine.defaultThreshold, routine.ocrMinConf,
                routine.resetHour, actionRunCounts, flags, prevState, stats, executedAction, execMeta);

            if (!executedAction.empty()) {
                lastActionDesc = executedAction;
            }

            if (status == ExecStatus::ActionExecuted) {
                // Gatilho C2 — falhas consecutivas de verify_effect no mesmo estado
                if (execMeta.verifyUsed) {
                    if (execMeta.verifyFailed) {
                        ++consecutiveVerifyFailuresInState;
                        if (routine.stagnationMaxVerifyFailures > 0 &&
                            consecutiveVerifyFailuresInState >= routine.stagnationMaxVerifyFailures) {
                            const double navLuma = !routine.anomalyNavDimRoi.empty()
                                ? detector_.measureRegionLuma(frame, routine.anomalyNavDimRoi)
                                : -1.0;
                            const bool navDimmed = (navLuma >= 0.0 && navLuma <= routine.anomalyNavDimMaxLuma);
                            triggerAnomalyHalt(frame, routine, ringBuffer,
                                               "Estagnacao C2: " + std::to_string(consecutiveVerifyFailuresInState) +
                                               " falhas consecutivas de verify_effect em " + activeState->id +
                                               " (" + execMeta.actionId + ")",
                                               lastKnownStateId, lastActionDesc, navTrail, navDimmed, navLuma);
                            endReason = "AnomalyHalt";
                            return RunResult::AnomalyHalt;
                        }
                    } else {
                        consecutiveVerifyFailuresInState = 0;
                    }
                }

                // Gatilho C1 — loop na mesma acao com tela parada
                if (execMeta.trackStagnation) {
                    double frameDiff = -1.0;
                    if (execMeta.actionId == lastStagnantActionId && !lastActionFrame.empty()) {
                        frameDiff = computeFrameDiff(lastActionFrame, frame, cv::Rect());
                        if (frameDiff >= 0.0 && frameDiff < routine.stagnationMinDiff) {
                            ++stagnantStreak;
                        } else {
                            stagnantStreak = 1;
                        }
                    } else {
                        lastStagnantActionId = execMeta.actionId;
                        stagnantStreak = 1;
                    }
                    lastActionFrame = frame.clone();

                    if (routine.stagnationMaxRepeats > 0 && stagnantStreak >= routine.stagnationMaxRepeats) {
                        const double navLuma = !routine.anomalyNavDimRoi.empty()
                            ? detector_.measureRegionLuma(frame, routine.anomalyNavDimRoi)
                            : -1.0;
                        const bool navDimmed = (navLuma >= 0.0 && navLuma <= routine.anomalyNavDimMaxLuma);
                        triggerAnomalyHalt(frame, routine, ringBuffer,
                                           "Estagnacao C1: acao " + execMeta.actionId +
                                           " repetida " + std::to_string(stagnantStreak) +
                                           "x com tela parada (diff=" + std::to_string(frameDiff) + ")",
                                           lastKnownStateId, lastActionDesc, navTrail, navDimmed, navLuma);
                        endReason = "AnomalyHalt";
                        return RunResult::AnomalyHalt;
                    }
                } else {
                    stagnantStreak = 0;
                    lastStagnantActionId.clear();
                    lastActionFrame.release();
                }
            } else {
                stagnantStreak = 0;
                lastStagnantActionId.clear();
                lastActionFrame.release();
            }

            if (activeState != nullptr && combatHandler_ != nullptr &&
                activeState->id.rfind("BATTLE", 0) == 0) {
                combatHandler_->onBattleFrame(frame, adb_, detector_, rng_);
            }
            
            if (status == ExecStatus::Finished) {
                endReason = "Success";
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
                log.error("Watchdog: trilha de navegacao: " + navTrail);
                log.error("Watchdog: bot travado no estado " + currentStateId + " mesmo apos recuperacao.");
                endReason = "Watchdog";
                return RunResult::Error;
            }
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(routine.loopIntervalMs));
    }

    Logger::instance().info("FSM interrompida por solicitacao do usuario.");
    endReason = "Stopped";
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
                 << " | nav=" << snap.navTrail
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
                                      const std::string& navTrail,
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
    log.error("Trilha de navegacao: " + navTrail);
    log.error("Top-3 templates mais proximos: " + (limit > 0 ? top3.str() : std::string("nenhum")));
}

bool StateMachine::waitForStableFrame(const cv::Rect& roi, int maxWaitMs, int pollIntervalMs, double maxMeanDiff) const {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(maxWaitMs);
    cv::Mat prevFrame = adb_.captureScreen();
    if (prevFrame.empty()) {
        return false;
    }

    int stableStreak = 0;

    while (!stopRequested_.load() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(pollIntervalMs));
        if (stopRequested_.load()) {
            return false;
        }

        const cv::Mat currFrame = adb_.captureScreen();
        const double meanDiff = computeFrameDiff(prevFrame, currFrame, roi);
        if (meanDiff < 0.0) {
            prevFrame = currFrame;
            stableStreak = 0;
            continue;
        }

        if (meanDiff >= 0.0 && meanDiff <= maxMeanDiff) {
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