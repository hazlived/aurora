#pragma once

#include "playback_engine.h"
#ifdef _WIN32
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
#endif
#include <mpv/client.h>
#include <mpv/render.h>
#include <array>
#include <atomic>
#include <deque>
#include <string>
#include <vector>

namespace aurora {

class MpvPlaybackEngine final : public IPlaybackEngine {
public:
    ~MpvPlaybackEngine() override;

    PlaybackResult initialize(void* videoWindow, void* eventWindow) override;
    PlaybackResult initializeHost(const EngineRenderHost& host) override;
    PlaybackResult initializeOpenGl(const std::function<void*(const char*)>& getProcAddress) override;
    void releaseOpenGl() override;
    PlaybackResult renderOpenGlFrame(int fboId, int width, int height, bool flipY = true) override;
    PlaybackResult openMedia(const MediaSource& source) override;
    void closeMedia() override;
    PlaybackResult play() override;
    PlaybackResult pause() override;
    PlaybackResult stop() override;
    PlaybackResult seek(double seconds) override;
    PlaybackResult frameStepForward() override;
    PlaybackResult frameStepBackward() override;
    PlaybackResult setVolume(double volume) override;
    PlaybackResult setPlaybackRate(double rate) override;
    PlaybackState state() const override { return state_; }
    MediaInfo mediaInfo() const override;
    MediaError lastError() const override { return lastError_; }
    PlaybackStats playbackStats() const override;
    void handleEvent(PlaybackEvent event = PlaybackEvent::Other, PlatformStatus result = StatusOk) override;
    void updateVideo(bool forceRedraw = false) override;
    void shutdown() override;

    std::vector<TrackInfo> tracks() const override;
    std::vector<ChapterInfo> chapters() const override;
    PlaybackResult setAudioTrack(std::int64_t trackId) override;
    PlaybackResult setSubtitleTrack(std::int64_t trackId) override;
    PlaybackResult disableSubtitles() override;
    PlaybackResult addExternalAudio(const std::wstring& path) override;
    PlaybackResult addExternalSubtitle(const std::wstring& path) override;
    PlaybackResult jumpToChapter(int chapterIndex) override;

    std::vector<AudioDeviceInfo> audioDevices() const override;
    PlaybackResult setAudioDevice(const std::wstring& deviceName) override;
    PlaybackResult setAudioDelay(double seconds) override;
    PlaybackResult setAudioBalance(double balance) override;
    PlaybackResult setEqualizer(const std::array<double, 10>& bandGainsDb, bool enabled) override;
    PlaybackResult setAudioChannelLayout(const std::wstring& layout) override;
    PlaybackResult setAudioPassthrough(const std::wstring& codecs) override;
    PlaybackResult setReplayGain(const std::wstring& mode) override;

    PlaybackResult setSubtitleDelay(double seconds) override;
    PlaybackResult setSubtitleStyle(const SubtitleStyle& style) override;

    PlaybackResult applyVideoAdjustments(const VideoAdjustments& adj) override;
    std::wstring currentHardwareDecoder() const override;
    PlaybackResult setShaders(const std::vector<std::wstring>& shaderPaths) override;
    PlaybackResult takeScreenshot(const std::wstring& outputFilePath) override;
    PlaybackResult showOsdMessage(const std::wstring& text, int durationMs = 2000) override;

    PlaybackResult configureNetwork(int cacheMs, int timeoutSeconds, const std::wstring& proxy,
                                    const std::wstring& userAgent, const std::wstring& referrer) override;

    PlaybackResult setSafeProperty(const std::wstring& name, const std::wstring& value) override;
    std::wstring getSafeProperty(const std::wstring& name) const override;

private:
    static void onWakeup(void* context);
    static void onRenderUpdate(void* context);
#ifdef _WIN32
    PlaybackResult createD3DDevice();
    PlaybackResult createSwapChain();
    PlaybackResult resizeSwapChain(UINT width, UINT height);
#endif
    PlaybackResult runCommand(const char** args, const wchar_t* userMessage);
    PlaybackResult setPropertyStr(const char* name, const std::string& value, const wchar_t* userMessage);
    PlaybackResult setPropertyStringList(const char* name, const std::vector<std::string>& items);
    PlaybackResult rebuildAudioFilters();
    PlaybackResult rebuildVideoFilters();
    void refreshMediaDetails();
    void releaseVideoResources();
    std::wstring recentMpvLogs() const;

    EngineRenderHost host_{};
#ifdef _WIN32
    HWND videoWindow_{};
    HWND eventWindow_{};
    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> deviceContext_;
    Microsoft::WRL::ComPtr<IDXGISwapChain1> swapChain_;
    UINT surfaceWidth_{};
    UINT surfaceHeight_{};
#endif
    mpv_handle* player_{};
    mpv_render_context* renderContext_{};
    std::atomic_bool wakeupPending_{};
    std::atomic_bool renderPending_{};
    MediaInfo cachedInfo_{};
    MediaError lastError_{};
    PlaybackState state_ = PlaybackState::Uninitialized;
    std::deque<std::wstring> mpvLogTail_;
    bool headlessMode_{};
    bool eofReached_{};

    // Audio filter state
    double audioBalance_{0.0};
    bool eqEnabled_{false};
    std::array<double, 10> eqBands_{};

    // Video filter state
    VideoAdjustments videoAdj_{};
    MediaSource lastOpenedSource_{};
};

}  // namespace aurora
