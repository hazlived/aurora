#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace aurora {

std::string toUtf8(std::wstring_view value);
std::wstring fromUtf8(std::string_view value);
std::wstring fromUtf8(const char* value);
std::wstring toLower(std::wstring_view value);
std::wstring trim(std::wstring_view value);

std::wstring formatDuration(double seconds);
std::wstring formatDuration100ns(std::uint64_t duration100ns);
std::wstring formatBytes(std::uint64_t bytes);

std::wstring redactSensitiveText(std::wstring_view text);
std::wstring sanitizeUrlForLog(std::wstring_view url);
std::wstring generateCorrelationId();

}  // namespace aurora
