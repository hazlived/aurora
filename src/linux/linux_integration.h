#pragma once

#include "../engine/playback_engine.h"
#include "../utilities/error.h"
#include <gtk/gtk.h>
#include <cstdint>
#include <functional>
#include <string>

namespace aurora::linux_ui {

struct MprisCallbacks {
    std::function<void()> onPlay;
    std::function<void()> onPause;
    std::function<void()> onPlayPause;
    std::function<void()> onStop;
    std::function<void()> onNext;
    std::function<void()> onPrevious;
    std::function<void(double)> onSeekRelativeSeconds;
    std::function<void(double)> onSeekAbsoluteSeconds;
    std::function<void(double)> onSetVolumeNormalized;
    std::function<void()> onRaise;
    std::function<void()> onQuit;
    std::function<double()> getPositionSeconds;
};

class LinuxIntegration {
public:
    struct Impl;
    LinuxIntegration() = default;
    ~LinuxIntegration();

    LinuxIntegration(const LinuxIntegration&) = delete;
    LinuxIntegration& operator=(const LinuxIntegration&) = delete;

    void startMpris(MprisCallbacks callbacks);
    void stopMpris();

    void updateMprisState(PlaybackState state, const std::wstring& title, const std::wstring& artist,
                          const std::wstring& album, double durationSeconds, double positionSeconds,
                          double volumeNormalized, bool canGoNext, bool canGoPrevious, bool canSeek);
    void notifySeeked(double positionSeconds);

    void updateSleepInhibit(GtkApplication* app, GtkWindow* window, bool inhibit);

    static VoidResult installUserDesktopEntry();
    static VoidResult removeUserDesktopEntry();
    static bool isUserDesktopEntryInstalled();

private:
    Impl* impl_ = nullptr;
};

}  // namespace aurora::linux_ui
