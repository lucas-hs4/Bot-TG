#include "core/RunAudit.hpp"

#include <algorithm>
#include <chrono>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <sstream>

#include <nlohmann/json.hpp>
#include <opencv2/imgcodecs.hpp>

#include "core/Logger.hpp"

namespace tgbot {

namespace {
constexpr int kMaxOcrSnapshotsPerKey = 2;
constexpr int kMaxVerifyFailSnapshotsPerKey = 2;
constexpr int kMaxUnexpectedTransSnapshotsPerKey = 2;
constexpr int kMaxEmptyVisitSnapshotsPerKey = 2;
constexpr int kMaxRecentContextFrames = 3;
constexpr int kMaxNearMissPngsGlobal = 8;
} // namespace

RunAudit::RunAudit(std::filesystem::path outputDir)
    : outputDir_(std::move(outputDir)) {}

std::string RunAudit::nowIsoTimestamp() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t tt = std::chrono::system_clock::to_time_t(now);
    std::tm tmLocal{};
    localtime_s(&tmLocal, &tt);
    std::ostringstream oss;
    oss << std::put_time(&tmLocal, "%Y-%m-%dT%H:%M:%S");
    return oss.str();
}

std::string RunAudit::sanitizeToken(const std::string& raw) {
    std::string out;
    out.reserve(raw.size());
    for (unsigned char c : raw) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '_' || c == '-') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('_');
        }
    }
    if (out.empty()) {
        return "unknown";
    }
    return out;
}

std::string RunAudit::savePng(const cv::Mat& img, const std::string& fileName) const {
    if (!active_ || img.empty()) {
        return {};
    }
    std::error_code ec;
    std::filesystem::create_directories(outputDir_, ec);
    const auto fullPath = outputDir_ / fileName;
    if (cv::imwrite(fullPath.string(), img)) {
        return fullPath.generic_string();
    }
    return {};
}

void RunAudit::beginRun(const std::string& routineName,
                        const std::string& logicalDay,
                        const std::string& localTime) {
    routineName_ = routineName;
    logicalDay_ = logicalDay;
    localTime_ = localTime;
    startedAt_ = nowIsoTimestamp();
    finalized_ = false;
    lobbyEntryPath_.clear();
    lobbyExitPath_.clear();
    issues_.clear();
    ocrIssueIndex_.clear();
    ocrSnapshotsSaved_.clear();
    verifyFailSnapshotsSaved_.clear();
    unexpectedTransIndex_.clear();
    unexpectedTransSaved_.clear();
    emptyVisitIndex_.clear();
    emptyVisitSaved_.clear();
    nearMisses_.clear();
    nearMissIndex_.clear();
    totalNearMissPngs_ = 0;

    std::error_code ec;
    if (std::filesystem::exists(outputDir_, ec)) {
        std::filesystem::remove_all(outputDir_, ec);
    }
    std::filesystem::create_directories(outputDir_, ec);
    active_ = !ec;
    if (!active_) {
        Logger::instance().warn("RunAudit: nao foi possivel criar diretorio " + outputDir_.string());
    }
}

void RunAudit::recordOcrIssue(const std::string& kind,
                              const std::string& state,
                              int actionIdx,
                              const std::string& ocrText,
                              double conf,
                              double minConf,
                              const cv::Rect& roi,
                              const cv::Mat& frame) {
    if (!active_) {
        return;
    }

    const std::string key = kind + "|" + state + "|" + std::to_string(actionIdx);
    auto it = ocrIssueIndex_.find(key);
    std::size_t idx = 0;
    if (it == ocrIssueIndex_.end()) {
        IssueEntry entry;
        entry.kind = kind;
        entry.timestamp = nowIsoTimestamp();
        entry.state = state;
        entry.actionIdx = actionIdx;
        entry.ocrText = ocrText;
        entry.conf = conf;
        entry.minConf = minConf;
        entry.roi = roi;
        idx = issues_.size();
        issues_.push_back(std::move(entry));
        ocrIssueIndex_[key] = idx;
    } else {
        idx = it->second;
        issues_[idx].occurrences++;
        issues_[idx].ocrText = ocrText;
        issues_[idx].conf = conf;
    }

    int& savedCount = ocrSnapshotsSaved_[key];
    if (savedCount < kMaxOcrSnapshotsPerKey && !frame.empty()) {
        ++savedCount;
        const std::string prefix = "ocr_" + sanitizeToken(state) + "_a" +
                                   std::to_string(actionIdx) + "_" + std::to_string(savedCount);
        const std::string fullSaved = savePng(frame, prefix + ".png");
        if (!fullSaved.empty()) {
            issues_[idx].snapshots.push_back(fullSaved);
        }
        const cv::Rect bounds(0, 0, frame.cols, frame.rows);
        const cv::Rect safeRoi = roi & bounds;
        if (safeRoi.width > 0 && safeRoi.height > 0) {
            const std::string roiSaved = savePng(frame(safeRoi), prefix + "_roi.png");
            if (!roiSaved.empty()) {
                issues_[idx].snapshots.push_back(roiSaved);
            }
        }
    }
}

