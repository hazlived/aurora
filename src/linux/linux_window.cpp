#include "linux_window.h"
#include "linux_dialogs.h"
#include "linux_menus.h"
#include "../engine/mpv_playback_engine.h"
#include "../media/media_source.h"
#include "../platform/platform.h"
#include "../streaming/ytdlp_resolver.h"
#include "../subtitles/subtitle_helper.h"
#include "../utilities/logger.h"
#include "../utilities/string_utils.h"

#include <dlfcn.h>
#include <epoxy/gl.h>
#include <gdk/gdkkeysyms.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>

namespace aurora::linux_ui {
namespace {

constexpr int kFsOverlayHeight = 114;
constexpr int kPreviewW = 204;
constexpr int kPreviewH = 140;

int topBarHeightForTheme(ThemeMode mode) {
    switch (mode) {
    case ThemeMode::NeoBrutal: return 44;
    case ThemeMode::Skeuomorphic: return 42;
    case ThemeMode::Studio: return 38;
    case ThemeMode::LiquidGlass: return 54;  // 8px top inset + 42px pill + 4px bottom gap
    }
    return 44;
}

int outerPadForTheme(ThemeMode mode, bool theater) {
    if (theater) return 4;
    switch (mode) {
    case ThemeMode::NeoBrutal:
    case ThemeMode::LiquidGlass: return 12;
    case ThemeMode::Skeuomorphic: return 10;
    case ThemeMode::Studio: return 8;
    }
    return 12;
}

void* lookupGlProc(const char* name) {
    if (!name) return nullptr;
    using EglGetProcFn = void* (*)(const char*);
    static EglGetProcFn eglGetProc = []() -> EglGetProcFn {
        if (void* lib = dlopen("libEGL.so.1", RTLD_LAZY | RTLD_LOCAL)) {
            return reinterpret_cast<EglGetProcFn>(dlsym(lib, "eglGetProcAddress"));
        }
        return nullptr;
    }();
    if (eglGetProc) {
        if (void* p = eglGetProc(name)) return p;
    }

    using GlxGetProcFn = void* (*)(const unsigned char*);
    static GlxGetProcFn glxGetProc = []() -> GlxGetProcFn {
        for (const char* soname : {"libGLX.so.0", "libGL.so.1"}) {
            if (void* lib = dlopen(soname, RTLD_LAZY | RTLD_LOCAL)) {
                if (void* fn = dlsym(lib, "glXGetProcAddressARB")) {
                    return reinterpret_cast<GlxGetProcFn>(fn);
                }
            }
        }
        return nullptr;
    }();
    if (glxGetProc) {
        if (void* p = glxGetProc(reinterpret_cast<const unsigned char*>(name))) return p;
    }
    return dlsym(RTLD_DEFAULT, name);
}

bool matchShortcutEvent(guint keyval, GdkModifierType state, const std::wstring& keyText) {
    if (keyText.empty()) return false;
    bool needCtrl = false, needShift = false, needAlt = false;
    std::wstring rem = trim(keyText);
    auto stripMod = [&](const std::wstring& pref, bool& flag) {
        if (toLower(rem).rfind(pref, 0) == 0) {
            flag = true;
            rem = trim(rem.substr(pref.size()));
            return true;
        }
        return false;
    };
    for (int i = 0; i < 3; ++i) {
        if (!stripMod(L"ctrl+", needCtrl) && !stripMod(L"shift+", needShift) && !stripMod(L"alt+", needAlt)) break;
    }

    const bool hasCtrl = (state & GDK_CONTROL_MASK) != 0;
    const bool hasShift = (state & GDK_SHIFT_MASK) != 0;
    const bool hasAlt = (state & GDK_ALT_MASK) != 0;
    if (hasCtrl != needCtrl || hasAlt != needAlt) return false;

    const std::wstring low = toLower(rem);
    guint target = 0;
    bool shiftOptional = false;
    if (low == L"space") target = GDK_KEY_space;
    else if (low == L"left") target = GDK_KEY_Left;
    else if (low == L"right") target = GDK_KEY_Right;
    else if (low == L"up") target = GDK_KEY_Up;
    else if (low == L"down") target = GDK_KEY_Down;
    else if (low == L"esc" || low == L"escape") target = GDK_KEY_Escape;
    else if (low == L"pgup" || low == L"pageup") target = GDK_KEY_Page_Up;
    else if (low == L"pgdn" || low == L"pagedown") target = GDK_KEY_Page_Down;
    else if (low == L"enter" || low == L"return") target = GDK_KEY_Return;
    else if (low == L"[") { target = GDK_KEY_bracketleft; shiftOptional = true; }
    else if (low == L"]") { target = GDK_KEY_bracketright; shiftOptional = true; }
    else if (low == L".") { target = GDK_KEY_period; shiftOptional = true; }
    else if (low == L",") { target = GDK_KEY_comma; shiftOptional = true; }
    else if (low.size() >= 2 && low[0] == L'f') {
        try {
            const int fn = std::stoi(low.substr(1));
            if (fn >= 1 && fn <= 12) target = static_cast<guint>(GDK_KEY_F1 + fn - 1);
        } catch (...) {}
    } else if (low.size() == 1) {
        const wchar_t ch = low[0];
        if (ch >= L'a' && ch <= L'z') {
            target = static_cast<guint>(GDK_KEY_a + (ch - L'a'));
            return hasShift == needShift && (keyval == target || keyval == static_cast<guint>(GDK_KEY_A + (ch - L'a')));
        }
        if (ch >= L'0' && ch <= L'9') {
            target = static_cast<guint>(GDK_KEY_0 + (ch - L'0'));
        }
    }
    if (target == 0) return false;
    return keyval == target && (shiftOptional || hasShift == needShift);
}

std::string toUpperAscii(std::string s) {
    for (char& c : s) {
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    }
    return s;
}

bool detectEdgeForPoint(int w, int h, double x, double y, int margin, GdkSurfaceEdge& outEdge, const char*& outCursor) {
    const bool left = (x >= 0.0 && x < margin);
    const bool right = (x <= w && x > w - margin);
    const bool top = (y >= 0.0 && y < margin);
    const bool bottom = (y <= h && y > h - margin);
    if (!left && !right && !top && !bottom) return false;

    if (top && left) { outEdge = GDK_SURFACE_EDGE_NORTH_WEST; outCursor = "nwse-resize"; }
    else if (top && right) { outEdge = GDK_SURFACE_EDGE_NORTH_EAST; outCursor = "nesw-resize"; }
    else if (bottom && left) { outEdge = GDK_SURFACE_EDGE_SOUTH_WEST; outCursor = "nesw-resize"; }
    else if (bottom && right) { outEdge = GDK_SURFACE_EDGE_SOUTH_EAST; outCursor = "nwse-resize"; }
    else if (left) { outEdge = GDK_SURFACE_EDGE_WEST; outCursor = "ew-resize"; }
    else if (right) { outEdge = GDK_SURFACE_EDGE_EAST; outCursor = "ew-resize"; }
    else if (top) { outEdge = GDK_SURFACE_EDGE_NORTH; outCursor = "ns-resize"; }
    else { outEdge = GDK_SURFACE_EDGE_SOUTH; outCursor = "ns-resize"; }
    return true;
}

bool beginWindowMoveFromGesture(GtkWindow* window, GtkGesture* gesture) {
    GdkSurface* surf = gtk_native_get_surface(GTK_NATIVE(window));
    if (!surf || !GDK_IS_TOPLEVEL(surf)) return false;
    GdkEvent* ev = gtk_event_controller_get_current_event(GTK_EVENT_CONTROLLER(gesture));
    if (!ev) return false;
    double sx = 0.0, sy = 0.0;
    gdk_event_get_position(ev, &sx, &sy);
    gdk_toplevel_begin_move(GDK_TOPLEVEL(surf), gdk_event_get_device(ev),
                            gtk_gesture_single_get_current_button(GTK_GESTURE_SINGLE(gesture)),
                            sx, sy, gdk_event_get_time(ev));
    return true;
}

}  // namespace

LinuxWindow::LinuxWindow(GtkApplication* app) : app_(app) {
    controller_ = std::make_unique<PlaybackController>(std::make_unique<MpvPlaybackEngine>());
}

LinuxWindow::~LinuxWindow() {
    destroyed_ = true;
    dismissActiveCustomPopovers();
    clearThemeAmbientSource();
    if (tickTimerId_ != 0) {
        g_source_remove(tickTimerId_);
        tickTimerId_ = 0;
    }
    if (resolveThread_.joinable()) {
        resolveThread_.join();
    }
    saveResumePosition(false);
    integration_.stopMpris();
    saveCurrentSettings();
    if (controller_) controller_->shutdown();

    std::lock_guard lock(previewMutex_);
    if (hoverPreviewSurf_) cairo_surface_destroy(hoverPreviewSurf_);
    if (audioCoverSurf_) cairo_surface_destroy(audioCoverSurf_);
    for (auto& [k, v] : drawerThumbs_) {
        if (v.surface) cairo_surface_destroy(v.surface);
    }
    drawerThumbs_.clear();
}

void LinuxWindow::loadInitialSettings() {
    settings_ = settingsStore_.load();
    drawerVisible_ = settings_.sidebarVisible;
    drawerWidth_ = std::clamp(settings_.sidebarWidth, 210, 560);
    subtitlesEnabled_ = true;
}

void LinuxWindow::saveCurrentSettings() const {
    AppSettings copy = settings_;
    if (window_ && !fullscreen_ && !pipMode_) {
        const int w = gtk_widget_get_width(GTK_WIDGET(window_));
        const int h = gtk_widget_get_height(GTK_WIDGET(window_));
        if (w >= 480) copy.width = w;
        if (h >= 360) copy.height = h;
    }
    copy.sidebarVisible = drawerVisible_;
    copy.sidebarWidth = drawerWidth_;
    settingsStore_.save(copy);
}

void LinuxWindow::saveResumePosition(bool atEnd) {
    if (!settings_.resumeLastPlayback || currentSourceLocation_.empty()) return;
    if (currentSourceLocation_.find(L"://") != std::wstring::npos) return;
    if (!db_.isOpen()) return;
    if (atEnd || endedAtNaturalEof_) {
        db_.clearResumePosition(currentSourceLocation_);
        return;
    }
    if (cachedDurSec_ > 10.0 && cachedPosSec_ > 3.0 && cachedPosSec_ < cachedDurSec_ - 5.0) {
        db_.saveResumePosition(currentSourceLocation_, cachedPosSec_, cachedDurSec_);
    }
}

void LinuxWindow::restoreResumePositionIfEnabled() {
    if (resumeRestoredForCurrent_ || !settings_.resumeLastPlayback || currentSourceLocation_.empty()) return;
    if (currentSourceLocation_.find(L"://") != std::wstring::npos) return;
    resumeRestoredForCurrent_ = true;
    const double savedPos = db_.loadResumePosition(currentSourceLocation_);
    if (savedPos > 3.0 && (cachedDurSec_ <= 0.0 || savedPos < cachedDurSec_ - 5.0)) {
        controller_->seek(savedPos);
        showToast(L"RESUMED AT " + fromUtf8(formatDuration(savedPos)));
    }
}

bool LinuxWindow::create() {
    loadInitialSettings();
    db_.open();
    libraryCache_ = db_.queryLibrary(L"", L"", L"title", false);

    window_ = GTK_WINDOW(gtk_application_window_new(app_));
    gtk_window_set_title(window_, "Aurora");
    gtk_window_set_decorated(window_, FALSE);  // Custom Windows-style frameless chrome
    gtk_window_set_default_size(window_, std::max(760, settings_.width), std::max(460, settings_.height));
    gtk_widget_set_size_request(GTK_WIDGET(window_), 760, 460);

    // GActions for MPRIS & keyboard helpers
    struct ActionDef { const char* name; int cmd; };
    const ActionDef actions[] = {
        {"open", CommandOpen},
        {"open_url", CommandOpenUrl},
        {"media_info", CommandMediaInfo},
        {"preferences", CommandPreferences},
        {"quit", 9001},
        {"play_pause", CommandTogglePlayback},
        {"stop", CommandStop},
        {"prev", CommandPrevItem},
        {"next", CommandNextItem},
        {"ab_repeat", CommandAbRepeat},
        {"shuffle", CommandToggleShuffle},
        {"repeat", CommandCycleRepeat},
        {"speed", CommandSpeedDialog},
        {"audio_dlg", CommandAudioDialog},
        {"eq_dlg", CommandAudioEqualizer},
        {"mute", CommandMute},
        {"aud_delay_plus", CommandAudioDelayPlus},
        {"aud_delay_minus", CommandAudioDelayMinus},
        {"sub_dlg", CommandSubtitleDialog},
        {"sub_ext", CommandLoadExternalSub},
        {"sub_toggle", CommandToggleSubtitles},
        {"sub_delay_plus", CommandSubDelayPlus},
        {"sub_delay_minus", CommandSubDelayMinus},
        {"video_dlg", CommandVideoDialog},
        {"aspect_cycle", CommandCycleAspectRatio},
        {"deinterlace", CommandToggleDeinterlace},
        {"rotate90", CommandRotate90},
        {"hwdec", CommandToggleHwdec},
        {"theater", CommandToggleTheater},
        {"pip", CommandTogglePip},
        {"fullscreen", CommandFullscreen},
        {"snapshot", CommandScreenshot},
        {"utilities", CommandUtilities},
        {"bookmarks", CommandBookmarks},
        {"profiles", CommandProfilesPlugins},
        {"inspector", CommandPropertyInspector},
        {"stats", CommandStatsDialog},
        {"logs", CommandDiagnosticsLogs},
        {"palette", CommandPalette},
        {"theme_neobrutal", CommandThemeNeoBrutal},
        {"theme_skeuo", CommandThemeSkeuomorphic},
        {"theme_glass", CommandThemeLiquidGlass},
        {"theme_studio", CommandThemeStudio},
        {"toggle_dark", CommandToggleTheme}
    };
    for (const auto& a : actions) {
        GSimpleAction* sa = g_simple_action_new(a.name, nullptr);
        struct ActCtx { LinuxWindow* self; int cmd; };
        auto* ac = new ActCtx{this, a.cmd};
        g_signal_connect_data(sa, "activate", G_CALLBACK(+[](GSimpleAction*, GVariant*, gpointer d) {
            auto* c = static_cast<ActCtx*>(d);
            if (c->cmd == 9001) gtk_window_close(c->self->window_);
            else c->self->dispatchCommand(c->cmd);
        }), ac, [](gpointer d, GClosure*) { delete static_cast<ActCtx*>(d); }, static_cast<GConnectFlags>(0));
        g_action_map_add_action(G_ACTION_MAP(window_), G_ACTION(sa));
        g_object_unref(sa);
    }

    rootBox_ = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);

