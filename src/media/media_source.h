#pragma once

#include "../utilities/error.h"
#include <string>
#include <vector>

namespace aurora {

enum class MediaSourceKind {
    Unknown = 0,
    LocalFile,
    Folder,
    DirectUrl,
    StreamProtocol,
    PlaylistFile,
    PlaylistUrl,
    WebsiteUrl,
    CaptureDevice
};

struct MediaSource {
    std::wstring location;
    std::wstring title;
    MediaSourceKind kind = MediaSourceKind::Unknown;
    std::wstring scheme;
    std::wstring userAgent;
    std::wstring referrer;
    std::wstring proxy;
    int networkCacheMs = 0;

    // Extended streaming / resolved-web metadata
    std::wstring audioLocation;
    std::wstring thumbnailUrl;
    std::vector<std::wstring> httpHeaders;
    bool isAudioOnly = false;
    bool isLiveStream = false;
    bool resolvedFromWeb = false;
    bool directFallbackAttempted = false;

    bool isNetwork() const {
        return kind == MediaSourceKind::DirectUrl ||
               kind == MediaSourceKind::StreamProtocol ||
               kind == MediaSourceKind::PlaylistUrl ||
               kind == MediaSourceKind::WebsiteUrl;
    }

    static std::wstring normalizeUrlInput(const std::wstring& rawInput);
    static Result<MediaSource> parse(const std::wstring& rawInput);
    static bool isSupportedMediaExtension(const std::wstring& extLower);
    static bool isSupportedPlaylistExtension(const std::wstring& extLower);
    static bool isSupportedSubtitleExtension(const std::wstring& extLower);
};

}  // namespace aurora