void RunAudit::recordVerifyRetry(const std::string& state,
                                 int actionIdx,
                                 int attempt,
                                 double diff,
                                 double minDiff) {
    if (!active_) {
        return;
    }
    IssueEntry entry;
    entry.kind = "verify_retry";
    entry.timestamp = nowIsoTimestamp();
    entry.state = state;
    entry.actionIdx = actionIdx;
    entry.attempt = attempt;
    entry.diff = diff;
    entry.minDiff = minDiff;
    issues_.push_back(std::move(entry));
}

void RunAudit::recordVerifyFailure(const std::string& state,
                                   int actionIdx,
                                   double diff,
                                   double minDiff,
                                   const cv::Mat& beforeFrame,
                                   const cv::Mat& afterFrame,
                                   const std::vector<cv::Mat>& recentFrames) {
    if (!active_) {
        return;
    }
    IssueEntry entry;
    entry.kind = "verify_failure";
    entry.timestamp = nowIsoTimestamp();
    entry.state = state;
    entry.actionIdx = actionIdx;
    entry.diff = diff;
    entry.minDiff = minDiff;

    const std::string key = state + "|" + std::to_string(actionIdx);
    int& savedCount = verifyFailSnapshotsSaved_[key];
    if (savedCount < kMaxVerifyFailSnapshotsPerKey) {
        ++savedCount;
        const std::string prefix = "verify_fail_" + sanitizeToken(state) + "_a" +
                                   std::to_string(actionIdx) + "_" + std::to_string(savedCount);
        if (!beforeFrame.empty()) {
            const std::string p = savePng(beforeFrame, prefix + "_before.png");
            if (!p.empty()) entry.snapshots.push_back(p);
        }
        if (!afterFrame.empty()) {
            const std::string p = savePng(afterFrame, prefix + "_after.png");
            if (!p.empty()) entry.snapshots.push_back(p);
        }
        const int count = static_cast<int>(recentFrames.size());
        const int start = std::max(0, count - kMaxRecentContextFrames);
        int ctxIdx = 1;
        for (int i = start; i < count; ++i) {
            if (!recentFrames[static_cast<std::size_t>(i)].empty()) {
                const std::string p = savePng(
                    recentFrames[static_cast<std::size_t>(i)],
                    prefix + "_ctx" + std::to_string(ctxIdx++) + ".png");
                if (!p.empty()) entry.snapshots.push_back(p);
            }
        }
    }

    issues_.push_back(std::move(entry));
}

void RunAudit::recordWaitStableTimeout(const std::string& state, int actionIdx, int maxWaitMs) {
    if (!active_) {
        return;
    }
    IssueEntry entry;
    entry.kind = "wait_stable_timeout";
    entry.timestamp = nowIsoTimestamp();
    entry.state = state;
    entry.actionIdx = actionIdx;
    entry.timeoutMs = maxWaitMs;
    issues_.push_back(std::move(entry));
}

void RunAudit::recordWaitUntilTimeout(const std::string& state,
                                      int actionIdx,
                                      const std::string& pattern,
                                      int timeoutMs) {
    if (!active_) {
        return;
    }
    IssueEntry entry;
    entry.kind = "wait_until_timeout";
    entry.timestamp = nowIsoTimestamp();
    entry.state = state;
    entry.actionIdx = actionIdx;
    entry.pattern = pattern;
    entry.timeoutMs = timeoutMs;
    issues_.push_back(std::move(entry));
}

void RunAudit::recordAnomalyHalt(const std::string& reason,
                                 const std::string& lastKnownState,
                                 const std::string& lastAction,
                                 const std::string& navTrail,
                                 const std::string& anomalyImagePath,
                                 const std::string& crashDumpDir) {
    if (!active_) {
        return;
    }
    IssueEntry entry;
    entry.kind = "anomaly_halt";
    entry.timestamp = nowIsoTimestamp();
    entry.reason = reason;
    entry.lastKnownState = lastKnownState;
    entry.lastAction = lastAction;
    entry.navTrail = navTrail;
    entry.anomalyImagePath = anomalyImagePath;
    entry.crashDumpDir = crashDumpDir;
    issues_.push_back(std::move(entry));
}