    // 1. Custom Frameless Top Chrome Bar
    topChromeArea_ = gtk_drawing_area_new();
    gtk_widget_set_size_request(topChromeArea_, -1, topBarHeightForTheme(settings_.theme));
    gtk_widget_set_hexpand(topChromeArea_, TRUE);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(topChromeArea_),
        +[](GtkDrawingArea*, cairo_t* cr, int w, int h, gpointer d) {
            static_cast<LinuxWindow*>(d)->drawTopChrome(cr, w, h);
        }, this, nullptr);
    gtk_box_append(GTK_BOX(rootBox_), topChromeArea_);

    // 2. Center Split (Stage Overlay + Splitter + Side Drawer)
    centerBox_ = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_vexpand(centerBox_, TRUE);
    gtk_widget_set_hexpand(centerBox_, TRUE);

    stageOverlay_ = gtk_overlay_new();
    gtk_widget_set_hexpand(stageOverlay_, TRUE);
    gtk_widget_set_vexpand(stageOverlay_, TRUE);

    glArea_ = gtk_gl_area_new();
    gtk_widget_set_hexpand(glArea_, TRUE);
    gtk_widget_set_vexpand(glArea_, TRUE);
    gtk_gl_area_set_auto_render(GTK_GL_AREA(glArea_), FALSE);
    g_signal_connect(glArea_, "realize", G_CALLBACK(+[](GtkWidget* w, gpointer d) {
        auto* self = static_cast<LinuxWindow*>(d);
        gtk_gl_area_make_current(GTK_GL_AREA(w));
        if (gtk_gl_area_get_error(GTK_GL_AREA(w)) != nullptr) return;
        const auto res = self->controller_->initializeOpenGl([](const char* fn) { return lookupGlProc(fn); });
        self->glInitialized_ = res.succeeded();
        if (!res.succeeded()) {
            Logger::error(L"Failed to initialize libmpv OpenGL context: " + res.error.userMessage);
        }
    }), this);
    g_signal_connect(glArea_, "unrealize", G_CALLBACK(+[](GtkWidget* w, gpointer d) {
        auto* self = static_cast<LinuxWindow*>(d);
        gtk_gl_area_make_current(GTK_GL_AREA(w));
        self->controller_->releaseOpenGl();
        self->glInitialized_ = false;
    }), this);
    g_signal_connect(glArea_, "render", G_CALLBACK(+[](GtkGLArea* area, GdkGLContext*, gpointer d) -> gboolean {
        auto* self = static_cast<LinuxWindow*>(d);
        GLint fbo = 0;
        glGetIntegerv(GL_FRAMEBUFFER_BINDING, &fbo);
        const int scale = gtk_widget_get_scale_factor(GTK_WIDGET(area));
        const int w = std::max(1, gtk_widget_get_width(GTK_WIDGET(area)) * scale);
        const int h = std::max(1, gtk_widget_get_height(GTK_WIDGET(area)) * scale);
        if (!self->glInitialized_ || !self->hasMediaLoaded_) {
            glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
            glClear(GL_COLOR_BUFFER_BIT);
            return TRUE;
        }
        self->controller_->renderOpenGlFrame(static_cast<int>(fbo), w, h, true);
        return TRUE;
    }), this);
    gtk_overlay_set_child(GTK_OVERLAY(stageOverlay_), glArea_);

    // Welcome / Audio Deck / Stats HUD / Toast Overlay (click-through)
    audioHudArea_ = gtk_drawing_area_new();
    gtk_widget_set_can_target(audioHudArea_, FALSE);
    gtk_widget_set_hexpand(audioHudArea_, TRUE);
    gtk_widget_set_vexpand(audioHudArea_, TRUE);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(audioHudArea_),
        +[](GtkDrawingArea*, cairo_t* cr, int w, int h, gpointer d) {
            static_cast<LinuxWindow*>(d)->drawAudioDiscStage(cr, w, h);
        }, this, nullptr);
    gtk_overlay_add_overlay(GTK_OVERLAY(stageOverlay_), audioHudArea_);

    // PiP Top-Right Floating Auto-Hide Bar (Play/Pause + Maximize/Restore)
    pipOverlayBar_ = gtk_drawing_area_new();
    gtk_widget_set_size_request(pipOverlayBar_, 108, 32);
    gtk_widget_set_halign(pipOverlayBar_, GTK_ALIGN_END);
    gtk_widget_set_valign(pipOverlayBar_, GTK_ALIGN_START);
    gtk_widget_set_margin_top(pipOverlayBar_, 8);
    gtk_widget_set_margin_end(pipOverlayBar_, 8);
    gtk_widget_set_visible(pipOverlayBar_, FALSE);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(pipOverlayBar_),
        +[](GtkDrawingArea*, cairo_t* cr, int w, int h, gpointer d) {
            static_cast<LinuxWindow*>(d)->drawPipOverlay(cr, w, h);
        }, this, nullptr);
    gtk_overlay_add_overlay(GTK_OVERLAY(stageOverlay_), pipOverlayBar_);

    // Hover Preview Floating Card over Stage Bottom
    hoverPreviewArea_ = gtk_drawing_area_new();
    gtk_widget_set_size_request(hoverPreviewArea_, kPreviewW, kPreviewH);
    gtk_widget_set_halign(hoverPreviewArea_, GTK_ALIGN_START);
    gtk_widget_set_valign(hoverPreviewArea_, GTK_ALIGN_END);
    gtk_widget_set_can_target(hoverPreviewArea_, FALSE);
    gtk_widget_set_visible(hoverPreviewArea_, FALSE);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(hoverPreviewArea_),
        +[](GtkDrawingArea*, cairo_t* cr, int w, int h, gpointer d) {
            static_cast<LinuxWindow*>(d)->drawHoverPreview(cr, w, h);
        }, this, nullptr);
    gtk_overlay_add_overlay(GTK_OVERLAY(stageOverlay_), hoverPreviewArea_);

    // Fullscreen Auto-Hide Floating Control Strip
    fsOverlayBar_ = gtk_drawing_area_new();
    gtk_widget_set_size_request(fsOverlayBar_, 920, kFsOverlayHeight);
    gtk_widget_set_halign(fsOverlayBar_, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(fsOverlayBar_, GTK_ALIGN_END);
    gtk_widget_set_margin_bottom(fsOverlayBar_, 14);
    gtk_widget_set_visible(fsOverlayBar_, FALSE);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(fsOverlayBar_),
        +[](GtkDrawingArea*, cairo_t* cr, int w, int h, gpointer d) {
            static_cast<LinuxWindow*>(d)->drawTransportDeck(cr, w, h, true);
        }, this, nullptr);
    gtk_overlay_add_overlay(GTK_OVERLAY(stageOverlay_), fsOverlayBar_);

    gtk_box_append(GTK_BOX(centerBox_), stageOverlay_);

    // Resizable Splitter Handle
    splitterHandle_ = gtk_drawing_area_new();
    gtk_widget_set_size_request(splitterHandle_, 12, -1);
    gtk_widget_set_cursor(splitterHandle_, getThemeCursor(settings_.theme, settings_.darkMode, ThemeCursorKind::SizeWE));
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(splitterHandle_),
        +[](GtkDrawingArea*, cairo_t* cr, int w, int h, gpointer d) {
            auto* self = static_cast<LinuxWindow*>(d);
            const auto& pal = getThemeTokenPalette(self->settings_.theme, self->settings_.darkMode);
            drawThemeBackdrop(cr, w, h, self->settings_.theme, self->settings_.darkMode);
            const double pillW = (pal.style == ThemeSurfaceStyle::NeoBrutal || pal.style == ThemeSurfaceStyle::LiquidGlass) ? 4.0 : 3.0;
            const double pillH = (pal.style == ThemeSurfaceStyle::NeoBrutal) ? 56.0 : 48.0;
            const double py = std::max(8.0, (h - pillH) * 0.5);
            addRoundedRectPath(cr, (w - pillW) * 0.5, py, pillW, pillH, pal.style == ThemeSurfaceStyle::NeoBrutal ? 0.0 : pillW * 0.5);
            cairoSetRgb(cr, pal.border, pal.style == ThemeSurfaceStyle::NeoBrutal ? 0.85 : 0.45);
            cairo_fill(cr);
        }, this, nullptr);
    GtkGesture* splitDrag = gtk_gesture_drag_new();
    struct SplitCtx { LinuxWindow* self; int startW = 276; };
    auto* spCtx = new SplitCtx{this, drawerWidth_};
    g_signal_connect_data(splitDrag, "drag-begin", G_CALLBACK(+[](GtkGestureDrag*, double, double, gpointer d) {
        auto* c = static_cast<SplitCtx*>(d);
        c->startW = c->self->drawerWidth_;
    }), spCtx, [](gpointer d, GClosure*) { delete static_cast<SplitCtx*>(d); }, static_cast<GConnectFlags>(0));
    g_signal_connect(splitDrag, "drag-update", G_CALLBACK(+[](GtkGestureDrag*, double dx, double, gpointer d) {
        auto* c = static_cast<SplitCtx*>(d);
        c->self->drawerWidth_ = std::clamp(c->startW - static_cast<int>(dx), 210, 560);
        gtk_widget_set_size_request(c->self->drawerBox_, c->self->drawerWidth_, -1);
    }), spCtx);
    g_signal_connect(splitDrag, "drag-end", G_CALLBACK(+[](GtkGestureDrag*, double, double, gpointer d) {
        static_cast<SplitCtx*>(d)->self->saveCurrentSettings();
    }), spCtx);
    gtk_widget_add_controller(splitterHandle_, GTK_EVENT_CONTROLLER(splitDrag));
    gtk_box_append(GTK_BOX(centerBox_), splitterHandle_);

    // Right Drawer Container
    drawerBox_ = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_set_size_request(drawerBox_, drawerWidth_, -1);

    drawerControlsRow_ = gtk_drawing_area_new();
    gtk_widget_set_size_request(drawerControlsRow_, -1, 68);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(drawerControlsRow_),
        +[](GtkDrawingArea*, cairo_t* cr, int w, int h, gpointer d) {
            auto* self = static_cast<LinuxWindow*>(d);
            const auto& pal = getThemeTokenPalette(self->settings_.theme, self->settings_.darkMode);
            drawThemeBackdrop(cr, w, h, self->settings_.theme, self->settings_.darkMode);
            self->drawerTargets_.clear();

            const double pad = 4.0;
            const double bw = (w - pad * 4.0) / 3.0;
            const double row1Y = 4.0, row2Y = 36.0, bh = 28.0;
            const bool brutal = (pal.style == ThemeSurfaceStyle::NeoBrutal);
            auto addTab = [&](int zone, const char* lbl, double x, double y, bool active, ThemeRgb customFill, bool hasCustom) {
                CairoRect r{x, y, bw, bh};
                self->drawerTargets_.push_back({zone, -1, r, ThemeCursorKind::Hand});
                CairoButtonVisual vis;
                vis.active = active;
                vis.hovered = (self->hoverZone_ == zone);
                vis.pressed = (self->pressedZone_ == zone);
                vis.fontSizePt = 9;
                if (hasCustom) { vis.fill = customFill; vis.hasCustomFill = true; }
                else if (active && brutal) { vis.fill = pal.accentDeep; vis.hasCustomFill = true; }
                drawThemeButton(cr, r, lbl, pal, vis);
            };
            addTab(HitTabQueue,    brutal ? "QUEUE" : "Queue",    pad,            row1Y, self->drawerTab_ == DrawerTab::Queue,    {}, false);
            addTab(HitTabChapters, brutal ? "CHAPS" : "Chapters", pad * 2 + bw,   row1Y, self->drawerTab_ == DrawerTab::Chapters, {}, false);
            addTab(HitTabLibrary,  brutal ? "LIB"   : "Library",  pad * 3 + bw*2, row1Y, self->drawerTab_ == DrawerTab::Library,  {}, false);

            addTab(HitSideAddFile, brutal ? "+FILE" : "File", pad,            row2Y, false, pal.lime, brutal);
            addTab(HitSideAddUrl,  brutal ? "+URL"  : "URL",  pad * 2 + bw,   row2Y, false, pal.accent, brutal);
            addTab(HitSideScanLib, brutal ? "SCAN"  : "Scan", pad * 3 + bw*2, row2Y, false, {}, false);
        }, this, nullptr);
    gtk_box_append(GTK_BOX(drawerBox_), drawerControlsRow_);

    drawerSearchEntry_ = gtk_search_entry_new();
    gtk_widget_set_margin_start(drawerSearchEntry_, 6);
    gtk_widget_set_margin_end(drawerSearchEntry_, 6);
    gtk_widget_set_visible(drawerSearchEntry_, FALSE);
    g_signal_connect(drawerSearchEntry_, "search-changed", G_CALLBACK(+[](GtkSearchEntry* e, gpointer d) {
        auto* self = static_cast<LinuxWindow*>(d);
        const std::wstring q = trim(fromUtf8(gtk_editable_get_text(GTK_EDITABLE(e))));
        self->libraryCache_ = self->db_.queryLibrary(L"", q, L"title", false);
        gtk_widget_queue_draw(self->drawerListArea_);
    }), this);
    gtk_box_append(GTK_BOX(drawerBox_), drawerSearchEntry_);

    drawerScroll_ = gtk_scrolled_window_new();
    gtk_widget_set_vexpand(drawerScroll_, TRUE);
    drawerListArea_ = gtk_drawing_area_new();
    gtk_widget_set_hexpand(drawerListArea_, TRUE);
    gtk_widget_set_vexpand(drawerListArea_, TRUE);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(drawerListArea_),
        +[](GtkDrawingArea*, cairo_t* cr, int w, int h, gpointer d) {
            static_cast<LinuxWindow*>(d)->drawDrawerContent(cr, w, h);
        }, this, nullptr);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(drawerScroll_), drawerListArea_);
    gtk_box_append(GTK_BOX(drawerBox_), drawerScroll_);

    gtk_box_append(GTK_BOX(centerBox_), drawerBox_);
    gtk_box_append(GTK_BOX(rootBox_), centerBox_);

    // 3. Bottom Transport Deck (Timeline Card + Control Deck)
    transportArea_ = gtk_drawing_area_new();
    gtk_widget_set_size_request(transportArea_, -1, 108);
    gtk_widget_set_hexpand(transportArea_, TRUE);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(transportArea_),
        +[](GtkDrawingArea*, cairo_t* cr, int w, int h, gpointer d) {
            static_cast<LinuxWindow*>(d)->drawTransportDeck(cr, w, h, false);
        }, this, nullptr);
    gtk_box_append(GTK_BOX(rootBox_), transportArea_);

    gtk_window_set_child(window_, rootBox_);

    // Frameless edge resize capture controller on window
    GtkEventController* edgeMotion = gtk_event_controller_motion_new();
    gtk_event_controller_set_propagation_phase(edgeMotion, GTK_PHASE_CAPTURE);
    g_signal_connect(edgeMotion, "motion", G_CALLBACK(+[](GtkEventControllerMotion*, double x, double y, gpointer d) {
        auto* self = static_cast<LinuxWindow*>(d);
        if (self->fullscreen_ || gtk_window_is_maximized(self->window_)) return;
        const int w = gtk_widget_get_width(GTK_WIDGET(self->window_));
        const int h = gtk_widget_get_height(GTK_WIDGET(self->window_));
        GdkSurfaceEdge edge{};
        const char* cur = nullptr;
        if (detectEdgeForPoint(w, h, x, y, self->pipMode_ ? 8 : 6, edge, cur)) {
            GdkCursor* rc = gdk_cursor_new_from_name(cur, nullptr);
            gtk_widget_set_cursor(GTK_WIDGET(self->window_), rc);
            if (rc) g_object_unref(rc);
        }
    }), this);
    gtk_widget_add_controller(GTK_WIDGET(window_), edgeMotion);

    GtkGesture* edgeClick = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(edgeClick), GDK_BUTTON_PRIMARY);
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(edgeClick), GTK_PHASE_CAPTURE);
    const auto onEdgePressed = +[](GtkGestureClick* g, int, double x, double y, gpointer d) {
        auto* self = static_cast<LinuxWindow*>(d);
        if (self->fullscreen_ || gtk_window_is_maximized(self->window_)) return;
        const int w = gtk_widget_get_width(GTK_WIDGET(self->window_));
        const int h = gtk_widget_get_height(GTK_WIDGET(self->window_));
        GdkSurfaceEdge edge{};
        const char* cur = nullptr;
        if (detectEdgeForPoint(w, h, x, y, self->pipMode_ ? 8 : 6, edge, cur)) {
            GdkSurface* surf = gtk_native_get_surface(GTK_NATIVE(self->window_));
            GdkEvent* ev = gtk_event_controller_get_current_event(GTK_EVENT_CONTROLLER(g));
            if (surf && GDK_IS_TOPLEVEL(surf) && ev) {
                double sx = 0.0;
                double sy = 0.0;
                gdk_event_get_position(ev, &sx, &sy);
                gdk_toplevel_begin_resize(GDK_TOPLEVEL(surf), edge, gdk_event_get_device(ev),
                                          GDK_BUTTON_PRIMARY, sx, sy, gdk_event_get_time(ev));
            }
        }
    };
    g_signal_connect(edgeClick, "pressed", G_CALLBACK(onEdgePressed), this);
    gtk_widget_add_controller(GTK_WIDGET(window_), GTK_EVENT_CONTROLLER(edgeClick));

    // Wire mouse input controllers for Cairo panels (0=top, 1=transport, 2=drawerHdr, 3=drawerList, 4=fs, 5=pipOverlay)
    auto wireCairoSurfaceInput = [&](GtkWidget* widget, int kind) {
        GtkEventController* motion = gtk_event_controller_motion_new();
        struct MotionCtx { LinuxWindow* self; int kind; GtkWidget* w; };
        auto* mctx = new MotionCtx{this, kind, widget};
        g_signal_connect_data(motion, "motion", G_CALLBACK(+[](GtkEventControllerMotion*, double x, double y, gpointer d) {
            auto* c = static_cast<MotionCtx*>(d);
            auto* self = c->self;
            self->lastMouseMoveUs_ = g_get_monotonic_time();
            if (self->fullscreen_ && !self->fsControlsVisible_) {
                self->fsControlsVisible_ = true;
                self->updateFullscreenOverlayVisibility();
            }
            if (self->pipMode_ && !self->pipOverlayVisible_) {
                self->pipOverlayVisible_ = true;
                self->updatePipOverlayVisibility();
            }
            if (c->kind == 0) {
                int idx = -1;
                const auto z = self->hitTestTargets(self->topTargets_, x, y, &idx);
                if (z != self->hoverZone_) {
                    self->hoverZone_ = z;
                    self->syncCursor(z != HitNone ? ThemeCursorKind::Hand : ThemeCursorKind::Arrow);
                    gtk_widget_queue_draw(c->w);
                }
            } else if (c->kind == 1 || c->kind == 4) {
                const CairoRect& sRect = (c->kind == 4) ? self->fsSeekRect_ : self->activeSeekRect_;
                const CairoRect& vRect = (c->kind == 4) ? self->fsVolRect_ : self->activeVolRect_;
                if (self->draggingSeek_) {
                    self->handleSeekClickOrDrag(x - sRect.x, sRect.w, false);
                } else if (self->draggingVol_) {
                    self->handleVolumeClickOrDrag(x, vRect);
                }
                if (sRect.contains(x, y)) {
                    self->hoveringSeek_ = true;
                    self->handleHoverMotion(x - sRect.x, y, sRect.w);
                } else if (self->hoveringSeek_) {
                    self->hoveringSeek_ = false;
                    gtk_widget_set_visible(self->hoverPreviewArea_, FALSE);
                }
                const auto& list = (c->kind == 4) ? self->fsTargets_ : self->transportTargets_;
                int idx = -1;
                const auto z = self->hitTestTargets(list, x, y, &idx);
                self->hoverZone_ = z;
                self->syncCursor(z != HitNone ? ThemeCursorKind::Hand : ThemeCursorKind::Arrow);
                gtk_widget_queue_draw(c->w);
            } else if (c->kind == 2) {
                int idx = -1;
                const auto z = self->hitTestTargets(self->drawerTargets_, x, y, &idx);
                if (z != self->hoverZone_) {
                    self->hoverZone_ = z;
                    self->syncCursor(z != HitNone ? ThemeCursorKind::Hand : ThemeCursorKind::Arrow);
                    gtk_widget_queue_draw(c->w);
                }
            } else if (c->kind == 3) {
                const int row = static_cast<int>((y - 4.0) / 56.0);
                if (row != self->hoverIndex_ || self->hoverZone_ != HitDrawerItemBase) {
                    self->hoverZone_ = HitDrawerItemBase;
                    self->hoverIndex_ = row;
                    self->syncCursor(ThemeCursorKind::Hand);
                    gtk_widget_queue_draw(c->w);
                }
            } else if (c->kind == 5) {
                int idx = -1;
                const auto z = self->hitTestTargets(self->pipTargets_, x, y, &idx);
                if (z != self->hoverZone_) {
                    self->hoverZone_ = z;
                    self->syncCursor(z != HitNone ? ThemeCursorKind::Hand : ThemeCursorKind::Arrow);
                    gtk_widget_queue_draw(c->w);
                }
            }
        }), mctx, [](gpointer d, GClosure*) { delete static_cast<MotionCtx*>(d); }, static_cast<GConnectFlags>(0));

        g_signal_connect(motion, "leave", G_CALLBACK(+[](GtkEventControllerMotion*, gpointer d) {
            auto* c = static_cast<MotionCtx*>(d);
            c->self->hoverZone_ = HitNone;
            c->self->hoverIndex_ = -1;
            c->self->hoveringSeek_ = false;
            gtk_widget_set_visible(c->self->hoverPreviewArea_, FALSE);
            gtk_widget_queue_draw(c->w);
        }), mctx);
        gtk_widget_add_controller(widget, motion);

        GtkGesture* click = gtk_gesture_click_new();
        gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(click), GDK_BUTTON_PRIMARY);
        g_signal_connect(click, "pressed", G_CALLBACK(+[](GtkGestureClick* g, int nPress, double x, double y, gpointer d) {
            auto* c = static_cast<MotionCtx*>(d);
            auto* self = c->self;
            if (c->kind == 0) {
                int idx = -1;
                const auto z = self->hitTestTargets(self->topTargets_, x, y, &idx);
                self->pressedZone_ = z;
                if (z != HitNone) {
                    self->handleTopChromeClick(z);
                } else if (nPress == 2) {
                    if (gtk_window_is_maximized(self->window_)) gtk_window_unmaximize(self->window_);
                    else gtk_window_maximize(self->window_);
                } else {
                    beginWindowMoveFromGesture(self->window_, GTK_GESTURE(g));
                }
                gtk_widget_queue_draw(c->w);
            } else if (c->kind == 1 || c->kind == 4) {
                const CairoRect& sRect = (c->kind == 4) ? self->fsSeekRect_ : self->activeSeekRect_;
                const CairoRect& vRect = (c->kind == 4) ? self->fsVolRect_ : self->activeVolRect_;
                if (sRect.contains(x, y)) {
                    self->draggingSeek_ = true;
                    self->handleSeekClickOrDrag(x - sRect.x, sRect.w, true);
                } else if (vRect.contains(x, y)) {
                    self->draggingVol_ = true;
                    self->handleVolumeClickOrDrag(x, vRect);
                } else {
                    int idx = -1;
                    const auto& list = (c->kind == 4) ? self->fsTargets_ : self->transportTargets_;
                    const auto z = self->hitTestTargets(list, x, y, &idx);
                    self->pressedZone_ = z;
                    for (const auto& t : list) {
                        if (t.zone == z) {
                            self->handleTransportClick(z, t.rect, c->kind == 4);
                            break;
                        }
                    }
                }
                gtk_widget_queue_draw(c->w);
            } else if (c->kind == 2) {
                int idx = -1;
                const auto z = self->hitTestTargets(self->drawerTargets_, x, y, &idx);
                if (z != HitNone) self->handleDrawerClick(z, -1);
                gtk_widget_queue_draw(c->w);
            } else if (c->kind == 3) {
                const int row = static_cast<int>((y - 4.0) / 56.0);
                if (nPress >= 1) self->handleDrawerClick(HitDrawerItemBase, row);
            } else if (c->kind == 5) {
                int idx = -1;
                const auto z = self->hitTestTargets(self->pipTargets_, x, y, &idx);
                self->pressedZone_ = z;
                if (z == HitPipPlayPause) self->dispatchCommand(CommandTogglePlayback);
                else if (z == HitPipMaximize) self->togglePipMode(true);
                gtk_widget_queue_draw(c->w);
            }
        }), mctx);
        g_signal_connect(click, "released", G_CALLBACK(+[](GtkGestureClick*, int, double, double, gpointer d) {
            auto* c = static_cast<MotionCtx*>(d);
            c->self->pressedZone_ = HitNone;
            c->self->draggingSeek_ = false;
            c->self->draggingVol_ = false;
            gtk_widget_queue_draw(c->w);
        }), mctx);
        gtk_widget_add_controller(widget, GTK_EVENT_CONTROLLER(click));
    };

    wireCairoSurfaceInput(topChromeArea_, 0);
    wireCairoSurfaceInput(transportArea_, 1);
    wireCairoSurfaceInput(drawerControlsRow_, 2);
    wireCairoSurfaceInput(drawerListArea_, 3);
    wireCairoSurfaceInput(fsOverlayBar_, 4);
    wireCairoSurfaceInput(pipOverlayBar_, 5);

    // Stage cursor/auto-hide + primary/middle/right mouse bindings
    GtkEventController* stageMotion = gtk_event_controller_motion_new();
    g_signal_connect(stageMotion, "motion", G_CALLBACK(+[](GtkEventControllerMotion*, double, double, gpointer d) {
        auto* self = static_cast<LinuxWindow*>(d);
        self->lastMouseMoveUs_ = g_get_monotonic_time();
        if (self->fullscreen_ && !self->fsControlsVisible_) {
            self->fsControlsVisible_ = true;
            self->updateFullscreenOverlayVisibility();
            self->syncCursor(ThemeCursorKind::Arrow);
        }
        if (self->pipMode_ && !self->pipOverlayVisible_) {
            self->pipOverlayVisible_ = true;
            self->updatePipOverlayVisibility();
        }
    }), this);
    gtk_widget_add_controller(stageOverlay_, stageMotion);

    GtkGesture* stagePrimary = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(stagePrimary), GDK_BUTTON_PRIMARY);
    g_signal_connect(stagePrimary, "pressed", G_CALLBACK(+[](GtkGestureClick* g, int nPress, double, double, gpointer d) {
        auto* self = static_cast<LinuxWindow*>(d);
        if (self->pipMode_) {
            if (nPress == 2) self->togglePipMode(true);
            else beginWindowMoveFromGesture(self->window_, GTK_GESTURE(g));
            return;
        }
        if (nPress == 2) self->toggleFullscreen();
        else self->dispatchCommand(CommandTogglePlayback);
    }), this);
    gtk_widget_add_controller(glArea_, GTK_EVENT_CONTROLLER(stagePrimary));

    GtkGesture* stageMiddle = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(stageMiddle), GDK_BUTTON_MIDDLE);
    g_signal_connect(stageMiddle, "pressed", G_CALLBACK(+[](GtkGestureClick*, int, double, double, gpointer d) {
        static_cast<LinuxWindow*>(d)->dispatchCommand(CommandTogglePlayback);
    }), this);
    gtk_widget_add_controller(glArea_, GTK_EVENT_CONTROLLER(stageMiddle));

    GtkGesture* stageRight = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(stageRight), GDK_BUTTON_SECONDARY);
    g_signal_connect(stageRight, "pressed", G_CALLBACK(+[](GtkGestureClick*, int, double x, double y, gpointer d) {
        static_cast<LinuxWindow*>(d)->showVideoContextMenu(x, y);
    }), this);
    gtk_widget_add_controller(glArea_, GTK_EVENT_CONTROLLER(stageRight));

    // Scroll wheel: volume on stage/transport
    auto addScrollVol = [&](GtkWidget* w) {
        GtkEventController* scroll = gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_VERTICAL);
        g_signal_connect(scroll, "scroll", G_CALLBACK(+[](GtkEventControllerScroll*, double, double dy, gpointer d) -> gboolean {
            auto* self = static_cast<LinuxWindow*>(d);
            const int maxVol = self->settings_.volumeBoost ? 200 : 100;
            self->settings_.volume = std::clamp(self->settings_.volume + (dy < 0 ? 5 : -5), 0, maxVol);
            if (self->settings_.muted && self->settings_.volume > 0) self->settings_.muted = false;
            self->controller_->setVolume(self->settings_.muted ? 0.0 : (static_cast<double>(self->settings_.volume) / 100.0));
            self->showToast(L"Volume: " + std::to_wstring(self->settings_.volume) + L"%");
            gtk_widget_queue_draw(self->transportArea_);
            if (self->fullscreen_) gtk_widget_queue_draw(self->fsOverlayBar_);
            return TRUE;
        }), this);
        gtk_widget_add_controller(w, scroll);
    };
    addScrollVol(glArea_);
    addScrollVol(transportArea_);

    // Global Keyboard shortcuts respecting user-customizable bindings
    GtkEventController* keyCtrl = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(keyCtrl, GTK_PHASE_CAPTURE);
    g_signal_connect(keyCtrl, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey*, guint keyval, guint, GdkModifierType state, gpointer d) -> gboolean {
        auto* self = static_cast<LinuxWindow*>(d);
        GtkWidget* focus = gtk_window_get_focus(self->window_);
        if (focus && (GTK_IS_EDITABLE(focus) || GTK_IS_TEXT_VIEW(focus))) {
            return FALSE;
        }
        if ((state & GDK_ALT_MASK) != 0 && keyval == GDK_KEY_F4) {
            gtk_window_close(self->window_);
            return TRUE;
        }
        const auto bindings = mergeShortcutBindings(self->settings_.customShortcuts);
        for (const auto& b : bindings) {
            if (matchShortcutEvent(keyval, state, b.keyText)) {
                const int cmd = commandIdFromName(b.commandId);
                if (cmd != 0) {
                    self->dispatchCommand(cmd);
                    return TRUE;
                }
            }
        }
        return FALSE;
    }), this);
    gtk_widget_add_controller(GTK_WIDGET(window_), keyCtrl);

    // Drag & Drop files or URLs onto stage
    GtkDropTarget* dropFiles = gtk_drop_target_new(GDK_TYPE_FILE_LIST, GDK_ACTION_COPY);
    g_signal_connect(dropFiles, "drop", G_CALLBACK(+[](GtkDropTarget*, const GValue* value, double, double, gpointer d) -> gboolean {
        auto* self = static_cast<LinuxWindow*>(d);
        if (G_VALUE_HOLDS(value, GDK_TYPE_FILE_LIST)) {
            auto* list = static_cast<GdkFileList*>(g_value_get_boxed(value));
            GSList* files = gdk_file_list_get_files(list);
            std::vector<std::wstring> srcs;
            for (GSList* it = files; it != nullptr; it = it->next) {
                GFile* f = G_FILE(it->data);
                if (char* p = g_file_get_path(f)) {
                    srcs.push_back(fromUtf8(p));
                    g_free(p);
                } else if (char* uri = g_file_get_uri(f)) {
                    srcs.push_back(fromUtf8(uri));
                    g_free(uri);
                }
            }
            if (!srcs.empty()) self->openSources(srcs);
            return TRUE;
        }
        return FALSE;
    }), this);
    gtk_widget_add_controller(stageOverlay_, GTK_EVENT_CONTROLLER(dropFiles));

    // Initialize Engine OpenGL Render Host
    EngineRenderHost host;
    host.useOpenGl = true;
    host.onWakeupCallback = [this]() {
        if (destroyed_) return;
        if (wakeupQueued_.exchange(1) == 0) {
            g_idle_add(+[](gpointer d) -> gboolean {
                auto* self = static_cast<LinuxWindow*>(d);
                self->wakeupQueued_.store(0);
                if (!self->destroyed_) self->onEngineWakeup();
                return G_SOURCE_REMOVE;
            }, this);
        }
    };
    host.onRenderCallback = [this]() {
        if (destroyed_) return;
        if (renderQueued_.exchange(1) == 0) {
            g_idle_add(+[](gpointer d) -> gboolean {
                auto* self = static_cast<LinuxWindow*>(d);
                self->renderQueued_.store(0);
                if (!self->destroyed_) self->onGlRenderNeeded();
                return G_SOURCE_REMOVE;
            }, this);
        }
    };
    const auto initRes = controller_->initializeHost(host);
    if (!initRes.succeeded()) {
        showErrorDialog(window_, initRes.error, false);
    }
    syncEngineFromSettings();

    // Start MPRIS2 D-Bus controller
    integration_.startMpris({
        [this]() { controller_->play(); },
        [this]() { controller_->pause(); },
        [this]() { dispatchCommand(CommandTogglePlayback); },
        [this]() { dispatchCommand(CommandStop); },
        [this]() { dispatchCommand(CommandNextItem); },
        [this]() { dispatchCommand(CommandPrevItem); },
        [this](double off) { controller_->seek(std::max(0.0, cachedPosSec_ + off)); },
        [this](double pos) { controller_->seek(std::max(0.0, pos)); },
        [this](double vol) {
            settings_.volume = std::clamp<int>(static_cast<int>(std::lround(vol * 100.0)), 0, settings_.volumeBoost ? 200 : 100);
            controller_->setVolume(settings_.muted ? 0.0 : (static_cast<double>(settings_.volume) / 100.0));
        },
        [this]() { gtk_window_present(window_); },
        [this]() { gtk_window_close(window_); },
        [this]() { return cachedPosSec_; }
    });

    applyThemeToWindow();
    gtk_widget_set_visible(drawerBox_, drawerVisible_ ? TRUE : FALSE);
    gtk_widget_set_visible(splitterHandle_, drawerVisible_ ? TRUE : FALSE);
    updateAudioHudVisibility();

    tickTimerId_ = g_timeout_add(16, +[](gpointer d) -> gboolean {
        auto* self = static_cast<LinuxWindow*>(d);
        if (self->destroyed_) return G_SOURCE_REMOVE;
        self->onTick();
        return G_SOURCE_CONTINUE;
    }, this);

    return true;
}

