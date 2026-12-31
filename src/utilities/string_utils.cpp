#include "string_utils.h"

#include <windows.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cwctype>
#include <iomanip>
#include <sstream>

namespace aurora {

std::string toUtf8(std::wstring_view value) {
    if (value.empty()) return {};
    const int required = WideCharToMultiByte(
        CP_UTF8, 0, value.data(), static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
    if (required <= 0) return {};
    std::string result(static_cast<size_t>(required), '\0');
    const int written = WideCharToMultiByte(
        CP_UTF8, 0, value.data(), static_cast<int>(value.size()), result.data(), required, nullptr, nullptr);
    if (written <= 0) return {};
    return result;
}

std::wstring fromUtf8(std::string_view value) {
    if (value.empty()) return {};
    const int required = MultiByteToWideChar(
        CP_UTF8, 0, value.data(), static_cast<int>(value.size()), nullptr, 0);
    if (required <= 0) return {};
    std::wstring result(static_cast<size_t>(required), L'\0');
    const int written = MultiByteToWideChar(
        CP_UTF8, 0, value.data(), static_cast<int>(value.size()), result.data(), required);
    if (written <= 0) return {};
    return result;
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
        std::swprintf(buffer, std::size(buffer), L"%llu:%02llu:%02llu", hours, minutes, secs);
    } else {
        std::swprintf(buffer, std::size(buffer), L"%02llu:%02llu", minutes, secs);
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
        std::swprintf(buffer, std::size(buffer), L"%llu %s", bytes, units[unitIndex]);
    } else {
        std::swprintf(buffer, std::size(buffer), L"%.2f %s", value, units[unitIndex]);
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
