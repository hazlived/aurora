#pragma once

#include "../app/player_commands.h"
#include "../engine/playback_controller.h"
#include "../library/database.h"
#include "../library/library_scanner.h"
#include "../media/media_prober.h"
#include "../playlist/playlist_manager.h"
#include "../settings/settings_store.h"
#include "cairo_theme.h"
#include "linux_integration.h"

#include <cairo.h>
#include <gtk/gtk.h>
#include <atomic>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace aurora::linux_ui {

class LinuxWindow {
public:
    explicit LinuxWindow(GtkApplication* app);
    ~LinuxWindow();

    LinuxWindow(const LinuxWindow&) = delete;
    LinuxWindow& operator=(const LinuxWindow&) = delete;

    bool create();
    GtkWindow* handle() const { return window_; }
    void present();
    void openSources(const std::vector<std::wstring>& sources);
    void dispatchCommand(int commandId);

private:
    enum HitZone {
        HitNone = 0,
        HitBrandBtn,
        HitToolbarFile,
        HitToolbarPlay,
        HitToolbarAudio,
        HitToolbarSubs,
        HitToolbarVideo,
        HitToolbarTools,
        HitToolbarTheme,
        HitToolbarDarkToggle,
        HitToolbarDrawerToggle,
        HitToolbarOpen,
        HitMinBtn,
        HitTheaterBtn,
        HitCloseBtn,
        HitBtnPrev10,
        HitBtnPlayPause,
        HitBtnNext10,
        HitBtnNextItem,
        HitBtnAbRepeat,
        HitBtnShuffle,
        HitBtnRepeat,
        HitBtnMute,
        HitVolumeBar,
        HitBtnBoost,
        HitTimeReadout,
        HitBtnSubs,
        HitBtnSpeed,
        HitBtnSnap,
        HitBtnPip,
        HitBtnFullscreen,
        HitBtnHideChrome,
        HitSeekbar,
        HitSplitter,
        HitTabQueue,
        HitTabChapters,
        HitTabLibrary,
        HitSideAddFile,
        HitSideAddUrl,
        HitSideScanLib,
        HitPipPlayPause,
        HitPipMaximize,
        HitDrawerItemBase = 1000
    };

    struct HitTarget {
        int zone = HitNone;
        int index = -1;
        CairoRect rect{};
        ThemeCursorKind cursor = ThemeCursorKind::Hand;
    };

    struct CachedThumb {
        cairo_surface_t* surface = nullptr;
        int w = 0;
        int h = 0;
    };

    void loadInitialSettings();
    void saveCurrentSettings() const;
    void saveResumePosition(bool atEnd);
    void restoreResumePositionIfEnabled();
    void applyThemeToWindow();
    void syncCursor(ThemeCursorKind kind);
    void syncEngineFromSettings();

    void startPlaybackForItem(const PlaylistItem& item);
    void openSingleSourceAsync(const std::wstring& source, bool autoPlay);
    void showToast(const std::wstring& text);
    void showAboutDialog();
    void showVideoContextMenu(double x, double y);

    void onEngineWakeup();
    void onGlRenderNeeded();
    void onTick();

    void updateStatusCaches();
    void updateFullscreenOverlayVisibility();
    void updatePipOverlayVisibility();
    void updateAudioHudVisibility();
    void toggleFullscreen();
    void toggleTheaterMode();
    void togglePipMode(bool forceMaximizeOnExit = false);
    void toggleDrawerVisible();

    // Cairo Draw handlers
    void drawTopChrome(cairo_t* cr, int width, int height);
    void drawTransportDeck(cairo_t* cr, int width, int height, bool overlayMode);
    void drawAudioDiscStage(cairo_t* cr, int width, int height);
    void drawPipOverlay(cairo_t* cr, int width, int height);
    void drawHoverPreview(cairo_t* cr, int width, int height);
    void drawDrawerContent(cairo_t* cr, int width, int height);

    void showDropdownMenuForZone(int zone, const CairoRect& anchorRect);
    HitZone hitTestTargets(const std::vector<HitTarget>& targets, double x, double y, int* outIdx = nullptr) const;
    void handleTransportClick(int zone, const CairoRect& zoneRect, bool overlayMode);
    void handleTopChromeClick(int zone);
    void handleDrawerClick(int zone, int itemIndex);
    void handleSeekClickOrDrag(double x, double width, bool commit);
    void handleVolumeClickOrDrag(double x, const CairoRect& barRect);
    void handleHoverMotion(double x, double y, double width);

    void requestHoverPreviewAsync(double targetSec, double durationSec);
    void requestAudioArtAsync(const std::wstring& sourcePath, const std::wstring& thumbUrl);
    void requestQueueThumbAsync(const std::wstring& sourcePath);
    cairo_surface_t* makeSurfaceFromBgra(const VideoFrameBgra& frame);
    cairo_surface_t* getOrLoadDrawerThumb(const std::wstring& thumbPathOrVideo);