void LinuxWindow::present() {
    if (window_) gtk_window_present(window_);
}

void LinuxWindow::applyThemeToWindow() {
    syncDialogThemeCss(settings_.theme, settings_.darkMode);
    gtk_widget_set_size_request(topChromeArea_, -1, topBarHeightForTheme(settings_.theme));
    const int margin = (fullscreen_ || pipMode_) ? 0 : outerPadForTheme(settings_.theme, theaterMode_);
    gtk_widget_set_margin_start(centerBox_, margin);
    gtk_widget_set_margin_end(centerBox_, margin);
    gtk_widget_set_margin_bottom(transportArea_, margin);
    gtk_widget_set_margin_start(transportArea_, margin);
    gtk_widget_set_margin_end(transportArea_, margin);
    syncCursor(ThemeCursorKind::Arrow);
    gtk_widget_set_cursor(splitterHandle_, getThemeCursor(settings_.theme, settings_.darkMode, ThemeCursorKind::SizeWE));
    gtk_widget_queue_draw(topChromeArea_);
    gtk_widget_queue_draw(transportArea_);
    gtk_widget_queue_draw(drawerControlsRow_);
    gtk_widget_queue_draw(drawerListArea_);
    gtk_widget_queue_draw(splitterHandle_);
    gtk_widget_queue_draw(audioHudArea_);
    gtk_widget_queue_draw(fsOverlayBar_);
    gtk_widget_queue_draw(pipOverlayBar_);
}

void LinuxWindow::syncCursor(ThemeCursorKind kind) {
    if (!window_) return;
    if (fullscreen_ && !fsControlsVisible_) {
        GdkCursor* blank = gdk_cursor_new_from_name("none", nullptr);
        gtk_widget_set_cursor(stageOverlay_, blank);
        if (blank) g_object_unref(blank);
        return;
    }
    GdkCursor* c = getThemeCursor(settings_.theme, settings_.darkMode, kind);
    gtk_widget_set_cursor(GTK_WIDGET(window_), c);
    gtk_widget_set_cursor(stageOverlay_, getThemeCursor(settings_.theme, settings_.darkMode, ThemeCursorKind::Arrow));
}

void LinuxWindow::syncEngineFromSettings() {
    controller_->setVolume(settings_.muted ? 0.0 : (static_cast<double>(settings_.volume) / 100.0));
    controller_->setAudioDelay(settings_.audioDelaySeconds);
    controller_->setAudioBalance(settings_.audioBalance);
    controller_->setEqualizer(settings_.equalizerBands, settings_.equalizerEnabled);
    controller_->setAudioDevice(settings_.audioDevice);
    controller_->setAudioChannelLayout(settings_.audioChannelLayout);
    controller_->setAudioPassthrough(settings_.audioPassthrough);
    controller_->setReplayGain(settings_.replayGain);
    controller_->setSubtitleDelay(settings_.subtitleDelaySeconds);
    controller_->setSubtitleStyle(settings_.subtitleStyle);
    controller_->applyVideoAdjustments(settings_.video);
    controller_->configureNetwork(settings_.networkCacheMs, settings_.networkTimeoutSec,
                                  settings_.proxyUrl, settings_.userAgent, L"");
}

void LinuxWindow::showToast(const std::wstring& text) {
    activeToastText_ = text;
    toastExpireUs_ = g_get_monotonic_time() + 2200000;
    updateAudioHudVisibility();
    gtk_widget_queue_draw(audioHudArea_);
}

void LinuxWindow::showAboutDialog() {
    GtkWidget* dlg = gtk_message_dialog_new(
        window_,
        static_cast<GtkDialogFlags>(GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT),
        GTK_MESSAGE_INFO,
        GTK_BUTTONS_OK,
        "Aurora Player 1.0.0\nNative GTK4 + OpenGL + libmpv desktop media player");
    gtk_window_set_title(GTK_WINDOW(dlg), "About Aurora");
    gtk_widget_add_css_class(dlg, "aurora-dialog");
    g_signal_connect(dlg, "response", G_CALLBACK(+[](GtkDialog* d, int, gpointer) {
        gtk_window_destroy(GTK_WINDOW(d));
    }), nullptr);
    gtk_window_present(GTK_WINDOW(dlg));
}

void LinuxWindow::onGlRenderNeeded() {
    if (glArea_ && glInitialized_) gtk_gl_area_queue_render(GTK_GL_AREA(glArea_));
}

void LinuxWindow::updateAudioHudVisibility() {
    const bool need = !hasMediaLoaded_ || isAudioOnly_ || statsOsdEnabled_ || !activeToastText_.empty();
    gtk_widget_set_visible(audioHudArea_, need ? TRUE : FALSE);
}

void LinuxWindow::onEngineWakeup() {
    const PlaybackState prev = controller_->state();
    controller_->handleEvent(PlaybackEvent::Other, StatusOk);
    const PlaybackState now = controller_->state();

    if (now == PlaybackState::Playing || now == PlaybackState::Paused) {
        hasMediaLoaded_ = true;
        endedAtNaturalEof_ = false;
        if (pendingAutoPlay_) {
            pendingAutoPlay_ = false;
            controller_->play();
        }
        updateStatusCaches();
        if (now == PlaybackState::Playing) restoreResumePositionIfEnabled();
    } else if ((now == PlaybackState::Ended || now == PlaybackState::Stopped) && prev != now &&
               prev != PlaybackState::Idle && prev != PlaybackState::Stopped) {
        const bool eof = (now == PlaybackState::Ended);
        if (eof) {
            endedAtNaturalEof_ = true;
            saveResumePosition(true);
            if (playlist_.repeatMode() == RepeatMode::One) {
                controller_->seek(0.0);
                controller_->play();
                endedAtNaturalEof_ = false;
            } else if (const auto* next = playlist_.next(false)) {
                startPlaybackForItem(*next);
            }
        }
    } else if (now == PlaybackState::Error) {
        const MediaError err = controller_->lastError();
        if (err.code == MediaErrorCode::InvalidSource || err.code == MediaErrorCode::AuthenticationFailed || !err.userMessage.empty()) {
            const bool botBlock = err.technicalDetails.find(L"Sign in to confirm") != std::wstring::npos ||
                                  err.userMessage.find(L"cookies") != std::wstring::npos;
            if (showErrorDialog(window_, err, botBlock)) {
                dispatchCommand(CommandOpenUrl);
            }
        }
    }

    const MediaInfo mi = controller_->mediaInfo();
    isAudioOnly_ = hasMediaLoaded_ && !mi.hasVideo && (mi.hasAudio || !playlist_.empty());
    updateAudioHudVisibility();
    gtk_widget_queue_draw(topChromeArea_);
    gtk_widget_queue_draw(transportArea_);
    gtk_widget_queue_draw(audioHudArea_);
    if (fullscreen_) gtk_widget_queue_draw(fsOverlayBar_);
    if (pipMode_) gtk_widget_queue_draw(pipOverlayBar_);

    integration_.updateSleepInhibit(app_, window_, now == PlaybackState::Playing);
    integration_.updateMprisState(now, mi.title.empty() ? currentSourceTitle_ : mi.title,
                                  mi.artist, mi.album, cachedDurSec_, cachedPosSec_,
                                  static_cast<double>(settings_.volume) / 100.0,
                                  playlist_.hasNext(), playlist_.hasPrevious(), mi.isSeekable);
}

void LinuxWindow::onTick() {
    const gint64 nowUs = g_get_monotonic_time();
    if (lastTickUs_ == 0) lastTickUs_ = nowUs;
    lastTickUs_ = nowUs;
    busyTick_ = (busyTick_ + 1) % 60;

    if (hasMediaLoaded_) {
        const MediaInfo mi = controller_->mediaInfo();
        cachedPosSec_ = static_cast<double>(mi.position100ns) / 1e7;
        cachedDurSec_ = static_cast<double>(mi.duration100ns) / 1e7;
        mediaInfoCache_ = mi;

        if (abStartSec_.has_value() && abEndSec_.has_value() &&
            controller_->state() == PlaybackState::Playing && cachedPosSec_ >= *abEndSec_) {
            controller_->seek(*abStartSec_);
        }

        if (isAudioOnly_) {
            const bool playing = controller_->state() == PlaybackState::Playing;
            const double targetVel = playing ? 0.028 : 0.0;
            discVelRadPerFrame_ += (targetVel - discVelRadPerFrame_) * (playing ? 0.14 : 0.10);
            discAngleRad_ += discVelRadPerFrame_;
            const double targetArm = playing ? 1.0 : 0.0;
            tonearmBlend_ += (targetArm - tonearmBlend_) * 0.20;
            gtk_widget_queue_draw(audioHudArea_);
        } else if (statsOsdEnabled_) {
            gtk_widget_queue_draw(audioHudArea_);
        }
        gtk_widget_queue_draw(transportArea_);
        if (fullscreen_ && fsControlsVisible_) gtk_widget_queue_draw(fsOverlayBar_);
    }

    if (resolvingUrl_.load() || controller_->state() == PlaybackState::Loading ||
        controller_->state() == PlaybackState::Buffering) {
        gtk_widget_queue_draw(topChromeArea_);
    }

    if (!activeToastText_.empty() && nowUs > toastExpireUs_) {
        activeToastText_.clear();
        updateAudioHudVisibility();
        gtk_widget_queue_draw(audioHudArea_);
    }

    if (fullscreen_ && fsControlsVisible_ && !draggingSeek_ && !draggingVol_ &&
        (nowUs - lastMouseMoveUs_) > 2500000) {
        fsControlsVisible_ = false;
        updateFullscreenOverlayVisibility();
        syncCursor(ThemeCursorKind::Arrow);
    }

    if (pipMode_ && pipOverlayVisible_ && (nowUs - lastMouseMoveUs_) > 2000000) {
        pipOverlayVisible_ = false;
        updatePipOverlayVisibility();
    }
}

void LinuxWindow::updateStatusCaches() {
    chaptersCache_ = controller_->chapters();
    mediaInfoCache_ = controller_->mediaInfo();
    if (drawerTab_ == DrawerTab::Chapters) gtk_widget_queue_draw(drawerListArea_);
}

void LinuxWindow::openSources(const std::vector<std::wstring>& sources) {
    if (sources.empty()) return;
    saveResumePosition(false);
    playlist_.clear();
    for (const auto& s : sources) {
        const std::wstring clean = trim(s);
        if (clean.empty()) continue;
        const std::filesystem::path p = pathFromWide(clean);
        const std::wstring ext = toLower(pathToWide(p.extension()));
        if (ext == L".m3u" || ext == L".m3u8" || ext == L".pls") {
            playlist_.loadFromFile(clean);
            continue;
        }
        std::error_code ec;
        if (std::filesystem::exists(p, ec) && std::filesystem::is_directory(p, ec)) {
            for (const auto& entry : std::filesystem::recursive_directory_iterator(p, ec)) {
                if (!entry.is_regular_file(ec)) continue;
                const std::wstring fext = toLower(pathToWide(entry.path().extension()));
                if (MediaSource::isSupportedMediaExtension(fext)) {
                    auto parsed = MediaSource::parse(pathToWide(entry.path()));
                    if (parsed.succeeded()) {
                        playlist_.addItem({parsed.value, pathToWide(entry.path().filename()), 0.0});
                    }
                }
            }
            continue;
        }
        auto parsed = MediaSource::parse(clean);
        if (parsed.succeeded()) {
            const std::wstring title = parsed.value.isNetwork()
                ? clean
                : pathToWide(p.filename());
            playlist_.addItem({parsed.value, title, 0.0});
        }
    }
    if (!playlist_.empty()) {
        playlist_.setCurrentIndex(0);
        if (const auto* item = playlist_.currentItem()) startPlaybackForItem(*item);
    }
    gtk_widget_queue_draw(drawerListArea_);
}

void LinuxWindow::startPlaybackForItem(const PlaylistItem& item) {
    saveResumePosition(false);
    abStartSec_.reset();
    abEndSec_.reset();
    endedAtNaturalEof_ = false;
    resumeRestoredForCurrent_ = false;
    currentSourceLocation_ = item.source.location;
    currentSourceTitle_ = item.displayTitle;
    if (item.source.kind == MediaSourceKind::WebsiteUrl) {
        openSingleSourceAsync(item.source.location, true);
        return;
    }

    pendingAutoPlay_ = true;
    const auto res = controller_->openMedia(item.source);
    if (!res.succeeded()) {
        pendingAutoPlay_ = false;
        showErrorDialog(window_, res.error, false);
        return;
    }
    hasMediaLoaded_ = true;
    if (!item.source.isNetwork()) {
        requestQueueThumbAsync(item.source.location);
    }
    if (settings_.autoDiscoverSubtitles && !item.source.isNetwork()) {
        for (const auto& sub : discoverLocalSubtitles(pathFromWide(item.source.location))) {
            controller_->addExternalSubtitle(pathToWide(sub));
        }
    }
    requestAudioArtAsync(item.source.location, item.source.thumbnailUrl);
    updateAudioHudVisibility();
    if (drawerVisible_) gtk_widget_queue_draw(drawerListArea_);
}

void LinuxWindow::openSingleSourceAsync(const std::wstring& url, bool autoPlay) {
    if (resolvingUrl_.exchange(true)) return;
    if (resolveThread_.joinable()) resolveThread_.join();
    showToast(L"Resolving URL...");
    YtdlpResolveOptions opts;
    opts.configuredExePath = settings_.ytdlpPath;
    opts.timeoutSeconds = std::max(15, settings_.networkTimeoutSec);
    opts.allowAutoDownload = true;
    opts.cookiesBrowser = settings_.ytdlpCookiesBrowser;
    opts.cookiesFile = settings_.ytdlpCookiesFile;
    opts.proxyUrl = settings_.proxyUrl;
    opts.userAgent = settings_.userAgent;

    resolveThread_ = std::thread([this, url, autoPlay, opts]() {
        const auto res = YtdlpResolver::resolve(url, opts);
        struct Done { LinuxWindow* self; Result<ResolvedStream> res; bool autoPlay; std::wstring origUrl; };
        g_idle_add(+[](gpointer d) -> gboolean {
            auto* done = static_cast<Done*>(d);
            auto* self = done->self;
            self->resolvingUrl_.store(false);
            if (self->destroyed_) { delete done; return G_SOURCE_REMOVE; }

            if (!done->res.succeeded()) {
                const bool botBlock = done->res.error.technicalDetails.find(L"Sign in to confirm") != std::wstring::npos ||
                                      done->res.error.userMessage.find(L"cookies") != std::wstring::npos;
                if (showErrorDialog(self->window_, done->res.error, botBlock)) {
                    std::wstring retryUrl = done->origUrl;
                    if (showOpenUrlDialog(self->window_, self->settings_, retryUrl)) {
                        self->saveCurrentSettings();
                        self->openSingleSourceAsync(retryUrl, true);
                    }
                }
                delete done;
                return G_SOURCE_REMOVE;
            }

            const ResolvedStream& rs = done->res.value;
            self->currentSourceLocation_ = rs.source.location;
            self->currentSourceTitle_ = rs.title.empty() ? done->origUrl : rs.title;
            self->isAudioOnly_ = rs.isAudioOnly;
            if (const int idx = self->playlist_.currentIndex(); idx >= 0) {
                PlaylistItem updated{rs.source, self->currentSourceTitle_, rs.durationSeconds};
                self->playlist_.insertItem(static_cast<size_t>(idx), updated);
                self->playlist_.removeItem(static_cast<size_t>(idx + 1));
                self->playlist_.setCurrentIndex(idx);
            }
            self->pendingAutoPlay_ = done->autoPlay;
            const auto openRes = self->controller_->openMedia(rs.source);
            if (!openRes.succeeded()) {
                self->pendingAutoPlay_ = false;
                showErrorDialog(self->window_, openRes.error, false);
            } else {
                self->hasMediaLoaded_ = true;
                self->requestAudioArtAsync(rs.source.location, rs.thumbnailUrl);
                self->showToast(L"Playing: " + self->currentSourceTitle_);
            }
            self->updateAudioHudVisibility();
            gtk_widget_queue_draw(self->topChromeArea_);
            gtk_widget_queue_draw(self->drawerListArea_);
            delete done;
            return G_SOURCE_REMOVE;
        }, new Done{this, res, autoPlay, url});
    });
}