void RunAudit::recordWatchdog(const std::string& reason,
                              const std::string& lastKnownState,
                              const std::string& lastAction,
                              const std::string& navTrail,
                              const std::string& crashDumpDir) {
    if (!active_) {
        return;
    }
    IssueEntry entry;
    entry.kind = "watchdog";
    entry.timestamp = nowIsoTimestamp();
    entry.reason = reason;
    entry.lastKnownState = lastKnownState;
    entry.lastAction = lastAction;
    entry.navTrail = navTrail;
    entry.crashDumpDir = crashDumpDir;
    issues_.push_back(std::move(entry));
}

void RunAudit::recordUnexpectedTransition(const std::string& sourceState,
                                          int actionIdx,
                                          const std::string& actionLabel,
                                          const std::vector<std::string>& expectedStates,
                                          const std::string& actualState,
                                          const std::vector<cv::Mat>& preFrames,
                                          const cv::Mat& postFrame) {
    if (!active_) {
        return;
    }
    const std::string key = sourceState + "|" + std::to_string(actionIdx) + "|" + actualState;
    auto it = unexpectedTransIndex_.find(key);
    std::size_t idx = 0;
    if (it == unexpectedTransIndex_.end()) {
        IssueEntry entry;
        entry.kind = "unexpected_transition";
        entry.timestamp = nowIsoTimestamp();
        entry.state = sourceState;
        entry.actionIdx = actionIdx;
        entry.actionLabel = actionLabel;
        entry.expectedStates = expectedStates;
        entry.actualState = actualState;
        idx = issues_.size();
        issues_.push_back(std::move(entry));
        unexpectedTransIndex_[key] = idx;
    } else {
        idx = it->second;
        issues_[idx].occurrences++;
    }

    int& savedCount = unexpectedTransSaved_[key];
    if (savedCount < kMaxUnexpectedTransSnapshotsPerKey) {
        ++savedCount;
        const std::string prefix = "trans_" + sanitizeToken(sourceState) + "_a" +
                                   std::to_string(actionIdx) + "_to_" + sanitizeToken(actualState) +
                                   "_" + std::to_string(savedCount);
        const int count = static_cast<int>(preFrames.size());
        const int start = std::max(0, count - 5);
        int preIdx = 1;
        for (int i = start; i < count; ++i) {
            const std::string p = savePng(preFrames[static_cast<std::size_t>(i)],
                                          prefix + "_pre" + std::to_string(preIdx++) + ".png");
            if (!p.empty()) issues_[idx].preSnapshots.push_back(p);
        }
        if (!postFrame.empty()) {
            const std::string p = savePng(postFrame, prefix + "_post.png");
            if (!p.empty()) issues_[idx].postSnapshot = p;
        }
    }
}

void RunAudit::recordEmptyVisitAfterAlert(const std::string& originState,
                                          int originActionIdx,
                                          const std::string& originActionLabel,
                                          const std::string& targetState,
                                          const std::vector<cv::Mat>& preFrames,
                                          const cv::Mat& entryFrame,
                                          const cv::Mat& exitFrame) {
    if (!active_) {
        return;
    }
    const std::string key = originState + "|" + std::to_string(originActionIdx) + "|" + targetState;
    auto it = emptyVisitIndex_.find(key);
    std::size_t idx = 0;
    if (it == emptyVisitIndex_.end()) {
        IssueEntry entry;
        entry.kind = "empty_visit_after_alert";
        entry.timestamp = nowIsoTimestamp();
        entry.state = originState;
        entry.actionIdx = originActionIdx;
        entry.actionLabel = originActionLabel;
        entry.targetState = targetState;
        idx = issues_.size();
        issues_.push_back(std::move(entry));
        emptyVisitIndex_[key] = idx;
    } else {
        idx = it->second;
        issues_[idx].occurrences++;
    }

    int& savedCount = emptyVisitSaved_[key];
    if (savedCount < kMaxEmptyVisitSnapshotsPerKey) {
        ++savedCount;
        const std::string prefix = "empty_" + sanitizeToken(originState) + "_a" +
                                   std::to_string(originActionIdx) + "_in_" + sanitizeToken(targetState) +
                                   "_" + std::to_string(savedCount);
        const int count = static_cast<int>(preFrames.size());
        const int start = std::max(0, count - 3);
        int preIdx = 1;
        for (int i = start; i < count; ++i) {
            const std::string p = savePng(preFrames[static_cast<std::size_t>(i)],
                                          prefix + "_pre" + std::to_string(preIdx++) + ".png");
            if (!p.empty()) issues_[idx].preSnapshots.push_back(p);
        }
        if (!entryFrame.empty()) {
            const std::string p = savePng(entryFrame, prefix + "_entry.png");
            if (!p.empty()) issues_[idx].entrySnapshot = p;
        }
        if (!exitFrame.empty()) {
            const std::string p = savePng(exitFrame, prefix + "_exit.png");
            if (!p.empty()) issues_[idx].exitSnapshot = p;
        }
    }
}

