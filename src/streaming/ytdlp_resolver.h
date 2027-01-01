#pragma once

#include "../media/media_source.h"
#include "../utilities/error.h"
#include <atomic>
#include <filesystem>
#include <string>
#include <vector>

namespace aurora {

struct ResolvedPlaylistEntry {
    std::wstring url;
    std::wstring title;
    double durationSeconds = 0.0;
};

struct ResolvedStream {
    MediaSource source;
    std::wstring title;
    std::wstring uploader;
    std::wstring thumbnailUrl;
    double durationSeconds = 0.0;
    bool isAudioOnly = false;
    bool isLive = false;
    std::vector<ResolvedPlaylistEntry> playlistEntries;
};

struct YtdlpResolveOptions {
    std::wstring configuredExePath;
    int timeoutSeconds = 30;
    std::atomic_bool* cancelFlag = nullptr;
    bool allowAutoDownload = false;
    std::wstring cookiesBrowser;
    std::wstring cookiesFile;
    std::wstring proxyUrl;
    std::wstring userAgent;
};

class YtdlpResolver {
public:
    static std::filesystem::path findExecutable(const std::wstring& configuredPath = {});
    static std::filesystem::path findJsRuntime(std::wstring* runtimeNameOut = nullptr);
    static Result<std::filesystem::path> ensureExecutable(const std::wstring& configuredPath = {});
    static std::string probeHttpContentType(const std::wstring& url, int timeoutSeconds = 4);
    static bool isDirectMediaContentType(const std::string& contentType);

    static std::vector<std::wstring> buildResolveArgs(const std::filesystem::path& exe,
                                                      const std::wstring& cleanUrl,
                                                      const YtdlpResolveOptions& options);
    static MediaError classifyResolveFailure(const std::string& rawOutput);

    static Result<ResolvedStream> parseJsonOutput(const std::string& jsonUtf8, const std::wstring& originalUrl = {});
    static Result<ResolvedStream> resolve(const std::wstring& websiteUrl,
                                          const YtdlpResolveOptions& options);
    static Result<ResolvedStream> resolve(const std::wstring& websiteUrl,
                                          const std::wstring& configuredExePath = {},
                                          int timeoutSeconds = 30,
                                          std::atomic_bool* cancelFlag = nullptr,
                                          bool allowAutoDownload = false);
    static std::wstring quoteWin32Arg(const std::wstring& arg);
};

}  // namespace aurora