void LinuxWindow::requestAudioArtAsync(const std::wstring& sourcePath, const std::wstring& thumbUrl) {
    {
        std::lock_guard lock(previewMutex_);
        if (audioCoverSurf_) {
            cairo_surface_destroy(audioCoverSurf_);
            audioCoverSurf_ = nullptr;
        }
        audioCoverSource_ = sourcePath;
        clearThemeAmbientSource();
    }
    std::thread([this, sourcePath, thumbUrl]() {
        Result<VideoFrameBgra> art = !thumbUrl.empty()
            ? MediaProber::decodeImageFromUrl(thumbUrl, 360, 6000)
            : MediaProber::extractAlbumArt(sourcePath, 360);
        if (!art.succeeded() || art.value.pixels.empty()) return;
        struct ArtDone { LinuxWindow* self; std::wstring src; VideoFrameBgra frame; };
        g_idle_add(+[](gpointer d) -> gboolean {
            auto* ad = static_cast<ArtDone*>(d);
            if (!ad->self->destroyed_ && ad->self->audioCoverSource_ == ad->src) {
                setThemeAmbientSource(ad->frame.pixels.data(), ad->frame.width, ad->frame.height);
                std::lock_guard lock(ad->self->previewMutex_);
                if (ad->self->audioCoverSurf_) cairo_surface_destroy(ad->self->audioCoverSurf_);
                ad->self->audioCoverSurf_ = ad->self->makeSurfaceFromBgra(ad->frame);
                gtk_widget_queue_draw(ad->self->topChromeArea_);
                gtk_widget_queue_draw(ad->self->transportArea_);
                gtk_widget_queue_draw(ad->self->audioHudArea_);
            }
            delete ad;
            return G_SOURCE_REMOVE;
        }, new ArtDone{this, sourcePath, std::move(art.value)});
    }).detach();
}

void LinuxWindow::requestQueueThumbAsync(const std::wstring& sourcePath) {
    if (sourcePath.empty() || sourcePath.find(L"://") != std::wstring::npos) return;
    if (drawerThumbs_.find(sourcePath) != drawerThumbs_.end() || thumbPending_[sourcePath]) return;
    thumbPending_[sourcePath] = true;
    std::thread([this, sourcePath]() {
        auto frame = MediaProber::extractFrame(sourcePath, 2.0, false, 160);
        struct ThumbDone { LinuxWindow* self; std::wstring path; Result<VideoFrameBgra> frame; };
        g_idle_add(+[](gpointer d) -> gboolean {
            auto* td = static_cast<ThumbDone*>(d);
            td->self->thumbPending_.erase(td->path);
            if (!td->self->destroyed_ && td->frame.succeeded()) {
                cairo_surface_t* surf = td->self->makeSurfaceFromBgra(td->frame.value);
                td->self->drawerThumbs_[td->path] = {surf, td->frame.value.width, td->frame.value.height};
                if (!td->self->isAudioOnly_) {
                    setThemeAmbientSource(td->frame.value.pixels.data(), td->frame.value.width, td->frame.value.height);
                }
                gtk_widget_queue_draw(td->self->drawerListArea_);
            }
            delete td;
            return G_SOURCE_REMOVE;
        }, new ThumbDone{this, sourcePath, std::move(frame)});
    }).detach();
}

cairo_surface_t* LinuxWindow::makeSurfaceFromBgra(const VideoFrameBgra& frame) {
    if (frame.width <= 0 || frame.height <= 0 || frame.pixels.size() < static_cast<size_t>(frame.width * frame.height * 4)) {
        return nullptr;
    }
    cairo_surface_t* surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, frame.width, frame.height);
    if (!surf || cairo_surface_status(surf) != CAIRO_STATUS_SUCCESS) {
        if (surf) cairo_surface_destroy(surf);
        return nullptr;
    }
    unsigned char* dst = cairo_image_surface_get_data(surf);
    const int stride = cairo_image_surface_get_stride(surf);
    for (int y = 0; y < frame.height; ++y) {
        std::memcpy(dst + y * stride, frame.pixels.data() + static_cast<size_t>(y * frame.width * 4),
                    static_cast<size_t>(frame.width * 4));
    }
    cairo_surface_mark_dirty(surf);
    return surf;
}

void LinuxWindow::requestHoverPreviewAsync(double targetSec, double durationSec) {
    const int slot = static_cast<int>(std::floor(targetSec / 2.0));
    if (slot == hoverPreviewSlot_ || previewFetching_.exchange(true)) return;
    hoverPreviewSlot_ = slot;

    const auto* item = playlist_.currentItem();
    if (!item) { previewFetching_.store(false); return; }
    const MediaSource src = item->source;

    std::thread([this, src, targetSec, durationSec, slot]() {
        Result<VideoFrameBgra> frameRes = Result<VideoFrameBgra>::failure(makeError(MediaErrorCode::UnsupportedFormat, L""));
        if (src.storyboard.valid() && durationSec > 0.0) {
            const int perFrag = src.storyboard.rows * src.storyboard.columns;
            double accum = 0.0;
            for (const auto& frag : src.storyboard.fragments) {
                const double fDur = frag.durationSeconds > 0.0 ? frag.durationSeconds : durationSec;
                if (targetSec <= accum + fDur || &frag == &src.storyboard.fragments.back()) {
                    const double localFrac = std::clamp((targetSec - accum) / std::max(0.1, fDur), 0.0, 0.999);
                    const int tileIdx = std::clamp(static_cast<int>(localFrac * perFrag), 0, perFrag - 1);
                    const int r = tileIdx / src.storyboard.columns;
                    const int c = tileIdx % src.storyboard.columns;
                    auto mosaic = MediaProber::decodeImageFromUrl(frag.url, 1280, 5000);
                    if (mosaic.succeeded()) {
                        const int tw = std::max(1, mosaic.value.width / src.storyboard.columns);
                        const int th = std::max(1, mosaic.value.height / src.storyboard.rows);
                        frameRes = Result<VideoFrameBgra>::success(
                            MediaProber::cropAndScaleBgra(mosaic.value, c * tw, r * th, tw, th, kPreviewW - 12));
                    }
                    break;
                }
                accum += fDur;
            }
        } else if (!src.isNetwork()) {
            frameRes = MediaProber::extractFrame(src.location, targetSec, false, kPreviewW - 12);
        }

        struct PrevDone { LinuxWindow* self; Result<VideoFrameBgra> res; int slot; };
        g_idle_add(+[](gpointer d) -> gboolean {
            auto* pd = static_cast<PrevDone*>(d);
            pd->self->previewFetching_.store(false);
            if (!pd->self->destroyed_ && pd->res.succeeded() && pd->slot == pd->self->hoverPreviewSlot_) {
                std::lock_guard lock(pd->self->previewMutex_);
                if (pd->self->hoverPreviewSurf_) cairo_surface_destroy(pd->self->hoverPreviewSurf_);
                pd->self->hoverPreviewSurf_ = pd->self->makeSurfaceFromBgra(pd->res.value);
                gtk_widget_queue_draw(pd->self->hoverPreviewArea_);
            }
            delete pd;
            return G_SOURCE_REMOVE;
        }, new PrevDone{this, std::move(frameRes), slot});
    }).detach();
}

void LinuxWindow::toggleFullscreen() {
    fullscreen_ = !fullscreen_;
    if (fullscreen_) {
        if (pipMode_) pipMode_ = false;
        gtk_window_fullscreen(window_);
        fsControlsVisible_ = true;
        lastMouseMoveUs_ = g_get_monotonic_time();
        gtk_widget_set_visible(topChromeArea_, FALSE);
        gtk_widget_set_visible(transportArea_, FALSE);
        gtk_widget_set_visible(drawerBox_, FALSE);
        gtk_widget_set_visible(splitterHandle_, FALSE);
    } else {
        gtk_window_unfullscreen(window_);
        gtk_widget_set_visible(topChromeArea_, theaterMode_ ? FALSE : TRUE);
        gtk_widget_set_visible(transportArea_, TRUE);
        gtk_widget_set_visible(drawerBox_, (drawerVisible_ && !theaterMode_) ? TRUE : FALSE);
        gtk_widget_set_visible(splitterHandle_, (drawerVisible_ && !theaterMode_) ? TRUE : FALSE);
        syncCursor(ThemeCursorKind::Arrow);
    }
    applyThemeToWindow();
    updateFullscreenOverlayVisibility();
    updatePipOverlayVisibility();
}

void LinuxWindow::updateFullscreenOverlayVisibility() {
    gtk_widget_set_visible(fsOverlayBar_, (fullscreen_ && fsControlsVisible_) ? TRUE : FALSE);
    if (fullscreen_ && fsControlsVisible_) gtk_widget_queue_draw(fsOverlayBar_);
}

void LinuxWindow::updatePipOverlayVisibility() {
    gtk_widget_set_visible(pipOverlayBar_, (pipMode_ && pipOverlayVisible_) ? TRUE : FALSE);
    if (pipMode_ && pipOverlayVisible_) gtk_widget_queue_draw(pipOverlayBar_);
}

void LinuxWindow::toggleTheaterMode() {
    if (fullscreen_ || pipMode_) return;
    theaterMode_ = !theaterMode_;
    gtk_widget_set_visible(drawerBox_, (drawerVisible_ && !theaterMode_) ? TRUE : FALSE);
    gtk_widget_set_visible(splitterHandle_, (drawerVisible_ && !theaterMode_) ? TRUE : FALSE);
    applyThemeToWindow();
    showToast(theaterMode_ ? L"Theater Mode ON (Press T to restore)" : L"Theater Mode OFF");
}

void LinuxWindow::togglePipMode(bool forceMaximizeOnExit) {
    pipMode_ = !pipMode_;
    if (pipMode_) {
        if (fullscreen_) toggleFullscreen();
        savedPrePipW_ = std::max(760, gtk_widget_get_width(GTK_WIDGET(window_)));
        savedPrePipH_ = std::max(460, gtk_widget_get_height(GTK_WIDGET(window_)));
        gtk_widget_set_size_request(GTK_WIDGET(window_), 260, 160);
        if (gtk_window_is_maximized(window_)) gtk_window_unmaximize(window_);
        gtk_widget_set_visible(topChromeArea_, FALSE);
        gtk_widget_set_visible(transportArea_, FALSE);
        gtk_widget_set_visible(drawerBox_, FALSE);
        gtk_widget_set_visible(splitterHandle_, FALSE);
        gtk_window_set_default_size(window_, 440, 254);
        pipOverlayVisible_ = true;
        lastMouseMoveUs_ = g_get_monotonic_time();
        showToast(L"PiP Mode ON (Drag to move, double-click or MAX to restore)");
    } else {
        gtk_widget_set_size_request(GTK_WIDGET(window_), 760, 460);
        gtk_widget_set_visible(topChromeArea_, TRUE);
        gtk_widget_set_visible(transportArea_, TRUE);
        gtk_widget_set_visible(drawerBox_, (drawerVisible_ && !theaterMode_) ? TRUE : FALSE);
        gtk_widget_set_visible(splitterHandle_, (drawerVisible_ && !theaterMode_) ? TRUE : FALSE);
        if (forceMaximizeOnExit) {
            gtk_window_maximize(window_);
        } else {
            gtk_window_set_default_size(window_, savedPrePipW_, savedPrePipH_);
        }
    }
    applyThemeToWindow();
    updatePipOverlayVisibility();
}

void LinuxWindow::toggleDrawerVisible() {
    drawerVisible_ = !drawerVisible_;
    if (!fullscreen_ && !theaterMode_ && !pipMode_) {
        gtk_widget_set_visible(drawerBox_, drawerVisible_ ? TRUE : FALSE);
        gtk_widget_set_visible(splitterHandle_, drawerVisible_ ? TRUE : FALSE);
    }
    gtk_widget_queue_draw(topChromeArea_);
    gtk_widget_queue_draw(transportArea_);
    saveCurrentSettings();
}

void LinuxWindow::dispatchCommand(int commandId) {
    switch (commandId) {
    case CommandTogglePlayback: {
        const PlaybackState st = controller_->state();
        if (endedAtNaturalEof_ || st == PlaybackState::Stopped || st == PlaybackState::Ended) {
            endedAtNaturalEof_ = false;
            if (hasMediaLoaded_) {
                controller_->seek(0.0);
                controller_->play();
            } else if (const auto* it = playlist_.currentItem()) {
                startPlaybackForItem(*it);
            }
        } else if (st == PlaybackState::Playing) {
            controller_->pause();
        } else {
            controller_->play();
        }
        break;
    }
    case CommandStop:
        saveResumePosition(false);
        controller_->stop();
        abStartSec_.reset();
        abEndSec_.reset();
        break;
    case CommandSeekBack:
        controller_->seek(std::max(0.0, cachedPosSec_ - 10.0));
        showToast(L"-10s");
        break;
    case CommandSeekForward:
        controller_->seek(cachedPosSec_ + 10.0);
        showToast(L"+10s");
        break;
    case CommandSeekBackLong:
        controller_->seek(std::max(0.0, cachedPosSec_ - 60.0));
        showToast(L"-60s");
        break;
    case CommandSeekForwardLong:
        controller_->seek(cachedPosSec_ + 60.0);
        showToast(L"+60s");
        break;
    case CommandVolumeUp: {
        const int maxV = settings_.volumeBoost ? 200 : 100;
        settings_.volume = std::clamp(settings_.volume + 5, 0, maxV);
        settings_.muted = false;
        controller_->setVolume(static_cast<double>(settings_.volume) / 100.0);
        showToast(L"Volume: " + std::to_wstring(settings_.volume) + L"%");
        break;
    }
    case CommandVolumeDown:
        settings_.volume = std::clamp(settings_.volume - 5, 0, 200);
        controller_->setVolume(settings_.muted ? 0.0 : (static_cast<double>(settings_.volume) / 100.0));
        showToast(L"Volume: " + std::to_wstring(settings_.volume) + L"%");
        break;
    case CommandMute:
        settings_.muted = !settings_.muted;
        controller_->setVolume(settings_.muted ? 0.0 : (static_cast<double>(settings_.volume) / 100.0));
        showToast(settings_.muted ? L"Muted" : L"Unmuted");
        break;
    case CommandFullscreen:
        toggleFullscreen();
        break;
    case CommandExitFullscreen:
        if (fullscreen_) toggleFullscreen();
        else if (pipMode_) togglePipMode(false);
        else if (theaterMode_) toggleTheaterMode();
        break;
    case CommandTogglePip:
        togglePipMode(false);
        break;
    case CommandToggleTheater:
        toggleTheaterMode();
        break;
    case CommandToggleDrawer:
        toggleDrawerVisible();
        break;
    case CommandOpen: {
        const auto files = pickOpenMediaFiles(window_);
        if (!files.empty()) openSources(files);
        break;
    }
    case CommandOpenUrl: {
        std::wstring url;
        if (showOpenUrlDialog(window_, settings_, url)) {
            saveCurrentSettings();
            openSources({url});
        }
        break;
    }
    case CommandNextItem:
        if (const auto* n = playlist_.next(true)) startPlaybackForItem(*n);
        break;
    case CommandPrevItem:
        if (const auto* p = playlist_.previous()) startPlaybackForItem(*p);
        break;
    case CommandNextChapter:
        for (const auto& ch : chaptersCache_) {
            if (ch.startSeconds > cachedPosSec_ + 0.5) {
                controller_->seek(ch.startSeconds);
                showToast(L"Chapter: " + ch.title);
                break;
            }
        }
        break;
    case CommandPrevChapter:
        for (auto it = chaptersCache_.rbegin(); it != chaptersCache_.rend(); ++it) {
            if (it->startSeconds < cachedPosSec_ - 1.5) {
                controller_->seek(it->startSeconds);
                showToast(L"Chapter: " + it->title);
                break;
            }
        }
        break;
    case CommandCycleRepeat: {
        const RepeatMode rm = playlist_.cycleRepeatMode();
        showToast(rm == RepeatMode::One ? L"Repeat: ONE" : rm == RepeatMode::All ? L"Repeat: ALL" : L"Repeat: OFF");
        break;
    }
    case CommandToggleShuffle:
        playlist_.setShuffle(!playlist_.shuffle());
        showToast(playlist_.shuffle() ? L"Shuffle ON" : L"Shuffle OFF");
        break;
    case CommandAbRepeat:
        if (!abStartSec_.has_value()) {
            abStartSec_ = cachedPosSec_;
            showToast(L"A->B Loop Point A Set");
        } else if (!abEndSec_.has_value()) {
            if (cachedPosSec_ > *abStartSec_ + 0.25) {
                abEndSec_ = cachedPosSec_;
                showToast(L"A->B Loop Active");
            } else {
                abStartSec_.reset();
            }
        } else {
            abStartSec_.reset();
            abEndSec_.reset();
            showToast(L"A->B Loop Cleared");
        }
        break;
    case CommandSpeedDown:
        playbackRate_ = std::max(0.25, playbackRate_ - 0.25);
        controller_->setPlaybackRate(playbackRate_);
        showToast(L"Speed: " + std::to_wstring(playbackRate_) + L"x");
        break;
    case CommandSpeedUp:
        playbackRate_ = std::min(4.0, playbackRate_ + 0.25);
        controller_->setPlaybackRate(playbackRate_);
        showToast(L"Speed: " + std::to_wstring(playbackRate_) + L"x");
        break;
    case CommandSpeedDialog: {
        CairoRect anchor{static_cast<double>(gtk_widget_get_width(transportArea_)) - 240.0, 44.0, 54.0, 40.0};
        for (const auto& t : (fullscreen_ ? fsTargets_ : transportTargets_)) {
            if (t.zone == HitBtnSpeed) { anchor = t.rect; break; }
        }
        showSpeedPopup(fullscreen_ ? fsOverlayBar_ : transportArea_, anchor, settings_.theme, settings_.darkMode,
                       playbackRate_, [this](double r) {
                           playbackRate_ = r;
                           controller_->setPlaybackRate(r);
                           gtk_widget_queue_draw(transportArea_);
                           if (fullscreen_) gtk_widget_queue_draw(fsOverlayBar_);
                       });
        break;
    }
    case CommandFrameStepForward:
        controller_->frameStepForward();
        break;
    case CommandFrameStepBackward:
        controller_->frameStepBackward();
        break;
    case CommandCycleAspectRatio: {
        static const std::wstring kAspects[5] = {L"-1", L"16:9", L"4:3", L"21:9", L"1:1"};
        int idx = 0;
        for (int i = 0; i < 5; ++i) {
            if (settings_.video.aspectOverride == kAspects[i]) { idx = (i + 1) % 5; break; }
        }
        settings_.video.aspectOverride = kAspects[idx];
        controller_->applyVideoAdjustments(settings_.video);
        showToast(L"Aspect: " + (settings_.video.aspectOverride == L"-1" ? std::wstring(L"auto") : settings_.video.aspectOverride));
        break;
    }
    case CommandToggleDeinterlace:
        settings_.video.deinterlace = !settings_.video.deinterlace;
        controller_->applyVideoAdjustments(settings_.video);
        showToast(settings_.video.deinterlace ? L"Deinterlace ON" : L"Deinterlace OFF");
        break;
    case CommandRotate90:
        settings_.video.rotateDegrees = (settings_.video.rotateDegrees + 90) % 360;
        controller_->applyVideoAdjustments(settings_.video);
        showToast(L"Rotate: " + std::to_wstring(settings_.video.rotateDegrees) + L" deg");
        break;
    case CommandToggleHwdec:
        settings_.video.hwdecMode = (settings_.video.hwdecMode == L"no") ? L"auto-safe" : L"no";
        controller_->applyVideoAdjustments(settings_.video);
        showToast(L"HW Decode: " + settings_.video.hwdecMode);
        break;
    case CommandDisableSubtitles:
        subtitlesEnabled_ = false;
        controller_->disableSubtitles();
        showToast(L"Subtitles OFF");
        break;
    case CommandToggleSubtitles:
        subtitlesEnabled_ = !subtitlesEnabled_;
        if (!subtitlesEnabled_) {
            controller_->disableSubtitles();
            showToast(L"Subtitles OFF");
        } else {
            for (const auto& t : controller_->tracks()) {
                if (t.type == TrackType::Subtitle) { controller_->setSubtitleTrack(t.id); break; }
            }
            showToast(L"Subtitles ON");
        }
        break;
    case CommandLoadExternalSub: {
        const std::wstring sf = pickSingleFile(window_, "Load Subtitle File", {"*.srt", "*.ass", "*.ssa", "*.vtt", "*.sub", "*.idx"});
        if (!sf.empty()) {
            controller_->addExternalSubtitle(sf);
            subtitlesEnabled_ = true;
            showToast(L"Subtitle loaded");
        }
        break;
    }
    case CommandSubDelayPlus:
        settings_.subtitleDelaySeconds = std::clamp(settings_.subtitleDelaySeconds + 0.1, -60.0, 60.0);
        controller_->setSubtitleDelay(settings_.subtitleDelaySeconds);
        showToast(L"Subtitle Delay: +0.1s");
        break;
    case CommandSubDelayMinus:
        settings_.subtitleDelaySeconds = std::clamp(settings_.subtitleDelaySeconds - 0.1, -60.0, 60.0);
        controller_->setSubtitleDelay(settings_.subtitleDelaySeconds);
        showToast(L"Subtitle Delay: -0.1s");
        break;
    case CommandAudioDelayPlus:
        settings_.audioDelaySeconds = std::clamp(settings_.audioDelaySeconds + 0.1, -30.0, 30.0);
        controller_->setAudioDelay(settings_.audioDelaySeconds);
        showToast(L"Audio Delay: +0.1s");
        break;
    case CommandAudioDelayMinus:
        settings_.audioDelaySeconds = std::clamp(settings_.audioDelaySeconds - 0.1, -30.0, 30.0);
        controller_->setAudioDelay(settings_.audioDelaySeconds);
        showToast(L"Audio Delay: -0.1s");
        break;
    case CommandScreenshot: {
        const std::wstring out = pickSaveFile(window_, "Save Frame Snapshot", "aurora_snapshot.png");
        if (!out.empty()) {
            const auto res = controller_->takeScreenshot(out);
            showToast(res.succeeded() ? L"Snapshot saved!" : L"Snapshot failed");
        }
        break;
    }
    case CommandToggleTheme:
        settings_.darkMode = !settings_.darkMode;
        applyThemeToWindow();
        saveCurrentSettings();
        break;
    case CommandThemeNeoBrutal:
        settings_.theme = ThemeMode::NeoBrutal; applyThemeToWindow(); saveCurrentSettings(); break;
    case CommandThemeSkeuomorphic:
        settings_.theme = ThemeMode::Skeuomorphic; applyThemeToWindow(); saveCurrentSettings(); break;
    case CommandThemeLiquidGlass:
        settings_.theme = ThemeMode::LiquidGlass; applyThemeToWindow(); saveCurrentSettings(); break;
    case CommandThemeStudio:
        settings_.theme = ThemeMode::Studio; applyThemeToWindow(); saveCurrentSettings(); break;
    case CommandPreferences:
        if (showPreferencesDialog(window_, settings_, [this]() { applyThemeToWindow(); })) {
            applyThemeToWindow();
            syncEngineFromSettings();
            saveCurrentSettings();
        } else {
            settings_ = settingsStore_.load();
            applyThemeToWindow();
        }
        break;
    case CommandAudioDialog:
    case CommandAudioEqualizer:
        showAudioDialog(window_, *controller_, settings_, [this]() { saveCurrentSettings(); });
        break;
    case CommandSubtitleDialog: {
        CairoRect anchor{static_cast<double>(gtk_widget_get_width(transportArea_)) - 296.0, 44.0, 46.0, 40.0};
        for (const auto& t : (fullscreen_ ? fsTargets_ : transportTargets_)) {
            if (t.zone == HitBtnSubs) { anchor = t.rect; break; }
        }
        showSubtitlePopup(fullscreen_ ? fsOverlayBar_ : transportArea_, anchor, *controller_, settings_,
            [this]() {
                bool anySub = false;
                for (const auto& t : controller_->tracks()) {
                    if (t.type == TrackType::Subtitle && t.selected) anySub = true;
                }
                subtitlesEnabled_ = anySub;
                saveCurrentSettings();
                gtk_widget_queue_draw(transportArea_);
                if (fullscreen_) gtk_widget_queue_draw(fsOverlayBar_);
            },
            [this]() { dispatchCommand(CommandLoadExternalSub); },
            [this]() {
                if (!currentSourceLocation_.empty() && currentSourceLocation_.find(L"://") == std::wstring::npos) {
                    int added = 0;
                    for (const auto& s : discoverLocalSubtitles(pathFromWide(currentSourceLocation_))) {
                        controller_->addExternalSubtitle(pathToWide(s));
                        ++added;
                    }
                    showToast(added > 0 ? L"Loaded local subtitles" : L"No matching local subtitles found");
                }
            });
        break;
    }
    case CommandVideoDialog:
        showVideoDialog(window_, *controller_, settings_, [this]() { saveCurrentSettings(); });
        break;
    case CommandMediaInfo:
        if (const auto* it = playlist_.currentItem()) {
            showMediaInfoDialog(window_, mediaInfoCache_, it->source);
        }
        break;
    case CommandStatsOverlay:
        statsOsdEnabled_ = !statsOsdEnabled_;
        if (!statsOsdEnabled_) showToast(L"Stats OSD: Off");
        updateAudioHudVisibility();
        gtk_widget_queue_draw(audioHudArea_);
        break;
    case CommandStatsDialog:
        showStatsDialog(window_, *controller_);
        break;
    case CommandBookmarks:
        showBookmarksDialog(window_, db_, currentSourceLocation_, currentSourceTitle_, cachedPosSec_,
            [this](double s) { controller_->seek(s); });
        break;
    case CommandUtilities:
        showUtilitiesDialog(window_, playlist_.currentItem() ? playlist_.currentItem()->source.location : L"", cachedDurSec_);
        break;
    case CommandProfilesPlugins:
        showProfilesPluginsDialog(window_, settings_, *controller_, [this]() { saveCurrentSettings(); });
        break;
    case CommandPropertyInspector:
        showPropertyInspectorDialog(window_, *controller_);
        break;
    case CommandDiagnosticsLogs:
        showDiagnosticsDialog(window_);
        break;
    case CommandCheckUpdates:
        showToast(settings_.optInUpdateCheck
                      ? L"Aurora Player 1.0.0 is up to date (offline/local build)."
                      : L"Manual update checks disabled in Preferences.");
        break;
    case CommandPalette:
        if (const int picked = showCommandPaletteDialog(window_, settings_); picked != 0) {
            dispatchCommand(picked);
        }
        break;
    default:
        break;
    }
    gtk_widget_queue_draw(topChromeArea_);
    gtk_widget_queue_draw(transportArea_);
}