void RunAudit::recordNearMiss(const std::string& state,
                              int actionIdx,
                              const std::string& tpl,
                              double conf,
                              double threshold,
                              const cv::Mat& frame) {
    if (!active_ || tpl.empty() || tpl == "@red_alert") {
        return;
    }
    if (conf < (threshold - 0.05) || conf <= 0.50 || conf >= threshold) {
        return;
    }

    const std::string key = state + "|" + std::to_string(actionIdx) + "|" + tpl;
    auto it = nearMissIndex_.find(key);
    if (it == nearMissIndex_.end()) {
        NearMissEntry entry;
        entry.state = state;
        entry.actionIdx = actionIdx;
        entry.tpl = tpl;
        entry.peakConf = conf;
        entry.threshold = threshold;
        entry.occurrences = 1;
        if (totalNearMissPngs_ < kMaxNearMissPngsGlobal && !frame.empty()) {
            const std::string fname = "near_miss_" + sanitizeToken(state) + "_a" +
                                      std::to_string(actionIdx) + "_" +
                                      std::to_string(totalNearMissPngs_ + 1) + ".png";
            const std::string saved = savePng(frame, fname);
            if (!saved.empty()) {
                entry.snapshot = saved;
                ++totalNearMissPngs_;
            }
        }
        nearMissIndex_[key] = nearMisses_.size();
        nearMisses_.push_back(std::move(entry));
    } else {
        auto& existing = nearMisses_[it->second];
        existing.occurrences++;
        if (conf > existing.peakConf) {
            existing.peakConf = conf;
        }
    }
}

void RunAudit::recordLobbyEntry(const cv::Mat& frame) {
    if (!active_ || !lobbyEntryPath_.empty() || frame.empty()) {
        return;
    }
    lobbyEntryPath_ = savePng(frame, "lobby_entry.png");
}

void RunAudit::recordLobbyExit(const cv::Mat& frame) {
    if (!active_ || frame.empty()) {
        return;
    }
    lobbyExitPath_ = savePng(frame, "lobby_exit.png");
}

