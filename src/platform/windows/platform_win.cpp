#include "../platform.h"
#include "../../utilities/string_utils.h"

#include <windows.h>
#include <shlobj.h>
#include <winhttp.h>
#include <algorithm>
#include <chrono>

namespace aurora::platform {
namespace {

void drainPipe(HANDLE pipe, std::string& dst, size_t maxBytes, const std::function<void(const char*, size_t)>& onChunk = {}) {
    DWORD avail = 0;
    while (PeekNamedPipe(pipe, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
        char buf[4096];
        DWORD read = 0;
        if (!ReadFile(pipe, buf, sizeof(buf), &read, nullptr) || read == 0) break;
        if (onChunk) onChunk(buf, static_cast<size_t>(read));
        if (dst.size() < maxBytes) {
            const size_t take = (std::min)(static_cast<size_t>(read), maxBytes - dst.size());
            dst.append(buf, take);
        }
    }
}

std::filesystem::path knownAppDataSubdir(const wchar_t* sub) {
    wchar_t appData[MAX_PATH]{};
    const DWORD len = GetEnvironmentVariableW(L"APPDATA", appData, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) {
        return std::filesystem::temp_directory_path() / L"AuroraPlayer" / sub;
    }
    std::filesystem::path base = std::filesystem::path(appData) / L"AuroraPlayer";
    return (sub && *sub) ? (base / sub) : base;
}

}  // namespace

std::filesystem::path configDir() {
    return knownAppDataSubdir(L"");
}

std::filesystem::path dataDir() {
    return knownAppDataSubdir(L"");
}

std::filesystem::path stateDir() {
    return knownAppDataSubdir(L"logs");
}

std::filesystem::path toolsDir() {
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

std::filesystem::path thumbnailsDir() {
    return knownAppDataSubdir(L"thumbnails");
}

std::filesystem::path executablePath() {
    wchar_t buf[MAX_PATH]{};
    const DWORD len = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    if (len == 0) return {};
    return std::filesystem::path(buf);
}

std::filesystem::path findOnPath(const std::wstring& exeName) {
    if (exeName.empty()) return {};
    wchar_t found[MAX_PATH]{};
    if (SearchPathW(nullptr, exeName.c_str(), nullptr, MAX_PATH, found, nullptr) > 0) {
        return std::filesystem::path(found);
    }
    return {};
}

void debugLog(const std::wstring& line) {
    OutputDebugStringW((line + L"\n").c_str());
}

std::wstring decodeProcessOutput(const std::string& raw) {
    if (raw.empty()) return {};
    const int utf8Len = MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS, raw.data(), static_cast<int>(raw.size()), nullptr, 0);
    if (utf8Len > 0) {
        std::wstring out(static_cast<size_t>(utf8Len), L'\0');
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, raw.data(), static_cast<int>(raw.size()), out.data(), utf8Len);
        return out;
    }
    const int acpLen = MultiByteToWideChar(CP_ACP, 0, raw.data(), static_cast<int>(raw.size()), nullptr, 0);
    if (acpLen > 0) {
        std::wstring out(static_cast<size_t>(acpLen), L'\0');
        MultiByteToWideChar(CP_ACP, 0, raw.data(), static_cast<int>(raw.size()), out.data(), acpLen);
        return out;
    }
    return fromUtf8(raw);
}

std::wstring quoteProcessArg(const std::wstring& arg) {
    if (!arg.empty() && arg.find_first_of(L" \t\n\v\"") == std::wstring::npos) {
        return arg;
    }
    std::wstring quoted = L"\"";
    for (auto it = arg.begin();; ++it) {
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

HttpResponse httpGet(const std::wstring& url, int timeoutMs, size_t maxBytes) {
    HttpResponse res;
    if (url.empty()) return res;

    URL_COMPONENTSW uc{sizeof(uc)};
    wchar_t hostBuf[512]{};
    wchar_t pathBuf[2048]{};
    uc.lpszHostName = hostBuf;
    uc.dwHostNameLength = static_cast<DWORD>(std::size(hostBuf));
    uc.lpszUrlPath = pathBuf;
    uc.dwUrlPathLength = static_cast<DWORD>(std::size(pathBuf));
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc)) return res;

    HINTERNET session = WinHttpOpen(L"AuroraPlayer/1.0.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                    WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) return res;
    const int to = std::clamp(timeoutMs, 1000, 60000);
    WinHttpSetTimeouts(session, to, to, to, to);

    HINTERNET conn = WinHttpConnect(session, hostBuf, uc.nPort, 0);
    if (conn) {
        const DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
        HINTERNET req = WinHttpOpenRequest(conn, L"GET", pathBuf[0] ? pathBuf : L"/", nullptr,
                                           WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
        if (req) {
            if (WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
                WinHttpReceiveResponse(req, nullptr)) {
                DWORD status = 0;
                DWORD statusLen = sizeof(status);
                WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                    WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusLen, WINHTTP_NO_HEADER_INDEX);
                res.statusCode = static_cast<long>(status);

                wchar_t ctBuf[256]{};
                DWORD ctLen = sizeof(ctBuf);
                if (WinHttpQueryHeaders(req, WINHTTP_QUERY_CONTENT_TYPE, WINHTTP_HEADER_NAME_BY_INDEX,
                                        ctBuf, &ctLen, WINHTTP_NO_HEADER_INDEX)) {
                    res.contentType = toUtf8(ctBuf);
                }

                if (res.ok()) {
                    DWORD avail = 0;
                    while (WinHttpQueryDataAvailable(req, &avail) && avail > 0) {
                        if (res.body.size() >= maxBytes) break;
                        const size_t prev = res.body.size();
                        const size_t take = (std::min)(static_cast<size_t>(avail), maxBytes - prev);
                        res.body.resize(prev + take);
                        DWORD read = 0;
                        if (!WinHttpReadData(req, res.body.data() + prev, static_cast<DWORD>(take), &read) || read == 0) {
                            res.body.resize(prev);
                            break;
                        }
                        res.body.resize(prev + read);
                    }
                }
            }
            WinHttpCloseHandle(req);
        }
        WinHttpCloseHandle(conn);
    }
    WinHttpCloseHandle(session);
    return res;
}

std::string httpHeadContentType(const std::wstring& url, int timeoutSeconds) {
    URL_COMPONENTSW uc{sizeof(uc)};
    wchar_t host[256]{};
    wchar_t path[2048]{};
    uc.lpszHostName = host;
    uc.dwHostNameLength = static_cast<DWORD>(std::size(host));
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = static_cast<DWORD>(std::size(path));
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc)) return {};