std::string LinuxWindow::formatDuration(double sec) {
    if (sec < 0.0 || !std::isfinite(sec)) sec = 0.0;
    const long long total = static_cast<long long>(std::floor(sec));
    const long long h = total / 3600;
    const long long m = (total % 3600) / 60;
    const long long s = total % 60;
    char buf[32]{};
    if (h > 0) std::snprintf(buf, sizeof(buf), "%lld:%02lld:%02lld", h, m, s);
    else std::snprintf(buf, sizeof(buf), "%02lld:%02lld", m, s);
    return buf;
}

LinuxWindow::HitZone LinuxWindow::hitTestTargets(const std::vector<HitTarget>& targets, double x, double y, int* outIdx) const {
    for (const auto& t : targets) {
        if (t.rect.contains(x, y)) {
            if (outIdx) *outIdx = t.index;
            return static_cast<HitZone>(t.zone);
        }
    }
    return HitNone;
}

void LinuxWindow::drawTopChrome(cairo_t* cr, int width, int height) {
    const ThemeTokenPalette& pal = getThemeTokenPalette(settings_.theme, settings_.darkMode);
    drawThemeBackdrop(cr, width, height, settings_.theme, settings_.darkMode);
    topTargets_.clear();

    const bool brutal = (pal.style == ThemeSurfaceStyle::NeoBrutal);
    const bool isGlass = (pal.style == ThemeSurfaceStyle::LiquidGlass);
    const bool isStudio = (pal.style == ThemeSurfaceStyle::Studio);
    const int outer = outerPadForTheme(settings_.theme, theaterMode_);

    CairoRect pillRect{0.0, 0.0, static_cast<double>(width), static_cast<double>(height)};
    if (isGlass) {
        pillRect = {static_cast<double>(outer), 8.0, std::max(100.0, static_cast<double>(width - outer * 2)), 42.0};
        drawGlassTierPanel(cr, pillRect, GlassTier::Primary, pal.darkMode, false, false, false, nullptr, 16.0);
    } else if (brutal) {
        cairoSetRgb(cr, pal.border);
        cairo_rectangle(cr, 0.0, static_cast<double>(height - pal.borderWidth), static_cast<double>(width), pal.borderWidth);
        cairo_fill(cr);
    } else {
        cairoSetRgb(cr, pal.border, 0.55);
        cairo_rectangle(cr, 0.0, static_cast<double>(height - 1), static_cast<double>(width), 1.0);
        cairo_fill(cr);
    }

    double x = isGlass ? (pillRect.x + 8.0) : static_cast<double>(outer);
    const double ty = isGlass ? (pillRect.y + 6.0) : (isStudio ? 4.0 : 6.0);
    const double th = 30.0;

    auto pushNav = [&](int zone, const std::string& label, double w, AuroraIcon icon,
                       ThemeRgb customFill, bool hasCustom, bool active = false,
                       bool primaryAccent = false, bool dangerAccent = false,
                       bool silentRest = false, bool limeHl = false, double gapAfter = 4.0) {
        CairoRect r{x, ty, w, th};
        topTargets_.push_back({zone, -1, r, ThemeCursorKind::Hand});
        CairoButtonVisual vis;
        vis.fill = customFill;
        vis.hasCustomFill = hasCustom;
        vis.active = active;
        vis.accentHighlight = limeHl;
        vis.primaryAccent = primaryAccent;
        vis.dangerAccent = dangerAccent;
        vis.silentRest = silentRest;
        vis.icon = icon;
        vis.hovered = (hoverZone_ == zone);
        vis.pressed = (pressedZone_ == zone);
        vis.fontSizePt = (zone == HitBrandBtn) ? 10 : 9;
        vis.monospace = (zone != HitBrandBtn);
        drawThemeButton(cr, r, label, pal, vis);
        x += w + gapAfter;
    };

    const bool modernSilent = (pal.style == ThemeSurfaceStyle::Skeuomorphic || isStudio);
    if (brutal) {
        pushNav(HitBrandBtn,          "AURORA",                          72, AuroraIcon::None, pal.accentDeep, true, false, false, false, false, false, 6);
        pushNav(HitToolbarFile,       "FILE",                            44, AuroraIcon::None, {}, false, false, false, false, false, false, 4);
        pushNav(HitToolbarPlay,       "PLAY",                            46, AuroraIcon::None, {}, false, false, false, false, false, false, 4);
        pushNav(HitToolbarAudio,      "AUDIO",                           52, AuroraIcon::None, {}, false, false, false, false, false, false, 4);
        pushNav(HitToolbarSubs,       "SUBS",                            48, AuroraIcon::None, {}, false, false, false, false, false, false, 4);
        pushNav(HitToolbarVideo,      "VIDEO",                           50, AuroraIcon::None, {}, false, false, false, false, false, false, 4);
        pushNav(HitToolbarTools,      "TOOLS",                           52, AuroraIcon::None, {}, false, false, false, false, false, false, 4);
        pushNav(HitToolbarTheme,      "THEMES",                          56, AuroraIcon::None, {}, false, false, false, false, false, false, 4);
        pushNav(HitToolbarDarkToggle, settings_.darkMode ? "DARK" : "LIGHT", 48, AuroraIcon::None,
                settings_.darkMode ? pal.accentDeep : pal.panel, settings_.darkMode, settings_.darkMode, false, false, false, false, 4);
        pushNav(HitToolbarDrawerToggle, (drawerVisible_ && !theaterMode_) ? "SIDE ON" : "SIDEBAR", 66, AuroraIcon::None,
                pal.lime, (drawerVisible_ && !theaterMode_), (drawerVisible_ && !theaterMode_), false, false, false, true, 6);
        pushNav(HitToolbarOpen,       "OPEN",                            52, AuroraIcon::None, pal.accent, true, false, true, false, false, false, 8);
    } else {
        pushNav(HitBrandBtn,          "", 32, AuroraIcon::AuroraPrism, {}, false, false, false, false, modernSilent, false, 6);
        pushNav(HitToolbarFile,       "File",   40, AuroraIcon::None, {}, false, false, false, false, modernSilent, false, 2);
        pushNav(HitToolbarPlay,       "Play",   42, AuroraIcon::None, {}, false, false, false, false, modernSilent, false, 2);
        pushNav(HitToolbarAudio,      "Audio",  48, AuroraIcon::None, {}, false, false, false, false, modernSilent, false, 2);
        pushNav(HitToolbarSubs,       "Subs",   44, AuroraIcon::None, {}, false, false, false, false, modernSilent, false, 2);
        pushNav(HitToolbarVideo,      "Video",  46, AuroraIcon::None, {}, false, false, false, false, modernSilent, false, 2);
        pushNav(HitToolbarTools,      "Tools",  46, AuroraIcon::None, {}, false, false, false, false, modernSilent, false, 2);
        pushNav(HitToolbarTheme,      "Themes", 56, AuroraIcon::None, {}, false, false, false, false, modernSilent, false, 6);
        pushNav(HitToolbarDarkToggle, "", 32, settings_.darkMode ? AuroraIcon::Sun : AuroraIcon::Moon,
                {}, false, settings_.darkMode, false, false, modernSilent, false, 4);
        pushNav(HitToolbarDrawerToggle, "", 32, AuroraIcon::Sidebar, {}, false, (drawerVisible_ && !theaterMode_), false, false, modernSilent, false, 4);
        pushNav(HitToolbarOpen,       "Open",   58, AuroraIcon::None, {}, false, false, true, false, false, false, 12);
    }

    // Right-aligned custom window caption buttons: Minimize, Theater, Close
    const double winBtnW = brutal ? 34.0 : 30.0;
    const double rightEdge = isGlass ? (pillRect.x + pillRect.w - 8.0) : static_cast<double>(width - outer);
    double cx = rightEdge;
    auto pushCap = [&](int zone, const std::string& lbl, AuroraIcon icon, ThemeRgb fill, bool custom, bool active, bool danger) {
        cx -= winBtnW;
        CairoRect r{cx, ty, winBtnW, th};
        topTargets_.push_back({zone, -1, r, ThemeCursorKind::Hand});
        CairoButtonVisual vis;
        vis.fill = fill; vis.hasCustomFill = custom; vis.active = active; vis.dangerAccent = danger;
        vis.silentRest = modernSilent && !active;
        vis.icon = brutal ? AuroraIcon::None : icon;
        vis.hovered = (hoverZone_ == zone);
        vis.pressed = (pressedZone_ == zone);
        vis.fontSizePt = 9;
        drawThemeButton(cr, r, lbl, pal, vis);
        cx -= 6.0;
    };
    pushCap(HitCloseBtn,   brutal ? "X" : "", AuroraIcon::Close, pal.danger, brutal, false, true);
    pushCap(HitTheaterBtn, brutal ? (theaterMode_ ? "><" : "[]") : "", AuroraIcon::Theater, pal.accentDeep, brutal && theaterMode_, theaterMode_, false);
    pushCap(HitMinBtn,     brutal ? "_" : "", AuroraIcon::Minimize, pal.panel, false, false, false);

    // Media title, loading sweep bar & technical metadata badges
    const double remW = (cx - 10.0) - x;
    if (remW > 60.0) {
        const std::string titleUtf8 = toUpperAscii(toUtf8(currentSourceTitle_.empty() ? L"AURORA" : currentSourceTitle_));
        const bool isBusy = resolvingUrl_.load() ||
                            controller_->state() == PlaybackState::Loading ||
                            controller_->state() == PlaybackState::Buffering;

        std::vector<std::pair<std::string, ThemeRgb>> badges;
        if (hasMediaLoaded_) {
            if (mediaInfoCache_.videoHeight > 0) {
                badges.push_back({std::to_string(mediaInfoCache_.videoHeight) + "P", pal.accentDeep});
            }
            if (!mediaInfoCache_.videoCodec.empty()) {
                badges.push_back({toUpperAscii(toUtf8(mediaInfoCache_.videoCodec)), pal.lime});
            } else if (!mediaInfoCache_.audioCodec.empty()) {
                badges.push_back({toUpperAscii(toUtf8(mediaInfoCache_.audioCodec)), pal.lime});
            }
            if (mediaInfoCache_.frameRate > 1.0 && mediaInfoCache_.hasVideo) {
                badges.push_back({std::to_string(static_cast<int>(std::lround(mediaInfoCache_.frameRate))) + " FPS", pal.panel});
            }
            if (mediaInfoCache_.audioChannels > 0) {
                badges.push_back({mediaInfoCache_.audioChannels == 2 ? "STEREO"
                                  : mediaInfoCache_.audioChannels == 1 ? "MONO"
                                  : (std::to_string(mediaInfoCache_.audioChannels) + "CH"), pal.panel});
            }
        }

        double badgesW = 0.0;
        const size_t maxBadges = brutal ? badges.size() : std::min<size_t>(badges.size(), 2);
        for (size_t i = 0; i < maxBadges; ++i) {
            badgesW += measurePangoTextWidth(cr, badges[i].first, brutal ? 9.0 : 8.5, true, true) + 15.0;
        }
        const double busyW = isBusy ? 120.0 : 0.0;
        const double titleW = std::max(40.0, remW - badgesW - busyW - 6.0);
        drawPangoText(cr, {x, ty, titleW, th}, titleUtf8, pal.text, 0.96, 10.0, true, false, PANGO_ALIGN_LEFT);

        double bx = x + titleW + 6.0;
        if (isBusy) {
            const double barW = std::min(116.0, cx - 10.0 - bx);
            if (barW > 40.0) {
                const double barH = brutal ? 18.0 : 6.0;
                const CairoRect barR{bx, ty + (th - barH) * 0.5, barW, barH};
                addRoundedRectPath(cr, barR.x, barR.y, barR.w, barR.h, brutal ? 0.0 : 3.0);
                cairoSetRgb(cr, pal.sidebar);
                cairo_fill(cr);
                const int ping = (busyTick_ <= 30) ? busyTick_ : (60 - busyTick_);
                const double segW = 34.0;
                const double segX = barR.x + (barR.w - segW) * (static_cast<double>(ping) / 30.0);
                addRoundedRectPath(cr, segX, barR.y + 1.0, segW, barR.h - 2.0, brutal ? 0.0 : 2.5);
                cairoSetRgb(cr, resolvingUrl_.load() ? pal.accent : pal.lime);
                cairo_fill(cr);
                bx += barW + 6.0;
            }
        }
        for (size_t i = 0; i < maxBadges; ++i) {
            const double bw = measurePangoTextWidth(cr, badges[i].first, brutal ? 9.0 : 8.5, true, true) + 10.0;
            if (bx + bw > cx - 10.0) break;
            drawThemeBadge(cr, {bx, ty + 5.0, bw, th - 10.0}, badges[i].first, badges[i].second, pal.activeText, pal);
            bx += bw + 5.0;
        }
    }
}

