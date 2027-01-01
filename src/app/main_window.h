#pragma once

#include "../engine/playback_controller.h"
#include "../library/database.h"
#include "../library/library_scanner.h"
#include "../media/media_prober.h"
#include "../playlist/playlist_manager.h"
#include "../settings/settings_store.h"
#include "../ui/liquid_glass.h"
#include "../ui/studio_skeuo.h"
#include <windows.h>
#include <atomic>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace aurora {

enum PlayerCommand : int {
    CommandTogglePlayback = 3001,
    CommandStop = 3002,
    CommandSeekBack = 3003,
    CommandSeekForward = 3004,
    CommandSeekBackLong = 3005,
    CommandSeekForwardLong = 3006,
    CommandVolumeUp = 3007,
    CommandVolumeDown = 3008,
    CommandMute = 3009,
    CommandFullscreen = 3010,
    CommandOpen = 3011,
    CommandMediaInfo = 3012,
    CommandExitFullscreen = 3013,
    CommandSpeedDown = 3014,
    CommandSpeedUp = 3015,
    CommandFrameStepForward = 3016,
    CommandFrameStepBackward = 3017,
    CommandNextItem = 3018,
    CommandPrevItem = 3019,
    CommandCycleRepeat = 3020,
    CommandToggleShuffle = 3021,
    CommandAbRepeat = 3022,
    CommandNextChapter = 3023,
    CommandPrevChapter = 3024,
    CommandScreenshot = 3025,
    CommandStatsOverlay = 3026,
    CommandStatsDialog = 3027,
    CommandToggleTheme = 3028,
    CommandAudioDialog = 3029,
    CommandAudioEqualizer = 3030,
    CommandAudioDelayPlus = 3031,
    CommandAudioDelayMinus = 3032,
    CommandSubtitleDialog = 3033,
    CommandLoadExternalSub = 3034,
    CommandDisableSubtitles = 3035,
    CommandSubDelayPlus = 3036,
    CommandSubDelayMinus = 3037,
    CommandVideoDialog = 3038,
    CommandToggleDeinterlace = 3039,
    CommandRotate90 = 3040,
    CommandToggleHwdec = 3041,
    CommandOpenUrl = 3042,
    CommandBookmarks = 3043,
    CommandUtilities = 3044,
    CommandPalette = 3045,
    CommandProfilesPlugins = 3046,
    CommandPropertyInspector = 3047,
    CommandDiagnosticsLogs = 3048,
    CommandPreferences = 3049,
    CommandCheckUpdates = 3050,
    CommandTogglePip = 3051,
    CommandToggleTheater = 3052,
    CommandToggleDrawer = 3053,
    CommandToggleSubtitles = 3054,
    CommandSpeedDialog = 3055,
    CommandCycleAspectRatio = 3056,
    CommandThemeNeoBrutal = 3057,
    CommandThemeSkeuomorphic = 3058,
    CommandThemeLiquidGlass = 3059,
    CommandThemeStudio = 3060
};

enum class DrawerTab {
    Queue = 0,
    Chapters = 1,
    Library = 2
};

