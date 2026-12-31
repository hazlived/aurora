#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace aurora {

enum class LogLevel { Error = 0, Warning = 1, Info = 2, Debug = 3 };

class Logger {
public:
    static void initialize(const std::filesystem::path& customDirectory = {});
    static void setLevel(LogLevel level);
    static LogLevel level();

    static void log(LogLevel level, const std::wstring& message);
    static void error(const std::wstring& message) { log(LogLevel::Error, message); }
    static void warn(const std::wstring& message) { log(LogLevel::Warning, message); }
    static void info(const std::wstring& message) { log(LogLevel::Info, message); }
    static void debug(const std::wstring& message) { log(LogLevel::Debug, message); }

    // Legacy compatibility helper
    static void write(const std::wstring& message) { log(LogLevel::Info, message); }

    static std::filesystem::path logFilePath();
    static std::vector<std::wstring> recentEntries();
    static void clearRecent();
};

}  // namespace aurora
