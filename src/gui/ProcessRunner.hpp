#pragma once

#include <windows.h>

#include <atomic>
#include <mutex>
#include <string>
#include <thread>

namespace tgbot::gui {

constexpr UINT WM_APP_LOG_LINE = WM_APP + 1;
constexpr UINT WM_APP_PROCESS_DONE = WM_APP + 2;

class ProcessRunner {
public:
    ProcessRunner() = default;
    ~ProcessRunner();

    ProcessRunner(const ProcessRunner&) = delete;
    ProcessRunner& operator=(const ProcessRunner&) = delete;

    bool start(HWND targetHwnd, const std::wstring& exePath, const std::wstring& args);
    void stop();
    bool isRunning() const;

private:
    void postLog(HWND targetHwnd, const std::wstring& text) const;

    mutable std::mutex mutex_;
    HANDLE hProcess_ = nullptr;
    std::atomic<bool> running_{false};
    std::jthread worker_;
};

}