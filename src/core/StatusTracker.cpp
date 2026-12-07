#include "core/StatusTracker.hpp"

#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <ctime>
#include <iomanip>
#include <sstream>

#include <nlohmann/json.hpp>

#include "core/Logger.hpp"

namespace tgbot {

namespace {

class UniqueHInternet {
public:
    UniqueHInternet() = default;
    explicit UniqueHInternet(HINTERNET h) noexcept : handle_(h) {}
    ~UniqueHInternet() { reset(); }

    UniqueHInternet(const UniqueHInternet&) = delete;
    UniqueHInternet& operator=(const UniqueHInternet&) = delete;

    UniqueHInternet(UniqueHInternet&& other) noexcept : handle_(other.handle_) {
        other.handle_ = nullptr;
    }
    UniqueHInternet& operator=(UniqueHInternet&& other) noexcept {
        if (this != &other) {
            reset();
            handle_ = other.handle_;
            other.handle_ = nullptr;
        }
        return *this;
    }

    HINTERNET get() const noexcept { return handle_; }
    explicit operator bool() const noexcept { return handle_ != nullptr; }

    void reset(HINTERNET h = nullptr) noexcept {
        if (handle_ != nullptr) {
            WinHttpCloseHandle(handle_);
        }
        handle_ = h;
    }

private:
    HINTERNET handle_ = nullptr;
};

std::wstring utf8ToWide(const std::string& utf8) {
    if (utf8.empty()) {
        return {};
    }
    const int needed = MultiByteToWideChar(
        CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (needed <= 0) {
        return {};
    }
    std::wstring wide(static_cast<std::size_t>(needed), L'\0');
    MultiByteToWideChar(
        CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), wide.data(), needed);
    return wide;
}

std::string formatIsoTimestamp() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t t = std::chrono::system_clock::to_time_t(now);
    std::tm tmBuf{};
    localtime_s(&tmBuf, &t);
    std::ostringstream oss;
    oss << std::put_time(&tmBuf, "%Y-%m-%dT%H:%M:%S");
    return oss.str();
}

std::string makeRunId() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t t = std::chrono::system_clock::to_time_t(now);
    std::tm tmBuf{};
    localtime_s(&tmBuf, &t);
    std::ostringstream oss;
    oss << std::put_time(&tmBuf, "%Y%m%d_%H%M%S");
    return oss.str();
}

std::string dumpJsonSafe(const nlohmann::json& j) {
    return j.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
}

constexpr std::size_t kMaxQueueSize = 64;

}

StatusTracker::StatusTracker(std::string endpointUrl, std::string token, int heartbeatSec)
    : heartbeatSec_(std::max(1, heartbeatSec)),
      runId_(makeRunId()),
      runStartedAt_(std::chrono::steady_clock::now()),
      lastHeartbeatAt_(runStartedAt_) {
    if (endpointUrl.empty()) {
        return;
    }

    const std::wstring wideUrl = utf8ToWide(endpointUrl);
    if (wideUrl.empty()) {
        Logger::instance().warn("StatusTracker: telemetry_url invalida (UTF-8).");
        return;
    }

    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    uc.dwHostNameLength = static_cast<DWORD>(-1);
    uc.dwUrlPathLength = static_cast<DWORD>(-1);
    uc.dwExtraInfoLength = static_cast<DWORD>(-1);

    if (!WinHttpCrackUrl(wideUrl.c_str(), static_cast<DWORD>(wideUrl.size()), 0, &uc)) {
        Logger::instance().warn("StatusTracker: falha ao interpretar telemetry_url: " + endpointUrl);
        return;
    }
    if (uc.nScheme != INTERNET_SCHEME_HTTP && uc.nScheme != INTERNET_SCHEME_HTTPS) {
        Logger::instance().warn("StatusTracker: esquema nao suportado em telemetry_url (use http/https).");
        return;
    }

    parsedUrl_.isHttps = (uc.nScheme == INTERNET_SCHEME_HTTPS);
    parsedUrl_.port = uc.nPort;
    parsedUrl_.host.assign(uc.lpszHostName, uc.dwHostNameLength);
    parsedUrl_.path.assign(uc.lpszUrlPath, uc.dwUrlPathLength);
    if (uc.dwExtraInfoLength > 0 && uc.lpszExtraInfo != nullptr) {
        parsedUrl_.path.append(uc.lpszExtraInfo, uc.dwExtraInfoLength);
    }
    if (parsedUrl_.path.empty()) {
        parsedUrl_.path = L"/";
    }

    if (!token.empty()) {
        tokenHeader_ = L"X-Telemetry-Token: " + utf8ToWide(token) + L"\r\n";
    }

    enabled_ = true;
    worker_ = std::jthread([this]() { workerLoop(); });
    Logger::instance().info("StatusTracker: telemetria ativa (" + endpointUrl +
                            ", heartbeat=" + std::to_string(heartbeatSec_) + "s).");
}

