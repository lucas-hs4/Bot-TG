#pragma once

#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

#include <opencv2/core/mat.hpp>
#include <opencv2/core/types.hpp>

namespace tgbot {

class RunAudit {
public:
    struct TopStateEntry {
        std::string stateId;
        double totalSec = 0.0;
        double pct = 0.0;
        int visits = 0;
        int actions = 0;
    };

    struct FinalizeSummary {
        std::string endReason;
        double durationSec = 0.0;
        int iterations = 0;
        int totalActions = 0;
        int fastPathHits = 0;
        int fullScanFallbacks = 0;
        int verifyRetries = 0;
        int verifyFailures = 0;
        int ocrLowConfSkips = 0;
        int unexpectedTransitions = 0;
        int emptyVisitsAfterAlert = 0;
        int waitStableTimeouts = 0;
        int waitUntilTimeouts = 0;
        std::vector<TopStateEntry> topStates;
    };

    explicit RunAudit(std::filesystem::path outputDir = "debug/last_run");

    void beginRun(const std::string& routineName,
                  const std::string& logicalDay,
                  const std::string& localTime);

    void recordOcrIssue(const std::string& kind,
                        const std::string& state,
                        int actionIdx,
                        const std::string& ocrText,
                        double conf,
                        double minConf,
                        const cv::Rect& roi,
                        const cv::Mat& frame);

    void recordVerifyRetry(const std::string& state,
                           int actionIdx,
                           int attempt,
                           double diff,
                           double minDiff);

    void recordVerifyFailure(const std::string& state,
                             int actionIdx,
                             double diff,
                             double minDiff,
                             const cv::Mat& beforeFrame,
                             const cv::Mat& afterFrame,
                             const std::vector<cv::Mat>& recentFrames);

    void recordWaitStableTimeout(const std::string& state, int actionIdx, int maxWaitMs);
    void recordWaitUntilTimeout(const std::string& state,
                                int actionIdx,
                                const std::string& pattern,
                                int timeoutMs);

    void recordAnomalyHalt(const std::string& reason,
                           const std::string& lastKnownState,
                           const std::string& lastAction,
                           const std::string& navTrail,
                           const std::string& anomalyImagePath,
                           const std::string& crashDumpDir);

    void recordWatchdog(const std::string& reason,
                        const std::string& lastKnownState,
                        const std::string& lastAction,
                        const std::string& navTrail,
                        const std::string& crashDumpDir);

    void recordUnexpectedTransition(const std::string& sourceState,
                                    int actionIdx,
                                    const std::string& actionLabel,
                                    const std::vector<std::string>& expectedStates,
                                    const std::string& actualState,
                                    const std::vector<cv::Mat>& preFrames,
                                    const cv::Mat& postFrame);

    void recordEmptyVisitAfterAlert(const std::string& originState,
                                    int originActionIdx,
                                    const std::string& originActionLabel,
                                    const std::string& targetState,
                                    const std::vector<cv::Mat>& preFrames,
                                    const cv::Mat& entryFrame,
                                    const cv::Mat& exitFrame);

    void recordNearMiss(const std::string& state,
                        int actionIdx,
                        const std::string& tpl,
                        double conf,
                        double threshold,
                        const cv::Mat& frame);

    void recordLobbyEntry(const cv::Mat& frame);
    void recordLobbyExit(const cv::Mat& frame);

    bool finalize(const FinalizeSummary& summary);

    const std::filesystem::path& outputDir() const noexcept { return outputDir_; }
    bool isActive() const noexcept { return active_; }

private:
    struct IssueEntry {
        std::string kind;
        std::string timestamp;
        std::string state;
        int actionIdx = -1;
        int occurrences = 1;
        std::string ocrText;
        double conf = 0.0;
        double minConf = 0.0;
        cv::Rect roi;
        int attempt = 0;
        double diff = 0.0;
        double minDiff = 0.0;
        int timeoutMs = 0;
        std::string pattern;
        std::string reason;
        std::string lastKnownState;
        std::string lastAction;
        std::string navTrail;
        std::string anomalyImagePath;
        std::string crashDumpDir;
        std::string actionLabel;
        std::vector<std::string> expectedStates;
        std::string actualState;
        std::string targetState;
        std::vector<std::string> preSnapshots;
        std::string postSnapshot;
        std::string entrySnapshot;
        std::string exitSnapshot;
        std::vector<std::string> snapshots;
    };

    struct NearMissEntry {
        std::string state;
        int actionIdx = -1;
        std::string tpl;
        double peakConf = 0.0;
        double threshold = 0.0;
        int occurrences = 1;
        std::string snapshot;
    };

    static std::string nowIsoTimestamp();
    static std::string sanitizeToken(const std::string& raw);
    std::string savePng(const cv::Mat& img, const std::string& fileName) const;

    std::filesystem::path outputDir_;
    bool active_ = false;
    bool finalized_ = false;

    std::string routineName_;
    std::string logicalDay_;
    std::string localTime_;
    std::string startedAt_;

    std::string lobbyEntryPath_;
    std::string lobbyExitPath_;

    std::vector<IssueEntry> issues_;
    std::unordered_map<std::string, std::size_t> ocrIssueIndex_;
    std::unordered_map<std::string, int> ocrSnapshotsSaved_;
    std::unordered_map<std::string, int> verifyFailSnapshotsSaved_;
    std::unordered_map<std::string, std::size_t> unexpectedTransIndex_;
    std::unordered_map<std::string, int> unexpectedTransSaved_;
    std::unordered_map<std::string, std::size_t> emptyVisitIndex_;
    std::unordered_map<std::string, int> emptyVisitSaved_;

    std::vector<NearMissEntry> nearMisses_;
    std::unordered_map<std::string, std::size_t> nearMissIndex_;
    int totalNearMissPngs_ = 0;
};

} // namespace tgbot
