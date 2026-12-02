#include "core/Logger.hpp"

#include <chrono>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>

namespace tgbot {

namespace {

std::string formatLocalTime(std::time_t rawTime, const char* fmt) {
    std::tm localTm{};
    localtime_s(&localTm, &rawTime);
    std::ostringstream oss;
    oss << std::put_time(&localTm, fmt);
    return oss.str();
}

std::string resolvePreviousRunStamp(const std::filesystem::path& logPath) {
    std::ifstream in(logPath);
    std::string firstLine;
    if (in.is_open() && std::getline(in, firstLine)) {
        constexpr std::string_view prefix = "# Run started: ";
        if (firstLine.rfind(prefix, 0) == 0 && firstLine.size() >= prefix.size() + 19) {
            std::string stamp = firstLine.substr(prefix.size(), 19);
            for (char& ch : stamp) {
                if (ch == ' ') ch = '_';
                else if (ch == ':') ch = '-';
            }
            return stamp;
        }
    }

    std::error_code ec;
    const auto ftime = std::filesystem::last_write_time(logPath, ec);
    if (!ec) {
        const auto sysTime = std::chrono::clock_cast<std::chrono::system_clock>(ftime);
        return formatLocalTime(std::chrono::system_clock::to_time_t(sysTime), "%Y-%m-%d_%H-%M-%S");
    }

    const auto now = std::chrono::system_clock::now();
    return formatLocalTime(std::chrono::system_clock::to_time_t(now), "%Y-%m-%d_%H-%M-%S");
}

} // namespace

Logger& Logger::instance() {
    static Logger logger;
    return logger;
}

void Logger::setLevel(LogLevel level) {
    std::lock_guard<std::mutex> lock(mutex_);
    minLevel_ = level;
}

void Logger::enableFileOutput(const std::string& filePath, bool truncate) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (fileStream_.is_open()) {
        fileStream_.close();
    }
    const std::filesystem::path p(filePath);
    if (p.has_parent_path()) {
        std::filesystem::create_directories(p.parent_path());
    }

    if (truncate) {
        std::error_code ec;
        if (std::filesystem::exists(p, ec) && std::filesystem::file_size(p, ec) > 0) {
            const std::string stamp = resolvePreviousRunStamp(p);
            const std::filesystem::path parent = p.has_parent_path() ? p.parent_path() : std::filesystem::path(".");
            std::filesystem::path archivePath = parent / ("run_" + stamp + ".log");
            int suffix = 2;
            while (std::filesystem::exists(archivePath, ec)) {
                archivePath = parent / ("run_" + stamp + "_" + std::to_string(suffix++) + ".log");
            }
            std::filesystem::rename(p, archivePath, ec);
        }
    }

    const auto mode = truncate ? std::ios::trunc : std::ios::app;
    fileStream_.open(filePath, mode);
    if (fileStream_.is_open() && truncate) {
        const auto now = std::chrono::system_clock::now();
        fileStream_ << "# Run started: "
                    << formatLocalTime(std::chrono::system_clock::to_time_t(now), "%Y-%m-%d %H:%M:%S")
                    << '\n';
        fileStream_.flush();
    }
}

void Logger::log(LogLevel level, std::string_view message) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (static_cast<int>(level) < static_cast<int>(minLevel_)) {
        return;
    }

    const std::string line = "[" + currentTimestamp() + "] [" + levelToString(level) + "] " + std::string(message);

    if (level == LogLevel::Error) {
        std::cerr << line << '\n' << std::flush;
    } else {
        std::cout << line << '\n' << std::flush;
    }

    if (fileStream_.is_open()) {
        fileStream_ << line << '\n';
        fileStream_.flush();
    }
}

const char* Logger::levelToString(LogLevel level) {
    switch (level) {
        case LogLevel::Debug: return "DEBUG";
        case LogLevel::Info: return "INFO";
        case LogLevel::Warn: return "WARN";
        case LogLevel::Error: return "ERROR";
    }
    return "INFO";
}

std::string Logger::currentTimestamp() {
    const auto now = std::chrono::system_clock::now();
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds> (now.time_since_epoch()) % 1000;
    const std::time_t nowTime = std::chrono::system_clock::to_time_t(now);

    std::tm localTm{};
    localtime_s(&localTm, &nowTime);

    std::ostringstream oss;
    oss << std::put_time(&localTm, "%H:%M:%S")
        << '.' << std::setw(3) << std::setfill('0') << ms.count();
    return oss.str();
}

}