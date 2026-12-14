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
#include "core/StatusTracker.hpp"
#include "vision/ScreenDetector.hpp"
#include "fsm/ICombatHandler.hpp"

namespace tgbot {

namespace {

bool containsSubstr(const std::string& s, const char* needle) {
    return s.find(needle) != std::string::npos;
}

bool isExitAction(const ActionDef& act) {
    if (act.isExit) return true;
    if (act.type == ActionType::Wait || act.type == ActionType::WaitUntil || act.type == ActionType::Finish) {
        return true;
    }
    if (containsSubstr(act.ifTemplate, "btn_home") || containsSubstr(act.ifTemplate, "btn_back") ||
        containsSubstr(act.ifTemplate, "btn_close_x") ||
        containsSubstr(act.targetTemplate, "btn_home") || containsSubstr(act.targetTemplate, "btn_back") ||
        containsSubstr(act.targetTemplate, "btn_close_x")) {
        return true;
    }
    if (act.type == ActionType::TapPoint) {
        const bool isBackZone = (act.tapPoint.x <= 80 && act.tapPoint.y <= 95);
        const bool isHomeZone = (act.tapPoint.x >= 260 && act.tapPoint.x <= 330 && act.tapPoint.y <= 95);
        if (isBackZone || isHomeZone) return true;
    }
    return false;
}

bool isAlertTriggeredAction(const ActionDef& act) {
    if (act.expectWork.has_value()) {
        return *act.expectWork;
    }
    if (act.type == ActionType::Wait || act.type == ActionType::WaitUntil ||
        act.type == ActionType::Finish || act.type == ActionType::Swipe) {
        return false;
    }
    if (isExitAction(act)) {
        return false;
    }
    return act.ifTemplate == "@red_alert" ||
           containsSubstr(act.ifTemplate, "red_alert") ||
           containsSubstr(act.badgeTemplate, "red_alert");
}

std::string formatExpectedList(const std::vector<std::string>& items) {
    std::string out = "[";
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (i > 0) out += ", ";
        out += items[i];
    }
    out += "]";
    return out;
}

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

std::string toLowerAscii(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char ch : s) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
    }
    return out;
}

cv::Rect computeTapBox(const ActionDef& act, const cv::Rect& actionBox, const cv::Rect& frameBounds) {
    if (act.type == ActionType::TapDetected) {
        const cv::Rect shiftedBox = actionBox + act.tapOffset;
        cv::Rect clampedBox = shiftedBox & frameBounds;
        if (clampedBox.empty()) {
            const int cx = std::clamp(shiftedBox.x + shiftedBox.width / 2, 0, frameBounds.width - 1);
            const int cy = std::clamp(shiftedBox.y + shiftedBox.height / 2, 0, frameBounds.height - 1);
            clampedBox = cv::Rect(cx, cy, 1, 1);
        }
        return clampedBox;
    }
    const cv::Rect safeBox(act.tapPoint.x - 5, act.tapPoint.y - 5, 10, 10);
    cv::Rect clamped = safeBox & frameBounds;
    if (clamped.empty()) {
        const int cx = std::clamp(act.tapPoint.x, 0, frameBounds.width - 1);
        const int cy = std::clamp(act.tapPoint.y, 0, frameBounds.height - 1);
        clamped = cv::Rect(cx, cy, 1, 1);
    }
    return clamped;
}

bool checkFinancialGuard(const cv::Mat& frame,
                         const cv::Rect& tapBox,
                         const RoutineDef& routine,
                         const ScreenDetector& detector,
                         IOcrEngine* ocrEngine,
                         std::string& outReason,
                         cv::Rect& outGuardRoi) {
    outReason.clear();
    outGuardRoi = cv::Rect();

    if (frame.empty() || tapBox.empty()) {
        return false;
    }
    if (routine.financialGuardTemplates.empty() && routine.financialGuardOcrKeywords.empty()) {
        return false;
    }

    const cv::Rect frameBounds(0, 0, frame.cols, frame.rows);
    const int margin = std::max(0, routine.financialGuardMarginPx);
    outGuardRoi = cv::Rect(
        tapBox.x - margin,
        tapBox.y - margin,
        tapBox.width + 2 * margin,
        tapBox.height + 2 * margin
    ) & frameBounds;

    if (outGuardRoi.empty()) {
        return false;
    }

    for (const auto& tmpl : routine.financialGuardTemplates) {
        if (tmpl.empty() || !detector.hasTemplate(tmpl)) {
            continue;
        }
        const MatchResult res = detector.findTemplate(frame, tmpl, routine.financialGuardThreshold, outGuardRoi);
        if (res.found) {
            std::ostringstream oss;
            oss << "template='" << tmpl << "' conf=" << std::fixed << std::setprecision(3) << res.confidence
                << " roi=(" << outGuardRoi.x << "," << outGuardRoi.y << ","
                << outGuardRoi.width << "," << outGuardRoi.height << ")";
            outReason = oss.str();
            return true;
        }
    }

    if (!routine.financialGuardOcrKeywords.empty() && ocrEngine != nullptr) {
        const OcrResult ocr = ocrEngine->readText(frame, outGuardRoi, "");
        if (ocr.ok && ocr.confidence >= routine.financialGuardOcrMinConf) {
            const std::string textLow = toLowerAscii(ocr.text);
            for (const auto& kw : routine.financialGuardOcrKeywords) {
                if (kw.empty()) {
                    continue;
                }
                const std::string kwLow = toLowerAscii(kw);
                if (textLow.find(kwLow) != std::string::npos) {
                    std::ostringstream oss;
                    oss << "ocr='" << ocr.text << "' keyword='" << kw
                        << "' conf=" << std::fixed << std::setprecision(2) << ocr.confidence;
                    outReason = oss.str();
                    return true;
                }
            }
        }
    }

    return false;
}

}

StateMachine::StateMachine(AdbController& adb,
                           ScreenDetector& detector,
                           Randomizer& rng,
                           ICombatHandler* combatHandler,
                           IOcrEngine* ocrEngine,
                           StatusTracker* statusTracker)
    : adb_(adb),
      detector_(detector),
      rng_(rng),
      combatHandler_(combatHandler),
      ocrEngine_(ocrEngine),
      statusTracker_(statusTracker) {}

void StateMachine::requestStop() noexcept {
    stopRequested_.store(true);
}

MatchResult StateMachine::detectPattern(const cv::Mat& frame,
                                        const std::string& pattern,
                                        double threshold,
                                        const cv::Rect& roi,
                                        bool useEdges) const {
    if (pattern == "@red_alert") {
        return detector_.findRedAlert(frame, roi);
    }
    return detector_.findTemplate(frame, pattern, threshold, roi, useEdges);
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
        const MatchResult res = detectPattern(frame, state.detectTemplate, threshold, state.roi, state.edgeMatch);
        if (res.found) {
            outMatchedBox = res.box;
            return &state;
        }
    }
    return nullptr;
}

