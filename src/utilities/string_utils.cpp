#include "string_utils.h"

#ifdef _WIN32
#include <windows.h>
#endif
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cwchar>
#include <cwctype>
#include <iomanip>
#include <sstream>

namespace aurora {

std::string toUtf8(std::wstring_view value) {
    if (value.empty()) return {};
#ifdef _WIN32
    const int required = WideCharToMultiByte(
        CP_UTF8, 0, value.data(), static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
    if (required <= 0) return {};
    std::string result(static_cast<size_t>(required), '\0');
    const int written = WideCharToMultiByte(
        CP_UTF8, 0, value.data(), static_cast<int>(value.size()), result.data(), required, nullptr, nullptr);
    if (written <= 0) return {};
    return result;
#else
    // POSIX/Linux: wchar_t is 32-bit UTF-32 codepoints.
    std::string result;
    result.reserve(value.size());
    for (wchar_t ch : value) {
        std::uint32_t cp = static_cast<std::uint32_t>(ch);
        if (cp > 0x10FFFFU || (cp >= 0xD800U && cp <= 0xDFFFU)) cp = 0xFFFD;
        if (cp <= 0x7FU) {
            result.push_back(static_cast<char>(cp));
        } else if (cp <= 0x7FFU) {
            result.push_back(static_cast<char>(0xC0U | (cp >> 6)));
            result.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
        } else if (cp <= 0xFFFFU) {
            result.push_back(static_cast<char>(0xE0U | (cp >> 12)));
            result.push_back(static_cast<char>(0x80U | ((cp >> 6) & 0x3FU)));
            result.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
        } else {
            result.push_back(static_cast<char>(0xF0U | (cp >> 18)));
            result.push_back(static_cast<char>(0x80U | ((cp >> 12) & 0x3FU)));
            result.push_back(static_cast<char>(0x80U | ((cp >> 6) & 0x3FU)));
            result.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
        }
    }
    return result;
#endif
}

std::wstring fromUtf8(std::string_view value) {
    if (value.empty()) return {};
#ifdef _WIN32
    const int required = MultiByteToWideChar(
        CP_UTF8, 0, value.data(), static_cast<int>(value.size()), nullptr, 0);
    if (required <= 0) return {};
    std::wstring result(static_cast<size_t>(required), L'\0');
    const int written = MultiByteToWideChar(
        CP_UTF8, 0, value.data(), static_cast<int>(value.size()), result.data(), required);
    if (written <= 0) return {};
    return result;
#else
    std::wstring result;
    result.reserve(value.size());
    size_t i = 0;
    while (i < value.size()) {
        const unsigned char b0 = static_cast<unsigned char>(value[i]);
        if (b0 < 0x80) {
            result.push_back(static_cast<wchar_t>(b0));
            ++i;
        } else if ((b0 & 0xE0) == 0xC0 && i + 1 < value.size()) {
            const std::uint32_t cp = ((b0 & 0x1FU) << 6) | (static_cast<unsigned char>(value[i + 1]) & 0x3FU);
            result.push_back(static_cast<wchar_t>(cp));
            i += 2;
        } else if ((b0 & 0xF0) == 0xE0 && i + 2 < value.size()) {
            const std::uint32_t cp = ((b0 & 0x0FU) << 12) |
                                     ((static_cast<unsigned char>(value[i + 1]) & 0x3FU) << 6) |
                                     (static_cast<unsigned char>(value[i + 2]) & 0x3FU);
            result.push_back(static_cast<wchar_t>(cp));
            i += 3;
        } else if ((b0 & 0xF8) == 0xF0 && i + 3 < value.size()) {
            const std::uint32_t cp = ((b0 & 0x07U) << 18) |
                                     ((static_cast<unsigned char>(value[i + 1]) & 0x3FU) << 12) |
                                     ((static_cast<unsigned char>(value[i + 2]) & 0x3FU) << 6) |
                                     (static_cast<unsigned char>(value[i + 3]) & 0x3FU);
            result.push_back(static_cast<wchar_t>(cp));
            i += 4;
        } else {
            result.push_back(static_cast<wchar_t>(0xFFFD));
            ++i;
        }
    }
    return result;
#endif
}

std::wstring fromUtf8(const char* value) {
    if (!value || !*value) return {};
    return fromUtf8(std::string_view(value));
}

std::wstring toLower(std::wstring_view value) {
    std::wstring out(value);
    std::transform(out.begin(), out.end(), out.begin(), [](wchar_t ch) {
        return static_cast<wchar_t>(std::towlower(ch));
    });
    return out;
}

std::wstring trim(std::wstring_view value) {
    size_t start = 0;
    while (start < value.size() && std::iswspace(value[start])) ++start;
    size_t end = value.size();
    while (end > start && std::iswspace(value[end - 1])) --end;
    return std::wstring(value.substr(start, end - start));
}

std::wstring formatDuration(double seconds) {
    if (seconds < 0.0 || !std::isfinite(seconds)) seconds = 0.0;
    const auto totalSeconds = static_cast<std::uint64_t>(seconds);
    const auto hours = totalSeconds / 3600;
    const auto minutes = (totalSeconds % 3600) / 60;
    const auto secs = totalSeconds % 60;
    wchar_t buffer[64]{};
    if (hours > 0) {
        std::swprintf(buffer, std::size(buffer), L"%llu:%02llu:%02llu",
                      static_cast<unsigned long long>(hours),
                      static_cast<unsigned long long>(minutes),
                      static_cast<unsigned long long>(secs));
    } else {
        std::swprintf(buffer, std::size(buffer), L"%02llu:%02llu",
                      static_cast<unsigned long long>(minutes),
                      static_cast<unsigned long long>(secs));
    }
    return buffer;
}

std::wstring formatDuration100ns(std::uint64_t duration100ns) {
    return formatDuration(static_cast<double>(duration100ns) / 10000000.0);
}

std::wstring formatBytes(std::uint64_t bytes) {
    const wchar_t* units[] = {L"B", L"KB", L"MB", L"GB", L"TB"};
    double value = static_cast<double>(bytes);
    size_t unitIndex = 0;
    while (value >= 1024.0 && unitIndex + 1 < std::size(units)) {
        value /= 1024.0;
        ++unitIndex;
    }
    wchar_t buffer[64]{};
    if (unitIndex == 0) {
        std::swprintf(buffer, std::size(buffer), L"%llu %ls",
                      static_cast<unsigned long long>(bytes), units[unitIndex]);
    } else {
        std::swprintf(buffer, std::size(buffer), L"%.2f %ls", value, units[unitIndex]);
    }
    return buffer;
}

std::wstring sanitizeUrlForLog(std::wstring_view url) {
    const size_t schemePos = url.find(L"://");
    if (schemePos == std::wstring_view::npos) {
        return std::wstring(url);
    }
    const size_t authorityStart = schemePos + 3;
    const size_t pathPos = url.find_first_of(L"/?#", authorityStart);
    const size_t authorityEnd = pathPos == std::wstring_view::npos ? url.size() : pathPos;
    const std::wstring_view authority = url.substr(authorityStart, authorityEnd - authorityStart);
    const size_t atPos = authority.rfind(L'@');
    std::wstring result(url.substr(0, authorityStart));
    if (atPos != std::wstring_view::npos) {
        result += L"***:***@";
        result += authority.substr(atPos + 1);
    } else {
        result += authority;
    }
    if (pathPos != std::wstring_view::npos) {
        // Also redact query parameters named token, key, password, sig, auth, cookie
        std::wstring_view rest = url.substr(pathPos);
        result += redactSensitiveText(rest);
    }
    return result;
}

std::wstring redactSensitiveText(std::wstring_view text) {
    std::wstring out(text);
    // Redact URL credentials: scheme://user:pass@host
    size_t searchPos = 0;
    while (true) {
        const size_t schemePos = out.find(L"://", searchPos);
        if (schemePos == std::wstring::npos) break;
        const size_t authStart = schemePos + 3;
        const size_t authEnd = out.find_first_of(L"/?# \t\r\n\"", authStart);
        const size_t limit = authEnd == std::wstring::npos ? out.size() : authEnd;
        const size_t atPos = out.find(L'@', authStart);
        if (atPos != std::wstring::npos && atPos < limit) {
            out.replace(authStart, atPos - authStart, L"***:***");
            searchPos = authStart + 7;
        } else {
            searchPos = limit;
        }
    }

    // Redact key=value or key: value tokens for common credential names
    const std::wstring lower = toLower(out);
    const wchar_t* sensitiveKeys[] = {
        L"authorization:", L"cookie:", L"set-cookie:", L"password=", L"passwd=",
        L"token=", L"access_token=", L"apikey=", L"api_key=", L"bearer "
    };
    for (const wchar_t* key : sensitiveKeys) {
        const std::wstring_view keyView(key);
        size_t pos = 0;
        while (true) {
            const std::wstring lowerNow = toLower(out);
            pos = lowerNow.find(keyView, pos);
            if (pos == std::wstring::npos) break;
            const size_t valStart = pos + keyView.size();
            size_t valEnd = out.find_first_of(L"& \t\r\n;\"", valStart);
            if (valEnd == std::wstring::npos) valEnd = out.size();
            if (valEnd > valStart) {
                out.replace(valStart, valEnd - valStart, L"[REDACTED]");
            }
            pos = valStart + 10;
        }
    }
    return out;
}

std::wstring generateCorrelationId() {
    static std::atomic<std::uint64_t> counter{1};
    const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto seq = counter.fetch_add(1, std::memory_order_relaxed);
    wchar_t buffer[48]{};
    std::swprintf(buffer, std::size(buffer), L"AUR-%08llX-%04llu",
                  static_cast<unsigned long long>(now & 0xFFFFFFFFULL),
                  static_cast<unsigned long long>(seq % 10000ULL));
    return buffer;
}

}  // namespace aurora