void LinuxWindow::drawTransportDeck(cairo_t* cr, int width, int height, bool overlayMode) {
    const ThemeTokenPalette& pal = getThemeTokenPalette(settings_.theme, settings_.darkMode);
    const bool brutal = (pal.style == ThemeSurfaceStyle::NeoBrutal);
    const bool isGlass = (pal.style == ThemeSurfaceStyle::LiquidGlass);
    const bool isSkeuo = (pal.style == ThemeSurfaceStyle::Skeuomorphic);
    const bool isStudio = (pal.style == ThemeSurfaceStyle::Studio);

    if (overlayMode) {
        drawThemePanel(cr, {2, 2, static_cast<double>(width - 4), static_cast<double>(height - 4)},
                       pal, true, brutal ? 0.0 : 16.0, isGlass ? 0.68 : 0.90);
    } else {
        drawThemeBackdrop(cr, width, height, settings_.theme, settings_.darkMode);
    }

    auto& targets = overlayMode ? fsTargets_ : transportTargets_;
    targets.clear();

    const double pad = overlayMode ? 12.0 : (brutal ? 0.0 : 8.0);
    const double deckW = static_cast<double>(width) - pad * 2.0;
    const double tlH = isStudio ? 38.0 : 44.0;
    const double tlY = overlayMode ? 10.0 : 4.0;
    const CairoRect cardRect{pad, tlY, deckW, tlH};
    if (!overlayMode) {
        drawThemePanel(cr, cardRect, pal, true, brutal ? 0.0 : (isGlass ? 14.0 : 6.0));
    }

    const double timeW = 166.0;
    const CairoRect seekRect{cardRect.x + 10.0, cardRect.y + 8.0, std::max(100.0, deckW - timeW - 26.0), tlH - 16.0};
    const CairoRect timeRect{cardRect.x + deckW - timeW - 8.0, cardRect.y + 7.0, timeW, tlH - 14.0};
    if (overlayMode) fsSeekRect_ = seekRect;
    else activeSeekRect_ = seekRect;

    std::vector<double> chapFracs;
    if (cachedDurSec_ > 0.0) {
        for (const auto& ch : chaptersCache_) chapFracs.push_back(ch.startSeconds / cachedDurSec_);
    }
    const double progFrac = cachedDurSec_ > 0.0 ? (cachedPosSec_ / cachedDurSec_) : 0.0;
    const double abA = (abStartSec_.has_value() && cachedDurSec_ > 0.0) ? (*abStartSec_ / cachedDurSec_) : -1.0;
    const double abB = (abEndSec_.has_value() && cachedDurSec_ > 0.0) ? (*abEndSec_ / cachedDurSec_) : -1.0;

    drawTimelineTrack(cr, seekRect, progFrac, hoverSeekFraction_, hoveringSeek_, draggingSeek_, abA, abB, chapFracs, pal);
    targets.push_back({HitSeekbar, -1, seekRect, ThemeCursorKind::Hand});

    targets.push_back({HitTimeReadout, -1, timeRect, ThemeCursorKind::Hand});
    const std::string timeStr = showRemainingTime_
        ? ("-" + formatDuration(std::max(0.0, cachedDurSec_ - cachedPosSec_)) + " / " + formatDuration(cachedDurSec_))
        : (formatDuration(cachedPosSec_) + " / " + formatDuration(cachedDurSec_));
    if (brutal) {
        CairoButtonVisual tv;
        tv.fill = ThemeRgb{12, 12, 14};
        tv.hasCustomFill = true;
        tv.monospace = true;
        tv.fontSizePt = 9;
        drawThemeButton(cr, timeRect, timeStr, pal, tv);
    } else if (isSkeuo) {
        drawSkeuoWell(cr, timeRect, pal, 4.0);
        drawPangoText(cr, timeRect, timeStr, pal.text, 0.96, 9.0, true, true, PANGO_ALIGN_CENTER);
    } else {
        drawPangoText(cr, timeRect, timeStr, pal.text, 0.90, 9.0, true, true, PANGO_ALIGN_CENTER);
    }

    // Row 2: Transport Deck Card
    const double deckY = cardRect.y + cardRect.h + (isStudio ? 6.0 : 8.0);
    const double deckH = std::max(36.0, static_cast<double>(height) - deckY - (overlayMode ? 8.0 : 2.0));
    const CairoRect deckCard{pad, deckY, deckW, deckH};
    if (!overlayMode && !brutal) {
        drawThemePanel(cr, deckCard, pal, true, isGlass ? 16.0 : 6.0);
    }

    const bool showSecondary = (deckW >= 880.0);
    const bool showSnap = (deckW >= 730.0);
    const bool compact = (deckW < 780.0);
    const double gap = compact ? 3.0 : (deckW < 940.0 ? 4.0 : 6.0);
    const double innerPad = brutal ? 0.0 : 10.0;
    const double btnH = isStudio ? 34.0 : 38.0;
    const double rowY = deckCard.y + (deckCard.h - btnH) * 0.5;
    double lx = deckCard.x + innerPad;

    auto pushLeft = [&](int zone, const std::string& lbl, double w, AuroraIcon icon,
                        ThemeRgb fill, bool custom, bool active = false, bool limeHl = false,
                        bool primaryAccent = false, const std::string& badge = "") {
        CairoRect r{lx, rowY, w, btnH};
        targets.push_back({zone, -1, r, ThemeCursorKind::Hand});
        CairoButtonVisual v;
        v.fill = fill; v.hasCustomFill = custom; v.active = active; v.accentHighlight = limeHl;
        v.primaryAccent = primaryAccent; v.silentRest = (!brutal && !primaryAccent && !active && !isGlass);
        v.icon = brutal ? AuroraIcon::None : icon;
        v.cornerBadge = brutal ? "" : badge;
        v.hovered = (hoverZone_ == zone); v.pressed = (pressedZone_ == zone);
        v.fontSizePt = 9;
        v.monospace = true;
        drawThemeButton(cr, r, lbl, pal, v);
        lx += w + gap;
    };

    const bool playing = controller_->state() == PlaybackState::Playing;
    const RepeatMode rm = playlist_.repeatMode();
    if (brutal) {
        pushLeft(HitBtnPrev10,    "-10S",                         compact ? 42 : 46, AuroraIcon::None, {}, false);
        pushLeft(HitBtnPlayPause, playing ? "PAUSE" : "PLAY",     compact ? 60 : 70, AuroraIcon::None, pal.lime, true, playing, true, true);
        pushLeft(HitBtnNext10,    "+10S",                         compact ? 42 : 46, AuroraIcon::None, {}, false);
        pushLeft(HitBtnNextItem,  "NEXT",                         compact ? 42 : 48, AuroraIcon::None, pal.accentDeep, true);
        if (showSecondary) {
            pushLeft(HitBtnAbRepeat, abEndSec_.has_value() ? "A-B" : abStartSec_.has_value() ? "A--" : "A->B",
                     44, AuroraIcon::None, pal.lime, abEndSec_.has_value(), abStartSec_.has_value());
            pushLeft(HitBtnShuffle, playlist_.shuffle() ? "SHUF*" : "SHUF", 46, AuroraIcon::None, {}, false, playlist_.shuffle());
            pushLeft(HitBtnRepeat, rm == RepeatMode::One ? "R:ONE" : rm == RepeatMode::All ? "R:ALL" : "R:OFF",
                     46, AuroraIcon::None, {}, false, rm != RepeatMode::Off);
        }
        const std::string volLbl = settings_.muted ? "MUTED" : (std::to_string(settings_.volume) + "%");
        pushLeft(HitBtnMute, volLbl, compact ? 50 : 62, AuroraIcon::None,
                 settings_.muted ? pal.danger : pal.panel, settings_.muted, settings_.muted);
    } else {
        pushLeft(HitBtnPrev10,    "", compact ? 38 : 42, AuroraIcon::Back10, {}, false);
        pushLeft(HitBtnPlayPause, "", compact ? 54 : 62, playing ? AuroraIcon::Pause : AuroraIcon::Play, {}, false, playing, false, true);
        pushLeft(HitBtnNext10,    "", compact ? 38 : 42, AuroraIcon::Fwd10,  {}, false);
        pushLeft(HitBtnNextItem,  "", compact ? 38 : 42, AuroraIcon::Next,   {}, false);
        if (showSecondary) {
            pushLeft(HitBtnAbRepeat, abEndSec_.has_value() ? "A-B" : abStartSec_.has_value() ? "A--" : "A->B",
                     44, AuroraIcon::None, {}, false, abStartSec_.has_value() || abEndSec_.has_value());
            pushLeft(HitBtnShuffle,  "", 38, AuroraIcon::Shuffle, {}, false, playlist_.shuffle());
            pushLeft(HitBtnRepeat,   "", 38, AuroraIcon::Repeat,  {}, false, rm != RepeatMode::Off, false, false,
                     rm == RepeatMode::One ? "1" : "");
        }
        pushLeft(HitBtnMute, "", 36, settings_.muted ? AuroraIcon::VolumeMuted : AuroraIcon::VolumeHigh,
                 {}, false, settings_.muted);
    }

    // Reserve right buttons width cleanly before volume control
    char spdBuf[16]{};
    std::snprintf(spdBuf, sizeof(spdBuf), "%.2gX", playbackRate_);
    const double rightReserve = (overlayMode ? 0.0 : ((compact ? 46.0 : 52.0) + gap))
                              + (compact ? 44.0 : 48.0) + gap
                              + (compact ? 36.0 : 40.0) + gap
                              + (showSnap ? (46.0 + gap) : 0.0)
                              + (compact ? 46.0 : 54.0) + gap
                              + (compact ? 44.0 : 46.0) + gap;
    const double boostW = brutal ? (compact ? 48.0 : 56.0) : 40.0;
    const double availVol = (deckCard.x + deckCard.w - innerPad - rightReserve) - (lx + boostW + gap * 2.0);
    if (availVol >= 36.0) {
        const double maxVolW = isStudio ? 96.0 : 116.0;
        const double volW = std::min(availVol, maxVolW);
        const CairoRect volRect{lx, rowY + 3.0, volW, btnH - 6.0};
        targets.push_back({HitVolumeBar, -1, volRect, ThemeCursorKind::Hand});
        drawVolumeControl(cr, volRect, settings_.volume, settings_.muted, settings_.volumeBoost, hoverZone_ == HitVolumeBar, pal);
        if (overlayMode) fsVolRect_ = volRect;
        else activeVolRect_ = volRect;
        lx += volW + gap;
    }

    pushLeft(HitBtnBoost, brutal ? (settings_.volumeBoost ? "200%" : "BOOST") : "", boostW,
             AuroraIcon::BoostBolt, pal.danger, brutal && settings_.volumeBoost, settings_.volumeBoost,
             false, false, settings_.volumeBoost ? "2x" : "+");

    double rx = deckCard.x + deckCard.w - innerPad;
    auto pushRight = [&](int zone, const std::string& lbl, double w, AuroraIcon icon,
                         ThemeRgb fill, bool custom, bool active = false) {
        rx -= w;
        if (rx <= lx + 4.0) return;
        CairoRect r{rx, rowY, w, btnH};
        targets.push_back({zone, -1, r, ThemeCursorKind::Hand});
        CairoButtonVisual v;
        v.fill = fill; v.hasCustomFill = custom; v.active = active;
        v.silentRest = (!brutal && !active && !isGlass);
        v.icon = brutal ? AuroraIcon::None : icon;
        v.hovered = (hoverZone_ == zone); v.pressed = (pressedZone_ == zone);
        v.fontSizePt = 9;
        v.monospace = true;
        drawThemeButton(cr, r, lbl, pal, v);
        rx -= gap;
    };

    if (!overlayMode) {
        const bool drawerShowing = drawerVisible_ && !theaterMode_;
        pushRight(HitBtnHideChrome, brutal ? (drawerShowing ? "HIDE" : "LIST") : "", compact ? 46 : 52,
                  AuroraIcon::Sidebar, pal.accentDeep, brutal && drawerShowing, drawerShowing);
    }
    pushRight(HitBtnFullscreen, brutal ? (fullscreen_ ? "EXIT" : "FULL") : "", compact ? 44 : 48,
              fullscreen_ ? AuroraIcon::FullscreenExit : AuroraIcon::Fullscreen, {}, false, fullscreen_);
    pushRight(HitBtnPip,        brutal ? "PIP" : "", compact ? 36 : 40, AuroraIcon::Pip, {}, false, pipMode_);
    if (showSnap) {
        pushRight(HitBtnSnap, brutal ? "SNAP" : "", 46, AuroraIcon::Snapshot, {}, false);
    }
    pushRight(HitBtnSpeed, spdBuf, compact ? 46 : 54, AuroraIcon::None, {}, false, std::abs(playbackRate_ - 1.0) > 0.01);
    pushRight(HitBtnSubs, brutal ? (subtitlesEnabled_ ? "CC ON" : "CC OFF") : "", compact ? 44 : 46,
              AuroraIcon::Subtitles, pal.accentDeep, brutal && subtitlesEnabled_, subtitlesEnabled_);
}

void LinuxWindow::drawAudioDiscStage(cairo_t* cr, int width, int height) {
    const ThemeTokenPalette& pal = getThemeTokenPalette(settings_.theme, settings_.darkMode);

    // 1. Empty Idle Welcome Screen (matches Windows main_window.cpp verbatim)
    if (!hasMediaLoaded_) {
        cairoSetRgb(cr, pal.style == ThemeSurfaceStyle::Skeuomorphic || pal.style == ThemeSurfaceStyle::Studio
                           ? adjustRgb(pal.sidebar, pal.darkMode ? -14 : 6) : pal.surface);
        cairo_rectangle(cr, 0, 0, width, height);
        cairo_fill(cr);

        const std::string welcome = (pal.style == ThemeSurfaceStyle::Skeuomorphic)
            ? "Aurora  ·  Drop media or select Open"
            : (pal.style == ThemeSurfaceStyle::Studio)
                ? "Drop media or click Open"
                : "AURORA // DROP MEDIA OR CLICK [OPEN]";
        const ThemeRgb ink = (pal.style == ThemeSurfaceStyle::NeoBrutal || pal.style == ThemeSurfaceStyle::LiquidGlass)
            ? pal.accentDeep : pal.muted;
        drawPangoText(cr, {24.0, height * 0.5 - 24.0, std::max(80.0, width - 48.0), 48.0},
                      welcome, ink, 1.0, (pal.style == ThemeSurfaceStyle::NeoBrutal ? 15.0 : 13.0),
                      true, pal.style == ThemeSurfaceStyle::NeoBrutal, PANGO_ALIGN_CENTER);
    } else if (isAudioOnly_) {
        // 2. Full Windows 1:1 Audio Stage: Gridded Backdrop, Platter Box, Grooves, Tonearm & Metadata Card
        ThemeRgb bg{16, 16, 18}, grid{28, 28, 32};
        if (pal.style == ThemeSurfaceStyle::LiquidGlass) {
            bg = pal.darkMode ? ThemeRgb{8, 17, 32} : ThemeRgb{24, 48, 82};
            grid = pal.darkMode ? ThemeRgb{20, 44, 74} : ThemeRgb{38, 72, 114};
        } else if (pal.style == ThemeSurfaceStyle::Skeuomorphic) {
            bg = pal.darkMode ? ThemeRgb{18, 20, 25} : ThemeRgb{30, 34, 40};
            grid = ThemeRgb{42, 46, 54};
        } else if (pal.style == ThemeSurfaceStyle::Studio) {
            bg = pal.darkMode ? ThemeRgb{11, 12, 16} : ThemeRgb{26, 30, 38};
            grid = ThemeRgb{28, 32, 42};
        }
        cairoSetRgb(cr, bg);
        cairo_rectangle(cr, 0, 0, width, height);
        cairo_fill(cr);

        cairoSetRgb(cr, grid);
        cairo_set_line_width(cr, 1.0);
        for (int gx = 0; gx < width; gx += 36) {
            cairo_move_to(cr, gx, 0); cairo_line_to(cr, gx, height); cairo_stroke(cr);
        }
        for (int gy = 0; gy < height; gy += 36) {
            cairo_move_to(cr, 0, gy); cairo_line_to(cr, width, gy); cairo_stroke(cr);
        }

        const bool wideLayout = (width >= 520 && height >= 240);
        const int diskAreaW = wideLayout ? (width * 52 / 100) : width;
        const int maxR = std::max(42, std::min(diskAreaW, height) * 38 / 100);
        const double cx = diskAreaW * 0.5;
        const double cy = height * 0.5;
        const CairoRect platterBox{cx - maxR - 12.0, cy - maxR - 12.0, (maxR + 12.0) * 2.0, (maxR + 12.0) * 2.0};

        cairoSetRgb(cr, {34, 34, 38});
        cairo_rectangle(cr, platterBox.x, platterBox.y, platterBox.w, platterBox.h);
        cairo_fill(cr);
        cairoSetRgb(cr, pal.accentDeep);
        cairo_set_line_width(cr, 2.5);
        cairo_rectangle(cr, platterBox.x + 1.25, platterBox.y + 1.25, platterBox.w - 2.5, platterBox.h - 2.5);
        cairo_stroke(cr);

        // Platter Disc + Groove Rings
        cairoSetRgb(cr, {16, 16, 18});
        cairo_arc(cr, cx, cy, maxR, 0, 6.2831853);
        cairo_fill(cr);
        cairoSetRgb(cr, {0, 0, 0});
        cairo_set_line_width(cr, 3.0);
        cairo_arc(cr, cx, cy, maxR, 0, 6.2831853);
        cairo_stroke(cr);

        cairoSetRgb(cr, {34, 34, 38});
        cairo_set_line_width(cr, 1.0);
        for (double gr = maxR * 0.56; gr < maxR - 4.0; gr += 5.0) {
            cairo_arc(cr, cx, cy, gr, 0, 6.2831853);
            cairo_stroke(cr);
        }

        // Specular groove sheen
        cairoSetRgb(cr, {48, 48, 54});
        cairo_set_line_width(cr, 2.0);
        for (double k = 0; k < 2; ++k) {
            const double a = discAngleRad_ + 0.6 + k * 3.14159265;
            cairo_move_to(cr, cx + std::cos(a) * (maxR * 0.58), cy + std::sin(a) * (maxR * 0.58));
            cairo_line_to(cr, cx + std::cos(a) * (maxR - 6.0), cy + std::sin(a) * (maxR - 6.0));
            cairo_stroke(cr);
        }

        bool hasCover = false;
        {
            std::lock_guard lock(previewMutex_);
            hasCover = (audioCoverSurf_ != nullptr);
            const double labelR = maxR * (hasCover ? 0.56 : 0.44);
            cairo_save(cr);
            cairo_translate(cr, cx, cy);
            cairo_rotate(cr, discAngleRad_);
            if (audioCoverSurf_) {
                cairo_arc(cr, 0, 0, labelR, 0, 6.2831853);
                cairo_clip(cr);
                const int sw = cairo_image_surface_get_width(audioCoverSurf_);
                const int sh = cairo_image_surface_get_height(audioCoverSurf_);
                if (sw > 0 && sh > 0) {
                    cairo_scale(cr, (labelR * 2.0) / sw, (labelR * 2.0) / sh);
                    cairo_set_source_surface(cr, audioCoverSurf_, -sw * 0.5, -sh * 0.5);
                    cairo_paint(cr);
                }
            } else {
                cairoSetRgb(cr, {20, 20, 20});
                cairo_arc(cr, 0, 0, labelR, 0, 6.2831853);
                cairo_fill(cr);

                auto sector = [&](double a0, double a1, double rr, ThemeRgb col) {
                    cairoSetRgb(cr, col);
                    cairo_move_to(cr, 0, 0);
                    cairo_arc(cr, 0, 0, rr, a0, a1);
                    cairo_close_path(cr);
                    cairo_fill(cr);
                };
                sector(-0.35, 0.35, labelR * 0.92, {198, 249, 31});
                sector(1.95, 2.65, labelR * 0.92, {255, 77, 77});
                sector(-2.65, -1.95, labelR * 0.92, {59, 91, 255});
                cairoSetRgb(cr, {255, 210, 63});
                cairo_set_line_width(cr, 2.5);
                cairo_arc(cr, 0, 0, std::max(8.0, labelR - 8.0), 0, 6.2831853);
                cairo_stroke(cr);
            }
            cairo_restore(cr);

            cairoSetRgb(cr, {0, 0, 0});
            cairo_set_line_width(cr, 3.0);
            cairo_arc(cr, cx, cy, labelR, 0, 6.2831853);
            cairo_stroke(cr);
        }

        // Spindle
        const double holeR = std::max(4.0, maxR * 0.065);
        cairoSetRgb(cr, {255, 210, 63});
        cairo_arc(cr, cx, cy, holeR, 0, 6.2831853);
        cairo_fill(cr);

        // Animated Tonearm
        const double armPx = platterBox.x + platterBox.w - 18.0;
        const double armPy = platterBox.y + 18.0;
        const double tipX = cx + maxR * (0.94 - 0.32 * tonearmBlend_);
        const double tipY = cy + maxR * (0.42 - 0.26 * tonearmBlend_);
        cairoSetRgb(cr, {255, 210, 63});
        cairo_set_line_width(cr, 5.0);
        cairo_move_to(cr, armPx, armPy);
        cairo_line_to(cr, tipX, tipY);
        cairo_stroke(cr);
        cairoSetRgb(cr, pal.danger);
        cairo_rectangle(cr, armPx - 8.0, armPy - 8.0, 16.0, 16.0);
        cairo_fill(cr);
        cairoSetRgb(cr, pal.lime);
        cairo_rectangle(cr, tipX - 6.0, tipY - 5.0, 12.0, 10.0);
        cairo_fill(cr);

        // Wide Layout Right-Hand Metadata Card
        if (wideLayout) {
            const double cardX = diskAreaW + 14.0;
            const double cardW = std::max(180.0, width - cardX - 24.0);
            const double cardH = std::min(220.0, static_cast<double>(height - 40));
            const double cardY = (height - cardH) * 0.5;
            const CairoRect card{cardX, cardY, cardW, cardH};

            if (pal.style == ThemeSurfaceStyle::NeoBrutal) {
                cairoSetRgb(cr, pal.accentDeep);
                cairo_rectangle(cr, card.x + 5.0, card.y + 5.0, card.w, card.h);
                cairo_fill(cr);
                cairoSetRgb(cr, {24, 24, 28});
                cairo_rectangle(cr, card.x, card.y, card.w, card.h);
                cairo_fill(cr);
                cairoSetRgb(cr, {0, 0, 0});
                cairo_set_line_width(cr, 2.5);
                cairo_rectangle(cr, card.x + 1.25, card.y + 1.25, card.w - 2.5, card.h - 2.5);
                cairo_stroke(cr);
            } else {
                drawThemePanel(cr, card, pal, true, pal.cornerRadius, 0.78);
            }

            const bool playing = (controller_->state() == PlaybackState::Playing);
            const CairoRect badgeR{card.x + 16.0, card.y + 16.0, 152.0, 26.0};
            drawThemeBadge(cr, badgeR, playing ? "AUDIO // PLAYING" : "AUDIO // PAUSED",
                           playing ? pal.lime : pal.accentDeep, {0, 0, 0}, pal);

            // Animated 4-bar equalizer at top-right of metadata card
            const ThemeRgb eqCols[4] = {pal.accent, pal.accent, pal.lime, pal.danger};
            for (int b = 0; b < 4; ++b) {
                const double eqH = playing ? (6.0 + 12.0 * std::abs(std::sin(discAngleRad_ * 4.0 + b * 1.3))) : 4.0;
                cairoSetRgb(cr, eqCols[b]);
                cairo_rectangle(cr, card.x + card.w - 18.0 - (3 - b) * 9.0, card.y + 34.0 - eqH, 6.0, eqH);
                cairo_fill(cr);
            }

            const ThemeRgb txtCol = (pal.style == ThemeSurfaceStyle::NeoBrutal) ? ThemeRgb{245, 245, 240} : pal.text;
            const std::string titleStr = toUpperAscii(toUtf8(mediaInfoCache_.title.empty() ? currentSourceTitle_ : mediaInfoCache_.title));
            std::string artAlb = toUtf8(mediaInfoCache_.artist);
            if (!mediaInfoCache_.album.empty()) artAlb += (artAlb.empty() ? "" : " // ") + toUtf8(mediaInfoCache_.album);
            if (artAlb.empty()) artAlb = "LOCAL / STREAM AUDIO";

            drawPangoText(cr, {card.x + 16.0, card.y + 56.0, card.w - 32.0, 42.0},
                          titleStr, txtCol, 1.0, 13.0, true, false, PANGO_ALIGN_LEFT);
            drawPangoText(cr, {card.x + 16.0, card.y + 104.0, card.w - 32.0, 28.0},
                          artAlb, pal.accentDeep, 0.95, 10.5, true, false, PANGO_ALIGN_LEFT);

            char footer[128]{};
            std::snprintf(footer, sizeof(footer), "%s  |  %d HZ  |  %dCH  |  %s",
                          mediaInfoCache_.audioCodec.empty() ? "AUDIO" : toUpperAscii(toUtf8(mediaInfoCache_.audioCodec)).c_str(),
                          mediaInfoCache_.audioSampleRate > 0 ? mediaInfoCache_.audioSampleRate : 48000,
                          mediaInfoCache_.audioChannels > 0 ? mediaInfoCache_.audioChannels : 2,
                          formatDuration(cachedDurSec_).c_str());
            drawPangoText(cr, {card.x + 16.0, card.y + card.h - 36.0, card.w - 32.0, 22.0},
                          footer, pal.muted, 0.95, 8.8, true, true, PANGO_ALIGN_LEFT);
        }
    }

    // 3. Live Telemetry Stats HUD Overlay (`I`)
    if (statsOsdEnabled_) {
        const std::string codec = toUpperAscii(toUtf8(mediaInfoCache_.videoCodec.empty() ? mediaInfoCache_.audioCodec : mediaInfoCache_.videoCodec));
        const std::string hwdec = toUpperAscii(toUtf8(controller_->currentHardwareDecoder()));
        char osd[256]{};
        std::snprintf(osd, sizeof(osd), "%s (%dx%d @ %.1f FPS) | %s | DROP:%lld | AV:%+.3fs",
                      codec.empty() ? "MEDIA" : codec.c_str(),
                      mediaInfoCache_.videoWidth, mediaInfoCache_.videoHeight, mediaInfoCache_.frameRate,
                      hwdec.empty() ? "SW" : hwdec.c_str(),
                      static_cast<long long>(mediaInfoCache_.droppedFrames),
                      mediaInfoCache_.avSyncSeconds);
        const double w = std::min(static_cast<double>(width - 32),
                                  std::max(280.0, measurePangoTextWidth(cr, osd, 9.0, true, true) + 28.0));
        const CairoRect hud{static_cast<double>(width) - w - 14.0, 14.0, w, 30.0};
        drawThemePanel(cr, hud, pal, true, pal.style == ThemeSurfaceStyle::NeoBrutal ? 0.0 : 8.0, 0.82);
        drawPangoText(cr, hud, osd, pal.accentDeep, 1.0, 9.0, true, true, PANGO_ALIGN_CENTER);
    }

    // 4. Transient OSD Toast Overlay
    if (!activeToastText_.empty()) {
        const std::string toast = toUtf8(activeToastText_);
        const double tw = std::clamp(measurePangoTextWidth(cr, toast, 11, true, false) + 28.0, 120.0, 420.0);
        CairoRect tr{18.0, 18.0, tw, 34.0};
        drawThemePanel(cr, tr, pal, true, -1.0, 0.85);
        drawPangoText(cr, tr, toast, pal.text, 1.0, 10.5, true, false, PANGO_ALIGN_CENTER);
    }
}

