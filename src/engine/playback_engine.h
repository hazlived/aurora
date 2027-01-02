#pragma once

#include "../media/media_info.h"
#include "../media/media_source.h"
#include "../utilities/error.h"
#include <array>
#include <functional>
#include <string>
#include <vector>

namespace aurora {

enum class PlaybackState {
    Uninitialized,
    Idle,
    Loading,
    Buffering,
    Playing,
    Paused,
    Stopped,
    Seeking,
    Ended,
    Error,
    ShuttingDown
};

enum class PlaybackEvent {
    MediaReady,
    Playing,
    Paused,
    Buffering,
    Stopped,
    Ended,
    Error,
    TracksChanged,
    SeekComplete,
    Other
};

struct SubtitleStyle {
    std::wstring fontName = L"Bahnschrift SemiBold";
    int fontSize = 46;
    std::wstring colorHex = L"#FFFFD23F";
    double borderSize = 3.5;
    double shadowOffset = 2.0;
    int positionY = 92;
    std::wstring codepage = L"auto";
};

struct VideoAdjustments {
    int brightness = 0;   // -100..100
    int contrast = 0;     // -100..100
    int saturation = 0;   // -100..100
    int gamma = 0;        // -100..100
    int hue = 0;          // -100..100
    int sharpen = 0;      // 0..100
    int denoise = 0;      // 0..100
    bool deinterlace = false;
    bool hflip = false;
    bool vflip = false;
    int rotateDegrees = 0;  // 0, 90, 180, 270
    std::wstring aspectOverride = L"-1";
    std::wstring cropRect;
    std::wstring scaleAlgorithm = L"spline36";
    std::wstring hwdecMode = L"auto-safe";
    std::wstring toneMapping = L"auto";
    std::wstring targetTrc = L"auto";
    std::wstring targetPrim = L"auto";
};

using EngineCallback = std::function<void()>;

struct EngineRenderHost {
    void* nativeVideoWindow = nullptr;
    void* nativeEventWindow = nullptr;
    bool useOpenGl = false;
    EngineCallback onWakeupCallback;
    EngineCallback onRenderCallback;
};

struct PlaybackResult {
    MediaError error{};

    bool succeeded() const { return error.ok(); }
    PlatformStatus code() const { return error.nativeCode; }
    std::wstring message() const { return error.userMessage; }

    static PlaybackResult success() { return {}; }
    static PlaybackResult failure(MediaError err) {
        PlaybackResult r;
        r.error = std::move(err);
        if (r.error.code == MediaErrorCode::None) r.error.code = MediaErrorCode::Unknown;
        if (r.error.nativeCode >= 0) r.error.nativeCode = StatusFail;
        return r;
    }
};

class IPlaybackEngine {
public:
    virtual ~IPlaybackEngine() = default;

    // Lifecycle & core transport
    virtual PlaybackResult initialize(void* videoWindow, void* eventWindow) = 0;
    virtual PlaybackResult initializeHost(const EngineRenderHost& host) = 0;
    virtual PlaybackResult initializeOpenGl(const std::function<void*(const char*)>& getProcAddress) = 0;
    virtual void releaseOpenGl() = 0;
    virtual PlaybackResult renderOpenGlFrame(int fboId, int width, int height, bool flipY = true) = 0;
    virtual PlaybackResult openMedia(const MediaSource& source) = 0;
    virtual void closeMedia() = 0;
    virtual PlaybackResult play() = 0;
    virtual PlaybackResult pause() = 0;
    virtual PlaybackResult stop() = 0;
    virtual PlaybackResult seek(double seconds) = 0;
    virtual PlaybackResult frameStepForward() = 0;
    virtual PlaybackResult frameStepBackward() = 0;
    virtual PlaybackResult setVolume(double volume) = 0;
    virtual PlaybackResult setPlaybackRate(double rate) = 0;
    virtual PlaybackState state() const = 0;
    virtual MediaInfo mediaInfo() const = 0;
    virtual MediaError lastError() const = 0;
    virtual PlaybackStats playbackStats() const = 0;
    virtual void handleEvent(PlaybackEvent event = PlaybackEvent::Other, PlatformStatus result = StatusOk) = 0;
    virtual void updateVideo(bool forceRedraw = false) = 0;
    virtual void shutdown() = 0;

    // Tracks & chapters
    virtual std::vector<TrackInfo> tracks() const = 0;
    virtual std::vector<ChapterInfo> chapters() const = 0;
    virtual PlaybackResult setAudioTrack(std::int64_t trackId) = 0;
    virtual PlaybackResult setSubtitleTrack(std::int64_t trackId) = 0;
    virtual PlaybackResult disableSubtitles() = 0;
    virtual PlaybackResult addExternalAudio(const std::wstring& path) = 0;
    virtual PlaybackResult addExternalSubtitle(const std::wstring& path) = 0;
    virtual PlaybackResult jumpToChapter(int chapterIndex) = 0;

    // Audio subsystem (Phase 5)
    virtual std::vector<AudioDeviceInfo> audioDevices() const = 0;
    virtual PlaybackResult setAudioDevice(const std::wstring& deviceName) = 0;
    virtual PlaybackResult setAudioDelay(double seconds) = 0;
    virtual PlaybackResult setAudioBalance(double balance) = 0;  // -1.0..1.0
    virtual PlaybackResult setEqualizer(const std::array<double, 10>& bandGainsDb, bool enabled) = 0;
    virtual PlaybackResult setAudioChannelLayout(const std::wstring& layout) = 0;
    virtual PlaybackResult setAudioPassthrough(const std::wstring& codecs) = 0;
    virtual PlaybackResult setReplayGain(const std::wstring& mode) = 0;

    // Subtitle subsystem (Phase 6)
    virtual PlaybackResult setSubtitleDelay(double seconds) = 0;
    virtual PlaybackResult setSubtitleStyle(const SubtitleStyle& style) = 0;

    // Video rendering & shaders (Phase 7)
    virtual PlaybackResult applyVideoAdjustments(const VideoAdjustments& adj) = 0;
    virtual std::wstring currentHardwareDecoder() const = 0;
    virtual PlaybackResult setShaders(const std::vector<std::wstring>& shaderPaths) = 0;
    virtual PlaybackResult takeScreenshot(const std::wstring& outputFilePath) = 0;
    virtual PlaybackResult showOsdMessage(const std::wstring& text, int durationMs = 2000) = 0;

    // Network options (Phase 8)
    virtual PlaybackResult configureNetwork(int cacheMs, int timeoutSeconds, const std::wstring& proxy,
                                            const std::wstring& userAgent, const std::wstring& referrer) = 0;

    // Safe property inspection / profile scripting (Phase 11)
    virtual PlaybackResult setSafeProperty(const std::wstring& name, const std::wstring& value) = 0;
    virtual std::wstring getSafeProperty(const std::wstring& name) const = 0;
};

}  // namespace aurora
