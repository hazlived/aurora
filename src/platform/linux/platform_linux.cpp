#include "../platform.h"
#include "../../utilities/string_utils.h"

#include <curl/curl.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>

namespace aurora::platform {
namespace {

std::filesystem::path xdgDir(const char* envName, const char* fallbackRel) {
    if (const char* v = std::getenv(envName); v && *v) {
        return std::filesystem::path(v) / "aurora-player";
    }
    if (const char* home = std::getenv("HOME"); home && *home) {
        return std::filesystem::path(home) / fallbackRel / "aurora-player";
    }
    return std::filesystem::temp_directory_path() / "aurora-player";
}

struct CurlWriteState {
    std::vector<std::uint8_t>* buf = nullptr;
    size_t maxBytes = 0;
};

size_t curlWriteCb(char* ptr, size_t size, size_t nmemb, void* userdata) {
    auto* st = static_cast<CurlWriteState*>(userdata);
    if (!st || !st->buf) return 0;
    const size_t n = size * nmemb;
    if (st->buf->size() >= st->maxBytes) return 0;
    const size_t take = (std::min)(n, st->maxBytes - st->buf->size());
    const size_t prev = st->buf->size();
    st->buf->resize(prev + take);
    std::memcpy(st->buf->data() + prev, ptr, take);
    return take;
}

void readPipeNonBlocking(int fd, std::string& dst, size_t maxBytes, const std::function<void(const char*, size_t)>& onChunk = {}) {
    char buf[4096];
    for (;;) {
        const ssize_t n = read(fd, buf, sizeof(buf));
        if (n > 0) {
            if (onChunk) onChunk(buf, static_cast<size_t>(n));
            if (dst.size() < maxBytes) {
                const size_t take = (std::min)(static_cast<size_t>(n), maxBytes - dst.size());
                dst.append(buf, take);
            }
        } else {
            break;
        }
    }
}

}  // namespace

std::filesystem::path configDir() {
    return xdgDir("XDG_CONFIG_HOME", ".config");
}

std::filesystem::path dataDir() {
    return xdgDir("XDG_DATA_HOME", ".local/share");
}

std::filesystem::path stateDir() {
    return xdgDir("XDG_STATE_HOME", ".local/state") / "logs";
}

std::filesystem::path toolsDir() {
    return dataDir() / "tools";
}

std::filesystem::path thumbnailsDir() {
    return xdgDir("XDG_CACHE_HOME", ".cache") / "thumbnails";
}

std::filesystem::path executablePath() {
    char buf[PATH_MAX]{};
    const ssize_t len = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (len <= 0) return {};
    buf[len] = '\0';
    return std::filesystem::path(buf);
}

std::filesystem::path findOnPath(const std::wstring& exeName) {
    if (exeName.empty()) return {};
    const std::string nameUtf8 = toUtf8(exeName);
    const char* pathEnv = std::getenv("PATH");
    if (!pathEnv) return {};

    std::stringstream ss(pathEnv);
    std::string dir;
    while (std::getline(ss, dir, ':')) {
        if (dir.empty()) continue;
        const std::filesystem::path candidate = std::filesystem::path(dir) / nameUtf8;
        if (access(candidate.c_str(), X_OK) == 0 && std::filesystem::is_regular_file(candidate)) {
            return candidate;
        }
    }
    return {};
}

void debugLog(const std::wstring& line) {
    const std::string utf8 = toUtf8(line);
    std::fprintf(stderr, "%s\n", utf8.c_str());
}

std::wstring decodeProcessOutput(const std::string& raw) {
    if (raw.empty()) return {};
    const std::wstring utf = fromUtf8(raw);
    if (utf.find(L'\xFFFD') == std::wstring::npos) {
        return utf;
    }
    // Fall back to Windows-1252 / Latin-1 when external tools emit non-UTF-8 bytes (e.g. 0x92).
    static constexpr wchar_t kCp1252[32] = {
        0x20AC, 0x0081, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
        0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x008D, 0x017D, 0x008F,
        0x0090, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
        0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x009D, 0x017E, 0x0178
    };
    std::wstring out;
    out.reserve(raw.size());
    for (unsigned char ch : raw) {
        if (ch >= 0x80 && ch <= 0x9F) out.push_back(kCp1252[ch - 0x80]);
        else out.push_back(static_cast<wchar_t>(ch));
    }
    return out;
}

std::wstring quoteProcessArg(const std::wstring& arg) {
    if (!arg.empty() && arg.find_first_of(L" \t\n\v'\"\\$&|;<>()!*?") == std::wstring::npos) {
        return arg;
    }
    std::wstring out = L"'";
    for (wchar_t ch : arg) {
        if (ch == L'\'') out += L"'\\''";
        else out.push_back(ch);
    }
    out.push_back(L'\'');
    return out;
}

HttpResponse httpGet(const std::wstring& url, int timeoutMs, size_t maxBytes) {
    HttpResponse res;
    if (url.empty()) return res;

    CURL* curl = curl_easy_init();
    if (!curl) return res;

    const std::string urlUtf8 = toUtf8(url);
    CurlWriteState st{&res.body, maxBytes};
    curl_easy_setopt(curl, CURLOPT_URL, urlUtf8.c_str());
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "AuroraPlayer/1.0.0");
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 8L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, static_cast<long>(std::clamp(timeoutMs, 1000, 60000)));
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curlWriteCb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &st);

    if (curl_easy_perform(curl) == CURLE_OK) {
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &res.statusCode);
        const char* ct = nullptr;
        if (curl_easy_getinfo(curl, CURLINFO_CONTENT_TYPE, &ct) == CURLE_OK && ct) {
            res.contentType = ct;
        }
    }
    curl_easy_cleanup(curl);
    return res;
}

