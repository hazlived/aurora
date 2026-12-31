#pragma once

#include <windows.h>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace aurora {

enum class TrackType { Video, Audio, Subtitle };

struct StreamInfo {
    int index = -1;
    TrackType type = TrackType::Video;
    std::wstring codec;
    std::wstring codecLongName;
    std::wstring profile;
    int width = 0;
    int height = 0;
    double frameRate = 0.0;
    std::int64_t bitrate = 0;
    int sampleRate = 0;
    int channels = 0;
    std::wstring channelLayout;
    std::wstring pixelFormat;
    std::wstring colorSpace;
    std::wstring colorTransfer;
    std::wstring colorPrimaries;
    std::wstring language;
    std::wstring title;
    bool isDefault = false;
    bool isForced = false;
    bool isHdr = false;
};

struct TrackInfo {
    std::int64_t id = 0;
    TrackType type = TrackType::Audio;
    std::wstring title;
    std::wstring language;
    std::wstring codec;
    int channels = 0;
    int sampleRate = 0;
    int width = 0;
    int height = 0;
    double fps = 0.0;
    bool selected = false;
    bool external = false;
    std::wstring externalFilename;
};

struct ChapterInfo {
    int index = 0;
    std::wstring title;
    double startSeconds = 0.0;
};

struct AudioDeviceInfo {
    std::wstring name;
    std::wstring description;
};

struct PlaybackStats {
    double videoFps = 0.0;
    double estimatedDisplayFps = 0.0;
    std::int64_t droppedFrames = 0;
    std::int64_t decoderDroppedFrames = 0;
    double avSyncSeconds = 0.0;
    double cacheDurationSeconds = 0.0;
    std::int64_t cacheUsedBytes = 0;
    std::wstring hwdecCurrent;
    std::wstring videoCodec;
    std::wstring audioCodec;
    std::wstring pixelFormat;
    std::wstring colorPrimaries;
    std::wstring colorTransfer;
    int width = 0;
    int height = 0;
    int outWidth = 0;
    int outHeight = 0;
    int audioSampleRate = 0;
    int audioChannels = 0;
};

struct MediaInfo {
    ULONGLONG position100ns = 0;
    ULONGLONG duration100ns = 0;
    std::uint64_t fileSizeBytes = 0;
    std::int64_t overallBitrate = 0;
    bool hasVideo = false;
    bool hasAudio = false;
    bool isSeekable = true;
    bool isLive = false;
    bool isHdr = false;
    int videoWidth = 0;
    int videoHeight = 0;
    double frameRate = 0.0;
    int audioSampleRate = 0;
    int audioChannels = 0;
    int videoTrackCount = 0;
    int audioTrackCount = 0;
    int subtitleTrackCount = 0;
    std::wstring container;
    std::wstring containerLongName;
    std::wstring videoCodec;
    std::wstring audioCodec;
    std::wstring title;
    std::wstring artist;
    std::wstring album;
    std::vector<StreamInfo> streams;
    std::vector<ChapterInfo> chapters;
    std::vector<std::pair<std::wstring, std::wstring>> metadata;
};

}  // namespace aurora
