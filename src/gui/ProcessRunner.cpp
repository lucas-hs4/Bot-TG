#include "gui/ProcessRunner.hpp"

#include <memory>
#include <vector>

namespace tgbot::gui {

namespace {

std::wstring utf8ToWide(const std::string& utf8) {
    if (utf8.empty()) {
        return {};
    }
    const int needed = MultiByteToWideChar(
        CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0
    );
    if (needed <= 0) {
        return {};
    }
    std::wstring out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(
        CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), needed
    );
    return out;
}

std::wstring normalizeNewlines(const std::wstring& input) {
    std::wstring out;
    out.reserve(input.size() + 16);
    for (size_t i = 0; i < input.size(); ++i) {
        if (input[i] == L'\n' && (i == 0 || input[i - 1] != L'\r')) {
            out += L"\r\n";
        } else {
            out += input[i];
        }
    }
    return out;
}

}

ProcessRunner::~ProcessRunner() {
    stop();
}

bool ProcessRunner::isRunning() const {
    return running_.load();
}

void ProcessRunner::postLog(HWND targetHwnd, const std::wstring& text) const {
    if (!targetHwnd || text.empty()) {
        return;
    }
    auto msg = std::make_unique<std::wstring>(normalizeNewlines(text));
    if (PostMessageW(targetHwnd, WM_APP_LOG_LINE, 0, reinterpret_cast<LPARAM>(msg.get()))) {
        msg.release();
    }
}

bool ProcessRunner::start(HWND targetHwnd, const std::wstring& exePath, const std::wstring& args) {
    if (running_.load()) {
        return false;
    }
    if (worker_.joinable()) {
        worker_.join();
    }

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE readPipe = nullptr;
    HANDLE writePipe = nullptr;
    if (!CreatePipe(&readPipe, &writePipe, &sa, 0)) {
        postLog(targetHwnd, L"[GUI] Erro ao criar pipe de saida.");
        return false;
    }

    SetHandleInformation(readPipe, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = writePipe;
    si.hStdError = writePipe;
    si.hStdInput = nullptr;

    PROCESS_INFORMATION pi{};
    std::wstring cmdLine = L"\"" + exePath + L"\"";
    if (!args.empty()) {
        cmdLine += L" " + args;
    }

    std::vector<wchar_t> cmdBuff(cmdLine.begin(), cmdLine.end());
    cmdBuff.push_back(L'\0');

    const BOOL ok = CreateProcessW(
        nullptr,
        cmdBuff.data(),
        nullptr,
        nullptr,
        TRUE,
        CREATE_NO_WINDOW,
        nullptr,
        nullptr,
        &si,
        &pi
    );

    CloseHandle(writePipe);

    if (!ok) {
        CloseHandle(readPipe);
        postLog(targetHwnd, L"[GUI] Nao foi possivel iniciar: " + exePath);
        return false;
    }

    CloseHandle(pi.hThread);
    {
        std::scoped_lock lock(mutex_);
        hProcess_ = pi.hProcess;
    }
    running_.store(true);

    worker_ = std::jthread([this, targetHwnd, readPipe, hProc = pi.hProcess]() {
        char buffer[2048];
        DWORD bytesRead = 0;
        std::string pending;

        while (ReadFile(readPipe, buffer, sizeof(buffer), &bytesRead, nullptr) && bytesRead > 0) {
            pending.append(buffer, bytesRead);
            size_t pos = 0;
            while ((pos = pending.find('\n')) != std::string::npos) {
                std::string line = pending.substr(0, pos);
                if (!line.empty() && line.back() == '\r') {
                    line.pop_back();
                }
                pending.erase(0, pos + 1);
                if (!line.empty()) {
                    postLog(targetHwnd, utf8ToWide(line));
                }
            }
        }

        if (!pending.empty()) {
            if (pending.back() == '\r') {
                pending.pop_back();
            }
            postLog(targetHwnd, utf8ToWide(pending));
        }

        CloseHandle(readPipe);
        WaitForSingleObject(hProc, INFINITE);

        DWORD exitCode = 0;
        GetExitCodeProcess(hProc, &exitCode);

        {
            std::scoped_lock lock(mutex_);
            CloseHandle(hProcess_);
            hProcess_ = nullptr;
        }
        running_.store(false);

        PostMessageW(targetHwnd, WM_APP_PROCESS_DONE, static_cast<WPARAM>(exitCode), 0);
    });

    return true;
}

void ProcessRunner::stop() {
    std::scoped_lock lock(mutex_);
    if (hProcess_ != nullptr) {
        TerminateProcess(hProcess_, 1);
    }
}

}   