    HINTERNET session = WinHttpOpen(L"AuroraPlayer/1.0.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                    WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) return {};
    const DWORD toMs = static_cast<DWORD>(std::clamp(timeoutSeconds, 1, 15) * 1000);
    WinHttpSetTimeouts(session, toMs, toMs, toMs, toMs);

    std::string contentType;
    HINTERNET conn = WinHttpConnect(session, host, uc.nPort, 0);
    if (conn) {
        const DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
        HINTERNET req = WinHttpOpenRequest(conn, L"HEAD", path[0] ? path : L"/", nullptr,
                                           WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
        if (req) {
            if (WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
                WinHttpReceiveResponse(req, nullptr)) {
                wchar_t ctBuf[256]{};
                DWORD ctLen = sizeof(ctBuf);
                if (WinHttpQueryHeaders(req, WINHTTP_QUERY_CONTENT_TYPE, WINHTTP_HEADER_NAME_BY_INDEX,
                                        ctBuf, &ctLen, WINHTTP_NO_HEADER_INDEX)) {
                    contentType = toUtf8(ctBuf);
                }
            }
            WinHttpCloseHandle(req);
        }
        WinHttpCloseHandle(conn);
    }
    WinHttpCloseHandle(session);

    const size_t semi = contentType.find(';');
    if (semi != std::string::npos) contentType = contentType.substr(0, semi);
    std::string lowered;
    for (unsigned char ch : contentType) {
        if (!std::isspace(ch)) lowered.push_back(static_cast<char>(std::tolower(ch)));
    }
    return lowered;
}

ProcessResult runProcess(const std::filesystem::path& exe,
                         const std::vector<std::wstring>& args,
                         const ProcessOptions& options) {
    ProcessResult res;
    std::wstring cmdLine = quoteProcessArg(exe.wstring());
    for (const auto& a : args) {
        cmdLine.push_back(L' ');
        cmdLine += quoteProcessArg(a);
    }

    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE stdoutRead = nullptr, stdoutWrite = nullptr;
    HANDLE stderrRead = nullptr, stderrWrite = nullptr;
    if (!CreatePipe(&stdoutRead, &stdoutWrite, &sa, 0)) {
        res.osError = static_cast<std::int32_t>(HRESULT_FROM_WIN32(GetLastError()));
        return res;
    }
    if (!CreatePipe(&stderrRead, &stderrWrite, &sa, 0)) {
        res.osError = static_cast<std::int32_t>(HRESULT_FROM_WIN32(GetLastError()));
        CloseHandle(stdoutRead);
        CloseHandle(stdoutWrite);
        return res;
    }
    SetHandleInformation(stdoutRead, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(stderrRead, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{sizeof(si)};
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.hStdOutput = stdoutWrite;
    si.hStdError = options.mergeStderrToStdout ? stdoutWrite : stderrWrite;
    si.wShowWindow = SW_HIDE;

    PROCESS_INFORMATION pi{};
    const std::wstring workDir = options.workingDirectory.empty() ? std::wstring{} : options.workingDirectory.wstring();
    const BOOL started = CreateProcessW(
        exe.c_str(), cmdLine.data(), nullptr, nullptr, TRUE,
        CREATE_NO_WINDOW, nullptr, workDir.empty() ? nullptr : workDir.c_str(), &si, &pi);
    CloseHandle(stdoutWrite);
    CloseHandle(stderrWrite);

    if (!started) {
        res.osError = static_cast<std::int32_t>(HRESULT_FROM_WIN32(GetLastError()));
        CloseHandle(stdoutRead);
        CloseHandle(stderrRead);
        return res;
    }

    res.started = true;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(std::clamp(options.timeoutSeconds, 1, 86400));
    for (;;) {
        if (options.cancelFlag && options.cancelFlag->load()) {
            res.cancelled = true;
            TerminateProcess(pi.hProcess, 1);
            break;
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            res.timedOut = true;
            TerminateProcess(pi.hProcess, 1);
            break;
        }
        drainPipe(stdoutRead, res.stdoutData, options.maxStdoutBytes, options.onStdoutChunk);
        if (!options.mergeStderrToStdout) drainPipe(stderrRead, res.stderrData, options.maxStderrBytes);
        if (WaitForSingleObject(pi.hProcess, 40) == WAIT_OBJECT_0) {
            for (int flushPass = 0; flushPass < 4; ++flushPass) {
                drainPipe(stdoutRead, res.stdoutData, options.maxStdoutBytes, options.onStdoutChunk);
                if (!options.mergeStderrToStdout) drainPipe(stderrRead, res.stderrData, options.maxStderrBytes);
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
    res.exitCode = static_cast<int>(exitCode);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    CloseHandle(stdoutRead);
    CloseHandle(stderrRead);
    return res;
}

}  // namespace aurora::platform
