#pragma once

#include "playback_engine.h"
#include <memory>

namespace aurora {

class PlaybackController {
public:
    explicit PlaybackController(std::unique_ptr<IPlaybackEngine> engine);

    PlaybackResult initialize(void* videoWindow, void* eventWindow);
    PlaybackResult initializeHost(const EngineRenderHost& host);
    PlaybackResult initializeOpenGl(const std::function<void*(const char*)>& getProcAddress);
    void releaseOpenGl();
    PlaybackResult renderOpenGlFrame(int fboId, int width, int height, bool flipY = true);
    PlaybackResult openMedia(const MediaSource& source);
    void closeMedia();
    PlaybackResult play();
    PlaybackResult pause();
    PlaybackResult stop();
    PlaybackResult seek(double seconds);
    PlaybackResult frameStepForward();
    PlaybackResult frameStepBackward();
    PlaybackResult setVolume(double volume);
    PlaybackResult setPlaybackRate(double rate);

    PlaybackState state() const;
    MediaInfo mediaInfo() const;
    MediaError lastError() const;
    PlaybackStats playbackStats() const;
    void handleEvent(PlaybackEvent event = PlaybackEvent::Other, PlatformStatus result = StatusOk);
    void updateVideo(bool forceRedraw = false);
    void shutdown();

    std::vector<TrackInfo> tracks() const;
    std::vector<ChapterInfo> chapters() const;
    PlaybackResult setAudioTrack(std::int64_t trackId);
    PlaybackResult setSubtitleTrack(std::int64_t trackId);
    PlaybackResult disableSubtitles();
    PlaybackResult addExternalAudio(const std::wstring& path);
    PlaybackResult addExternalSubtitle(const std::wstring& path);
    PlaybackResult jumpToChapter(int chapterIndex);

    std::vector<AudioDeviceInfo> audioDevices() const;
    PlaybackResult setAudioDevice(const std::wstring& deviceName);
    PlaybackResult setAudioDelay(double seconds);
    PlaybackResult setAudioBalance(double balance);
    PlaybackResult setEqualizer(const std::array<double, 10>& bandGainsDb, bool enabled);
    PlaybackResult setAudioChannelLayout(const std::wstring& layout);
    PlaybackResult setAudioPassthrough(const std::wstring& codecs);
    PlaybackResult setReplayGain(const std::wstring& mode);

    PlaybackResult setSubtitleDelay(double seconds);
    PlaybackResult setSubtitleStyle(const SubtitleStyle& style);

    PlaybackResult applyVideoAdjustments(const VideoAdjustments& adj);
    std::wstring currentHardwareDecoder() const;
    PlaybackResult setShaders(const std::vector<std::wstring>& shaderPaths);
    PlaybackResult takeScreenshot(const std::wstring& outputFilePath);
    PlaybackResult showOsdMessage(const std::wstring& text, int durationMs = 2000);

    PlaybackResult configureNetwork(int cacheMs, int timeoutSeconds, const std::wstring& proxy,
                                    const std::wstring& userAgent, const std::wstring& referrer);

    PlaybackResult setSafeProperty(const std::wstring& name, const std::wstring& value);
    std::wstring getSafeProperty(const std::wstring& name) const;

private:
    std::unique_ptr<IPlaybackEngine> engine_;
};

}  // namespace aurora
