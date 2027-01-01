#pragma once

#include "../engine/playback_controller.h"
#include "../media/media_info.h"
#include "../playlist/playlist_manager.h"
#include "../settings/settings_store.h"
#include "../utilities/error.h"
#include <windows.h>
#include <functional>
#include <string>
#include <vector>

namespace aurora {

void showTextInspectorDialog(HWND parent, const std::wstring& title, const std::wstring& body, ThemeMode theme = ThemeMode::Light);
void showMediaInfoDialog(HWND parent, const MediaInfo& info, const std::wstring& sourceLocation, ThemeMode theme = ThemeMode::Light);
void showPlaybackStatsDialog(HWND parent, PlaybackController& controller, ThemeMode theme = ThemeMode::Light);
void showErrorDetailsDialog(HWND parent, const MediaError& err, ThemeMode theme = ThemeMode::Light);

bool showAudioSettingsDialog(HWND parent, PlaybackController& controller, AppSettings& settings);
bool showAudioEqualizerDialog(HWND parent, PlaybackController& controller, AppSettings& settings);
bool showSubtitleSettingsDialog(HWND parent, PlaybackController& controller, AppSettings& settings,
                                POINT anchorScreenPt = {-1, -1}, std::function<void()> onAutoScan = {});
bool showVideoAdjustmentsDialog(HWND parent, PlaybackController& controller, AppSettings& settings);

struct OpenUrlDialogResult {
    bool accepted = false;
    bool useYtdlpResolver = false;
    MediaSource source;
};
OpenUrlDialogResult showOpenUrlDialog(HWND parent, AppSettings& settings);

class Database;
void showBookmarksDialog(HWND parent, Database& db, const std::wstring& currentLocation, double currentPosSec,
                         const std::wstring& currentTitle, std::function<void(const std::wstring&, double)> onJump);

void showUtilitiesDialog(HWND parent, const std::wstring& currentSource, double expectedDurationSec);

struct PaletteAction {
    int commandId = 0;
    std::wstring label;
};
int showCommandPaletteDialog(HWND parent, const std::vector<PaletteAction>& actions);
bool showProfilesAndPluginsDialog(HWND parent, PlaybackController& controller, AppSettings& settings);
void showPropertyInspectorDialog(HWND parent, PlaybackController& controller);
void showDiagnosticsLogDialog(HWND parent, const MediaError& lastError);
bool showPreferencesDialog(HWND parent, AppSettings& settings);
void showSpeedControlDialog(HWND parent, POINT anchorScreenPt, ThemeMode theme,
                            double initialSpeed, std::function<void(double)> onSpeedChanged);

}  // namespace aurora
