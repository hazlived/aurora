#include "media_source.h"
#include "../utilities/string_utils.h"

#include <algorithm>
#include <array>
#include <filesystem>

namespace aurora {
namespace {

bool isAllowedNetworkScheme(const std::wstring& scheme) {
    static constexpr std::array<const wchar_t*, 10> allowed = {
        L"http", L"https", L"rtsp", L"rtsps", L"rtmp", L"rtmps", L"rtp", L"udp", L"tcp", L"srt"
    };
    if (scheme == L"mms" || scheme == L"mmsh" || scheme == L"smb") return true;
    return std::find(allowed.begin(), allowed.end(), scheme) != allowed.end();
}

bool isStreamingProtocolScheme(const std::wstring& scheme) {
    static constexpr std::array<const wchar_t*, 10> protocols = {
        L"rtsp", L"rtsps", L"rtmp", L"rtmps", L"rtp", L"udp", L"tcp", L"srt", L"mms", L"mmsh"
    };
    return std::find(protocols.begin(), protocols.end(), scheme) != protocols.end();
}

std::wstring extractPathBeforeQuery(const std::wstring& url) {
    const size_t schemePos = url.find(L"://");
    const size_t start = schemePos == std::wstring::npos ? 0 : schemePos + 3;
    const size_t qPos = url.find_first_of(L"?#", start);
    return toLower(url.substr(0, qPos));
}

std::wstring extractHostLower(const std::wstring& url) {
    const size_t schemePos = url.find(L"://");
    if (schemePos == std::wstring::npos) return {};
    const size_t start = schemePos + 3;
    const size_t atPos = url.find(L'@', start);
    const size_t slashPos = url.find_first_of(L"/?#", start);
    const size_t hostStart = (atPos != std::wstring::npos && atPos < slashPos) ? (atPos + 1) : start;
    const size_t colonPos = url.find(L':', hostStart);
    const size_t hostEnd = (colonPos != std::wstring::npos && colonPos < slashPos) ? colonPos : slashPos;
    return toLower(url.substr(hostStart, hostEnd == std::wstring::npos ? std::wstring::npos : hostEnd - hostStart));
}

bool isKnownVideoHost(const std::wstring& host) {
    static constexpr std::array<const wchar_t*, 24> hosts = {
        L"youtube.com", L"youtu.be", L"music.youtube.com", L"gaming.youtube.com",
        L"twitch.tv", L"clips.twitch.tv", L"vimeo.com", L"player.vimeo.com",
        L"dailymotion.com", L"dai.ly", L"soundcloud.com", L"bandcamp.com",
        L"tiktok.com", L"instagram.com", L"facebook.com", L"fb.watch",
        L"twitter.com", L"x.com", L"reddit.com", L"v.redd.it",
        L"bilibili.com", L"b23.tv", L"rumble.com", L"odysee.com"
    };
    for (const wchar_t* h : hosts) {
        if (host == h) return true;
        const std::wstring suffix = std::wstring(L".") + h;
        if (host.size() > suffix.size() && host.compare(host.size() - suffix.size(), suffix.size(), suffix) == 0) {
            return true;
        }
    }
    return false;
}

bool looksLikeDirectMediaUrlPath(const std::wstring& lowerPath) {
    const size_t schemePos = lowerPath.find(L"://");
    const size_t hostEnd = lowerPath.find(L'/', schemePos == std::wstring::npos ? 0 : schemePos + 3);
    if (hostEnd == std::wstring::npos) return false;
    const size_t slash = lowerPath.rfind(L'/');
    const size_t dot = lowerPath.rfind(L'.');
    if (dot == std::wstring::npos || dot < slash) return false;
    const std::wstring ext = lowerPath.substr(dot);
    if (ext == L".m3u8" || ext == L".mpd" || ext == L".ism" || ext == L".ts") return true;
    return MediaSource::isSupportedMediaExtension(ext);
}

bool looksLikeBareWebUrl(const std::wstring& input) {
    if (input.empty()) return false;
    if (input.find(L"://") != std::wstring::npos) return false;
    if (input.size() >= 2 && input[1] == L':') return false;
    if (input.find(L'\\') != std::wstring::npos) return false;
    if (input.find_first_of(L" \t\r\n") != std::wstring::npos) return false;
    if (input.front() == L'.' || input.front() == L'/') return false;

    const size_t slash = input.find(L'/');
    const std::wstring host = toLower(slash == std::wstring::npos ? input : input.substr(0, slash));
    const size_t dot = host.rfind(L'.');
    if (dot == std::wstring::npos || dot == 0 || dot + 1 >= host.size()) return false;
    const std::wstring tld = host.substr(dot);
    if (slash == std::wstring::npos &&
        (MediaSource::isSupportedMediaExtension(tld) || MediaSource::isSupportedPlaylistExtension(tld))) {
        return false;
    }
    if (host.rfind(L"www.", 0) == 0 || isKnownVideoHost(host)) return true;
    if (slash != std::wstring::npos && host.find(L'.') != std::wstring::npos) {
        const std::wstring bareTld = host.substr(dot + 1);
        return bareTld.size() >= 2 && bareTld.size() <= 8;
    }
    return false;
}

}  // namespace

std::wstring MediaSource::normalizeUrlInput(const std::wstring& rawInput) {
    std::wstring input = trim(rawInput);
    if (input.size() >= 2 && input.front() == L'"' && input.back() == L'"') {
        input = trim(input.substr(1, input.size() - 2));
    }
    if (input.empty()) return {};
    if (looksLikeBareWebUrl(input)) {
        std::error_code ec;
        if (!std::filesystem::exists(std::filesystem::path(input), ec)) {
            return L"https://" + input;
        }
    }
    return input;
}

bool MediaSource::isSupportedMediaExtension(const std::wstring& extLower) {
    static constexpr std::array<const wchar_t*, 36> exts = {
        L".mp4", L".m4v", L".mkv", L".webm", L".avi", L".mov", L".wmv", L".flv",
        L".ts", L".m2ts", L".mts", L".vob", L".mpg", L".mpeg", L".3gp", L".3g2",
        L".ogv", L".ogg", L".oga", L".opus", L".mp3", L".aac", L".m4a", L".flac",
        L".wav", L".wma", L".alac", L".ac3", L".eac3", L".dts", L".mka", L".asf",
        L".rm", L".rmvb", L".divx", L".y4m"
    };
    return std::find(exts.begin(), exts.end(), extLower) != exts.end();
}

bool MediaSource::isSupportedPlaylistExtension(const std::wstring& extLower) {
    static constexpr std::array<const wchar_t*, 4> exts = {L".m3u", L".m3u8", L".pls", L".xspf"};
    return std::find(exts.begin(), exts.end(), extLower) != exts.end();
}

bool MediaSource::isSupportedSubtitleExtension(const std::wstring& extLower) {
    static constexpr std::array<const wchar_t*, 7> exts = {
        L".srt", L".ass", L".ssa", L".vtt", L".sub", L".idx", L".smi"
    };
    return std::find(exts.begin(), exts.end(), extLower) != exts.end();
}

Result<MediaSource> MediaSource::parse(const std::wstring& rawInput) {
    std::wstring input = normalizeUrlInput(rawInput);
    if (input.empty()) {
        return Result<MediaSource>::failure(
            makeError(MediaErrorCode::InvalidSource, L"No media source was provided.", L"Empty input string."));
    }

    // Check for capture prefixes explicitly created by Phase 10 utilities
    if (input.rfind(L"avdevice://", 0) == 0 || input.rfind(L"screen://", 0) == 0) {
        MediaSource src;
        src.location = input;
        src.kind = MediaSourceKind::CaptureDevice;
        src.scheme = input.substr(0, input.find(L':'));
        return Result<MediaSource>::success(std::move(src));
    }

    // Convert file:// URL to local path
    if (toLower(input).rfind(L"file://", 0) == 0) {
        std::wstring pathPart = input.substr(7);
#ifdef _WIN32
        if (!pathPart.empty() && pathPart.front() == L'/' && pathPart.size() > 2 && pathPart[2] == L':') {
            pathPart.erase(pathPart.begin());
        }
        std::replace(pathPart.begin(), pathPart.end(), L'/', L'\\');
#endif
        input = pathPart;
    }

    // Detect URI scheme (e.g., http://, rtsp://, javascript:, etc.)
    const size_t colonPos = input.find(L':');
    const bool isWindowsDrive = (input.size() >= 2 && input[1] == L':');
    const bool isUncPath = (input.rfind(L"\\\\", 0) == 0);
    if (!isWindowsDrive && !isUncPath && colonPos != std::wstring::npos && colonPos > 0) {
        const std::wstring scheme = toLower(input.substr(0, colonPos));
        const bool hasDoubleSlash = input.size() > colonPos + 2 && input[colonPos + 1] == L'/' && input[colonPos + 2] == L'/';
        if (hasDoubleSlash || scheme == L"javascript" || scheme == L"data" || scheme == L"vbscript") {
            if (!isAllowedNetworkScheme(scheme)) {
                return Result<MediaSource>::failure(makeError(
                    MediaErrorCode::UnsupportedProtocol,
                    L"The URL scheme '" + scheme + L"' is not supported.",
                    L"Scheme rejected: " + scheme,
                    L"Use http://, https://, rtsp://, rtmp://, udp://, tcp://, srt://, or a local file path."));
            }
            if (!hasDoubleSlash || input.size() <= colonPos + 3) {
                return Result<MediaSource>::failure(makeError(
                    MediaErrorCode::InvalidSource,
                    L"The network URL is incomplete.",
                    L"Malformed URL: " + sanitizeUrlForLog(input)));
            }

            MediaSource src;
            src.location = input;
            src.scheme = scheme;
            const std::wstring lowerPath = extractPathBeforeQuery(input);
            const std::wstring host = extractHostLower(input);
            if (isStreamingProtocolScheme(scheme)) {
                src.kind = MediaSourceKind::StreamProtocol;
            } else if (lowerPath.size() >= 4 &&
                       (lowerPath.rfind(L".m3u") == lowerPath.size() - 4 ||
                        lowerPath.rfind(L".pls") == lowerPath.size() - 4)) {
                src.kind = MediaSourceKind::PlaylistUrl;
            } else if (lowerPath.size() >= 5 && lowerPath.rfind(L".m3u8") == lowerPath.size() - 5) {
                // HLS manifest plays directly via libmpv/FFmpeg
                src.kind = MediaSourceKind::DirectUrl;
            } else if (looksLikeDirectMediaUrlPath(lowerPath)) {
                src.kind = MediaSourceKind::DirectUrl;
            } else if (scheme == L"http" || scheme == L"https") {
                if (isKnownVideoHost(host)) {
                    src.kind = MediaSourceKind::WebsiteUrl;
                } else {
                    // Extensionless HTTP/HTTPS URL: classify as WebsiteUrl so Aurora can sniff
                    // Content-Type / resolve pages and cleanly fall back to direct libmpv playback.
                    src.kind = MediaSourceKind::WebsiteUrl;
                }
            } else {
                src.kind = MediaSourceKind::StreamProtocol;
            }
            return Result<MediaSource>::success(std::move(src));
        }
    }

    // Local filesystem path (including SMB UNC path \\server\share\file)
    std::error_code ec;
    const std::filesystem::path fsPath = pathFromWide(input);
    if (!std::filesystem::exists(fsPath, ec)) {
        return Result<MediaSource>::failure(makeError(
            MediaErrorCode::FileNotFound,
            L"The selected file or folder could not be found.",
            L"Path does not exist: " + input,
            L"Check that the file has not been moved or the drive disconnected."));
    }

    MediaSource src;
    src.location = pathToWide(fsPath);
    src.title = pathToWide(fsPath.filename());
    if (std::filesystem::is_directory(fsPath, ec)) {
        src.kind = MediaSourceKind::Folder;
    } else {
        const std::wstring ext = toLower(pathToWide(fsPath.extension()));
        if (isSupportedPlaylistExtension(ext)) {
            src.kind = MediaSourceKind::PlaylistFile;
        } else {
            src.kind = MediaSourceKind::LocalFile;
        }
    }
    return Result<MediaSource>::success(std::move(src));
}

}  // namespace aurora