StatusTracker::~StatusTracker() {
    shutdown();
}

double StatusTracker::elapsedSec() const {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - runStartedAt_).count();
}

void StatusTracker::enqueue(std::string jsonBody, bool critical) {
    if (!enabled_) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(queueMutex_);
        if (shuttingDown_) {
            return;
        }
        if (queue_.size() >= kMaxQueueSize) {
            auto it = std::find_if(queue_.begin(), queue_.end(), [](const QueuedEvent& e) {
                return !e.critical;
            });
            if (it != queue_.end()) {
                queue_.erase(it);
            } else if (!critical) {
                return;
            }
        }
        queue_.push_back(QueuedEvent{std::move(jsonBody), critical});
    }
    queueCv_.notify_one();
}

void StatusTracker::onRunStarted(const std::string& routineName, const std::string& logicalDay) {
    if (!enabled_) {
        return;
    }
    routineName_ = routineName;
    logicalDay_ = logicalDay;
    runStartedAt_ = std::chrono::steady_clock::now();
    lastHeartbeatAt_ = runStartedAt_;
    stepCounters_.clear();

    nlohmann::json j = {
        {"event", "run_started"},
        {"run_id", runId_},
        {"timestamp", formatIsoTimestamp()},
        {"routine", routineName_},
        {"logical_day", logicalDay_},
        {"elapsed_sec", 0.0}
    };
    enqueue(dumpJsonSafe(j), true);
}

void StatusTracker::onStateChanged(const std::string& stateId,
                                   const std::string& displayName,
                                   const std::string& navTrail,
                                   int iterations,
                                   int totalActions) {
    if (!enabled_) {
        return;
    }
    const std::string effectiveName = !displayName.empty() ? displayName : stateId;
    if (effectiveName == currentDisplayName_) {
        currentStateId_ = stateId;
        return;
    }

    currentStateId_ = stateId;
    currentDisplayName_ = effectiveName;
    lastActionLabel_.clear();
    lastActionCount_ = 0;
    lastActivity_ = effectiveName;
    lastHeartbeatAt_ = std::chrono::steady_clock::now();

    nlohmann::json j = {
        {"event", "progress"},
        {"run_id", runId_},
        {"timestamp", formatIsoTimestamp()},
        {"routine", routineName_},
        {"logical_day", logicalDay_},
        {"elapsed_sec", elapsedSec()},
        {"state_id", currentStateId_},
        {"display_name", currentDisplayName_},
        {"action_label", ""},
        {"action_count", 0},
        {"activity", lastActivity_},
        {"nav_trail", navTrail},
        {"iterations", iterations},
        {"total_actions", totalActions}
    };
    enqueue(dumpJsonSafe(j), false);
}

void StatusTracker::onActionExecuted(const std::string& stateId,
                                     const std::string& displayName,
                                     const std::string& actionLabel,
                                     const std::string& navTrail,
                                     int iterations,
                                     int totalActions) {
    if (!enabled_ || actionLabel.empty()) {
        return;
    }
    const std::string effectiveName = !displayName.empty() ? displayName
        : (!currentDisplayName_.empty() ? currentDisplayName_ : stateId);
    const std::string key = effectiveName + "|" + actionLabel;
    const int count = ++stepCounters_[key];

    currentStateId_ = stateId;
    currentDisplayName_ = effectiveName;
    lastActionLabel_ = actionLabel;
    lastActionCount_ = count;
    lastActivity_ = effectiveName + " — " + actionLabel + " #" + std::to_string(count);
    lastHeartbeatAt_ = std::chrono::steady_clock::now();

    nlohmann::json j = {
        {"event", "progress"},
        {"run_id", runId_},
        {"timestamp", formatIsoTimestamp()},
        {"routine", routineName_},
        {"logical_day", logicalDay_},
        {"elapsed_sec", elapsedSec()},
        {"state_id", currentStateId_},
        {"display_name", currentDisplayName_},
        {"action_label", lastActionLabel_},
        {"action_count", lastActionCount_},
        {"activity", lastActivity_},
        {"nav_trail", navTrail},
        {"iterations", iterations},
        {"total_actions", totalActions}
    };
    enqueue(dumpJsonSafe(j), false);
}