class MainWindow {
public:
    explicit MainWindow(HINSTANCE instance);
    ~MainWindow();
    bool create();
    HWND handle() const { return window_; }
    const AppSettings& settings() const { return settings_; }
    void openSources(const std::vector<std::wstring>& sources);
    void toggleFullscreen();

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
        HitToolbarThemes,
        HitToolbarDarkMode,
        HitToolbarSidebar,
        HitOpenBtn,
        HitMinBtn,
        HitTheaterBtn,
        HitCloseBtn,
        HitTimeline,
        HitTimecodeBtn,
        HitBack10Btn,
        HitPlayPauseBtn,
        HitFwd10Btn,
        HitNextBtn,
        HitAbRepeatBtn,
        HitShuffleBtn,
        HitRepeatBtn,
        HitMuteBtn,
        HitVolumeBlocks,
        HitBoostBtn,
        HitSubsBtn,
        HitSpeedBtn,
        HitSnapBtn,
        HitPipBtn,
        HitFullBtn,
        HitDrawerBtn,
        HitDrawerSplitter,
        HitTabQueue,
        HitTabChapters,
        HitTabLibrary,
        HitDrawerOpenFile,
        HitDrawerOpenUrl,
        HitDrawerScan,
        HitDrawerRowBase = 1000
    };

    struct DrawerRowItem {
        std::wstring title;
        std::wstring durationText;
        std::wstring location;
        double startSeconds = 0.0;
        bool active = false;
        int playlistIndex = -1;
        int chapterIndex = -1;
    };

    static LRESULT CALLBACK windowProc(HWND, UINT, WPARAM, LPARAM);
    static LRESULT CALLBACK videoWindowProc(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
    static LRESULT CALLBACK vinylWindowProc(HWND, UINT, WPARAM, LPARAM);
    static LRESULT CALLBACK pipOverlayProc(HWND, UINT, WPARAM, LPARAM);
    static LRESULT CALLBACK fullscreenOverlayProc(HWND, UINT, WPARAM, LPARAM);
    static LRESULT CALLBACK hoverPreviewProc(HWND, UINT, WPARAM, LPARAM);
    LRESULT handleMessage(UINT, WPARAM, LPARAM);

    void recomputeLayout();
    void updateFonts();
    int dpiScale(int px) const;
    void ensureBackBuffer(int width, int height);
    void releaseBackBuffer();
    void ensureVinylBackBuffer(int width, int height);
    void releaseVinylBackBuffer();
    void ensureVinylBgCache(int width, int height, int maxR, bool wideLayout);
    void releaseVinylBgCache();
    void ensureHoverBackBuffer(int width, int height);
    void releaseHoverBackBuffer();
    void paintAll(HDC targetDc, int width, int height);
    void paintTimelineAndDeck(HDC dc);
    void paintGlassMainWindow(HDC dc, int width, int height);
    void paintGlassTimelineAndDeck(HDC dc, RECT containerRect, bool drawOuterPanel = true);
    void paintGlassHoverPreview(HDC dc, RECT box);
    void paintStudioSkeuoMainWindow(HDC dc, int width, int height);
    void paintStudioSkeuoTimelineAndDeck(HDC dc, RECT containerRect, bool drawOuterPanel = true);
    void paintStudioSkeuoHoverPreview(HDC dc, RECT box);
    void syncGlassWindowChrome();
    void rebuildAmbientAura();
    void releaseAmbientAura();
    void paintHoverPreviewBox(HDC dc, RECT box);
    void paintVinylDeck(HDC targetDc, int width, int height);
    void syncPipOverlayWindow();
    void syncFullscreenOverlayWindow();
    void syncHoverPreviewWindow();
    void updateStageVisibility();
    void showPipOverlayControls();
    void onCursorActivity(POINT screenPt, bool fromChildSurface);
    void ensureUiAnimTimer();
    void stepUiAnimations();
    int drawerMaxRows() const;
    void requestUiRepaint();

    HitZone hitTestZone(POINT pt, int* outRowOrStep = nullptr) const;
    void handleZoneClick(HitZone zone, int param, POINT pt);

    void chooseFile();
    void chooseFolder();
    void openNetworkUrl();
    void openNetworkSource(const MediaSource& source, bool allowResolve, bool addToPlaylist);
    void openPlaylistItem(const PlaylistItem& item);
    void setSource(const std::wstring& source);
    void playSource(const MediaSource& mediaSrc, bool addToPlaylist = true);
    void togglePlayback();
    void stopPlayback();
    void seekRelative(double seconds);
    void changeVolume(int delta);
    void setVolumePercent(int pct);
    void toggleVolumeBoost();
    void toggleMute();
    void setSpeed(double rate);
    void cycleSpeedPreset();
    void openSpeedDialog();
    void openSubtitlePopup(POINT anchorScreenPt = {-1, -1});
    void toggleSubtitles();
    void setAspectRatio(const std::wstring& aspect);
    void cycleAspectRatio();
    void toggleRemainingTime();
    std::wstring formattedTimePair(double posSec, double durSec) const;
    std::wstring shortcutText(const wchar_t* commandName) const;
    void stepFrame(bool forward);
    void playNextItem(bool manual);
    void playPrevItem();
    void cycleRepeat();
    void toggleShuffle();
    void cycleAbRepeat();
    void jumpChapter(int delta);
    void captureScreenshot();
    void showMediaInfo();
    void showStatsDialog();
    void toggleStatsOsd();
    void togglePipMode();
    void toggleTheaterMode();
    void toggleDrawer();
    void setTheme(ThemeMode mode);
    void setDarkMode(bool dark);
    void applyThemeVisuals();
    void showToolbarMenu(HitZone zone);
    void showMainPopupMenu(POINT screenPt);
    void showVideoContextMenu(POINT screenPt);

    void rebuildDrawerRows();
    void refreshThumbnailsAsync();
    void requestAlbumArtAsync(const std::wstring& mediaPath, const std::wstring& thumbnailUrl = {});
    void requestHoverPreviewAsync(double seconds);
    void updatePlaybackPosition();
    void releasePlayer();
    void applySavedAudioSubtitlePrefs();
    void autoLoadLocalSubtitles(const std::wstring& mediaPath);
    void saveResumePosition();
    void restoreResumePositionIfEnabled(const std::wstring& path);
    void scanLibraryFolder();
    void openBookmarks();
    void setStatusText(const std::wstring& text);
    void setTimeText(const std::wstring& text);

    void updateTrayIcon();
    void removeTrayIcon();
    void showTrayMenu();

    HINSTANCE instance_{};
    HWND window_{};
    HWND surface_{};
    HWND vinylSurface_{};
    HWND pipOverlayWnd_{};
    HWND fullscreenOverlayWnd_{};
    HWND hoverPreviewWnd_{};
    HWND statusBridge_{};  // Hidden control ID 2006 for automated test inspection
    HWND timeBridge_{};    // Hidden control ID 2007 for automated test inspection

    // Double-buffer GDI resources (zero flicker, instant BitBlt)
    HDC memDc_{};
    HBITMAP memBmp_{};
    HGDIOBJ memOldBmp_{};
    int bufW_ = 0;
    int bufH_ = 0;

    // Spinning audio disc offscreen 32-bit DIB buffer & cached static backdrop
    HDC vinylMemDc_{};
    HBITMAP vinylMemBmp_{};
    HGDIOBJ vinylOldBmp_{};
    void* vinylBits_{};
    int vinylBufW_ = 0;
    int vinylBufH_ = 0;

    HDC vinylBgDc_{};
    HBITMAP vinylBgBmp_{};
    HGDIOBJ vinylBgOldBmp_{};
    int vinylBgW_ = 0;
    int vinylBgH_ = 0;
    int vinylBgMaxR_ = 0;
    bool vinylBgWide_ = false;
    UINT vinylBgDpi_ = 96;
    ThemeMode vinylBgTheme_ = ThemeMode::NeoBrutal;
    bool vinylBgDarkMode_ = false;

    HDC hvMemDc_{};
    HBITMAP hvMemBmp_{};
    HGDIOBJ hvOldBmp_{};
    int hvBufW_ = 0;
    int hvBufH_ = 0;

    GlassRenderer glass_;
    GlassRenderer hvGlass_;
    GlassRenderer pipGlass_;
    HBITMAP ambientAuraBmp_{};
    std::wstring ambientAuraSource_;

    // Fonts (Grotesque bold uppercase + crisp monospace)
    HFONT fontTitle_{};
    HFONT fontButton_{};
    HFONT fontMono_{};
    HFONT fontSmallMono_{};

    // Cached layout rects
    RECT titleBarRect_{};
    RECT brandBtnRect_{};
    RECT tbFileRect_{};
    RECT tbPlayRect_{};
    RECT tbAudioRect_{};
    RECT tbSubsRect_{};
    RECT tbVideoRect_{};
    RECT tbToolsRect_{};
    RECT tbThemesRect_{};
    RECT tbDarkModeRect_{};
    RECT tbSidebarRect_{};
    RECT openBtnRect_{};
    RECT titleTextRect_{};
    RECT metaBadgeRect_{};
    RECT minBtnRect_{};
    RECT theaterBtnRect_{};
    RECT closeBtnRect_{};

    RECT videoFrameRect_{};
    RECT videoStageRect_{};

    RECT timelineCardRect_{};
    RECT timelineTrackRect_{};
    RECT timecodeRect_{};

    RECT controlDeckRect_{};
    RECT back10Rect_{};
    RECT playPauseRect_{};
    RECT fwd10Rect_{};
    RECT nextBtnRect_{};
    RECT abRepeatRect_{};
    RECT shuffleRect_{};
    RECT repeatRect_{};
    RECT muteBtnRect_{};
    RECT volumeBlocksRect_{};
    RECT boostBtnRect_{};
    RECT subsBtnRect_{};
    RECT speedBtnRect_{};
    RECT snapBtnRect_{};
    RECT pipBtnRect_{};
    RECT fullBtnRect_{};
    RECT drawerBtnRect_{};

    RECT pipPlayRect_{};
    RECT pipMaxRect_{};

    RECT drawerSplitterRect_{};
    RECT drawerRect_{};
    RECT tabQueueRect_{};
    RECT tabChaptersRect_{};
    RECT tabLibraryRect_{};
    RECT drawerOpenFileRect_{};
    RECT drawerOpenUrlRect_{};
    RECT drawerScanRect_{};
    RECT drawerListRect_{};

    // State
    std::unique_ptr<PlaybackController> playback_;
    PlaylistManager playlist_;
    Database database_;
    LibraryScanner scanner_;

    DrawerTab drawerTab_ = DrawerTab::Queue;
    std::vector<DrawerRowItem> drawerRows_;
    int drawerScrollOffset_ = 0;

    bool fullscreen_{};
    bool theaterMode_{};
    bool pipMode_{};
    bool drawerVisible_{true};
    bool drawerResizing_{false};
    bool activeResizeDrag_{false};
    int drawerWidthPx_ = 276;
    int splitterGrabOffsetPx_ = 0;
    ULONGLONG lastSwapResizeTick_ = 0;
    bool showRemainingTime_{false};
    bool seekDragging_{};
    bool volumeDragging_{};
    bool currentHasVideo_{};
    bool muted_{};
    bool statsOsdEnabled_{};
    bool subtitlesEnabled_{true};
    bool mouseInsideTimeline_{};
    POINT hoverPt_{};
    double hoverSeconds_ = -1.0;

    HitZone hoveredZone_ = HitNone;
    HitZone pressedZone_ = HitNone;
    int hoveredRowIndex_ = -1;
    int pressedRowIndex_ = -1;

    int volumeBeforeMute_ = 80;
    double playbackSpeed_ = 1.0;
    std::optional<double> abPointA_;
    std::optional<double> abPointB_;

    UINT dpi_ = 96;
    LONG_PTR windowedStyle_{};
    WINDOWPLACEMENT windowedPlacement_{sizeof(WINDOWPLACEMENT)};
    WINDOWPLACEMENT pipSavedPlacement_{sizeof(WINDOWPLACEMENT)};

    bool fullscreenControlsVisible_ = true;
    bool pipControlsVisible_ = false;
    bool pipPlayHovered_ = false;
    bool pipMaxHovered_ = false;
    ULONGLONG lastMouseActivityTick_ = 0;
    ULONGLONG lastPipHoverTick_ = 0;
    POINT lastMouseScreenPt_{};

    double vinylAngleRad_ = 0.0;
    double vinylSpinSpeed_ = 0.0;
    double tonearmBlend_ = 0.0;
    double visualPositionSec_ = 0.0;
    double timelineHoverAnim_ = 0.0;
    double hoverRevealAnim_ = 0.0;
    double hoverZoneBlend_ = 0.0;
    double fsOverlayAlpha_ = 1.0;
    bool fsHidingFade_ = false;
    HitZone prevAnimHoverZone_ = HitNone;
    int loadingSweepStep_ = 0;
    int lastPlayheadPx_ = -1;
    bool uiAnimTimerActive_ = false;
    RECT lastPipRect_{};
    RECT lastFsOverlayRect_{};
    RECT lastHoverRect_{};
    bool hasAlbumArt_ = false;
    VideoFrameBgra albumArt_;
    MediaInfo probedAudioInfo_{};

    SettingsStore settingsStore_;
    AppSettings settings_;
    std::wstring source_;
    std::wstring displayFileName_ = L"AURORA";
    std::wstring statusText_ = L"READY";
    std::wstring timeText_ = L"00:00 / 00:00";
    std::vector<std::wstring> metaBadges_;
    MediaSource currentMediaSource_;
    int networkRetryCount_ = 0;
    MediaError lastError_;
    bool trayAdded_ = false;
    double cachedPositionSec_ = 0.0;
    double cachedDurationSec_ = 0.0;
    double cachedFps_ = 24.0;
    int lastTaskbarPercent_ = -1;
    std::vector<ChapterInfo> cachedChapters_;

    // Async hover frame preview cache
    std::mutex previewMutex_;
    double previewFrameTimeSec_ = -1.0;
    double lastRequestedPreviewSec_ = -1.0;
    double pendingPreviewSec_ = -1.0;
    bool previewPending_ = false;
    std::atomic_bool previewInFlight_{false};
    std::atomic_bool resizeRedrawQueued_{false};
    uint64_t pendingUrlGeneration_ = 0;
    std::shared_ptr<std::atomic_bool> urlResolveCancel_;
    VideoFrameBgra previewFrame_;
    VideoFrameBgra cachedNetworkThumb_;
    std::unordered_map<int, VideoFrameBgra> storyboardCache_;
    std::unordered_map<std::wstring, VideoFrameBgra> drawerThumbs_;
};

}  // namespace aurora