bool RunAudit::finalize(const FinalizeSummary& summary) {
    if (!active_ || finalized_) {
        return false;
    }
    finalized_ = true;

    const bool hasIssues = (summary.endReason != "Success") ||
                           (summary.verifyFailures > 0) ||
                           (summary.ocrLowConfSkips > 0) ||
                           (summary.unexpectedTransitions > 0) ||
                           (summary.emptyVisitsAfterAlert > 0) ||
                           (summary.waitUntilTimeouts > 0);

    nlohmann::json topStatesJson = nlohmann::json::array();
    for (const auto& ts : summary.topStates) {
        topStatesJson.push_back({
            {"state_id", ts.stateId},
            {"total_sec", ts.totalSec},
            {"pct", ts.pct},
            {"visits", ts.visits},
            {"actions", ts.actions}
        });
    }

    nlohmann::json issuesJson = nlohmann::json::array();
    for (const auto& is : issues_) {
        nlohmann::json obj = {
            {"kind", is.kind},
            {"timestamp", is.timestamp}
        };
        if (!is.state.empty()) obj["state"] = is.state;
        if (is.actionIdx >= 0) obj["action_idx"] = is.actionIdx;
        if (is.occurrences > 1) obj["occurrences"] = is.occurrences;

        if (is.kind == "ocr_low_conf" || is.kind == "ocr_empty" || is.kind == "ocr_parse_fail") {
            obj["ocr_text"] = is.ocrText;
            obj["conf"] = is.conf;
            obj["min_conf"] = is.minConf;
            obj["roi"] = {is.roi.x, is.roi.y, is.roi.width, is.roi.height};
        } else if (is.kind == "verify_retry") {
            obj["attempt"] = is.attempt;
            obj["diff"] = is.diff;
            obj["min_diff"] = is.minDiff;
        } else if (is.kind == "verify_failure") {
            obj["diff"] = is.diff;
            obj["min_diff"] = is.minDiff;
        } else if (is.kind == "wait_stable_timeout") {
            obj["max_wait_ms"] = is.timeoutMs;
        } else if (is.kind == "wait_until_timeout") {
            obj["pattern"] = is.pattern;
            obj["timeout_ms"] = is.timeoutMs;
        } else if (is.kind == "anomaly_halt" || is.kind == "watchdog") {
            obj["reason"] = is.reason;
            obj["last_known_state"] = is.lastKnownState;
            obj["last_action"] = is.lastAction;
            obj["nav_trail"] = is.navTrail;
            if (!is.anomalyImagePath.empty()) obj["anomaly_image"] = is.anomalyImagePath;
            if (!is.crashDumpDir.empty()) obj["crash_dump_dir"] = is.crashDumpDir;
        } else if (is.kind == "unexpected_transition") {
            obj.erase("state");
            obj["source_state"] = is.state;
            obj["action_label"] = is.actionLabel;
            obj["expected_states"] = is.expectedStates;
            obj["actual_state"] = is.actualState;
            obj["occurrences"] = is.occurrences;
            obj["pre_snapshots"] = is.preSnapshots;
            obj["post_snapshot"] = is.postSnapshot;
        } else if (is.kind == "empty_visit_after_alert") {
            obj.erase("state");
            obj.erase("action_idx");
            obj["origin_state"] = is.state;
            obj["origin_action_idx"] = is.actionIdx;
            obj["origin_action_label"] = is.actionLabel;
            obj["target_state"] = is.targetState;
            obj["occurrences"] = is.occurrences;
            obj["pre_snapshots"] = is.preSnapshots;
            obj["entry_snapshot"] = is.entrySnapshot;
            obj["exit_snapshot"] = is.exitSnapshot;
        }
        if (!is.snapshots.empty()) {
            obj["snapshots"] = is.snapshots;
        }
        issuesJson.push_back(std::move(obj));
    }

    nlohmann::json nearMissesJson = nlohmann::json::array();
    for (const auto& nm : nearMisses_) {
        nlohmann::json obj = {
            {"state", nm.state},
            {"action_idx", nm.actionIdx},
            {"template", nm.tpl},
            {"peak_conf", nm.peakConf},
            {"threshold", nm.threshold},
            {"occurrences", nm.occurrences}
        };
        if (!nm.snapshot.empty()) {
            obj["snapshot"] = nm.snapshot;
        }
        nearMissesJson.push_back(std::move(obj));
    }

    nlohmann::json root = {
        {"routine_name", routineName_},
        {"started_at", startedAt_},
        {"finished_at", nowIsoTimestamp()},
        {"duration_sec", summary.durationSec},
        {"end_reason", summary.endReason},
        {"logical_day", logicalDay_},
        {"local_time", localTime_},
        {"summary", {
            {"iterations", summary.iterations},
            {"total_actions", summary.totalActions},
            {"fast_path_hits", summary.fastPathHits},
            {"full_scan_fallbacks", summary.fullScanFallbacks},
            {"verify_retries", summary.verifyRetries},
            {"verify_failures", summary.verifyFailures},
            {"ocr_low_conf_skips", summary.ocrLowConfSkips},
            {"unexpected_transitions", summary.unexpectedTransitions},
            {"empty_visits_after_alert", summary.emptyVisitsAfterAlert},
            {"near_miss_count", static_cast<int>(nearMisses_.size())},
            {"wait_stable_timeouts", summary.waitStableTimeouts},
            {"wait_until_timeouts", summary.waitUntilTimeouts},
            {"has_issues", hasIssues}
        }},
        {"top_states", std::move(topStatesJson)},
        {"lobby_snapshots", {
            {"lobby_entry", lobbyEntryPath_},
            {"lobby_exit", lobbyExitPath_}
        }},
        {"issues", std::move(issuesJson)},
        {"near_misses", std::move(nearMissesJson)}
    };

    const auto jsonPath = outputDir_ / "run_audit.json";
    std::ofstream out(jsonPath, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
        Logger::instance().warn("RunAudit: falha ao gravar " + jsonPath.string());
        return false;
    }
    out << root.dump(2, ' ', false, nlohmann::json::error_handler_t::replace) << '\n';
    return out.good();
}

} // namespace tgbot