StateMachine::ExecStatus StateMachine::executeStateActions(const cv::Mat& frame,
                                                           const RoutineDef& routine,
                                                           const StateDef& state,
                                                           const cv::Rect& stateBox,
                                                           std::unordered_map<std::string, int>& actionRunCounts,
                                                           std::unordered_set<std::string>& flags,
                                                           const std::string& prevState,
                                                           RunStats& stats,
                                                           std::string& outExecutedAction,
                                                           ActionExecMeta& outMeta,
                                                           RunAudit* audit,
                                                           const std::deque<FrameSnapshot>* ringBuffer) {
    const double defaultThreshold = routine.defaultThreshold;
    const double defaultOcrMinConf = routine.ocrMinConf;
    const int resetHour = routine.resetHour;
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
            const MatchResult cond = detectPattern(frame, act.ifTemplate, th, act.roi, act.edgeMatch);
            if (!cond.found) {
                if (audit != nullptr) {
                    audit->recordNearMiss(state.id, static_cast<int>(idx), act.ifTemplate, cond.confidence, th, frame);
                }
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

        if (act.minSat >= 0.0 || act.maxSat >= 0.0) {
            const cv::Rect& satArea = !act.satRoi.empty() ? act.satRoi : actionBox;
            const double sat = detector_.measureRegionSaturation(frame, satArea);
            Logger::instance().debug("RegionSat sat=" + std::to_string(sat) +
                                     " (min=" + std::to_string(act.minSat) +
                                     ", max=" + std::to_string(act.maxSat) + ")");
            if (sat < 0.0 ||
                (act.minSat >= 0.0 && sat < act.minSat) ||
                (act.maxSat >= 0.0 && sat > act.maxSat)) {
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
            const double minConf = (act.ocrMinConf >= 0.0) ? act.ocrMinConf : defaultOcrMinConf;
            if (!ocr.ok) {
                ++stats.ocrLowConfSkips;
                Logger::instance().warn("[" + state.id + "] action[" + std::to_string(idx) +
                                        "] ignorada: OCR vazio/falhou.");
                if (audit != nullptr) {
                    audit->recordOcrIssue("ocr_empty", state.id, static_cast<int>(idx),
                                          ocr.text, ocr.confidence, minConf, act.ocrRoi, frame);
                }
                continue;
            }
            if (ocr.confidence < minConf) {
                ++stats.ocrLowConfSkips;
                Logger::instance().warn("[" + state.id + "] action[" + std::to_string(idx) +
                                        "] ignorada: OCR conf baixa (" +
                                        std::to_string(ocr.confidence) + " < " +
                                        std::to_string(minConf) + ", text='" + ocr.text + "').");
                if (audit != nullptr) {
                    audit->recordOcrIssue("ocr_low_conf", state.id, static_cast<int>(idx),
                                          ocr.text, ocr.confidence, minConf, act.ocrRoi, frame);
                }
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
                    ++stats.ocrLowConfSkips;
                    Logger::instance().warn("[" + state.id + "] action[" + std::to_string(idx) +
                                            "] ignorada: OCR sem numero valido (text='" + ocr.text + "').");
                    if (audit != nullptr) {
                        audit->recordOcrIssue("ocr_parse_fail", state.id, static_cast<int>(idx),
                                              ocr.text, ocr.confidence, minConf, act.ocrRoi, frame);
                    }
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
            const MatchResult target = detectPattern(frame, act.targetTemplate, th, roi, act.targetEdgeMatch);
            if (!target.found) {
                if (audit != nullptr) {
                    audit->recordNearMiss(state.id, static_cast<int>(idx), act.targetTemplate, target.confidence, th, frame);
                }
                continue;
            }
            actionBox = target.box;
        }

        const bool isTapAction =
            (act.type == ActionType::TapDetected || act.type == ActionType::TapPoint);
        const bool guardActive =
            isTapAction && (state.financialGuard || act.financialGuard) && !act.bypassFinancialGuard;
        const cv::Rect frameBounds(0, 0, frame.cols, frame.rows);
        const cv::Rect tapBox = isTapAction ? computeTapBox(act, actionBox, frameBounds) : cv::Rect();

        if (guardActive) {
            std::string blockReason;
            cv::Rect guardRoi;
            if (checkFinancialGuard(frame, tapBox, routine, detector_, ocrEngine_, blockReason, guardRoi)) {
                outMeta.actionId = state.id + "#" + std::to_string(idx);
                outMeta.blockReason = blockReason;
                outMeta.blockedFrame = frame;
                outMeta.blockedOnRetry = false;
                Logger::instance().error("[" + state.id + "] action[" + std::to_string(idx) +
                                         "] BLOQUEADA pelo Guardrail Financeiro: " + blockReason);
                return ExecStatus::FinancialBlocked;
            }
        }

        ++actionRunCounts[actionKey];
        ++stats.totalActions;
        ++stats.byState[state.id].actions;

        outMeta.actionId = state.id + "#" + std::to_string(idx);
        outMeta.actionLabel = act.label;
        outMeta.executedActionIdx = static_cast<int>(idx);
        outMeta.executedActionDef = &act;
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
                if (act.type == ActionType::TapDetected || act.type == ActionType::TapPoint) {
                    adb_.tapInBox(tapBox, rng_);
                } else if (act.type == ActionType::Swipe) {
                    adb_.swipe(act.swipeFrom, act.swipeTo, act.swipeDurationMs);
                }
            };

            effectConfirmed = false;
            const int maxAttempts = 1 + std::max(0, act.verifyRetries);
            const int delayMs = std::max(0, act.verifyDelayMs);
            cv::Mat latestFrame = frame;

            for (int attempt = 0; attempt < maxAttempts; ++attempt) {
                if (attempt > 0 && guardActive) {
                    std::string blockReason;
                    cv::Rect guardRoi;
                    if (checkFinancialGuard(latestFrame, tapBox, routine, detector_, ocrEngine_, blockReason, guardRoi)) {
                        outMeta.blockReason = blockReason;
                        outMeta.blockedFrame = latestFrame;
                        outMeta.blockedOnRetry = true;
                        Logger::instance().error("[" + state.id + "] action[" + std::to_string(idx) +
                                                 "] BLOQUEADA pelo Guardrail Financeiro no retry: " + blockReason);
                        return ExecStatus::FinancialBlocked;
                    }
                }

                lastTapAt = std::chrono::steady_clock::now();
                performInput();

                sleepInterruptible(delayMs);
                if (stopRequested_.load()) {
                    return ExecStatus::NoAction;
                }

                const cv::Mat afterFrame = adb_.captureScreen();
                if (!afterFrame.empty()) {
                    latestFrame = afterFrame;
                }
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
                if (audit != nullptr) {
                    audit->recordVerifyRetry(state.id, static_cast<int>(idx), attempt + 1, diff, act.verifyMinDiff);
                }
            }

            if (!effectConfirmed) {
                outMeta.verifyFailed = true;
                ++stats.verifyFailures;
                Logger::instance().warn(
                    "[" + state.id + "] action[" + std::to_string(idx) +
                    "] esgotou tentativas de verify_effect sem mudanca na tela.");
                if (audit != nullptr) {
                    std::vector<cv::Mat> recent;
                    if (ringBuffer != nullptr) {
                        for (const auto& snap : *ringBuffer) {
                            recent.push_back(snap.frame);
                        }
                    }
                    const cv::Mat afterNow = adb_.captureScreen();
                    const double lastDiff = afterNow.empty() ? -1.0 : computeFrameDiff(frame, afterNow, act.verifyRoi);
                    audit->recordVerifyFailure(state.id, static_cast<int>(idx), lastDiff, act.verifyMinDiff,
                                               frame, afterNow, recent);
                }
                return ExecStatus::ActionExecuted;
            }
        } else {
            switch (act.type) {
                case ActionType::TapDetected:
                case ActionType::TapPoint:
                    adb_.tapInBox(tapBox, rng_);
                    break;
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
                            if (audit != nullptr) {
                                audit->recordWaitUntilTimeout(state.id, static_cast<int>(idx), act.untilTemplate, act.timeoutMs);
                            }
                        }
                    }
                    break;
                }
                case ActionType::KeyBack:
                    adb_.keyEvent(4);
                    break;
                case ActionType::Finish:
                    for (const auto& flagName : act.clearFlags) {
                        if (flags.erase(flagName) > 0) {
                            Logger::instance().debug("Flag removida: " + flagName);
                        }
                    }
                    if (!act.setFlag.empty()) {
                        flags.insert(act.setFlag);
                    }
                    Logger::instance().info("Acao 'finish' alcancada no estado: " + state.id);
                    if (audit != nullptr) {
                        audit->recordLobbyExit(frame);
                    }
                    return ExecStatus::Finished;
            }
        }

        if (effectConfirmed) {
            outMeta.effectConfirmed = true;
            for (const auto& flagName : act.clearFlags) {
                if (flags.erase(flagName) > 0) {
                    Logger::instance().debug("Flag removida: " + flagName);
                }
            }
            if (!act.setFlag.empty()) {
                flags.insert(act.setFlag);
            }
            for (const auto& targetStateId : act.resetActionCountsForStates) {
                const std::string directPrefix = targetStateId + "#";
                const std::string visitPrefix = "visit#" + targetStateId + "#";
                int erasedCount = 0;
                for (auto it = actionRunCounts.begin(); it != actionRunCounts.end();) {
                    if (it->first.rfind(directPrefix, 0) == 0 ||
                        it->first.rfind(visitPrefix, 0) == 0) {
                        it = actionRunCounts.erase(it);
                        ++erasedCount;
                    } else {
                        ++it;
                    }
                }
                Logger::instance().debug("Contadores zerados para estado '" + targetStateId +
                                         "': " + std::to_string(erasedCount));
            }
        }

        const auto targetWait = rng_.sleepDuration(act.waitMinMs, act.waitMaxMs);
        if (act.verifyEffect && supportsVerify) {
            const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - lastTapAt);
            if (targetWait > elapsed) {
                sleepInterruptible(static_cast<int>((targetWait - elapsed).count()));
            }
        } else {
            sleepInterruptible(static_cast<int>(targetWait.count()));
        }

        if (act.waitStable && !stopRequested_.load()) {
            if (!waitForStableFrame(act.waitStableRoi) && !stopRequested_.load()) {
                ++stats.waitStableTimeouts[state.id];
                if (audit != nullptr) {
                    audit->recordWaitStableTimeout(state.id, static_cast<int>(idx), 2500);
                }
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
        if (statusTracker_ != nullptr) {
            statusTracker_->onRunStarted(routine.name, dayIndexToName(clk.logicalWday));
        }
    }
    for (const auto& tmpl : routine.financialGuardTemplates) {
        if (!tmpl.empty() && !detector_.hasTemplate(tmpl)) {
            log.warn("Guardrail Financeiro: template '" + tmpl + "' nao encontrado no cache (ignorado).");
        }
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
    std::unordered_set<std::string> allStateIds;
    bool anyExplicitRoot = false;
    for (const auto& gh : routine.globalHandlers) {
        allStateIds.insert(gh.id);
    }
    for (std::size_t i = 0; i < routine.states.size(); ++i) {
        stateIndexById[routine.states[i].id] = i;
        allStateIds.insert(routine.states[i].id);
        if (routine.states[i].isRoot) {
            anyExplicitRoot = true;
        }
    }

    auto validateResetTargets = [&](const std::vector<StateDef>& list) {
        for (const auto& st : list) {
            for (std::size_t idx = 0; idx < st.actions.size(); ++idx) {
                for (const auto& targetId : st.actions[idx].resetActionCountsForStates) {
                    if (!allStateIds.contains(targetId)) {
                        log.warn("State '" + st.id + "' action[" + std::to_string(idx) +
                                 "]: reset_action_counts_for_states '" + targetId +
                                 "' nao existe na rotina (ignorado).");
                    }
                }
            }
        }
    };
    validateResetTargets(routine.globalHandlers);
    validateResetTargets(routine.states);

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

    RunAudit audit;
    {
        const ScheduleClock clk = getScheduleClock(routine.resetHour);
        std::ostringstream lt;
        lt << std::setw(2) << std::setfill('0') << clk.localHour << ":"
           << std::setw(2) << std::setfill('0') << clk.localMin;
        audit.beginRun(routine.name, dayIndexToName(clk.logicalWday), lt.str());
    }

    struct SummaryGuard {
        RunStats& stats;
        std::string& endReason;
        std::string& lastStateId;
        std::chrono::steady_clock::time_point& stateEnteredTime;
        StatusTracker* statusTracker;
        RunAudit* audit;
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
            std::vector<RunAudit::TopStateEntry> topAudit;
            for (std::size_t i = 0; i < topN; ++i) {
                const auto& [stId, m] = ranked[i];
                const double pct = (totalRunSec > 0.0) ? (100.0 * m.totalSec / totalRunSec) : 0.0;
                std::ostringstream line;
                line << "  " << (i + 1) << ". " << stId << ": "
                     << std::fixed << std::setprecision(1) << m.totalSec << "s ("
                     << pct << "%) | visitas=" << m.visits << " acoes=" << m.actions;
                out.info(line.str());
                topAudit.push_back({stId, m.totalSec, pct, m.visits, m.actions});
            }

            out.info("Timeouts wait_stable: " + formatTimeoutMap(stats.waitStableTimeouts));
            out.info("Timeouts wait_until: " + formatTimeoutMap(stats.waitUntilTimeouts));
            out.info("Verify effect: retries=" + std::to_string(stats.verifyRetries) +
                     " | falhas=" + std::to_string(stats.verifyFailures));
            out.info("OCR low-conf skips: " + std::to_string(stats.ocrLowConfSkips));
            out.info("Unexpected transitions: " + std::to_string(stats.unexpectedTransitions) +
                     " | Empty visits (!): " + std::to_string(stats.emptyVisitsAfterAlert));
            const int totalDet = stats.fastPathHits + stats.fullScanFallbacks;
            const double fastPct = (totalDet > 0) ? (100.0 * stats.fastPathHits / totalDet) : 0.0;
            std::ostringstream detLine;
            detLine << "Deteccao: fast_path=" << stats.fastPathHits
                    << " | full_scan=" << stats.fullScanFallbacks
                    << " (" << std::fixed << std::setprecision(1) << fastPct << "%)";
            out.info(detLine.str());
            out.info("===============================");

            int totalStableTo = 0;
            for (const auto& [k, v] : stats.waitStableTimeouts) totalStableTo += v;
            int totalUntilTo = 0;
            for (const auto& [k, v] : stats.waitUntilTimeouts) totalUntilTo += v;

            if (audit != nullptr) {
                RunAudit::FinalizeSummary fs;
                fs.endReason = endReason;
                fs.durationSec = totalRunSec;
                fs.iterations = stats.iterations;
                fs.totalActions = stats.totalActions;
                fs.fastPathHits = stats.fastPathHits;
                fs.fullScanFallbacks = stats.fullScanFallbacks;
                fs.verifyRetries = stats.verifyRetries;
                fs.verifyFailures = stats.verifyFailures;
                fs.ocrLowConfSkips = stats.ocrLowConfSkips;
                fs.unexpectedTransitions = stats.unexpectedTransitions;
                fs.emptyVisitsAfterAlert = stats.emptyVisitsAfterAlert;
                fs.waitStableTimeouts = totalStableTo;
                fs.waitUntilTimeouts = totalUntilTo;
                fs.topStates = std::move(topAudit);
                audit->finalize(fs);
            }

            if (statusTracker != nullptr) {
                statusTracker->onRunFinished(
                    endReason, totalRunSec, stats.iterations, stats.totalActions,
                    fastPct, stats.verifyRetries, stats.verifyFailures,
                    totalStableTo, totalUntilTo);
            }
        }
    } summaryGuard{stats, endReason, lastStateId, stateEnteredTime, statusTracker_, &audit};

    auto captureRecentFrames = [&](std::size_t maxFrames) {
        std::vector<cv::Mat> out;
        const std::size_t n = ringBuffer.size();
        const std::size_t start = (n > maxFrames) ? (n - maxFrames) : 0;
        for (std::size_t i = start; i < n; ++i) {
            if (!ringBuffer[i].frame.empty()) {
                out.push_back(ringBuffer[i].frame.clone());
            }
        }
        return out;
    };

    {
        std::unordered_set<std::string> knownIds;
        for (const auto& gh : routine.globalHandlers) knownIds.insert(gh.id);
        for (const auto& st : routine.states) knownIds.insert(st.id);
        auto validateList = [&](const std::vector<StateDef>& list) {
            for (const auto& st : list) {
                for (std::size_t i = 0; i < st.actions.size(); ++i) {
                    for (const auto& nxt : st.actions[i].expectedNextStates) {
                        if (!knownIds.contains(nxt)) {
                            log.warn("[" + st.id + "] action[" + std::to_string(i) +
                                     "] expected_next_states contem estado inexistente: '" + nxt + "'.");
                        }
                    }
                }
            }
        };
        validateList(routine.globalHandlers);
        validateList(routine.states);
    }

    struct PendingTransitionCheck {
        std::string sourceState;
        int actionIdx = -1;
        std::string actionLabel;
        std::vector<std::string> expectedStates;
        std::vector<cv::Mat> preFrames;
        std::chrono::steady_clock::time_point createdAt;
    };
    std::optional<PendingTransitionCheck> pendingTransition;

    struct PendingWorkVisit {
        std::string originState;
        int originActionIdx = -1;
        std::string originLabel;
        std::vector<cv::Mat> preFrames;
        bool enteredTarget = false;
        std::string targetState;
        cv::Mat entryFrame;
        cv::Mat lastTargetFrame;
        int productiveActions = 0;
    };
    std::optional<PendingWorkVisit> pendingVisit;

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
            sleepInterruptible(1000);
            continue;
        }
        consecutiveCaptureFailures = 0;

        cv::Rect matchedBox;
        bool matchedFromGlobal = false;
        const StateDef* activeState = matchAnyState(frame, routine.globalHandlers, routine.defaultThreshold, routine.resetHour, matchedBox);
        if (pendingTransition.has_value()) {
            if (activeState != nullptr) {
                const bool matchedExpected = std::find(
                    pendingTransition->expectedStates.begin(),
                    pendingTransition->expectedStates.end(),
                    activeState->id) != pendingTransition->expectedStates.end();
                if (!matchedExpected) {
                    log.warn("[" + pendingTransition->sourceState + "] action[" +
                             std::to_string(pendingTransition->actionIdx) +
                             "] transicao inesperada: esperado " +
                             formatExpectedList(pendingTransition->expectedStates) +
                             " mas detectou '" + activeState->id + "'.");
                    ++stats.unexpectedTransitions;
                    audit.recordUnexpectedTransition(
                        pendingTransition->sourceState, pendingTransition->actionIdx,
                        pendingTransition->actionLabel, pendingTransition->expectedStates,
                        activeState->id, pendingTransition->preFrames, frame);
                }
                pendingTransition.reset();
            } else {
                const auto elapsedPendingSec = std::chrono::duration_cast<std::chrono::seconds>(
                    std::chrono::steady_clock::now() - pendingTransition->createdAt).count();
                if (elapsedPendingSec >= 10) {
                    log.warn("[" + pendingTransition->sourceState + "] action[" +
                             std::to_string(pendingTransition->actionIdx) +
                             "] transicao inesperada: esperado " +
                             formatExpectedList(pendingTransition->expectedStates) +
                             " mas permaneceu em 'UNKNOWN' por " + std::to_string(elapsedPendingSec) + "s.");
                    ++stats.unexpectedTransitions;
                    audit.recordUnexpectedTransition(
                        pendingTransition->sourceState, pendingTransition->actionIdx,
                        pendingTransition->actionLabel, pendingTransition->expectedStates,
                        "UNKNOWN", pendingTransition->preFrames, frame);
                    pendingTransition.reset();
                }
            }
        }

        if (activeState != nullptr && pendingVisit.has_value()) {
            if (activeState->id == pendingVisit->originState) {
                if (pendingVisit->enteredTarget && pendingVisit->productiveActions == 0) {
                    log.warn("Visita vazia apos alerta '!': " + pendingVisit->originState + "#" +
                             std::to_string(pendingVisit->originActionIdx) + " -> " +
                             pendingVisit->targetState + " (0 acoes produtivas).");
                    ++stats.emptyVisitsAfterAlert;
                    audit.recordEmptyVisitAfterAlert(
                        pendingVisit->originState, pendingVisit->originActionIdx,
                        pendingVisit->originLabel, pendingVisit->targetState,
                        pendingVisit->preFrames, pendingVisit->entryFrame,
                        !pendingVisit->lastTargetFrame.empty() ? pendingVisit->lastTargetFrame : frame);
                }
                pendingVisit.reset();
            } else if (!(matchedFromGlobal && activeState->silentTelemetry)) {
                if (!pendingVisit->enteredTarget) {
                    pendingVisit->enteredTarget = true;
                    pendingVisit->targetState = activeState->id;
                    pendingVisit->entryFrame = frame.clone();
                }
                pendingVisit->lastTargetFrame = frame.clone();
            }
        }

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
                    const MatchResult res = detectPattern(frame, st.detectTemplate, th, st.roi, st.edgeMatch);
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
                    const MatchResult res = detectPattern(frame, st.detectTemplate, th, st.roi, st.edgeMatch);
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
        if (statusTracker_ != nullptr) {
            if (activeState != nullptr && !activeState->silentTelemetry) {
                statusTracker_->onStateChanged(
                    activeState->id, activeState->displayName, navTrail,
                    stats.iterations, stats.totalActions);
            }
            statusTracker_->tickHeartbeat(navTrail, stats.iterations, stats.totalActions);
        }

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
                    sleepInterruptible(900);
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

        if (pendingTransition.has_value()) {
            if (activeState != nullptr) {
                const bool matchedExpected = std::find(
                    pendingTransition->expectedStates.begin(),
                    pendingTransition->expectedStates.end(),
                    activeState->id) != pendingTransition->expectedStates.end();
                if (!matchedExpected) {
                    log.warn("[" + pendingTransition->sourceState + "] action[" +
                             std::to_string(pendingTransition->actionIdx) +
                             "] transicao inesperada: esperado " +
                             formatExpectedList(pendingTransition->expectedStates) +
                             " mas detectou '" + activeState->id + "'.");
                    ++stats.unexpectedTransitions;
                    audit.recordUnexpectedTransition(
                        pendingTransition->sourceState, pendingTransition->actionIdx,
                        pendingTransition->actionLabel, pendingTransition->expectedStates,
                        activeState->id, pendingTransition->preFrames, frame);
                }
                pendingTransition.reset();
            } else {
                const auto elapsedPendingSec = std::chrono::duration_cast<std::chrono::seconds>(
                    std::chrono::steady_clock::now() - pendingTransition->createdAt).count();
                if (elapsedPendingSec >= 10) {
                    log.warn("[" + pendingTransition->sourceState + "] action[" +
                             std::to_string(pendingTransition->actionIdx) +
                             "] transicao inesperada: esperado " +
                             formatExpectedList(pendingTransition->expectedStates) +
                             " mas permaneceu em 'UNKNOWN' por " + std::to_string(elapsedPendingSec) + "s.");
                    ++stats.unexpectedTransitions;
                    audit.recordUnexpectedTransition(
                        pendingTransition->sourceState, pendingTransition->actionIdx,
                        pendingTransition->actionLabel, pendingTransition->expectedStates,
                        "UNKNOWN", pendingTransition->preFrames, frame);
                    pendingTransition.reset();
                }
            }
        }

        if (activeState != nullptr && pendingVisit.has_value()) {
            if (activeState->id == pendingVisit->originState) {
                if (pendingVisit->enteredTarget && pendingVisit->productiveActions == 0) {
                    log.warn("Visita vazia apos alerta '!': " + pendingVisit->originState + "#" +
                             std::to_string(pendingVisit->originActionIdx) + " -> " +
                             pendingVisit->targetState + " (0 acoes produtivas).");
                    ++stats.emptyVisitsAfterAlert;
                    audit.recordEmptyVisitAfterAlert(
                        pendingVisit->originState, pendingVisit->originActionIdx,
                        pendingVisit->originLabel, pendingVisit->targetState,
                        pendingVisit->preFrames, pendingVisit->entryFrame,
                        !pendingVisit->lastTargetFrame.empty() ? pendingVisit->lastTargetFrame : frame);
                }
                pendingVisit.reset();
            } else if (!(matchedFromGlobal && activeState->silentTelemetry)) {
                if (!pendingVisit->enteredTarget) {
                    pendingVisit->enteredTarget = true;
                    pendingVisit->targetState = activeState->id;
                    pendingVisit->entryFrame = frame.clone();
                }
                pendingVisit->lastTargetFrame = frame.clone();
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

            if (activeState->isRoot) {
                audit.recordLobbyEntry(frame);
            }
            std::string executedAction;
            ActionExecMeta execMeta;
            const ExecStatus status = executeStateActions(
                frame, routine, *activeState, matchedBox,
                actionRunCounts, flags, prevState, stats, executedAction, execMeta,
                &audit, &ringBuffer);

            if (!executedAction.empty()) {
                lastActionDesc = executedAction;
            }

            if (status == ExecStatus::FinancialBlocked) {
                const cv::Mat& haltFrame = !execMeta.blockedFrame.empty() ? execMeta.blockedFrame : frame;
                if (execMeta.blockedOnRetry && !execMeta.blockedFrame.empty()) {
                    if (ringBuffer.size() >= kRingBufferCapacity) {
                        ringBuffer.pop_front();
                    }
                    ringBuffer.push_back(FrameSnapshot{
                        execMeta.blockedFrame.clone(), formatLocalTimestamp(),
                        "FINANCIAL_BLOCK_RETRY", lastActionDesc, navTrail});
                }
                const double navLuma = !routine.anomalyNavDimRoi.empty()
                    ? detector_.measureRegionLuma(haltFrame, routine.anomalyNavDimRoi)
                    : -1.0;
                const bool navDimmed = (navLuma >= 0.0 && navLuma <= routine.anomalyNavDimMaxLuma);
                triggerAnomalyHalt(haltFrame, routine, ringBuffer,
                                   "Guardrail Financeiro Ativo: " + execMeta.blockReason,
                                   lastKnownStateId, lastActionDesc, navTrail, navDimmed, navLuma);
                endReason = "AnomalyHalt";
                return RunResult::AnomalyHalt;
            }

            if (status == ExecStatus::ActionExecuted) {
                if (execMeta.effectConfirmed && execMeta.executedActionDef != nullptr) {
                    const ActionDef& execAct = *execMeta.executedActionDef;
                    if (!execAct.expectedNextStates.empty()) {
                        pendingTransition = PendingTransitionCheck{
                            activeState->id, execMeta.executedActionIdx, execAct.label,
                            execAct.expectedNextStates, captureRecentFrames(5),
                            std::chrono::steady_clock::now()
                        };
                    }
                    if (pendingVisit.has_value() && pendingVisit->enteredTarget &&
                        activeState->id != pendingVisit->originState) {
                        if (isExitAction(execAct)) {
                            pendingVisit->lastTargetFrame = frame.clone();
                        } else if (execAct.type != ActionType::Swipe) {
                            ++pendingVisit->productiveActions;
                        }
                    } else if (isAlertTriggeredAction(execAct)) {
                        pendingVisit = PendingWorkVisit{
                            activeState->id, execMeta.executedActionIdx, execAct.label,
                            captureRecentFrames(3), false, "", {}, {}, 0
                        };
                    }
                }
                if (statusTracker_ != nullptr && execMeta.effectConfirmed && !execMeta.actionLabel.empty()) {
                    statusTracker_->onActionExecuted(
                        activeState->id, activeState->displayName, execMeta.actionLabel,
                        navTrail, stats.iterations, stats.totalActions);
                }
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
                if (pendingVisit.has_value() && pendingVisit->enteredTarget && pendingVisit->productiveActions == 0) {
                    log.warn("Visita vazia apos alerta '!': " + pendingVisit->originState + "#" +
                             std::to_string(pendingVisit->originActionIdx) + " -> " +
                             pendingVisit->targetState + " (0 acoes produtivas).");
                    ++stats.emptyVisitsAfterAlert;
                    audit.recordEmptyVisitAfterAlert(
                        pendingVisit->originState, pendingVisit->originActionIdx,
                        pendingVisit->originLabel, pendingVisit->targetState,
                        pendingVisit->preFrames, pendingVisit->entryFrame,
                        !pendingVisit->lastTargetFrame.empty() ? pendingVisit->lastTargetFrame : frame);
                    pendingVisit.reset();
                }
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

        sleepInterruptible(routine.loopIntervalMs);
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
                                      double navLuma,
                                      RunAudit* audit) const {
    auto& log = Logger::instance();

    std::error_code ec;
    const std::filesystem::path anomalyDir = std::filesystem::path("debug") / "anomalies";
    std::filesystem::create_directories(anomalyDir, ec);
    const std::filesystem::path anomalyPath =
        anomalyDir / (formatLocalTimestamp() + "_" + lastKnownState + ".png");
    if (cv::imwrite(anomalyPath.string(), frame)) {
        log.warn("ANOMALY_HALT: frame intacto salvo em " + anomalyPath.generic_string());
    }

    if (statusTracker_ != nullptr) {
        std::string displayName;
        for (const auto& st : routine.states) {
            if (st.id == lastKnownState) {
                displayName = st.displayName;
                break;
            }
        }
        statusTracker_->onAnomalyHalt(
            reason, lastKnownState, displayName, navTrail,
            navDimmed, navLuma, lastAction, anomalyPath.generic_string());
    }

    dumpRingBuffer(ringBuffer, lastKnownState);
    if (audit != nullptr) {
        audit->recordAnomalyHalt(reason, lastKnownState, lastAction, navTrail,
                                 anomalyPath.generic_string(), "debug/crash_dump");
    }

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
            const MatchResult r = detector_.findTemplate(frame, st.detectTemplate, 2.0, st.roi, st.edgeMatch);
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
        sleepInterruptible(pollIntervalMs);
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
        sleepInterruptible(interval);
    }

    Logger::instance().debug("wait_until atingiu timeout (" + std::to_string(timeoutMs) +
                             " ms) para '" + pattern + "'.");
    return false;
}

void StateMachine::sleepInterruptible(int totalMs) const {
    int remaining = totalMs;
    while (remaining > 0 && !stopRequested_.load()) {
        const int step = std::min(remaining, 50);
        std::this_thread::sleep_for(std::chrono::milliseconds(step));
        remaining -= step;
    }
}

bool StateMachine::inspectImage(const cv::Mat& frame,
                                const RoutineDef& routine,
                                const ScreenDetector& detector,
                                IOcrEngine* ocrEngine,
                                const std::filesystem::path& outPath,
                                const std::string& forcedStateId) {
    auto& log = Logger::instance();
    if (frame.empty()) {
        log.error("inspectImage: frame vazio.");
        return false;
    }

    auto runDetect = [&](const std::string& pattern, double th, const cv::Rect& roi, bool useEdges) -> MatchResult {
        if (pattern == "@red_alert") {
            return detector.findRedAlert(frame, roi);
        }
        return detector.findTemplate(frame, pattern, th, roi, useEdges);
    };

    const ScheduleClock clk = getScheduleClock(routine.resetHour);
    std::ostringstream hdr;
    hdr << "=== INSPECT (" << routine.name << ") | frame=" << frame.cols << "x" << frame.rows
        << " | dia=" << dayIndexToName(clk.logicalWday) << " (reset_hour=" << routine.resetHour
        << ") | hora_local=" << std::setw(2) << std::setfill('0') << clk.localHour << ":"
        << std::setw(2) << std::setfill('0') << clk.localMin << " ===";
    log.info(hdr.str());

    cv::Mat annotated = frame.clone();
    const cv::Rect frameBounds(0, 0, frame.cols, frame.rows);

    if (!routine.anomalyNavDimRoi.empty()) {
        const double navLuma = detector.measureRegionLuma(frame, routine.anomalyNavDimRoi);
        const bool dimmed = (navLuma >= 0.0 && navLuma <= routine.anomalyNavDimMaxLuma);
        std::ostringstream lumaMsg;
        lumaMsg << "anomaly_nav_dim_roi: luma=" << std::fixed << std::setprecision(2) << navLuma
                << " (max=" << routine.anomalyNavDimMaxLuma << ") -> " << (dimmed ? "DIMMED" : "OK");
        log.info(lumaMsg.str());

        const cv::Rect safeNav = routine.anomalyNavDimRoi & frameBounds;
        if (!safeNav.empty()) {
            cv::rectangle(annotated, safeNav, cv::Scalar(0, 255, 255), 2);
            cv::putText(annotated, "nav_luma=" + std::to_string(static_cast<int>(navLuma)),
                        cv::Point(safeNav.x, std::max(14, safeNav.y - 4)),
                        cv::FONT_HERSHEY_SIMPLEX, 0.45, cv::Scalar(0, 255, 255), 1, cv::LINE_AA);
        }
    }

    struct StateEval {
        const StateDef* state = nullptr;
        bool isGlobal = false;
        bool scheduleOk = true;
        double threshold = 0.85;
        MatchResult res;
    };

    std::vector<StateEval> evals;
    const StateDef* winner = nullptr;
    cv::Rect winnerBox;
    double winnerConf = 0.0;

    auto evalList = [&](const std::vector<StateDef>& list, bool isGlobal) {
        for (const auto& st : list) {
            if (st.detectTemplate.empty()) {
                continue;
            }
            const bool schedOk = matchesSchedule(st.ifDays, st.ifTimeBetween, routine.resetHour);
            const double th = (st.threshold >= 0.0) ? st.threshold : routine.defaultThreshold;
            const MatchResult res = runDetect(st.detectTemplate, th, st.roi, st.edgeMatch);
            if (winner == nullptr && schedOk && res.found) {
                winner = &st;
                winnerBox = res.box;
                winnerConf = res.confidence;
            }
            evals.push_back(StateEval{&st, isGlobal, schedOk, th, res});
        }
    };

    evalList(routine.globalHandlers, true);
    evalList(routine.states, false);

    if (winner != nullptr) {
        std::ostringstream wMsg;
        wMsg << "Estado vencedor: " << winner->id << " (conf=" << std::fixed << std::setprecision(4)
             << winnerConf << ", tpl='" << winner->detectTemplate << "'"
             << (winner->edgeMatch ? " [edges]" : "") << ")";
        log.info(wMsg.str());

        if (!winner->roi.empty()) {
            cv::rectangle(annotated, winner->roi & frameBounds, cv::Scalar(120, 255, 120), 1);
        }
        cv::rectangle(annotated, winnerBox & frameBounds, cv::Scalar(0, 255, 0), 2);
        std::ostringstream wLbl;
        wLbl << winner->id << " " << std::fixed << std::setprecision(3) << winnerConf;
        cv::putText(annotated, wLbl.str(),
                    cv::Point(winnerBox.x, std::max(16, winnerBox.y - 5)),
                    cv::FONT_HERSHEY_SIMPLEX, 0.5, cv::Scalar(0, 255, 0), 1, cv::LINE_AA);
    } else {
        log.info("Estado vencedor: NONE");
    }

    std::sort(evals.begin(), evals.end(), [](const StateEval& a, const StateEval& b) {
        return a.res.confidence > b.res.confidence;
    });
    log.info("Top-5 estados por conf:");
    const std::size_t topN = std::min<std::size_t>(5, evals.size());
    for (std::size_t i = 0; i < topN; ++i) {
        const auto& e = evals[i];
        std::ostringstream line;
        line << "  " << (i + 1) << ". " << (e.isGlobal ? "[G] " : "") << e.state->id
             << " | tpl='" << e.state->detectTemplate << "'"
             << " | conf=" << std::fixed << std::setprecision(4) << e.res.confidence
             << " (th=" << std::setprecision(2) << e.threshold << ")"
             << (e.state->edgeMatch ? " [edges]" : "")
             << (!e.scheduleOk ? " [schedule_skip]" : "");
        log.info(line.str());
    }

    const StateDef* targetState = winner;
    cv::Rect targetStateBox = winnerBox;
    if (!forcedStateId.empty()) {
        targetState = nullptr;
        for (const auto& e : evals) {
            if (e.state->id == forcedStateId) {
                targetState = e.state;
                targetStateBox = e.res.found ? e.res.box : cv::Rect();
                break;
            }
        }
        if (targetState == nullptr) {
            log.error("inspectImage: --state '" + forcedStateId + "' nao encontrado na rotina.");
            return false;
        }
        log.info("Inspecionando acoes do estado forcado: " + targetState->id);
    }

    if (targetState != nullptr) {
        log.info("Acoes de " + targetState->id + " (" + std::to_string(targetState->actions.size()) + "):");
        bool firstEligibleFound = false;

        for (std::size_t idx = 0; idx < targetState->actions.size(); ++idx) {
            const auto& act = targetState->actions[idx];
            std::ostringstream desc;
            desc << "  action[" << idx << "] ";
            std::string skipReason;

            if (!matchesSchedule(act.ifDays, act.ifTimeBetween, routine.resetHour)) {
                skipReason = "schedule_skip";
            }

            if (skipReason.empty() && !act.dimRoi.empty()) {
                const double luma = detector.measureRegionLuma(frame, act.dimRoi);
                desc << "dim_luma=" << std::fixed << std::setprecision(1) << luma << " ";
                if (luma >= 0.0 && luma <= act.dimMaxLuma) {
                    skipReason = "dimmed";
                }
            }

            cv::Rect actionBox = targetStateBox;
            if (!act.ifTemplate.empty()) {
                const double th = (act.threshold >= 0.0) ? act.threshold : routine.defaultThreshold;
                const MatchResult cond = runDetect(act.ifTemplate, th, act.roi, act.edgeMatch);
                desc << "if='" << act.ifTemplate << "'(" << std::fixed << std::setprecision(3)
                     << cond.confidence << "/" << std::setprecision(2) << th
                     << (act.edgeMatch ? ",edges" : "") << ") ";
                if (cond.found) {
                    actionBox = cond.box;
                } else if (skipReason.empty()) {
                    skipReason = "if_template_miss";
                }
            }

            if (skipReason.empty() && !act.badgeTemplate.empty()) {
                const cv::Rect badgeRoi = cv::Rect(
                    actionBox.x + act.badgeOffsetRoi.x,
                    actionBox.y + act.badgeOffsetRoi.y,
                    act.badgeOffsetRoi.width,
                    act.badgeOffsetRoi.height
                ) & frameBounds;
                const double th = (act.badgeThreshold >= 0.0)
                    ? act.badgeThreshold
                    : ((act.threshold >= 0.0) ? act.threshold : routine.defaultThreshold);
                const MatchResult badge = badgeRoi.empty()
                    ? MatchResult{}
                    : runDetect(act.badgeTemplate, th, badgeRoi, false);
                desc << "badge='" << act.badgeTemplate << "'(" << std::fixed << std::setprecision(3)
                     << badge.confidence << ") ";
                if (!badge.found) {
                    skipReason = "badge_miss";
                }
            }

            if (skipReason.empty() && !act.unlessTemplate.empty()) {
                const double th = (act.unlessThreshold >= 0.0)
                    ? act.unlessThreshold
                    : ((act.threshold >= 0.0) ? act.threshold : routine.defaultThreshold);
                const MatchResult neg = runDetect(act.unlessTemplate, th, act.unlessRoi, false);
                desc << "unless='" << act.unlessTemplate << "'(" << std::fixed << std::setprecision(3)
                     << neg.confidence << ") ";
                if (neg.found) {
                    skipReason = "unless_hit";
                }
            }

            if (skipReason.empty() && (act.minSat >= 0.0 || act.maxSat >= 0.0)) {
                const cv::Rect& satArea = !act.satRoi.empty() ? act.satRoi : actionBox;
                const double sat = detector.measureRegionSaturation(frame, satArea);
                desc << "sat=" << std::fixed << std::setprecision(1) << sat << " ";
                if (sat < 0.0 ||
                    (act.minSat >= 0.0 && sat < act.minSat) ||
                    (act.maxSat >= 0.0 && sat > act.maxSat)) {
                    skipReason = "sat_out_of_range";
                }
            }

            if (!act.ocrRoi.empty() &&
                (!act.ocrContains.empty() || act.ocrMinNumber >= 0 || act.ocrMaxNumber >= 0)) {
                const cv::Rect safeOcr = act.ocrRoi & frameBounds;
                if (ocrEngine == nullptr) {
                    desc << "ocr=DISABLED ";
                    if (skipReason.empty()) skipReason = "ocr_disabled";
                } else {
                    const OcrResult ocr = ocrEngine->readText(frame, act.ocrRoi, act.ocrWhitelist);
                    const std::optional<int> parsedOpt = parseOcrNumber(ocr.text);
                    const double minConf = (act.ocrMinConf >= 0.0) ? act.ocrMinConf : routine.ocrMinConf;
                    desc << "ocr='" << ocr.text << "'(conf=" << std::fixed << std::setprecision(2)
                         << ocr.confidence << ",parsed="
                         << (parsedOpt ? std::to_string(*parsedOpt) : std::string("none")) << ") ";
                    if (!safeOcr.empty()) {
                        cv::rectangle(annotated, safeOcr, cv::Scalar(255, 0, 255), 2);
                        cv::putText(annotated, ocr.text + " (" + std::to_string(static_cast<int>(ocr.confidence * 100)) + "%)",
                                    cv::Point(safeOcr.x, std::max(14, safeOcr.y - 4)),
                                    cv::FONT_HERSHEY_SIMPLEX, 0.42, cv::Scalar(255, 0, 255), 1, cv::LINE_AA);
                    }
                    if (skipReason.empty()) {
                        if (!ocr.ok) skipReason = "ocr_empty";
                        else if (ocr.confidence < minConf) skipReason = "ocr_low_conf";
                        else if (!act.ocrContains.empty() && ocr.text.find(act.ocrContains) == std::string::npos) skipReason = "ocr_contains_miss";
                        else if ((act.ocrMinNumber >= 0 || act.ocrMaxNumber >= 0) &&
                                 (!parsedOpt.has_value() ||
                                  (act.ocrMinNumber >= 0 && *parsedOpt < act.ocrMinNumber) ||
                                  (act.ocrMaxNumber >= 0 && *parsedOpt > act.ocrMaxNumber))) {
                            skipReason = "ocr_number_out_of_range";
                        }
                    }
                }
            }

            if (skipReason.empty() && act.type == ActionType::TapDetected && !act.targetTemplate.empty()) {
                const double th = (act.targetThreshold >= 0.0)
                    ? act.targetThreshold
                    : ((act.threshold >= 0.0) ? act.threshold : routine.defaultThreshold);
                const cv::Rect& roi = !act.targetRoi.empty() ? act.targetRoi : act.roi;
                const MatchResult target = runDetect(act.targetTemplate, th, roi, act.targetEdgeMatch);
                desc << "target='" << act.targetTemplate << "'(" << std::fixed << std::setprecision(3)
                     << target.confidence << (act.targetEdgeMatch ? ",edges" : "") << ") ";
                if (target.found) {
                    actionBox = target.box;
                } else {
                    skipReason = "target_miss";
                }
            }

            const bool eligible = skipReason.empty();
            const bool isFirstEligible = eligible && !firstEligibleFound;
            if (isFirstEligible) {
                firstEligibleFound = true;
            }

            desc << "=> " << (isFirstEligible ? "ELIGIBLE (1st)" : (eligible ? "eligible" : ("SKIP: " + skipReason)));
            log.info(desc.str());

            const cv::Scalar color = isFirstEligible ? cv::Scalar(0, 255, 0) : cv::Scalar(0, 140, 255);
            if (!act.roi.empty()) {
                cv::rectangle(annotated, act.roi & frameBounds, color, isFirstEligible ? 2 : 1);
            }
            if (isFirstEligible) {
                const bool isTapAct = (act.type == ActionType::TapDetected || act.type == ActionType::TapPoint);
                const bool guardActive =
                    isTapAct && (targetState->financialGuard || act.financialGuard) && !act.bypassFinancialGuard;
                if (act.type == ActionType::TapDetected && !actionBox.empty()) {
                    const cv::Rect shifted = (actionBox + act.tapOffset) & frameBounds;
                    if (!shifted.empty()) {
                        cv::rectangle(annotated, shifted, cv::Scalar(0, 255, 0), 2);
                        cv::circle(annotated, cv::Point(shifted.x + shifted.width / 2, shifted.y + shifted.height / 2),
                                   5, cv::Scalar(0, 255, 0), -1);
                    }
                } else if (act.type == ActionType::TapPoint) {
                    cv::circle(annotated, act.tapPoint, 6, cv::Scalar(0, 255, 0), 2);
                }
                if (guardActive) {
                    const cv::Rect tBox = computeTapBox(act, actionBox, frameBounds);
                    std::string blockReason;
                    cv::Rect guardRoi;
                    const bool blocked = checkFinancialGuard(frame, tBox, routine, detector, ocrEngine, blockReason, guardRoi);
                    if (blocked) {
                        log.info("  -> GUARDRAIL: BLOCKED (" + blockReason + ")");
                    } else {
                        log.info("  -> GUARDRAIL: OK");
                    }
                    if (!guardRoi.empty()) {
                        const cv::Scalar gColor = blocked ? cv::Scalar(0, 0, 255) : cv::Scalar(255, 255, 0);
                        cv::rectangle(annotated, guardRoi, gColor, 2);
                    }
                }
            }
        }
    }

    if (!cv::imwrite(outPath.string(), annotated)) {
        log.error("inspectImage: falha ao salvar imagem anotada em " + outPath.generic_string());
        return false;
    }
    log.info("Imagem anotada salva em: " + outPath.generic_string());
    return true;
}

}