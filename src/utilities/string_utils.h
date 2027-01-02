#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace aurora {

std::string toUtf8(std::wstring_view value);
std::wstring fromUtf8(std::string_view value);
std::wstring fromUtf8(const char* value);
std::wstring toLower(std::wstring_view value);
std::wstring trim(std::wstring_view value);

inline std::filesystem::path pathFromWide(std::wstring_view w) {
#ifdef _WIN32
    return std::filesystem::path(w);
#else
    return std::filesystem::path(toUtf8(w));
#endif
}

inline std::wstring pathToWide(const std::filesystem::path& p) {
#ifdef _WIN32
    return p.wstring();
#else
    return fromUtf8(p.string());
#endif
}

std::wstring formatDuration(double seconds);
std::wstring formatDuration100ns(std::uint64_t duration100ns);
std::wstring formatBytes(std::uint64_t bytes);

std::wstring redactSensitiveText(std::wstring_view text);
std::wstring sanitizeUrlForLog(std::wstring_view url);
std::wstring generateCorrelationId();

}  // namespace aurora