void StatusTracker::tickHeartbeat(const std::string& navTrail, int iterations, int totalActions) {
    if (!enabled_) {
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    const auto sinceSec = std::chrono::duration_cast<std::chrono::seconds>(now - lastHeartbeatAt_).count();
    if (sinceSec < heartbeatSec_) {
        return;
    }
    lastHeartbeatAt_ = now;

    nlohmann::json j = {
        {"event", "heartbeat"},
        {"run_id", runId_},
        {"timestamp", formatIsoTimestamp()},
        {"routine", routineName_},
        {"logical_day", logicalDay_},
        {"elapsed_sec", elapsedSec()},
        {"state_id", currentStateId_},
        {"display_name", currentDisplayName_},
        {"action_label", lastActionLabel_},
        {"action_count", lastActionCount_},
        {"activity", lastActivity_},
        {"nav_trail", navTrail},
        {"iterations", iterations},
        {"total_actions", totalActions}
    };
    enqueue(dumpJsonSafe(j), false);
}

void StatusTracker::onAnomalyHalt(const std::string& reason,
                                  const std::string& stateId,
                                  const std::string& displayName,
                                  const std::string& navTrail,
                                  bool navDimmed,
                                  double navLuma,
                                  const std::string& lastAction,
                                  const std::string& anomalyImage) {
    if (!enabled_) {
        return;
    }
    const std::string effectiveName = !displayName.empty() ? displayName
        : (!currentDisplayName_.empty() ? currentDisplayName_ : stateId);

    nlohmann::json j = {
        {"event", "anomaly_halt"},
        {"run_id", runId_},
        {"timestamp", formatIsoTimestamp()},
        {"routine", routineName_},
        {"logical_day", logicalDay_},
        {"elapsed_sec", elapsedSec()},
        {"reason", reason},
        {"state_id", stateId},
        {"display_name", effectiveName},
        {"nav_trail", navTrail},
        {"nav_dimmed", navDimmed},
        {"nav_luma", navLuma},
        {"last_action", lastAction},
        {"anomaly_image", anomalyImage}
    };
    enqueue(dumpJsonSafe(j), true);
}

void StatusTracker::onRunFinished(const std::string& endReason,
                                  double durationSec,
                                  int iterations,
                                  int totalActions,
                                  double fastPathPct,
                                  int verifyRetries,
                                  int verifyFailures,
                                  int waitStableTimeouts,
                                  int waitUntilTimeouts) {
    if (!enabled_) {
        return;
    }

    nlohmann::json j = {
        {"event", "run_finished"},
        {"run_id", runId_},
        {"timestamp", formatIsoTimestamp()},
        {"routine", routineName_},
        {"logical_day", logicalDay_},
        {"elapsed_sec", durationSec},
        {"end_reason", endReason},
        {"duration_sec", durationSec},
        {"iterations", iterations},
        {"total_actions", totalActions},
        {"fast_path_pct", fastPathPct},
        {"verify_retries", verifyRetries},
        {"verify_failures", verifyFailures},
        {"wait_stable_timeouts", waitStableTimeouts},
        {"wait_until_timeouts", waitUntilTimeouts}
    };
    enqueue(dumpJsonSafe(j), true);
}

void StatusTracker::shutdown() {
    if (!enabled_) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(queueMutex_);
        if (shuttingDown_) {
            return;
        }
        shuttingDown_ = true;
        shutdownDeadline_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(2000);
        // Descarta eventos nao-criticos pendentes para drenar apenas os criticos
        for (auto it = queue_.begin(); it != queue_.end();) {
            if (!it->critical) {
                it = queue_.erase(it);
            } else {
                ++it;
            }
        }
    }
    queueCv_.notify_all();
    if (worker_.joinable()) {
        worker_.join();
    }
    enabled_ = false;
}