std::string httpHeadContentType(const std::wstring& url, int timeoutSeconds) {
    CURL* curl = curl_easy_init();
    if (!curl) return {};

    const std::string urlUtf8 = toUtf8(url);
    std::string contentType;
    curl_easy_setopt(curl, CURLOPT_URL, urlUtf8.c_str());
    curl_easy_setopt(curl, CURLOPT_NOBODY, 1L);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "AuroraPlayer/1.0.0");
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, static_cast<long>(std::clamp(timeoutSeconds, 1, 15)));

    if (curl_easy_perform(curl) == CURLE_OK) {
        const char* ct = nullptr;
        if (curl_easy_getinfo(curl, CURLINFO_CONTENT_TYPE, &ct) == CURLE_OK && ct) {
            contentType = ct;
        }
    }
    curl_easy_cleanup(curl);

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
    int outPipe[2]{-1, -1};
    int errPipe[2]{-1, -1};
    if (pipe(outPipe) != 0) {
        res.osError = -errno;
        return res;
    }
    if (pipe(errPipe) != 0) {
        res.osError = -errno;
        close(outPipe[0]);
        close(outPipe[1]);
        return res;
    }

    std::vector<std::string> argUtf8;
    argUtf8.reserve(args.size() + 1);
    argUtf8.push_back(exe.string());
    for (const auto& a : args) argUtf8.push_back(toUtf8(a));

    std::vector<char*> argv;
    argv.reserve(argUtf8.size() + 1);
    for (auto& s : argUtf8) argv.push_back(s.data());
    argv.push_back(nullptr);

    const pid_t pid = fork();
    if (pid < 0) {
        res.osError = -errno;
        close(outPipe[0]);
        close(outPipe[1]);
        close(errPipe[0]);
        close(errPipe[1]);
        return res;
    }

    if (pid == 0) {
        if (!options.workingDirectory.empty()) {
            (void)chdir(options.workingDirectory.c_str());
        }
        dup2(outPipe[1], STDOUT_FILENO);
        dup2(options.mergeStderrToStdout ? outPipe[1] : errPipe[1], STDERR_FILENO);
        close(outPipe[0]);
        close(outPipe[1]);
        close(errPipe[0]);
        close(errPipe[1]);
        execvp(exe.c_str(), argv.data());
        _exit(127);
    }

    close(outPipe[1]);
    close(errPipe[1]);
    fcntl(outPipe[0], F_SETFL, O_NONBLOCK);
    fcntl(errPipe[0], F_SETFL, O_NONBLOCK);
    res.started = true;

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(std::clamp(options.timeoutSeconds, 1, 86400));
    bool outOpen = true;
    bool errOpen = !options.mergeStderrToStdout;
    bool waited = false;
    int status = 0;

    while (outOpen || errOpen) {
        if (options.cancelFlag && options.cancelFlag->load()) {
            res.cancelled = true;
            kill(pid, SIGTERM);
            break;
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            res.timedOut = true;
            kill(pid, SIGTERM);
            break;
        }

        pollfd pfd[2]{};
        nfds_t nfds = 0;
        if (outOpen) { pfd[nfds].fd = outPipe[0]; pfd[nfds].events = POLLIN | POLLHUP; ++nfds; }
        if (errOpen) { pfd[nfds].fd = errPipe[0]; pfd[nfds].events = POLLIN | POLLHUP; ++nfds; }
        poll(pfd, nfds, 40);

        readPipeNonBlocking(outPipe[0], res.stdoutData, options.maxStdoutBytes, options.onStdoutChunk);
        if (errOpen) readPipeNonBlocking(errPipe[0], res.stderrData, options.maxStderrBytes);

        for (nfds_t i = 0; i < nfds; ++i) {
            if ((pfd[i].revents & (POLLHUP | POLLERR | POLLNVAL)) != 0 && (pfd[i].revents & POLLIN) == 0) {
                if (pfd[i].fd == outPipe[0]) outOpen = false;
                if (pfd[i].fd == errPipe[0]) errOpen = false;
            }
        }
        if (!waited && waitpid(pid, &status, WNOHANG) == pid) {
            waited = true;
            readPipeNonBlocking(outPipe[0], res.stdoutData, options.maxStdoutBytes, options.onStdoutChunk);
            if (errOpen) readPipeNonBlocking(errPipe[0], res.stderrData, options.maxStderrBytes);
            if (!outOpen && !errOpen) break;
        }
    }

    if (!waited) {
        if (res.cancelled || res.timedOut) {
            kill(pid, SIGKILL);
        }
        waitpid(pid, &status, 0);
    }
    close(outPipe[0]);
    close(errPipe[0]);

    if (WIFEXITED(status)) res.exitCode = WEXITSTATUS(status);
    else res.exitCode = 1;
    return res;
}

}  // namespace aurora::platform
