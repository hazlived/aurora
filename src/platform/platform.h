#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace aurora::platform {

struct HttpResponse {
    long statusCode = 0;
    std::string contentType;
    std::vector<std::uint8_t> body;

    bool ok() const { return statusCode >= 200 && statusCode < 400; }
};

struct ProcessOptions {
    int timeoutSeconds = 30;
    std::atomic_bool* cancelFlag = nullptr;
    size_t maxStdoutBytes = 64ULL * 1024ULL * 1024ULL;
    size_t maxStderrBytes = 256ULL * 1024ULL;
    std::filesystem::path workingDirectory;
    bool mergeStderrToStdout = false;
    std::function<void(const char*, size_t)> onStdoutChunk;
};

struct ProcessResult {
    bool started = false;
    bool timedOut = false;
    bool cancelled = false;
    int exitCode = 1;
    std::int32_t osError = 0;
    std::string stdoutData;
    std::string stderrData;
};

std::filesystem::path configDir();
std::filesystem::path dataDir();
std::filesystem::path stateDir();
std::filesystem::path toolsDir();
std::filesystem::path thumbnailsDir();
std::filesystem::path executablePath();
std::filesystem::path findOnPath(const std::wstring& exeName);

void debugLog(const std::wstring& line);
std::wstring decodeProcessOutput(const std::string& raw);
std::wstring quoteProcessArg(const std::wstring& arg);

HttpResponse httpGet(const std::wstring& url, int timeoutMs = 8000, size_t maxBytes = 64ULL * 1024ULL * 1024ULL);
std::string httpHeadContentType(const std::wstring& url, int timeoutSeconds = 4);

ProcessResult runProcess(const std::filesystem::path& exe,
                         const std::vector<std::wstring>& args,
                         const ProcessOptions& options = {});

}  // namespace aurora::platform