void LinuxWindow::drawPipOverlay(cairo_t* cr, int width, int height) {
    const ThemeTokenPalette& pal = getThemeTokenPalette(settings_.theme, settings_.darkMode);
    pipTargets_.clear();
    drawThemePanel(cr, {0, 0, static_cast<double>(width), static_cast<double>(height)},
                   pal, true, pal.style == ThemeSurfaceStyle::NeoBrutal ? 0.0 : 10.0, 0.84);

    const bool playing = controller_->state() == PlaybackState::Playing;
    const bool brutal = (pal.style == ThemeSurfaceStyle::NeoBrutal);

    const CairoRect playR{3.0, 3.0, 39.0, static_cast<double>(height - 6)};
    pipTargets_.push_back({HitPipPlayPause, -1, playR, ThemeCursorKind::Hand});
    CairoButtonVisual pv;
    pv.icon = brutal ? AuroraIcon::None : (playing ? AuroraIcon::Pause : AuroraIcon::Play);
    pv.fill = pal.lime;
    pv.hasCustomFill = brutal;
    pv.hovered = (hoverZone_ == HitPipPlayPause);
    pv.pressed = (pressedZone_ == HitPipPlayPause);
    drawThemeButton(cr, playR, playing ? "||" : ">", pal, pv);

    const CairoRect maxR{45.0, 3.0, static_cast<double>(width - 48), static_cast<double>(height - 6)};
    pipTargets_.push_back({HitPipMaximize, -1, maxR, ThemeCursorKind::Hand});
    CairoButtonVisual mv;
    mv.icon = brutal ? AuroraIcon::None : AuroraIcon::Maximize;
    mv.fill = pal.accentDeep;
    mv.hasCustomFill = brutal;
    mv.hovered = (hoverZone_ == HitPipMaximize);
    mv.pressed = (pressedZone_ == HitPipMaximize);
    mv.fontSizePt = 8;
    mv.monospace = true;
    drawThemeButton(cr, maxR, "MAX", pal, mv);
}

void LinuxWindow::drawHoverPreview(cairo_t* cr, int width, int height) {
    const ThemeTokenPalette& pal = getThemeTokenPalette(settings_.theme, settings_.darkMode);
    const bool brutal = (pal.style == ThemeSurfaceStyle::NeoBrutal);
    drawThemePanel(cr, {2, 2, static_cast<double>(width - 4), static_cast<double>(height - 4)}, pal, true, -1.0, 0.92);

    const CairoRect imgRect{8.0, 8.0, static_cast<double>(width - 16), static_cast<double>(height - 38)};
    {
        std::lock_guard lock(previewMutex_);
        cairo_surface_t* surf = hoverPreviewSurf_ ? hoverPreviewSurf_ : (isAudioOnly_ ? audioCoverSurf_ : nullptr);
        if (surf) {
            const int sw = cairo_image_surface_get_width(surf);
            const int sh = cairo_image_surface_get_height(surf);
            if (sw > 0 && sh > 0) {
                cairo_save(cr);
                cairo_rectangle(cr, imgRect.x, imgRect.y, imgRect.w, imgRect.h);
                cairo_clip(cr);
                cairo_translate(cr, imgRect.x, imgRect.y);
                cairo_scale(cr, imgRect.w / sw, imgRect.h / sh);
                cairo_set_source_surface(cr, surf, 0, 0);
                cairo_paint(cr);
                cairo_restore(cr);
            }
        } else {
            cairoSetRgb(cr, {10, 10, 12});
            cairo_rectangle(cr, imgRect.x, imgRect.y, imgRect.w, imgRect.h);
            cairo_fill(cr);
            drawPangoText(cr, imgRect, "PREVIEW...", pal.accentDeep, 1.0, 10.0, true, true, PANGO_ALIGN_CENTER);
        }
    }

    const double fps = mediaInfoCache_.frameRate > 0.5 ? mediaInfoCache_.frameRate : 24.0;
    const long long estFrame = static_cast<long long>(std::llround(hoverPreviewTimestampSec_ * fps));
    char cap[64]{};
    if (brutal) std::snprintf(cap, sizeof(cap), "%s | F#%lld", formatDuration(hoverPreviewTimestampSec_).c_str(), estFrame);
    else std::snprintf(cap, sizeof(cap), "%s  •  %lldf", formatDuration(hoverPreviewTimestampSec_).c_str(), estFrame);

    const CairoRect capRect{8.0, imgRect.y + imgRect.h + 2.0, static_cast<double>(width - 16), 24.0};
    if (brutal) {
        cairoSetRgb(cr, pal.accentDeep);
        cairo_rectangle(cr, capRect.x, capRect.y, capRect.w, capRect.h);
        cairo_fill(cr);
    }
    drawPangoText(cr, capRect, cap, brutal ? pal.activeText : pal.text, 1.0, 9.5, true, true, PANGO_ALIGN_CENTER);
}

cairo_surface_t* LinuxWindow::getOrLoadDrawerThumb(const std::wstring& thumbPath) {
    if (thumbPath.empty()) return nullptr;
    auto it = drawerThumbs_.find(thumbPath);
    if (it != drawerThumbs_.end()) return it->second.surface;
    std::error_code ec;
    if (!std::filesystem::exists(thumbPath, ec)) {
        drawerThumbs_[thumbPath] = {nullptr, 0, 0};
        return nullptr;
    }
    auto frame = MediaProber::extractFrame(thumbPath, 0.0, false, 160);
    cairo_surface_t* surf = frame.succeeded() ? makeSurfaceFromBgra(frame.value) : nullptr;
    drawerThumbs_[thumbPath] = {surf, frame.succeeded() ? frame.value.width : 0, frame.succeeded() ? frame.value.height : 0};
    return surf;
}

void LinuxWindow::drawDrawerContent(cairo_t* cr, int width, int height) {
    const ThemeTokenPalette& pal = getThemeTokenPalette(settings_.theme, settings_.darkMode);
    const bool brutal = (pal.style == ThemeSurfaceStyle::NeoBrutal);
    const bool isStudio = (pal.style == ThemeSurfaceStyle::Studio);
    drawThemeBackdrop(cr, width, height, settings_.theme, settings_.darkMode);

    int rowCount = 0;
    if (drawerTab_ == DrawerTab::Queue) rowCount = static_cast<int>(playlist_.count());
    else if (drawerTab_ == DrawerTab::Chapters) rowCount = static_cast<int>(chaptersCache_.size());
    else rowCount = static_cast<int>(libraryCache_.size());

    const int desiredH = std::max(height, rowCount * 56 + 12);
    gtk_widget_set_size_request(drawerListArea_, -1, desiredH);

    for (int i = 0; i < rowCount; ++i) {
        const CairoRect rowRect{6.0, 4.0 + i * 56.0, static_cast<double>(width - 12), 50.0};
        bool active = false;
        std::string idxText, titleText, subText;
        std::wstring thumbLookup;

        if (drawerTab_ == DrawerTab::Queue) {
            const auto& items = playlist_.items();
            active = (i == playlist_.currentIndex());
            char numBuf[16]{};
            std::snprintf(numBuf, sizeof(numBuf), "#%02d", i + 1);
            idxText = numBuf;
            titleText = toUpperAscii(toUtf8(items[static_cast<size_t>(i)].displayTitle));
            subText = items[static_cast<size_t>(i)].source.isNetwork() ? "STREAM" : "MEDIA";
            thumbLookup = items[static_cast<size_t>(i)].source.location;
        } else if (drawerTab_ == DrawerTab::Chapters) {
            const auto& ch = chaptersCache_[static_cast<size_t>(i)];
            active = (cachedPosSec_ >= ch.startSeconds &&
                     (i + 1 >= rowCount || cachedPosSec_ < chaptersCache_[static_cast<size_t>(i + 1)].startSeconds));
            idxText = formatDuration(ch.startSeconds);
            titleText = toUtf8(ch.title.empty() ? (L"Chapter " + std::to_wstring(i + 1)) : ch.title);
            subText = "CHAPTER";
        } else {
            const auto& lib = libraryCache_[static_cast<size_t>(i)];
            idxText = lib.width > 0 ? (std::to_string(lib.height) + "P") : toUpperAscii(toUtf8(lib.mediaType));
            titleText = toUtf8(lib.title.empty() ? lib.filename : lib.title);
            subText = formatDuration(lib.durationSeconds);
            thumbLookup = lib.thumbnailPath.empty() ? lib.path : lib.thumbnailPath;
        }

        CairoButtonVisual vis;
        vis.active = active;
        vis.hovered = (hoverZone_ == HitDrawerItemBase && hoverIndex_ == i);
        vis.accentHighlight = active;
        drawThemeButton(cr, rowRect, "", pal, vis);

        if (isStudio && active) {
            cairoSetRgb(cr, pal.accent);
            cairo_rectangle(cr, rowRect.x, rowRect.y + 4.0, 3.0, rowRect.h - 8.0);
            cairo_fill(cr);
        }

        const double thumbH = rowRect.h - 10.0;
        const double thumbW = std::min(68.0, thumbH * 16.0 / 9.0);
        const CairoRect badgeRect{rowRect.x + 6.0, rowRect.y + 5.0, thumbW, thumbH};
        cairo_surface_t* rowThumb = !thumbLookup.empty() ? getOrLoadDrawerThumb(thumbLookup) : nullptr;
        if (rowThumb) {
            const int tw = cairo_image_surface_get_width(rowThumb);
            const int th = cairo_image_surface_get_height(rowThumb);
            if (tw > 0 && th > 0) {
                cairo_save(cr);
                addRoundedRectPath(cr, badgeRect.x, badgeRect.y, badgeRect.w, badgeRect.h, brutal ? 0.0 : 4.0);
                cairo_clip(cr);
                cairo_translate(cr, badgeRect.x, badgeRect.y);
                cairo_scale(cr, badgeRect.w / tw, badgeRect.h / th);
                cairo_set_source_surface(cr, rowThumb, 0, 0);
                cairo_paint(cr);
                cairo_restore(cr);
            }
        } else {
            drawThemeBadge(cr, badgeRect, idxText, brutal ? ThemeRgb{14, 14, 16} : pal.sidebar,
                           brutal ? ThemeRgb{255, 255, 255} : pal.text, pal);
        }

        const ThemeRgb titleInk = (brutal && active) ? pal.activeText : pal.text;
        drawPangoText(cr, {badgeRect.x + badgeRect.w + 8.0, rowRect.y + 5.0, rowRect.w - badgeRect.w - 18.0, 22.0},
                      titleText, titleInk, 0.98, 9.5, true, false, PANGO_ALIGN_LEFT);
        drawPangoText(cr, {badgeRect.x + badgeRect.w + 8.0, rowRect.y + 26.0, rowRect.w - badgeRect.w - 18.0, 18.0},
                      subText, (brutal && active) ? pal.activeText : pal.muted, 0.85, 8.5, false, true, PANGO_ALIGN_LEFT);
    }
}