void StatusTracker::logWarnRateLimited(const std::string& msg) {
    const auto now = std::chrono::steady_clock::now();
    if (!hasLoggedError_ ||
        std::chrono::duration_cast<std::chrono::seconds>(now - lastErrorLogAt_).count() >= 60) {
        hasLoggedError_ = true;
        lastErrorLogAt_ = now;
        Logger::instance().warn("StatusTracker: " + msg);
    }
}

bool StatusTracker::sendPost(void* hSessionRaw, const std::string& jsonBody) {
    HINTERNET hSession = static_cast<HINTERNET>(hSessionRaw);
    if (hSession == nullptr) {
        return false;
    }

    UniqueHInternet hConnect(WinHttpConnect(hSession, parsedUrl_.host.c_str(), parsedUrl_.port, 0));
    if (!hConnect) {
        logWarnRateLimited("WinHttpConnect falhou (err=" + std::to_string(GetLastError()) + ").");
        return false;
    }

    const DWORD flags = parsedUrl_.isHttps ? WINHTTP_FLAG_SECURE : 0;
    UniqueHInternet hRequest(WinHttpOpenRequest(
        hConnect.get(), L"POST", parsedUrl_.path.c_str(),
        nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags));
    if (!hRequest) {
        logWarnRateLimited("WinHttpOpenRequest falhou (err=" + std::to_string(GetLastError()) + ").");
        return false;
    }

    std::wstring headers = L"Content-Type: application/json; charset=utf-8\r\n";
    if (!tokenHeader_.empty()) {
        headers += tokenHeader_;
    }

    const BOOL sent = WinHttpSendRequest(
        hRequest.get(),
        headers.c_str(),
        static_cast<DWORD>(headers.size()),
        const_cast<char*>(jsonBody.data()),
        static_cast<DWORD>(jsonBody.size()),
        static_cast<DWORD>(jsonBody.size()),
        0);
    if (!sent) {
        logWarnRateLimited("WinHttpSendRequest falhou (err=" + std::to_string(GetLastError()) + ").");
        return false;
    }

    if (!WinHttpReceiveResponse(hRequest.get(), nullptr)) {
        logWarnRateLimited("WinHttpReceiveResponse falhou (err=" + std::to_string(GetLastError()) + ").");
        return false;
    }

    DWORD statusCode = 0;
    DWORD statusSize = sizeof(statusCode);
    if (WinHttpQueryHeaders(hRequest.get(),
                            WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX,
                            &statusCode, &statusSize, WINHTTP_NO_HEADER_INDEX)) {
        if (statusCode < 200 || statusCode >= 300) {
            logWarnRateLimited("HTTP status inesperado: " + std::to_string(statusCode));
            return false;
        }
    }
    return true;
}

void StatusTracker::workerLoop() {
    UniqueHInternet hSession(WinHttpOpen(
        L"tgbot-telemetry/1.0",
        WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS,
        0));
    if (!hSession) {
        logWarnRateLimited("WinHttpOpen falhou (err=" + std::to_string(GetLastError()) + ").");
        return;
    }
    WinHttpSetTimeouts(hSession.get(), 1000, 1500, 1500, 1500);

    while (true) {
        QueuedEvent ev;
        {
            std::unique_lock<std::mutex> lock(queueMutex_);
            queueCv_.wait(lock, [this]() { return shuttingDown_ || !queue_.empty(); });

            if (shuttingDown_) {
                if (queue_.empty() || std::chrono::steady_clock::now() >= shutdownDeadline_) {
                    break;
                }
            }

            if (queue_.empty()) {
                continue;
            }
            ev = std::move(queue_.front());
            queue_.pop_front();
        }

        try {
            sendPost(hSession.get(), ev.jsonBody);
        } catch (const std::exception& e) {
            logWarnRateLimited(std::string("Excecao no envio HTTP: ") + e.what());
        } catch (...) {
            logWarnRateLimited("Excecao desconhecida no envio HTTP.");
        }
    }
}

}