    static std::string formatDuration(double sec);

    GtkApplication* app_ = nullptr;
    GtkWindow* window_ = nullptr;
    GtkWidget* rootBox_ = nullptr;
    GtkWidget* topChromeArea_ = nullptr;
    GtkWidget* centerBox_ = nullptr;
    GtkWidget* stageOverlay_ = nullptr;
    GtkWidget* glArea_ = nullptr;
    GtkWidget* audioHudArea_ = nullptr;
    GtkWidget* pipOverlayBar_ = nullptr;
    GtkWidget* hoverPreviewArea_ = nullptr;
    GtkWidget* fsOverlayBar_ = nullptr;
    GtkWidget* splitterHandle_ = nullptr;
    GtkWidget* drawerBox_ = nullptr;
    GtkWidget* drawerControlsRow_ = nullptr;
    GtkWidget* drawerSearchEntry_ = nullptr;
    GtkWidget* drawerScroll_ = nullptr;
    GtkWidget* drawerListArea_ = nullptr;
    GtkWidget* transportArea_ = nullptr;

    std::unique_ptr<PlaybackController> controller_;
    Database db_;
    LibraryScanner scanner_;
    PlaylistManager playlist_;
    SettingsStore settingsStore_;
    AppSettings settings_{};
    LinuxIntegration integration_;

    std::vector<HitTarget> topTargets_;
    std::vector<HitTarget> transportTargets_;
    std::vector<HitTarget> fsTargets_;
    std::vector<HitTarget> drawerTargets_;
    std::vector<HitTarget> pipTargets_;
    CairoRect activeSeekRect_{};
    CairoRect activeVolRect_{};
    CairoRect fsSeekRect_{};
    CairoRect fsVolRect_{};

    DrawerTab drawerTab_ = DrawerTab::Queue;
    bool drawerVisible_ = true;
    int drawerWidth_ = 276;
    bool fullscreen_ = false;
    bool theaterMode_ = false;
    bool pipMode_ = false;
    bool fsControlsVisible_ = true;
    bool pipOverlayVisible_ = true;
    bool showRemainingTime_ = false;
    bool statsOsdEnabled_ = false;
    bool resumeRestoredForCurrent_ = false;

    int hoverZone_ = HitNone;
    int hoverIndex_ = -1;
    int pressedZone_ = HitNone;
    bool draggingSeek_ = false;
    bool draggingVol_ = false;
    bool hoveringSeek_ = false;
    double hoverSeekFraction_ = 0.0;
    double hoverSeekX_ = 0.0;

    double cachedPosSec_ = 0.0;
    double cachedDurSec_ = 0.0;
    double playbackRate_ = 1.0;
    std::optional<double> abStartSec_;
    std::optional<double> abEndSec_;
    bool subtitlesEnabled_ = true;
    bool endedAtNaturalEof_ = false;
    bool pendingAutoPlay_ = false;
    int savedPrePipW_ = 1280;
    int savedPrePipH_ = 760;

    std::wstring currentSourceLocation_;
    std::wstring currentSourceTitle_;
    std::wstring activeToastText_;
    gint64 toastExpireUs_ = 0;
    gint64 lastMouseMoveUs_ = 0;
    double discAngleRad_ = 0.0;
    double discVelRadPerFrame_ = 0.0;
    double tonearmBlend_ = 0.0;
    int busyTick_ = 0;
    gint64 lastTickUs_ = 0;

    bool hasMediaLoaded_ = false;
    bool isAudioOnly_ = false;
    bool glInitialized_ = false;
    bool destroyed_ = false;
    guint tickTimerId_ = 0;

    // Preview & audio cover caches
    std::mutex previewMutex_;
    cairo_surface_t* hoverPreviewSurf_ = nullptr;
    int hoverPreviewSlot_ = -1;
    double hoverPreviewTimestampSec_ = 0.0;
    double hoverPreviewDurationSec_ = 0.0;
    std::atomic_bool previewFetching_{false};

    cairo_surface_t* audioCoverSurf_ = nullptr;
    std::wstring audioCoverSource_;

    std::unordered_map<std::wstring, CachedThumb> drawerThumbs_;
    std::unordered_map<std::wstring, bool> thumbPending_;
    std::vector<LibraryItemRecord> libraryCache_;
    std::vector<ChapterInfo> chaptersCache_;
    MediaInfo mediaInfoCache_{};

    std::atomic_bool resolvingUrl_{false};
    std::thread resolveThread_;
    std::atomic_int wakeupQueued_{0};
    std::atomic_int renderQueued_{0};
};

}  // namespace aurora::linux_ui
