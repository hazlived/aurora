#pragma once

#include "../app/player_commands.h"
#include "../engine/playback_controller.h"
#include "../library/database.h"
#include "../media/media_prober.h"
#include "../plugins/plugin_manager.h"
#include "../plugins/profile_manager.h"
#include "../settings/settings_store.h"
#include "../utilities/error.h"
#include <gtk/gtk.h>
#include <functional>
#include <string>
#include <vector>

namespace aurora::linux_ui {

/** Apply active Aurora theme CSS provider globally for dialogs & popovers. */
void syncDialogThemeCss(ThemeMode mode, bool darkMode);

/** Native file/folder pickers (GTK 4.10+ GtkFileDialog with GTK 4.6 GtkFileChooserNative fallback). */
std::vector<std::wstring> pickOpenMediaFiles(GtkWindow* parent);
std::wstring pickFolder(GtkWindow* parent, const std::string& title);
std::wstring pickSingleFile(GtkWindow* parent, const std::string& title, const std::vector<std::string>& patterns);
std::wstring pickSaveFile(GtkWindow* parent, const std::string& title, const std::string& suggestedName);

/** Error details dialog with optional "Configure Browser Cookies & Retry" action on YouTube bot blocks. */
bool showErrorDialog(GtkWindow* parent, const MediaError& err, bool offerCookieRetry = false);

/** Open Network URL dialog (supports yt-dlp browser cookies / cookies.txt selection). */
bool showOpenUrlDialog(GtkWindow* parent, AppSettings& settings, std::wstring& outUrl);

/** Preferences dialog updating theme, dark mode, decoding, network, yt-dlp cookies, and desktop integration. */
bool showPreferencesDialog(GtkWindow* parent, AppSettings& settings,
                           const std::function<void()>& onLiveThemeChanged);

/** Audio track, device, equalizer, delay, balance & channel configuration dialog. */
void showAudioDialog(GtkWindow* parent, PlaybackController& engine, AppSettings& settings,
                     const std::function<void()>& onApplied);

/** Subtitle tracks, external load, delay, and visual styling dialog. */
void showSubtitleDialog(GtkWindow* parent, PlaybackController& engine, AppSettings& settings,
                        const std::function<void()>& onApplied);

/** Video adjustments, aspect ratio, rotation, hardware decoding, tone mapping & GLSL shaders dialog. */
void showVideoDialog(GtkWindow* parent, PlaybackController& engine, AppSettings& settings,
                     const std::function<void()>& onApplied);

/** Media info & stream diagnostics dialog. */
void showMediaInfoDialog(GtkWindow* parent, const MediaInfo& info, const MediaSource& source);

/** Live playback performance & frame drop stats dialog. */
void showStatsDialog(GtkWindow* parent, PlaybackController& engine);

/** Bookmarks manager for adding, jumping to, or deleting saved timestamps. */
void showBookmarksDialog(GtkWindow* parent, Database& db, const std::wstring& currentLocation,
                         const std::wstring& currentTitle, double currentPosSec,
                         const std::function<void(double)>& onJumpSeconds);

/** FFmpeg conversion, audio extraction, stream recording & contact sheet generator dialog. */
void showUtilitiesDialog(GtkWindow* parent, const std::wstring& currentSource, double durationSec);

/** Profiles & local plugin manager dialog. */
void showProfilesPluginsDialog(GtkWindow* parent, AppSettings& settings, PlaybackController& engine,
                               const std::function<void()>& onApplied);

/** Engine safe property inspector & diagnostics log dialogs. */
void showPropertyInspectorDialog(GtkWindow* parent, PlaybackController& engine);
void showDiagnosticsDialog(GtkWindow* parent);

/** Quick Speed control dialog & Command Palette dialog. */
void showSpeedDialog(GtkWindow* parent, double currentRate, const std::function<void(double)>& onRateChanged);
int showCommandPaletteDialog(GtkWindow* parent, const AppSettings& settings);

}  // namespace aurora::linux_ui
