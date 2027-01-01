#include "ytdlp_resolver.h"
#include "../utilities/logger.h"
#include "../utilities/string_utils.h"

#include <windows.h>
#include <shlobj.h>
#include <winhttp.h>
#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <map>
#include <string>
#include <vector>

namespace aurora {
namespace {

// Minimal strict RFC 8259 JSON value representation for parsing yt-dlp JSON reliably.
struct JsonVal {
    enum class Kind { Null, Bool, Number, String, Array, Object };
    Kind kind = Kind::Null;
    bool boolVal = false;
    double numVal = 0.0;
    std::string strVal;
    std::vector<JsonVal> arrVal;
    std::map<std::string, JsonVal> objVal;

    const JsonVal* get(const char* key) const {
        if (kind != Kind::Object) return nullptr;
        const auto it = objVal.find(key);
        return it == objVal.end() ? nullptr : &it->second;
    }

    std::string getString(const char* key, const std::string& fallback = {}) const {
        const JsonVal* v = get(key);
        return (v && v->kind == Kind::String) ? v->strVal : fallback;
    }

    double getNumber(const char* key, double fallback = 0.0) const {
        const JsonVal* v = get(key);
        return (v && v->kind == Kind::Number) ? v->numVal : fallback;
    }

    bool getBool(const char* key, bool fallback = false) const {
        const JsonVal* v = get(key);
        return (v && v->kind == Kind::Bool) ? v->boolVal : fallback;
    }
};

void appendUtf8Codepoint(std::string& out, uint32_t cp) {
    if (cp <= 0x7F) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | ((cp >> 6) & 0x1F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | ((cp >> 12) & 0x0F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0x10FFFF) {
        out.push_back(static_cast<char>(0xF0 | ((cp >> 18) & 0x07)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

class JsonParser {
public:
    explicit JsonParser(const std::string& src) : s_(src) {}

    bool parse(JsonVal& out, bool allowTrailingGarbage = false) {
        skipWs();
        if (!parseValue(out)) return false;
        skipWs();
        return allowTrailingGarbage || (pos_ == s_.size());
    }

    size_t errorPos() const { return pos_; }

private:
    const std::string& s_;
    size_t pos_ = 0;

    void skipWs() {
        if (pos_ == 0 && s_.size() >= 3 &&
            static_cast<unsigned char>(s_[0]) == 0xEF &&
            static_cast<unsigned char>(s_[1]) == 0xBB &&
            static_cast<unsigned char>(s_[2]) == 0xBF) {
            pos_ += 3;
        }
        while (pos_ < s_.size()) {
            const unsigned char c = static_cast<unsigned char>(s_[pos_]);
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') ++pos_;
            else break;
        }
    }

    bool parseHex4(uint32_t& code) {
        if (pos_ + 4 > s_.size()) return false;
        code = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = s_[pos_++];
            code <<= 4;
            if (c >= '0' && c <= '9') code |= static_cast<uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') code |= static_cast<uint32_t>(10 + (c - 'a'));
            else if (c >= 'A' && c <= 'F') code |= static_cast<uint32_t>(10 + (c - 'A'));
            else return false;
        }
        return true;
    }

    bool parseString(std::string& out) {
        if (pos_ >= s_.size() || s_[pos_] != '"') return false;
        ++pos_;
        out.clear();
        while (pos_ < s_.size()) {
            const char c = s_[pos_++];
            if (c == '"') return true;
            if (c == '\\') {
                if (pos_ >= s_.size()) return false;
                const char esc = s_[pos_++];
                switch (esc) {
                case '"': case '\\': case '/': out.push_back(esc); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    uint32_t cp = 0;
                    if (!parseHex4(cp)) return false;
                    if (cp >= 0xD800 && cp <= 0xDBFF && pos_ + 6 <= s_.size() && s_[pos_] == '\\' && s_[pos_ + 1] == 'u') {
                        pos_ += 2;
                        uint32_t low = 0;
                        if (parseHex4(low) && low >= 0xDC00 && low <= 0xDFFF) {
                            cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
                        }
                    }
                    appendUtf8Codepoint(out, cp);
                    break;
                }
                default: out.push_back(esc); break;
                }
            } else {
                out.push_back(c);
            }
        }
        return false;
    }

    bool parseNumber(double& out) {
        const char* start = s_.c_str() + pos_;
        char* end = nullptr;
        out = std::strtod(start, &end);
        if (end == start) return false;
        pos_ = static_cast<size_t>(end - s_.c_str());
        return true;
    }

    bool parseValue(JsonVal& out) {
        skipWs();
        if (pos_ >= s_.size()) return false;
        const char c = s_[pos_];
        if (c == '"') {
            out = JsonVal{};
            out.kind = JsonVal::Kind::String;
            return parseString(out.strVal);
        }
        if (c == '{') {
            ++pos_;
            out = JsonVal{};
            out.kind = JsonVal::Kind::Object;
            skipWs();
            if (pos_ < s_.size() && s_[pos_] == '}') { ++pos_; return true; }
            while (pos_ < s_.size()) {
                skipWs();
                std::string key;
                if (!parseString(key)) return false;
                skipWs();
                if (pos_ >= s_.size() || s_[pos_] != ':') return false;
                ++pos_;
                JsonVal val;
                if (!parseValue(val)) return false;
                out.objVal[std::move(key)] = std::move(val);
                skipWs();
                if (pos_ < s_.size() && s_[pos_] == ',') { ++pos_; continue; }
                if (pos_ < s_.size() && s_[pos_] == '}') { ++pos_; return true; }
                return false;
            }
            return false;
        }
        if (c == '[') {
            ++pos_;
            out = JsonVal{};
            out.kind = JsonVal::Kind::Array;
            skipWs();
            if (pos_ < s_.size() && s_[pos_] == ']') { ++pos_; return true; }
            while (pos_ < s_.size()) {
                JsonVal item;
                if (!parseValue(item)) return false;
                out.arrVal.push_back(std::move(item));
                skipWs();
                if (pos_ < s_.size() && s_[pos_] == ',') { ++pos_; continue; }
                if (pos_ < s_.size() && s_[pos_] == ']') { ++pos_; return true; }
                return false;
            }
            return false;
        }
        if (s_.compare(pos_, 4, "true") == 0) {
            pos_ += 4;
            out = JsonVal{};
            out.kind = JsonVal::Kind::Bool;
            out.boolVal = true;
            return true;
        }
        if (s_.compare(pos_, 5, "false") == 0) {
            pos_ += 5;
            out = JsonVal{};
            out.kind = JsonVal::Kind::Bool;
            out.boolVal = false;
            return true;
        }
        if (s_.compare(pos_, 4, "null") == 0) {
            pos_ += 4;
            out = JsonVal{};
            out.kind = JsonVal::Kind::Null;
            return true;
        }
        // Python json.dumps(..., allow_nan=True) may emit unquoted NaN / Infinity / -Infinity
        if (s_.compare(pos_, 3, "NaN") == 0) {
            pos_ += 3;
            out = JsonVal{};
            out.kind = JsonVal::Kind::Null;
            return true;
        }
        if (s_.compare(pos_, 8, "Infinity") == 0) {
            pos_ += 8;
            out = JsonVal{};
            out.kind = JsonVal::Kind::Number;
            out.numVal = 0.0;
            return true;
        }
        if (s_.compare(pos_, 9, "-Infinity") == 0) {
            pos_ += 9;
            out = JsonVal{};
            out.kind = JsonVal::Kind::Number;
            out.numVal = 0.0;
            return true;
        }
        if (c == '-' || (c >= '0' && c <= '9')) {
            out = JsonVal{};
            out.kind = JsonVal::Kind::Number;
            return parseNumber(out.numVal);
        }
        return false;
    }
};

std::filesystem::path appToolsDir() {
    PWSTR localAppData = nullptr;
    std::filesystem::path base;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &localAppData)) && localAppData) {
        base = std::filesystem::path(localAppData) / L"AuroraPlayer" / L"tools";
        CoTaskMemFree(localAppData);
    } else {
        base = std::filesystem::temp_directory_path() / L"AuroraPlayer" / L"tools";
    }
    return base;
}

bool isLikelyPlaylistOnlyUrl(const std::wstring& url) {
    const std::wstring lower = toLower(url);
    if (lower.find(L"youtube.com/playlist") != std::wstring::npos ||
        lower.find(L"music.youtube.com/playlist") != std::wstring::npos) {
        return true;
    }
    if (lower.find(L"list=") != std::wstring::npos &&
        lower.find(L"v=") == std::wstring::npos &&
        lower.find(L"youtu.be/") == std::wstring::npos) {
        return true;
    }
    return false;
}

std::string asciiLower(std::string s) {
    for (char& ch : s) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return s;
}

void applyHttpHeaders(const JsonVal* headersNode, MediaSource& src) {
    if (!headersNode || headersNode->kind != JsonVal::Kind::Object) return;
    for (const auto& [key, val] : headersNode->objVal) {
        if (val.kind != JsonVal::Kind::String || val.strVal.empty()) continue;
        const std::string lowerKey = asciiLower(key);
        if (lowerKey == "user-agent") {
            if (src.userAgent.empty()) src.userAgent = fromUtf8(val.strVal);
        } else if (lowerKey == "referer" || lowerKey == "referrer") {
            if (src.referrer.empty()) src.referrer = fromUtf8(val.strVal);
        } else if (lowerKey != "host" && lowerKey != "connection" && lowerKey != "content-length") {
            src.httpHeaders.push_back(fromUtf8(key + ": " + val.strVal));
        }
    }
}

void drainPipe(HANDLE pipe, std::string& dst, size_t maxBytes) {
    DWORD avail = 0;
    while (PeekNamedPipe(pipe, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
        char buf[4096];
        DWORD read = 0;
        if (!ReadFile(pipe, buf, sizeof(buf), &read, nullptr) || read == 0) break;
        if (dst.size() < maxBytes) {
            const size_t take = (std::min)(static_cast<size_t>(read), maxBytes - dst.size());
            dst.append(buf, take);
        }
    }
}

}  // namespace

std::wstring YtdlpResolver::quoteWin32Arg(const std::wstring& arg) {
    if (!arg.empty() && arg.find_first_of(L" \t\n\v\"") == std::wstring::npos) {
        return arg;
    }
    std::wstring quoted = L"\"";
    for (auto it = arg.begin(); ; ++it) {
        size_t backslashes = 0;
        while (it != arg.end() && *it == L'\\') {
            ++it;
            ++backslashes;
        }
        if (it == arg.end()) {
            quoted.append(backslashes * 2, L'\\');
            break;
        }
        if (*it == L'"') {
            quoted.append(backslashes * 2 + 1, L'\\');
            quoted.push_back(L'"');
        } else {
            quoted.append(backslashes, L'\\');
            quoted.push_back(*it);
        }
    }
    quoted.push_back(L'"');
    return quoted;
}

std::filesystem::path YtdlpResolver::findExecutable(const std::wstring& configuredPath) {
    std::error_code ec;
    if (!configuredPath.empty()) {
        const std::filesystem::path p(configuredPath);
        if (std::filesystem::exists(p, ec) && std::filesystem::is_regular_file(p, ec)) return p;
        return {};
    }

    wchar_t exePath[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    const auto appDir = std::filesystem::path(exePath).parent_path();
    if (std::filesystem::exists(appDir / L"yt-dlp.exe", ec)) return appDir / L"yt-dlp.exe";

    const auto userTool = appToolsDir() / L"yt-dlp.exe";
    if (std::filesystem::exists(userTool, ec)) return userTool;

    wchar_t found[MAX_PATH]{};
    if (SearchPathW(nullptr, L"yt-dlp.exe", nullptr, MAX_PATH, found, nullptr) > 0) {
        return std::filesystem::path(found);
    }
    return {};
}

std::filesystem::path YtdlpResolver::findJsRuntime(std::wstring* runtimeNameOut) {
    static constexpr std::pair<const wchar_t*, const wchar_t*> candidates[] = {
        {L"deno.exe", L"deno"},
        {L"node.exe", L"node"},
        {L"bun.exe", L"bun"},
        {L"qjs.exe", L"quickjs"}
    };
    for (const auto& [exeName, runtimeName] : candidates) {
        wchar_t found[MAX_PATH]{};
        if (SearchPathW(nullptr, exeName, nullptr, MAX_PATH, found, nullptr) > 0) {
            if (runtimeNameOut) *runtimeNameOut = runtimeName;
            return std::filesystem::path(found);
        }
    }
    std::error_code ec;
    const std::filesystem::path defaultNode(L"C:\\Program Files\\nodejs\\node.exe");
    if (std::filesystem::exists(defaultNode, ec)) {
        if (runtimeNameOut) *runtimeNameOut = L"node";
        return defaultNode;
    }
    return {};
}

Result<std::filesystem::path> YtdlpResolver::ensureExecutable(const std::wstring& configuredPath) {
    const auto existing = findExecutable(configuredPath);
    if (!existing.empty()) return Result<std::filesystem::path>::success(existing);

    if (!configuredPath.empty()) {
        return Result<std::filesystem::path>::failure(makeError(
            MediaErrorCode::DependencyMissing,
            L"Configured yt-dlp.exe path was not found.",
            L"Path does not exist: " + configuredPath,
            L"Verify the yt-dlp.exe path in Preferences."));
    }

    const auto toolsDir = appToolsDir();
    std::error_code ec;
    std::filesystem::create_directories(toolsDir, ec);
    const auto target = toolsDir / L"yt-dlp.exe";
    const auto tempTarget = toolsDir / L"yt-dlp.exe.tmp";
    std::filesystem::remove(tempTarget, ec);

    HINTERNET session = WinHttpOpen(L"AuroraPlayer/0.2.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                    WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) {
        return Result<std::filesystem::path>::failure(makeError(
            MediaErrorCode::DependencyMissing,
            L"Could not initialize HTTP session to download yt-dlp.exe."));
    }
    WinHttpSetTimeouts(session, 5000, 10000, 10000, 30000);

    HINTERNET conn = WinHttpConnect(session, L"github.com", INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET req = conn
        ? WinHttpOpenRequest(conn, L"GET", L"/yt-dlp/yt-dlp/releases/latest/download/yt-dlp.exe",
                             nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)
        : nullptr;
    DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
    if (req) WinHttpSetOption(req, WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof(redirectPolicy));

    bool ok = false;
    if (req && WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(req, nullptr)) {
        DWORD status = 0;
        DWORD statusSz = sizeof(status);
        WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSz, WINHTTP_NO_HEADER_INDEX);
        if (status >= 200 && status < 300) {
            HANDLE f = CreateFileW(tempTarget.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (f != INVALID_HANDLE_VALUE) {
                ok = true;
                BYTE buf[65536];
                DWORD avail = 0;
                while (WinHttpQueryDataAvailable(req, &avail) && avail > 0) {
                    DWORD read = 0;
                    const DWORD chunk = (std::min)(avail, static_cast<DWORD>(sizeof(buf)));
                    if (!WinHttpReadData(req, buf, chunk, &read) || read == 0) break;
                    DWORD written = 0;
                    if (!WriteFile(f, buf, read, &written, nullptr) || written != read) {
                        ok = false;
                        break;
                    }
                }
                CloseHandle(f);
            }
        }
    }

    if (req) WinHttpCloseHandle(req);
    if (conn) WinHttpCloseHandle(conn);
    WinHttpCloseHandle(session);

    if (ok && std::filesystem::file_size(tempTarget, ec) > 1024 * 1024) {
        std::filesystem::rename(tempTarget, target, ec);
        if (!ec) {
            Logger::info(L"Downloaded yt-dlp.exe to " + target.wstring());
            return Result<std::filesystem::path>::success(target);
        }
    }
    std::filesystem::remove(tempTarget, ec);
    return Result<std::filesystem::path>::failure(makeError(
        MediaErrorCode::DependencyMissing,
        L"yt-dlp.exe could not be found or downloaded.",
        L"Place yt-dlp.exe next to AuroraPlayer.exe or configure its path in Tools -> Preferences."));
}

std::string YtdlpResolver::probeHttpContentType(const std::wstring& url, int timeoutSeconds) {
    const std::wstring lowerUrl = toLower(url);
    if (lowerUrl.rfind(L"http://", 0) != 0 && lowerUrl.rfind(L"https://", 0) != 0) return {};

    URL_COMPONENTS uc{sizeof(uc)};
    wchar_t host[256]{};
    wchar_t path[2048]{};
    uc.lpszHostName = host;
    uc.dwHostNameLength = static_cast<DWORD>(std::size(host));
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = static_cast<DWORD>(std::size(path));
    if (!WinHttpCrackUrl(url.c_str(), static_cast<DWORD>(url.size()), 0, &uc)) return {};

    HINTERNET session = WinHttpOpen(L"AuroraPlayer/0.2.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                    WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) return {};
    const int ms = std::clamp(timeoutSeconds, 1, 10) * 1000;
    WinHttpSetTimeouts(session, ms, ms, ms, ms);

    HINTERNET conn = WinHttpConnect(session, host, uc.nPort, 0);
    const DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET req = conn
        ? WinHttpOpenRequest(conn, L"HEAD", path[0] ? path : L"/", nullptr, WINHTTP_NO_REFERER,
                             WINHTTP_DEFAULT_ACCEPT_TYPES, flags)
        : nullptr;
    DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
    if (req) WinHttpSetOption(req, WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof(redirectPolicy));

    std::string contentType;
    if (req && WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(req, nullptr)) {
        DWORD status = 0;
        DWORD statusSz = sizeof(status);
        WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSz, WINHTTP_NO_HEADER_INDEX);
        if (status >= 200 && status < 400) {
            wchar_t ctBuf[256]{};
            DWORD ctSz = sizeof(ctBuf);
            if (WinHttpQueryHeaders(req, WINHTTP_QUERY_CONTENT_TYPE, WINHTTP_HEADER_NAME_BY_INDEX,
                                    ctBuf, &ctSz, WINHTTP_NO_HEADER_INDEX)) {
                contentType = toUtf8(trim(toLower(ctBuf)));
                const size_t semi = contentType.find(';');
                if (semi != std::string::npos) contentType.resize(semi);
                contentType = asciiLower(contentType);
            }
        }
    }

    if (req) WinHttpCloseHandle(req);
    if (conn) WinHttpCloseHandle(conn);
    WinHttpCloseHandle(session);
    return contentType;
}

bool YtdlpResolver::isDirectMediaContentType(const std::string& contentType) {
    if (contentType.empty()) return false;
    if (contentType.rfind("video/", 0) == 0 || contentType.rfind("audio/", 0) == 0) return true;
    static constexpr std::array<const char*, 8> directTypes = {
        "application/vnd.apple.mpegurl",
        "application/x-mpegurl",
        "application/dash+xml",
        "application/ogg",
        "application/octet-stream",
        "application/x-matroska",
        "audio/mpegurl",
        "video/mp2t"
    };
    return std::find(directTypes.begin(), directTypes.end(), contentType) != directTypes.end();
}

Result<ResolvedStream> YtdlpResolver::parseJsonOutput(const std::string& jsonUtf8, const std::wstring& originalUrl) {
    if (jsonUtf8.empty()) {
        return Result<ResolvedStream>::failure(makeError(
            MediaErrorCode::UnsupportedFormat,
            L"URL resolver returned invalid metadata.",
            L"yt-dlp returned empty stdout output."));
    }

    // Try candidate JSON object starts (line starts with '{' first, then any '{'), allowing trailing text/warnings.
    JsonVal root;
    bool parsedOk = false;
    size_t bestErrPos = 0;

    auto tryParseAt = [&](size_t startPos) -> bool {
        if (startPos >= jsonUtf8.size()) return false;
        const std::string slice = jsonUtf8.substr(startPos);
        JsonVal candidateRoot;
        JsonParser parser(slice);
        if (parser.parse(candidateRoot, true) && candidateRoot.kind == JsonVal::Kind::Object &&
            (candidateRoot.get("id") || candidateRoot.get("url") || candidateRoot.get("formats") ||
             candidateRoot.get("requested_formats") || candidateRoot.get("entries") || candidateRoot.get("title"))) {
            root = std::move(candidateRoot);
            return true;
        }
        bestErrPos = (std::max)(bestErrPos, startPos + parser.errorPos());
        return false;
    };

    // Pass 1: try starts at index 0 or right after '\n' (or BOM + '{')
    if (jsonUtf8[0] == '{' || (jsonUtf8.size() >= 4 && static_cast<unsigned char>(jsonUtf8[0]) == 0xEF && jsonUtf8[3] == '{')) {
        parsedOk = tryParseAt(0);
    }
    for (size_t pos = 0; !parsedOk;) {
        const size_t nl = jsonUtf8.find('\n', pos);
        if (nl == std::string::npos || nl + 1 >= jsonUtf8.size()) break;
        size_t next = nl + 1;
        while (next < jsonUtf8.size() && (jsonUtf8[next] == ' ' || jsonUtf8[next] == '\t' || jsonUtf8[next] == '\r')) {
            ++next;
        }
        if (next < jsonUtf8.size() && jsonUtf8[next] == '{') {
            parsedOk = tryParseAt(next);
        }
        pos = nl + 1;
    }
    // Pass 2: fallback scan for first valid '{' anywhere
    if (!parsedOk) {
        size_t pos = 0;
        while (!parsedOk && (pos = jsonUtf8.find('{', pos)) != std::string::npos) {
            parsedOk = tryParseAt(pos);
            if (!parsedOk) ++pos;
        }
    }

    if (!parsedOk) {
        const size_t tailStart = jsonUtf8.size() > 140 ? (jsonUtf8.size() - 140) : 0;
        const std::string snippet = "len=" + std::to_string(jsonUtf8.size()) +
            ", errPos=" + std::to_string(bestErrPos) +
            ", head=" + jsonUtf8.substr(0, (std::min<size_t>)(120, jsonUtf8.size())) +
            ", tail=" + jsonUtf8.substr(tailStart);
        Logger::warn(L"yt-dlp JSON parse failure: " + fromUtf8(snippet));
        return Result<ResolvedStream>::failure(makeError(
            MediaErrorCode::UnsupportedFormat,
            L"URL resolver returned invalid metadata.",
            fromUtf8("Failed to parse yt-dlp JSON output (" + snippet + ").")));
    }

    ResolvedStream resolved;
    resolved.title = fromUtf8(root.getString("title"));
    resolved.uploader = fromUtf8(root.getString("uploader", root.getString("channel")));
    resolved.thumbnailUrl = fromUtf8(root.getString("thumbnail"));
    if (const JsonVal* thumbs = root.get("thumbnails");
        thumbs && thumbs->kind == JsonVal::Kind::Array && !thumbs->arrVal.empty()) {
        int bestPref = -1;
        for (const auto& t : thumbs->arrVal) {
            if (t.kind != JsonVal::Kind::Object) continue;
            const std::string tUrl = t.getString("url");
            if (tUrl.empty()) continue;
            const std::string lowUrl = asciiLower(tUrl);
            const bool isJpgPng = (lowUrl.find(".jpg") != std::string::npos ||
                                   lowUrl.find(".jpeg") != std::string::npos ||
                                   lowUrl.find(".png") != std::string::npos);
            const int tw = static_cast<int>(t.getNumber("width", 0.0));
            const int pref = (isJpgPng ? 10000 : 0) + (tw > 0 ? (std::min)(tw, 640) : 100);
            if (pref > bestPref) {
                resolved.thumbnailUrl = fromUtf8(tUrl);
                bestPref = pref;
            }
        }
    }
    resolved.durationSeconds = root.getNumber("duration", 0.0);
    resolved.isLive = root.getBool("is_live", false);

    // Check for playlist / multi-entry JSON response first when no root stream was chosen.
    const JsonVal* reqFormats = root.get("requested_formats");
    const std::string rootUrl = root.getString("url");
    const JsonVal* entries = root.get("entries");

    if (rootUrl.empty() && (!reqFormats || reqFormats->kind != JsonVal::Kind::Array || reqFormats->arrVal.empty()) &&
        entries && entries->kind == JsonVal::Kind::Array && !entries->arrVal.empty()) {
        for (const auto& item : entries->arrVal) {
            if (item.kind != JsonVal::Kind::Object) continue;
            std::string itemUrl = item.getString("webpage_url");
            if (itemUrl.empty()) itemUrl = item.getString("url");
            if (itemUrl.empty()) continue;
            if (itemUrl.find("://") == std::string::npos) {
                const std::string ieKey = asciiLower(item.getString("ie_key"));
                if (ieKey == "youtube" || itemUrl.size() == 11) {
                    itemUrl = "https://www.youtube.com/watch?v=" + itemUrl;
                }
            }
            ResolvedPlaylistEntry pe;
            pe.url = fromUtf8(itemUrl);
            pe.title = fromUtf8(item.getString("title"));
            pe.durationSeconds = item.getNumber("duration", 0.0);
            resolved.playlistEntries.push_back(std::move(pe));
        }

        if (!resolved.playlistEntries.empty()) {
            const auto firstParsed = MediaSource::parse(resolved.playlistEntries.front().url);
            if (firstParsed.succeeded() && firstParsed.value.isNetwork()) {
                resolved.source = firstParsed.value;
                resolved.source.title = resolved.playlistEntries.front().title.empty()
                    ? resolved.title
                    : resolved.playlistEntries.front().title;
                resolved.source.thumbnailUrl = resolved.thumbnailUrl;
                resolved.source.resolvedFromWeb = true;
                return Result<ResolvedStream>::success(std::move(resolved));
            }
        }
    }

    std::string primaryUrl;
    std::string companionAudioUrl;
    bool audioOnly = false;
    const JsonVal* headerSourceObj = &root;

    if (reqFormats && reqFormats->kind == JsonVal::Kind::Array && !reqFormats->arrVal.empty()) {
        const JsonVal* videoFmt = nullptr;
        const JsonVal* audioFmt = nullptr;
        for (const auto& fmt : reqFormats->arrVal) {
            if (fmt.kind != JsonVal::Kind::Object) continue;
            const std::string fmtUrl = fmt.getString("url");
            if (fmtUrl.empty()) continue;
            const std::string vcodec = fmt.getString("vcodec", "none");
            const std::string acodec = fmt.getString("acodec", "none");
            if (vcodec != "none" && !videoFmt) {
                videoFmt = &fmt;
            } else if (acodec != "none" && vcodec == "none" && !audioFmt) {
                audioFmt = &fmt;
            }
        }
        if (videoFmt) {
            primaryUrl = videoFmt->getString("url");
            headerSourceObj = videoFmt;
            if (videoFmt->getString("acodec", "none") == "none" && audioFmt) {
                companionAudioUrl = audioFmt->getString("url");
            }
        } else if (audioFmt) {
            primaryUrl = audioFmt->getString("url");
            headerSourceObj = audioFmt;
            audioOnly = true;
        } else {
            for (const auto& fmt : reqFormats->arrVal) {
                if (fmt.kind == JsonVal::Kind::Object && !fmt.getString("url").empty()) {
                    primaryUrl = fmt.getString("url");
                    headerSourceObj = &fmt;
                    break;
                }
            }
        }
    } else if (!rootUrl.empty()) {
        primaryUrl = rootUrl;
        const std::string vcodec = root.getString("vcodec");
        const std::string acodec = root.getString("acodec");
        if (vcodec == "none" && !acodec.empty() && acodec != "none") {
            audioOnly = true;
        }
    }

    if (primaryUrl.empty()) {
        return Result<ResolvedStream>::failure(makeError(
            MediaErrorCode::UnsupportedFormat,
            L"Resolver output did not contain a playable direct stream URL.",
            L"Missing stream URL in JSON metadata."));
    }

    const auto validated = MediaSource::parse(fromUtf8(primaryUrl));
    if (!validated.succeeded() || !validated.value.isNetwork()) {
        return Result<ResolvedStream>::failure(makeError(
            MediaErrorCode::UnsupportedProtocol,
            L"Resolver returned an invalid or unsafe stream URL."));
    }

    resolved.isAudioOnly = audioOnly;
    resolved.source = validated.value;
    resolved.source.kind = MediaSourceKind::DirectUrl;
    if (!companionAudioUrl.empty()) {
        const auto audioValidated = MediaSource::parse(fromUtf8(companionAudioUrl));
        if (audioValidated.succeeded() && audioValidated.value.isNetwork()) {
            resolved.source.audioLocation = audioValidated.value.location;
        }
    }
    resolved.source.title = !resolved.title.empty() ? resolved.title : originalUrl;
    resolved.source.thumbnailUrl = resolved.thumbnailUrl;
    resolved.source.isAudioOnly = resolved.isAudioOnly;
    resolved.source.isLiveStream = resolved.isLive;
    resolved.source.resolvedFromWeb = true;

    // Extract best storyboard sprite-sheet track (for crisp instant seekbar hover previews)
    if (const JsonVal* allFormats = root.get("formats");
        allFormats && allFormats->kind == JsonVal::Kind::Array) {
        int bestScore = -1;
        for (const auto& fmt : allFormats->arrVal) {
            if (fmt.kind != JsonVal::Kind::Object) continue;
            if (asciiLower(fmt.getString("format_note")) != "storyboard" &&
                fmt.getString("protocol") != "mhtml") {
                continue;
            }
            const int tw = static_cast<int>(fmt.getNumber("width", 0.0));
            const int th = static_cast<int>(fmt.getNumber("height", 0.0));
            const int rows = static_cast<int>(fmt.getNumber("rows", 0.0));
            const int cols = static_cast<int>(fmt.getNumber("columns", 0.0));
            const JsonVal* frags = fmt.get("fragments");
            if (tw <= 0 || th <= 0 || rows <= 0 || cols <= 0 ||
                !frags || frags->kind != JsonVal::Kind::Array || frags->arrVal.empty()) {
                continue;
            }
            // Prefer ~160-320px wide tiles (sb0 320x180 or sb1 160x90) over tiny 48x27 sb3
            const int score = (tw <= 320) ? (1000 + tw) : (1000 - std::abs(tw - 240));
            if (score > bestScore) {
                StoryboardTrack candidateTrack;
                candidateTrack.tileWidth = tw;
                candidateTrack.tileHeight = th;
                candidateTrack.rows = rows;
                candidateTrack.columns = cols;
                for (const auto& frag : frags->arrVal) {
                    if (frag.kind != JsonVal::Kind::Object) continue;
                    const std::string fUrl = frag.getString("url");
                    if (fUrl.empty()) continue;
                    candidateTrack.fragments.push_back({fromUtf8(fUrl), frag.getNumber("duration", 0.0)});
                }
                if (candidateTrack.valid()) {
                    resolved.source.storyboard = std::move(candidateTrack);
                    bestScore = score;
                }
            }
        }
    }
    applyHttpHeaders(headerSourceObj->get("http_headers"), resolved.source);
    if (resolved.source.userAgent.empty() && resolved.source.referrer.empty() && resolved.source.httpHeaders.empty()) {
        applyHttpHeaders(root.get("http_headers"), resolved.source);
    }

    return Result<ResolvedStream>::success(std::move(resolved));
}

namespace {

std::wstring decodeYtdlpOutput(const std::string& raw) {
    if (raw.empty()) return {};
    const int utf8Len = MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS, raw.data(), static_cast<int>(raw.size()), nullptr, 0);
    if (utf8Len > 0) {
        std::wstring out(static_cast<size_t>(utf8Len), L'\0');
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, raw.data(), static_cast<int>(raw.size()), out.data(), utf8Len);
        return out;
    }
    // Python on Windows may emit CP_ACP (e.g., Windows-1252 0x92 right apostrophe) to non-TTY pipes.
    const int acpLen = MultiByteToWideChar(CP_ACP, 0, raw.data(), static_cast<int>(raw.size()), nullptr, 0);
    if (acpLen > 0) {
        std::wstring out(static_cast<size_t>(acpLen), L'\0');
        MultiByteToWideChar(CP_ACP, 0, raw.data(), static_cast<int>(raw.size()), out.data(), acpLen);
        return out;
    }
    return fromUtf8(raw);
}

}  // namespace

std::vector<std::wstring> YtdlpResolver::buildResolveArgs(const std::filesystem::path& exe,
                                                          const std::wstring& cleanUrl,
                                                          const YtdlpResolveOptions& options) {
    const bool playlistMode = isLikelyPlaylistOnlyUrl(cleanUrl);
    std::vector<std::wstring> args = {
        exe.wstring(),
        playlistMode ? L"--flat-playlist" : L"--no-playlist",
        L"--no-warnings",
        L"--dump-single-json",
        L"-f",
        L"bv*[vcodec!=none]+ba[acodec!=none]/b[vcodec!=none][acodec!=none]/ba[acodec!=none]/b",
        L"--socket-timeout",
        std::to_wstring(std::clamp(options.timeoutSeconds, 3, 90))
    };
    if (playlistMode) {
        args.push_back(L"--playlist-items");
        args.push_back(L"1-100");
    }

    std::error_code ec;
    const auto ffmpegInDir = exe.parent_path() / L"ffmpeg.exe";
    if (!exe.empty() && std::filesystem::exists(ffmpegInDir, ec)) {
        args.push_back(L"--ffmpeg-location");
        args.push_back(exe.parent_path().wstring());
    }

    std::wstring jsRuntimeName;
    const auto jsRuntimeExe = findJsRuntime(&jsRuntimeName);
    if (!jsRuntimeExe.empty() && !jsRuntimeName.empty()) {
        args.push_back(L"--js-runtimes");
        args.push_back(jsRuntimeName + L":" + jsRuntimeExe.wstring());
    }

    const std::wstring cookiesFile = trim(options.cookiesFile);
    const std::wstring cookiesBrowser = toLower(trim(options.cookiesBrowser));
    if (!cookiesFile.empty()) {
        args.push_back(L"--cookies");
        args.push_back(cookiesFile);
    } else if (!cookiesBrowser.empty() && cookiesBrowser != L"none") {
        args.push_back(L"--cookies-from-browser");
        args.push_back(cookiesBrowser);
    }

    const std::wstring proxyUrl = trim(options.proxyUrl);
    if (!proxyUrl.empty()) {
        args.push_back(L"--proxy");
        args.push_back(proxyUrl);
    }

    const std::wstring ua = trim(options.userAgent);
    if (!ua.empty()) {
        args.push_back(L"--user-agent");
        args.push_back(ua);
    }

    args.push_back(L"--");
    args.push_back(cleanUrl);
    return args;
}

MediaError YtdlpResolver::classifyResolveFailure(const std::string& rawOutput) {
    const std::wstring tech = decodeYtdlpOutput(rawOutput.substr(0, 750));
    const std::wstring lower = toLower(tech);

    if (lower.find(L"sign in to confirm") != std::wstring::npos ||
        lower.find(L"not a bot") != std::wstring::npos ||
        lower.find(L"use --cookies-from-browser") != std::wstring::npos) {
        return makeError(
            MediaErrorCode::AuthenticationFailed,
            L"YouTube requires signed-in browser cookies to verify this session.",
            tech,
            L"Sign in to YouTube in your browser (Firefox works directly even while open; Chrome/Edge may need a Netscape cookies.txt export). "
            L"Then choose your Browser cookies or Cookies file in File -> Open URL (Ctrl+U) or File -> Preferences.");
    }

    if (lower.find(L"could not copy chrome cookie") != std::wstring::npos ||
        lower.find(L"failed to decrypt") != std::wstring::npos ||
        lower.find(L"dpapi") != std::wstring::npos ||
        lower.find(L"cookie database") != std::wstring::npos ||
        lower.find(L"could not find cookies") != std::wstring::npos) {
        return makeError(
            MediaErrorCode::AuthenticationFailed,
            L"Could not read cookies from the selected browser.",
            tech,
            L"Close that browser completely and retry, switch 'Browser cookies' to Firefox, or select an exported Netscape cookies.txt file.");
    }

    return makeError(
        MediaErrorCode::InvalidSource,
        L"Could not extract a playable stream from this URL.",
        tech,
        L"Verify the link in a browser. If the site requires an account, configure Browser cookies or a cookies.txt file in Open URL or Preferences.");
}

Result<ResolvedStream> YtdlpResolver::resolve(const std::wstring& websiteUrl,
                                              const std::wstring& configuredExePath,
                                              int timeoutSeconds,
                                              std::atomic_bool* cancelFlag,
                                              bool allowAutoDownload) {
    YtdlpResolveOptions opts;
    opts.configuredExePath = configuredExePath;
    opts.timeoutSeconds = timeoutSeconds;
    opts.cancelFlag = cancelFlag;
    opts.allowAutoDownload = allowAutoDownload;
    return resolve(websiteUrl, opts);
}

Result<ResolvedStream> YtdlpResolver::resolve(const std::wstring& websiteUrl,
                                              const YtdlpResolveOptions& options) {
    const auto parsedInput = MediaSource::parse(websiteUrl);
    if (!parsedInput.succeeded() || !parsedInput.value.isNetwork()) {
        return Result<ResolvedStream>::failure(makeError(
            MediaErrorCode::InvalidSource,
            L"Only valid HTTP/HTTPS URLs can be passed to the external resolver."));
    }

    const auto exeResult = options.allowAutoDownload
        ? ensureExecutable(options.configuredExePath)
        : [&]() -> Result<std::filesystem::path> {
              const auto p = findExecutable(options.configuredExePath);
              if (!p.empty()) return Result<std::filesystem::path>::success(p);
              return Result<std::filesystem::path>::failure(makeError(
                  MediaErrorCode::DependencyMissing,
                  L"yt-dlp.exe was not found on PATH or in Preferences.",
                  L"External URL resolver unavailable.",
                  L"Install yt-dlp.exe or configure its path in File -> Preferences -> Network."));
          }();
    if (!exeResult.succeeded()) {
        return Result<ResolvedStream>::failure(exeResult.error);
    }
    const std::filesystem::path exe = exeResult.value;
    const std::vector<std::wstring> args = buildResolveArgs(exe, parsedInput.value.location, options);

    std::wstring cmdLine;
    for (size_t i = 0; i < args.size(); ++i) {
        if (i > 0) cmdLine.push_back(L' ');
        cmdLine += quoteWin32Arg(args[i]);
    }

    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE stdoutRead = nullptr, stdoutWrite = nullptr;
    HANDLE stderrRead = nullptr, stderrWrite = nullptr;
    if (!CreatePipe(&stdoutRead, &stdoutWrite, &sa, 0)) {
        return Result<ResolvedStream>::failure(makeError(MediaErrorCode::Unknown, L"Could not create resolver stdout pipe."));
    }
    if (!CreatePipe(&stderrRead, &stderrWrite, &sa, 0)) {
        CloseHandle(stdoutRead);
        CloseHandle(stdoutWrite);
        return Result<ResolvedStream>::failure(makeError(MediaErrorCode::Unknown, L"Could not create resolver stderr pipe."));
    }
    SetHandleInformation(stdoutRead, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(stderrRead, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{sizeof(si)};
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.hStdOutput = stdoutWrite;
    si.hStdError = stderrWrite;
    si.wShowWindow = SW_HIDE;

    PROCESS_INFORMATION pi{};
    const BOOL started = CreateProcessW(
        exe.c_str(), cmdLine.data(), nullptr, nullptr, TRUE,
        CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(stdoutWrite);
    CloseHandle(stderrWrite);

    if (!started) {
        CloseHandle(stdoutRead);
        CloseHandle(stderrRead);
        return Result<ResolvedStream>::failure(makeError(
            MediaErrorCode::DependencyMissing,
            L"Could not start yt-dlp resolver.",
            L"CreateProcessW failed",
            {},
            HRESULT_FROM_WIN32(GetLastError())));
    }

    std::string stdoutBuf;
    std::string stderrBuf;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(std::clamp(options.timeoutSeconds, 3, 90));
    bool timedOut = false;
    bool cancelled = false;

    constexpr size_t kMaxStdoutBytes = 64 * 1024 * 1024;
    for (;;) {
        if (options.cancelFlag && options.cancelFlag->load()) {
            cancelled = true;
            TerminateProcess(pi.hProcess, 1);
            break;
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            timedOut = true;
            TerminateProcess(pi.hProcess, 1);
            break;
        }
        drainPipe(stdoutRead, stdoutBuf, kMaxStdoutBytes);
        drainPipe(stderrRead, stderrBuf, 256 * 1024);
        if (WaitForSingleObject(pi.hProcess, 40) == WAIT_OBJECT_0) {
            for (int flushPass = 0; flushPass < 4; ++flushPass) {
                drainPipe(stdoutRead, stdoutBuf, kMaxStdoutBytes);
                drainPipe(stderrRead, stderrBuf, 256 * 1024);
                DWORD remOut = 0;
                if (!PeekNamedPipe(stdoutRead, nullptr, 0, nullptr, &remOut, nullptr) || remOut == 0) {
                    if (flushPass > 0) break;
                    Sleep(15);
                }
            }
            break;
        }
    }

    DWORD exitCode = 1;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    CloseHandle(stdoutRead);
    CloseHandle(stderrRead);

    if (cancelled) {
        return Result<ResolvedStream>::failure(makeError(MediaErrorCode::Cancelled, L"URL resolution was cancelled."));
    }
    if (timedOut) {
        return Result<ResolvedStream>::failure(makeError(MediaErrorCode::Timeout, L"URL resolver timed out."));
    }
    if (exitCode != 0) {
        Logger::warn(L"yt-dlp failed for URL: " + sanitizeUrlForLog(websiteUrl));
        const std::string errMsg = !stderrBuf.empty() ? stderrBuf : stdoutBuf;
        return Result<ResolvedStream>::failure(classifyResolveFailure(errMsg));
    }

    return parseJsonOutput(stdoutBuf, parsedInput.value.location);
}

}  // namespace aurora
