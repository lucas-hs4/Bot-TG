#pragma once

#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>

namespace tgbot {

class StatusTracker {
public:
    StatusTracker(std::string endpointUrl,
                  std::string token,
                  int heartbeatSec = 5);
    ~StatusTracker();

    StatusTracker(const StatusTracker&) = delete;
    StatusTracker& operator=(const StatusTracker&) = delete;

    bool isEnabled() const noexcept { return enabled_; }

    void onRunStarted(const std::string& routineName, const std::string& logicalDay);
    void onStateChanged(const std::string& stateId,
                        const std::string& displayName,
                        const std::string& navTrail,
                        int iterations,
                        int totalActions);
    void onActionExecuted(const std::string& stateId,
                          const std::string& displayName,
                          const std::string& actionLabel,
                          const std::string& navTrail,
                          int iterations,
                          int totalActions);
    void tickHeartbeat(const std::string& navTrail, int iterations, int totalActions);
    void onAnomalyHalt(const std::string& reason,
                       const std::string& stateId,
                       const std::string& displayName,
                       const std::string& navTrail,
                       bool navDimmed,
                       double navLuma,
                       const std::string& lastAction,
                       const std::string& anomalyImage);
    void onRunFinished(const std::string& endReason,
                       double durationSec,
                       int iterations,
                       int totalActions,
                       double fastPathPct,
                       int verifyRetries,
                       int verifyFailures,
                       int waitStableTimeouts,
                       int waitUntilTimeouts);

    void shutdown();

private:
    struct QueuedEvent {
        std::string jsonBody;
        bool critical = false;
    };

    struct ParsedUrl {
        std::wstring host;
        std::wstring path;
        unsigned short port = 80;
        bool isHttps = false;
    };

    void enqueue(std::string jsonBody, bool critical);
    void workerLoop();
    bool sendPost(void* hSession, const std::string& jsonBody);
    double elapsedSec() const;
    void logWarnRateLimited(const std::string& msg);

    bool enabled_ = false;
    ParsedUrl parsedUrl_;
    std::wstring tokenHeader_;
    int heartbeatSec_ = 5;

    std::string runId_;
    std::string routineName_;
    std::string logicalDay_;
    std::chrono::steady_clock::time_point runStartedAt_;
    std::chrono::steady_clock::time_point lastHeartbeatAt_;

    std::string currentStateId_;
    std::string currentDisplayName_;
    std::string lastActionLabel_;
    int lastActionCount_ = 0;
    std::string lastActivity_;
    std::unordered_map<std::string, int> stepCounters_;

    std::mutex queueMutex_;
    std::condition_variable queueCv_;
    std::deque<QueuedEvent> queue_;
    bool shuttingDown_ = false;
    std::chrono::steady_clock::time_point shutdownDeadline_;
    std::jthread worker_;

    bool hasLoggedError_ = false;
    std::chrono::steady_clock::time_point lastErrorLogAt_;
};

}