void LinuxWindow::showDropdownMenuForZone(int zone, const CairoRect& anchorRect) {
    std::vector<ThemedMenuItem> items;

    switch (zone) {
    case HitBrandBtn:
        items.push_back({"Open File...", "", false, true, false, nullptr, [this]() { dispatchCommand(CommandOpen); }, {}});
        items.push_back({"Open Folder...", "", false, true, false, nullptr, [this]() {
            const std::wstring f = pickFolder(window_, "Open Media Folder");
            if (!f.empty()) openSources({f});
        }, {}});
        items.push_back({"Open Network URL...", "", false, true, false, nullptr, [this]() { dispatchCommand(CommandOpenUrl); }, {}});
        items.push_back({"", "", false, true, true, nullptr, nullptr, {}});
        items.push_back({"Play / Pause", "Space", controller_->state() == PlaybackState::Playing, true, false, nullptr, [this]() { dispatchCommand(CommandTogglePlayback); }, {}});
        items.push_back({"Speed Slider & Custom...", "", false, true, false, nullptr, [this]() { dispatchCommand(CommandSpeedDialog); }, {}});
        items.push_back({"Cycle Aspect Ratio", "A", false, true, false, nullptr, [this]() { dispatchCommand(CommandCycleAspectRatio); }, {}});
        items.push_back({"Subtitles & Styling...", "C", false, true, false, nullptr, [this]() { dispatchCommand(CommandSubtitleDialog); }, {}});
        items.push_back({"Toggle Side Drawer", "H", drawerVisible_, true, false, nullptr, [this]() { dispatchCommand(CommandToggleDrawer); }, {}});
        items.push_back({"", "", false, true, true, nullptr, nullptr, {}});
        items.push_back({"Preferences & Keybinds...", "", false, true, false, nullptr, [this]() { dispatchCommand(CommandPreferences); }, {}});
        items.push_back({"About Aurora", "", false, true, false, nullptr, [this]() { showAboutDialog(); }, {}});
        items.push_back({"Exit Aurora", "Alt+F4", false, true, false, nullptr, [this]() { gtk_window_close(window_); }, {}});
        break;

    case HitToolbarFile:
        items.push_back({"Open File...", "Ctrl+O", false, true, false, nullptr, [this]() { dispatchCommand(CommandOpen); }, {}});
        items.push_back({"Open Folder...", "", false, true, false, nullptr, [this]() {
            const std::wstring f = pickFolder(window_, "Open Media Folder");
            if (!f.empty()) openSources({f});
        }, {}});
        items.push_back({"Open Network URL / Stream...", "Ctrl+U", false, true, false, nullptr, [this]() { dispatchCommand(CommandOpenUrl); }, {}});
        items.push_back({"", "", false, true, true, nullptr, nullptr, {}});
        items.push_back({"Bookmarks...", "Ctrl+B", false, true, false, nullptr, [this]() { dispatchCommand(CommandBookmarks); }, {}});
        items.push_back({"Toggle Side Drawer", "H", drawerVisible_, true, false, nullptr, [this]() { dispatchCommand(CommandToggleDrawer); }, {}});
        items.push_back({"", "", false, true, true, nullptr, nullptr, {}});
        items.push_back({"Exit Aurora", "Alt+F4", false, true, false, nullptr, [this]() { gtk_window_close(window_); }, {}});
        break;

    case HitToolbarPlay: {
        items.push_back({"Play / Pause", "Space", controller_->state() == PlaybackState::Playing, true, false, nullptr, [this]() { dispatchCommand(CommandTogglePlayback); }, {}});
        items.push_back({"Stop", "S", false, true, false, nullptr, [this]() { dispatchCommand(CommandStop); }, {}});
        items.push_back({"Step Frame Forward", ".", false, true, false, nullptr, [this]() { dispatchCommand(CommandFrameStepForward); }, {}});
        items.push_back({"Step Frame Backward", ",", false, true, false, nullptr, [this]() { dispatchCommand(CommandFrameStepBackward); }, {}});
        items.push_back({"Speed Slider & Presets...", "", false, true, false, nullptr, [this]() { dispatchCommand(CommandSpeedDialog); }, {}});
        items.push_back({"Quick Speed", "", false, true, false,
            [this]() { char b[16]{}; std::snprintf(b, sizeof(b), "%.2gx", playbackRate_); return std::string(b); },
            nullptr,
            {
                {"0.5x", false, [this]() { return std::abs(playbackRate_ - 0.5) < 0.02; }, [this]() { playbackRate_ = 0.5; controller_->setPlaybackRate(0.5); gtk_widget_queue_draw(transportArea_); }},
                {"1.0x*", false, [this]() { return std::abs(playbackRate_ - 1.0) < 0.02; }, [this]() { playbackRate_ = 1.0; controller_->setPlaybackRate(1.0); gtk_widget_queue_draw(transportArea_); }},
                {"1.5x", false, [this]() { return std::abs(playbackRate_ - 1.5) < 0.02; }, [this]() { playbackRate_ = 1.5; controller_->setPlaybackRate(1.5); gtk_widget_queue_draw(transportArea_); }},
                {"2.0x", false, [this]() { return std::abs(playbackRate_ - 2.0) < 0.02; }, [this]() { playbackRate_ = 2.0; controller_->setPlaybackRate(2.0); gtk_widget_queue_draw(transportArea_); }},
            }});
        items.push_back({"A -> B Repeat", "", abEndSec_.has_value(), true, false,
            [this]() {
                if (!abStartSec_.has_value()) return std::string("OFF");
                if (!abEndSec_.has_value()) return std::string("A=") + formatDuration(*abStartSec_);
                return formatDuration(*abStartSec_) + "-" + formatDuration(*abEndSec_);
            },
            nullptr,
            {
                {"SET A/B*", false, [this]() { return abStartSec_.has_value(); }, [this]() { dispatchCommand(CommandAbRepeat); }},
                {"CLEAR", false, nullptr, [this]() { abStartSec_.reset(); abEndSec_.reset(); showToast(L"A->B Loop Cleared"); gtk_widget_queue_draw(transportArea_); }},
            }});
        items.push_back({"Shuffle Queue", "Ctrl+H", playlist_.shuffle(), true, false, nullptr, [this]() { dispatchCommand(CommandToggleShuffle); }, {}});
        items.push_back({"Cycle Repeat (Off/All/One)", "R", playlist_.repeatMode() != RepeatMode::Off, true, false, nullptr, [this]() { dispatchCommand(CommandCycleRepeat); }, {}});
        items.push_back({"", "", false, true, true, nullptr, nullptr, {}});
        items.push_back({"Save Snapshot Frame", "F12", false, true, false, nullptr, [this]() { dispatchCommand(CommandScreenshot); }, {}});
        items.push_back({"Media Information...", "Ctrl+I", false, true, false, nullptr, [this]() { dispatchCommand(CommandMediaInfo); }, {}});
        items.push_back({"Playback Statistics...", "Shift+I", false, true, false, nullptr, [this]() { dispatchCommand(CommandStatsDialog); }, {}});
        break;
    }

    case HitToolbarAudio:
        items.push_back({"Audio Tracks & Output Device...", "", false, true, false, nullptr, [this]() { dispatchCommand(CommandAudioDialog); }, {}});
        items.push_back({"10-Band Parametric Equalizer...", "", false, true, false, nullptr, [this]() { dispatchCommand(CommandAudioEqualizer); }, {}});
        items.push_back({"Mute Audio", "M", settings_.muted, true, false, nullptr, [this]() { dispatchCommand(CommandMute); }, {}});
        items.push_back({"Volume & Boost", "", settings_.volumeBoost, true, false,
            [this]() { return std::to_string(settings_.volume) + "%"; }, nullptr,
            {
                {"-10%", false, nullptr, [this]() {
                    settings_.volume = std::clamp(settings_.volume - 10, 0, settings_.volumeBoost ? 200 : 100);
                    controller_->setVolume(settings_.muted ? 0.0 : settings_.volume / 100.0);
                    gtk_widget_queue_draw(transportArea_);
                }},
                {"+10%", false, nullptr, [this]() {
                    settings_.volume = std::clamp(settings_.volume + 10, 0, settings_.volumeBoost ? 200 : 100);
                    settings_.muted = false;
                    controller_->setVolume(settings_.volume / 100.0);
                    gtk_widget_queue_draw(transportArea_);
                }},
                {"BOOST 200%*", false, [this]() { return settings_.volumeBoost; }, [this]() {
                    settings_.volumeBoost = !settings_.volumeBoost;
                    if (!settings_.volumeBoost && settings_.volume > 100) settings_.volume = 100;
                    controller_->setVolume(settings_.muted ? 0.0 : settings_.volume / 100.0);
                    saveCurrentSettings();
                    gtk_widget_queue_draw(transportArea_);
                }},
            }});
        items.push_back({"Audio Delay", "", false, true, false,
            [this]() { char b[32]{}; std::snprintf(b, sizeof(b), "%+.0f ms", settings_.audioDelaySeconds * 1000.0); return std::string(b); },
            nullptr,
            {
                {"-100", false, nullptr, [this]() { settings_.audioDelaySeconds = std::clamp(settings_.audioDelaySeconds - 0.1, -30.0, 30.0); controller_->setAudioDelay(settings_.audioDelaySeconds); }},
                {"-50",  false, nullptr, [this]() { settings_.audioDelaySeconds = std::clamp(settings_.audioDelaySeconds - 0.05, -30.0, 30.0); controller_->setAudioDelay(settings_.audioDelaySeconds); }},
                {"0*",   false, [this]() { return std::abs(settings_.audioDelaySeconds) < 0.01; }, [this]() { settings_.audioDelaySeconds = 0.0; controller_->setAudioDelay(0.0); }},
                {"+50",  false, nullptr, [this]() { settings_.audioDelaySeconds = std::clamp(settings_.audioDelaySeconds + 0.05, -30.0, 30.0); controller_->setAudioDelay(settings_.audioDelaySeconds); }},
                {"+100", false, nullptr, [this]() { settings_.audioDelaySeconds = std::clamp(settings_.audioDelaySeconds + 0.1, -30.0, 30.0); controller_->setAudioDelay(settings_.audioDelaySeconds); }},
            }});
        break;

    case HitToolbarSubs:
        items.push_back({"Subtitles & Styling Popup...", "", false, true, false, nullptr, [this]() { dispatchCommand(CommandSubtitleDialog); }, {}});
        items.push_back({"Add External Subtitle File...", "", false, true, false, nullptr, [this]() { dispatchCommand(CommandLoadExternalSub); }, {}});
        items.push_back({"Auto-Scan Folder Subtitles", "", false, true, false, nullptr, [this]() {
            if (!currentSourceLocation_.empty() && currentSourceLocation_.find(L"://") == std::wstring::npos) {
                for (const auto& s : discoverLocalSubtitles(pathFromWide(currentSourceLocation_))) {
                    controller_->addExternalSubtitle(pathToWide(s));
                }
                showToast(L"Scanned folder subtitles");
            }
        }, {}});
        items.push_back({"Toggle Subtitles (CC)", "C", subtitlesEnabled_, true, false, nullptr, [this]() { dispatchCommand(CommandToggleSubtitles); }, {}});
        items.push_back({"Subtitle Delay", "", false, true, false,
            [this]() { char b[32]{}; std::snprintf(b, sizeof(b), "%+.0f ms", settings_.subtitleDelaySeconds * 1000.0); return std::string(b); },
            nullptr,
            {
                {"-500", false, nullptr, [this]() { settings_.subtitleDelaySeconds = std::clamp(settings_.subtitleDelaySeconds - 0.5, -60.0, 60.0); controller_->setSubtitleDelay(settings_.subtitleDelaySeconds); }},
                {"-100", false, nullptr, [this]() { settings_.subtitleDelaySeconds = std::clamp(settings_.subtitleDelaySeconds - 0.1, -60.0, 60.0); controller_->setSubtitleDelay(settings_.subtitleDelaySeconds); }},
                {"0*",   false, [this]() { return std::abs(settings_.subtitleDelaySeconds) < 0.01; }, [this]() { settings_.subtitleDelaySeconds = 0.0; controller_->setSubtitleDelay(0.0); }},
                {"+100", false, nullptr, [this]() { settings_.subtitleDelaySeconds = std::clamp(settings_.subtitleDelaySeconds + 0.1, -60.0, 60.0); controller_->setSubtitleDelay(settings_.subtitleDelaySeconds); }},
                {"+500", false, nullptr, [this]() { settings_.subtitleDelaySeconds = std::clamp(settings_.subtitleDelaySeconds + 0.5, -60.0, 60.0); controller_->setSubtitleDelay(settings_.subtitleDelaySeconds); }},
            }});
        break;

    case HitToolbarVideo: {
        items.push_back({"Video Adjustments, HDR & Shaders...", "", false, true, false, nullptr, [this]() { dispatchCommand(CommandVideoDialog); }, {}});
        items.push_back({"Aspect Ratio", "", false, true, false,
            [this]() { return settings_.video.aspectOverride == L"-1" ? std::string("AUTO") : toUtf8(settings_.video.aspectOverride); },
            nullptr,
            {
                {"AUTO", false, [this]() { return settings_.video.aspectOverride == L"-1"; },   [this]() { settings_.video.aspectOverride = L"-1";   controller_->applyVideoAdjustments(settings_.video); }},
                {"16:9", false, [this]() { return settings_.video.aspectOverride == L"16:9"; }, [this]() { settings_.video.aspectOverride = L"16:9"; controller_->applyVideoAdjustments(settings_.video); }},
                {"4:3",  false, [this]() { return settings_.video.aspectOverride == L"4:3"; },  [this]() { settings_.video.aspectOverride = L"4:3";  controller_->applyVideoAdjustments(settings_.video); }},
                {"21:9", false, [this]() { return settings_.video.aspectOverride == L"21:9"; }, [this]() { settings_.video.aspectOverride = L"21:9"; controller_->applyVideoAdjustments(settings_.video); }},
                {"1:1",  false, [this]() { return settings_.video.aspectOverride == L"1:1"; },  [this]() { settings_.video.aspectOverride = L"1:1";  controller_->applyVideoAdjustments(settings_.video); }},
            }});
        items.push_back({"Cycle Aspect Ratio", "A", false, true, false, nullptr, [this]() { dispatchCommand(CommandCycleAspectRatio); }, {}});
        items.push_back({"Hardware Decoding", "", settings_.video.hwdecMode != L"no", true, false, nullptr, [this]() { dispatchCommand(CommandToggleHwdec); }, {}});
        items.push_back({"Deinterlace", "", settings_.video.deinterlace, true, false, nullptr, [this]() { dispatchCommand(CommandToggleDeinterlace); }, {}});
        items.push_back({"Orientation", "", false, true, false,
            [this]() { return std::to_string(settings_.video.rotateDegrees) + " deg"; }, nullptr,
            {
                {"+90*", false, [this]() { return settings_.video.rotateDegrees != 0; }, [this]() { dispatchCommand(CommandRotate90); }},
                {"RESET", false, nullptr, [this]() { settings_.video.rotateDegrees = 0; controller_->applyVideoAdjustments(settings_.video); }},
            }});
        items.push_back({"", "", false, true, true, nullptr, nullptr, {}});
        items.push_back({"Theater Mode", "T", theaterMode_, true, false, nullptr, [this]() { dispatchCommand(CommandToggleTheater); }, {}});
        items.push_back({"Picture-in-Picture", "P", pipMode_, true, false, nullptr, [this]() { dispatchCommand(CommandTogglePip); }, {}});
        items.push_back({"Fullscreen", "F / F11", fullscreen_, true, false, nullptr, [this]() { dispatchCommand(CommandFullscreen); }, {}});
        break;
    }

    case HitToolbarTools:
        items.push_back({"Convert, Record & Contact Sheet...", "", false, true, false, nullptr, [this]() { dispatchCommand(CommandUtilities); }, {}});
        items.push_back({"Command Palette...", "Ctrl+P", false, true, false, nullptr, [this]() { dispatchCommand(CommandPalette); }, {}});
        items.push_back({"Profiles, Config & Plugins...", "", false, true, false, nullptr, [this]() { dispatchCommand(CommandProfilesPlugins); }, {}});
        items.push_back({"Engine Safe Property Inspector...", "", false, true, false, nullptr, [this]() { dispatchCommand(CommandPropertyInspector); }, {}});
        items.push_back({"Diagnostics & Logs...", "", false, true, false, nullptr, [this]() { dispatchCommand(CommandDiagnosticsLogs); }, {}});
        items.push_back({"", "", false, true, true, nullptr, nullptr, {}});
        items.push_back({"Preferences & Keybinds...", "", false, true, false, nullptr, [this]() { dispatchCommand(CommandPreferences); }, {}});
        items.push_back({"Dark Mode (All Themes)", "", settings_.darkMode, true, false, nullptr, [this]() { dispatchCommand(CommandToggleTheme); }, {}});
        items.push_back({"Check for Updates...", "", false, true, false, nullptr, [this]() { dispatchCommand(CommandCheckUpdates); }, {}});
        items.push_back({"About Aurora", "", false, true, false, nullptr, [this]() { showAboutDialog(); }, {}});
        break;

    case HitToolbarTheme:
        items.push_back({"Neo-Brutalist (Default)", "", settings_.theme == ThemeMode::NeoBrutal, true, false, nullptr, [this]() { dispatchCommand(CommandThemeNeoBrutal); }, {}});
        items.push_back({"Restrained Skeuomorphic", "", settings_.theme == ThemeMode::Skeuomorphic, true, false, nullptr, [this]() { dispatchCommand(CommandThemeSkeuomorphic); }, {}});
        items.push_back({"Liquid Glass", "", settings_.theme == ThemeMode::LiquidGlass, true, false, nullptr, [this]() { dispatchCommand(CommandThemeLiquidGlass); }, {}});
        items.push_back({"Minimal Studio", "", settings_.theme == ThemeMode::Studio, true, false, nullptr, [this]() { dispatchCommand(CommandThemeStudio); }, {}});
        items.push_back({"", "", false, true, true, nullptr, nullptr, {}});
        items.push_back({"Dark Mode", "", settings_.darkMode, true, false, nullptr, [this]() { dispatchCommand(CommandToggleTheme); }, {}});
        break;

    default:
        return;
    }

    showCustomThemedMenu(topChromeArea_, anchorRect, settings_.theme, settings_.darkMode, false, std::move(items));
}

void LinuxWindow::showVideoContextMenu(double x, double y) {
    std::vector<ThemedMenuItem> items;
    items.push_back({"Play / Pause", "Space", controller_->state() == PlaybackState::Playing, true, false, nullptr, [this]() { dispatchCommand(CommandTogglePlayback); }, {}});
    items.push_back({"Stop", "S", false, true, false, nullptr, [this]() { dispatchCommand(CommandStop); }, {}});
    items.push_back({"", "", false, true, true, nullptr, nullptr, {}});
    items.push_back({"Speed Slider & Presets...", "", false, true, false, nullptr, [this]() { dispatchCommand(CommandSpeedDialog); }, {}});
    items.push_back({"Cycle Aspect Ratio", "A", false, true, false, nullptr, [this]() { dispatchCommand(CommandCycleAspectRatio); }, {}});
    items.push_back({"Subtitles & Styling...", "C", false, true, false, nullptr, [this]() { dispatchCommand(CommandSubtitleDialog); }, {}});
    items.push_back({"Audio Tracks & EQ...", "", false, true, false, nullptr, [this]() { dispatchCommand(CommandAudioDialog); }, {}});
    items.push_back({"Video & Shaders...", "", false, true, false, nullptr, [this]() { dispatchCommand(CommandVideoDialog); }, {}});
    items.push_back({"", "", false, true, true, nullptr, nullptr, {}});
    items.push_back({"Save Snapshot Frame", "F12", false, true, false, nullptr, [this]() { dispatchCommand(CommandScreenshot); }, {}});
    items.push_back({"Picture-in-Picture", "P", pipMode_, true, false, nullptr, [this]() { dispatchCommand(CommandTogglePip); }, {}});
    items.push_back({fullscreen_ ? "Exit Fullscreen" : "Fullscreen", "F / F11", fullscreen_, true, false, nullptr, [this]() { dispatchCommand(CommandFullscreen); }, {}});

    showCustomThemedMenu(glArea_, {x, y, 2.0, 2.0}, settings_.theme, settings_.darkMode, true, std::move(items));
}

void LinuxWindow::handleTopChromeClick(int zone) {
    if (zone == HitMinBtn) { gtk_window_minimize(window_); return; }
    if (zone == HitTheaterBtn) { dispatchCommand(CommandToggleTheater); return; }
    if (zone == HitCloseBtn) { gtk_window_close(window_); return; }
    if (zone == HitToolbarDarkToggle) { dispatchCommand(CommandToggleTheme); return; }
    if (zone == HitToolbarDrawerToggle) { dispatchCommand(CommandToggleDrawer); return; }
    if (zone == HitToolbarOpen) { dispatchCommand(CommandOpen); return; }

    for (const auto& t : topTargets_) {
        if (t.zone == zone) {
            showDropdownMenuForZone(zone, t.rect);
            return;
        }
    }
}

void LinuxWindow::handleTransportClick(int zone, const CairoRect& zoneRect, bool overlayMode) {
    switch (zone) {
    case HitBtnPrev10: dispatchCommand(CommandSeekBack); break;
    case HitBtnPlayPause: dispatchCommand(CommandTogglePlayback); break;
    case HitBtnNext10: dispatchCommand(CommandSeekForward); break;
    case HitBtnNextItem: dispatchCommand(CommandNextItem); break;
    case HitBtnAbRepeat: dispatchCommand(CommandAbRepeat); break;
    case HitBtnShuffle: dispatchCommand(CommandToggleShuffle); break;
    case HitBtnRepeat: dispatchCommand(CommandCycleRepeat); break;
    case HitBtnMute: dispatchCommand(CommandMute); break;
    case HitBtnBoost:
        settings_.volumeBoost = !settings_.volumeBoost;
        if (!settings_.volumeBoost && settings_.volume > 100) settings_.volume = 100;
        controller_->setVolume(settings_.muted ? 0.0 : (static_cast<double>(settings_.volume) / 100.0));
        saveCurrentSettings();
        break;
    case HitTimeReadout:
        showRemainingTime_ = !showRemainingTime_;
        break;
    case HitBtnSubs:
        showSubtitlePopup(overlayMode ? fsOverlayBar_ : transportArea_, zoneRect, *controller_, settings_,
            [this]() {
                bool anySub = false;
                for (const auto& t : controller_->tracks()) {
                    if (t.type == TrackType::Subtitle && t.selected) anySub = true;
                }
                subtitlesEnabled_ = anySub;
                saveCurrentSettings();
                gtk_widget_queue_draw(transportArea_);
                if (fullscreen_) gtk_widget_queue_draw(fsOverlayBar_);
            },
            [this]() { dispatchCommand(CommandLoadExternalSub); },
            [this]() {
                if (!currentSourceLocation_.empty() && currentSourceLocation_.find(L"://") == std::wstring::npos) {
                    int added = 0;
                    for (const auto& s : discoverLocalSubtitles(pathFromWide(currentSourceLocation_))) {
                        controller_->addExternalSubtitle(pathToWide(s));
                        ++added;
                    }
                    showToast(added > 0 ? L"Loaded local subtitles" : L"No matching local subtitles found");
                }
            });
        break;
    case HitBtnSpeed:
        showSpeedPopup(overlayMode ? fsOverlayBar_ : transportArea_, zoneRect, settings_.theme, settings_.darkMode,
                       playbackRate_, [this](double r) {
                           playbackRate_ = r;
                           controller_->setPlaybackRate(r);
                           gtk_widget_queue_draw(transportArea_);
                           if (fullscreen_) gtk_widget_queue_draw(fsOverlayBar_);
                       });
        break;
    case HitBtnSnap: dispatchCommand(CommandScreenshot); break;
    case HitBtnPip: dispatchCommand(CommandTogglePip); break;
    case HitBtnFullscreen: dispatchCommand(CommandFullscreen); break;
    case HitBtnHideChrome: dispatchCommand(CommandToggleDrawer); break;
    default: break;
    }
}

void LinuxWindow::handleDrawerClick(int zone, int itemIndex) {
    if (zone == HitTabQueue) {
        drawerTab_ = DrawerTab::Queue;
        gtk_widget_set_visible(drawerSearchEntry_, FALSE);
    } else if (zone == HitTabChapters) {
        drawerTab_ = DrawerTab::Chapters;
        gtk_widget_set_visible(drawerSearchEntry_, FALSE);
    } else if (zone == HitTabLibrary) {
        drawerTab_ = DrawerTab::Library;
        gtk_widget_set_visible(drawerSearchEntry_, TRUE);
        libraryCache_ = db_.queryLibrary(L"", L"", L"title", false);
    } else if (zone == HitSideAddFile) {
        const auto files = pickOpenMediaFiles(window_);
        if (!files.empty()) openSources(files);
    } else if (zone == HitSideAddUrl) {
        dispatchCommand(CommandOpenUrl);
    } else if (zone == HitSideScanLib) {
        const std::wstring folder = pickFolder(window_, "Scan Folder into Media Library");
        if (!folder.empty() && !scanner_.isRunning()) {
            showToast(L"Scanning library folder...");
            scanner_.startScan(folder, &db_, platform::thumbnailsDir(), [this](const ScanProgress& p) {
                if (!p.finished) return;
                g_idle_add(+[](gpointer d) -> gboolean {
                    auto* self = static_cast<LinuxWindow*>(d);
                    if (!self->destroyed_) {
                        self->libraryCache_ = self->db_.queryLibrary(L"", L"", L"title", false);
                        self->drawerTab_ = DrawerTab::Library;
                        gtk_widget_set_visible(self->drawerSearchEntry_, TRUE);
                        gtk_widget_queue_draw(self->drawerControlsRow_);
                        gtk_widget_queue_draw(self->drawerListArea_);
                        self->showToast(L"Library scan complete");
                    }
                    return G_SOURCE_REMOVE;
                }, this);
            });
        }
    } else if (zone == HitDrawerItemBase && itemIndex >= 0) {
        if (drawerTab_ == DrawerTab::Queue && static_cast<size_t>(itemIndex) < playlist_.count()) {
            playlist_.setCurrentIndex(itemIndex);
            if (const auto* it = playlist_.currentItem()) startPlaybackForItem(*it);
        } else if (drawerTab_ == DrawerTab::Chapters && static_cast<size_t>(itemIndex) < chaptersCache_.size()) {
            controller_->seek(chaptersCache_[static_cast<size_t>(itemIndex)].startSeconds);
        } else if (drawerTab_ == DrawerTab::Library && static_cast<size_t>(itemIndex) < libraryCache_.size()) {
            openSources({libraryCache_[static_cast<size_t>(itemIndex)].path});
        }
    }
    gtk_widget_queue_draw(drawerControlsRow_);
    gtk_widget_queue_draw(drawerListArea_);
}

void LinuxWindow::handleSeekClickOrDrag(double localX, double seekWidth, bool commit) {
    if (seekWidth <= 2.0 || cachedDurSec_ <= 0.0) return;
    const double frac = std::clamp(localX / seekWidth, 0.0, 1.0);
    cachedPosSec_ = frac * cachedDurSec_;
    if (commit || draggingSeek_) {
        controller_->seek(cachedPosSec_);
    }
    gtk_widget_queue_draw(transportArea_);
}

void LinuxWindow::handleVolumeClickOrDrag(double x, const CairoRect& barRect) {
    if (barRect.w <= 2.0) return;
    const double frac = std::clamp((x - barRect.x) / barRect.w, 0.0, 1.0);
    const int maxV = settings_.volumeBoost ? 200 : 100;
    settings_.volume = std::clamp<int>(static_cast<int>(std::lround(frac * maxV)), 0, maxV);
    settings_.muted = false;
    controller_->setVolume(static_cast<double>(settings_.volume) / 100.0);
    gtk_widget_queue_draw(transportArea_);
}

void LinuxWindow::handleHoverMotion(double localX, double, double seekWidth) {
    if (seekWidth <= 2.0 || cachedDurSec_ <= 0.0) {
        gtk_widget_set_visible(hoverPreviewArea_, FALSE);
        return;
    }
    hoverSeekFraction_ = std::clamp(localX / seekWidth, 0.0, 1.0);
    hoverSeekX_ = localX;
    hoverPreviewTimestampSec_ = hoverSeekFraction_ * cachedDurSec_;
    hoverPreviewDurationSec_ = cachedDurSec_;

    const int stageW = std::max(kPreviewW + 20, gtk_widget_get_width(stageOverlay_));
    const int px = std::clamp(static_cast<int>(localX - kPreviewW * 0.5), 10, stageW - kPreviewW - 10);
    gtk_widget_set_margin_start(hoverPreviewArea_, px);
    gtk_widget_set_margin_bottom(hoverPreviewArea_, fullscreen_ ? (kFsOverlayHeight + 22) : 10);
    gtk_widget_set_visible(hoverPreviewArea_, TRUE);
    requestHoverPreviewAsync(hoverPreviewTimestampSec_, cachedDurSec_);
    gtk_widget_queue_draw(hoverPreviewArea_);
}

}  // namespace aurora::linux_ui
