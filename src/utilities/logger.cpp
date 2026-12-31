#include "logger.h"
#include "string_utils.h"

#include <windows.h>
#include <deque>
#include <fstream>
#include <mutex>

namespace aurora {
namespace {

constexpr std::uintmax_t MaxLogFileBytes = 2ULL * 1024ULL * 1024ULL;
constexpr int MaxRotatedFiles = 4;
constexpr size_t MaxRecentEntries = 300;

std::mutex g_logMutex;
std::filesystem::path g_logPath;
LogLevel g_level = LogLevel::Info;
std::deque<std::wstring> g_recent;

const wchar_t* levelTag(LogLevel lvl) {
    switch (lvl) {
    case LogLevel::Error: return L"ERR";
    case LogLevel::Warning: return L"WRN";
    case LogLevel::Info: return L"INF";
    case LogLevel::Debug: return L"DBG";
    default: return L"INF";
    }
}

void rotateIfNeededLocked() {
    if (g_logPath.empty()) return;
    std::error_code ec;
    if (!std::filesystem::exists(g_logPath, ec)) return;
    const auto sz = std::filesystem::file_size(g_logPath, ec);
    if (ec || sz < MaxLogFileBytes) return;

    const auto parent = g_logPath.parent_path();
    const auto stem = g_logPath.stem().wstring();
    const auto ext = g_logPath.extension().wstring();

    for (int i = MaxRotatedFiles; i >= 1; --i) {
        const auto src = (i == 1)
            ? g_logPath
            : (parent / (stem + L"." + std::to_wstring(i - 1) + ext));
        const auto dst = parent / (stem + L"." + std::to_wstring(i) + ext);
        if (std::filesystem::exists(dst, ec)) {
            std::filesystem::remove(dst, ec);
        }
        if (std::filesystem::exists(src, ec)) {
            std::filesystem::rename(src, dst, ec);
        }
    }
}

}  // namespace

void Logger::initialize(const std::filesystem::path& customDirectory) {
    std::lock_guard lock(g_logMutex);
    std::filesystem::path dir = customDirectory;
    if (dir.empty()) {
        wchar_t appData[MAX_PATH]{};
        const DWORD length = GetEnvironmentVariableW(L"APPDATA", appData, MAX_PATH);
        if (length == 0 || length >= MAX_PATH) {
            OutputDebugStringW(L"Aurora Player: APPDATA is unavailable; file logging is disabled.\n");
            return;
        }
        dir = std::filesystem::path(appData) / L"AuroraPlayer" / L"logs";
    }
    std::error_code error;
    std::filesystem::create_directories(dir, error);
    if (!error) {
        g_logPath = dir / L"aurora.log";
    } else {
        OutputDebugStringW(L"Aurora Player: could not create the log directory.\n");
    }
}

void Logger::setLevel(LogLevel level) {
    std::lock_guard lock(g_logMutex);
    g_level = level;
}

LogLevel Logger::level() {
    std::lock_guard lock(g_logMutex);
    return g_level;
}

void Logger::log(LogLevel level, const std::wstring& message) {
    std::lock_guard lock(g_logMutex);
    if (static_cast<int>(level) > static_cast<int>(g_level)) return;

    SYSTEMTIME time{};
    GetLocalTime(&time);
    wchar_t timestamp[32]{};
    std::swprintf(timestamp, std::size(timestamp), L"%04u-%02u-%02u %02u:%02u:%02u.%03u",
                  time.wYear, time.wMonth, time.wDay,
                  time.wHour, time.wMinute, time.wSecond, time.wMilliseconds);

    const std::wstring safeMessage = redactSensitiveText(message);
    const std::wstring line = std::wstring(timestamp) + L" [" + levelTag(level) + L"] " + safeMessage;

    g_recent.push_back(line);
    while (g_recent.size() > MaxRecentEntries) {
        g_recent.pop_front();
    }

    if (g_logPath.empty()) {
        OutputDebugStringW((line + L"\n").c_str());
        return;
    }

    rotateIfNeededLocked();
    std::ofstream stream(g_logPath, std::ios::app | std::ios::binary);
    if (stream) {
        const std::string utf8 = toUtf8(line) + "\n";
        stream.write(utf8.data(), static_cast<std::streamsize>(utf8.size()));
    } else {
        OutputDebugStringW(L"Aurora Player: could not append to the log file.\n");
    }
}

std::filesystem::path Logger::logFilePath() {
    std::lock_guard lock(g_logMutex);
    return g_logPath;
}

std::vector<std::wstring> Logger::recentEntries() {
    std::lock_guard lock(g_logMutex);
    return {g_recent.begin(), g_recent.end()};
}

void Logger::clearRecent() {
    std::lock_guard lock(g_logMutex);
    g_recent.clear();
}

}  // namespace aurora
