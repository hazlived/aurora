#pragma once

#include "../ui/theme_tokens.h"
#include <cairo.h>
#include <cstdint>
#include <gtk/gtk.h>
#include <pango/pangocairo.h>
#include <string>
#include <vector>

namespace aurora::linux_ui {

struct CairoRect {
    double x = 0.0;
    double y = 0.0;
    double w = 0.0;
    double h = 0.0;

    bool contains(double px, double py) const {
        return px >= x && px < (x + w) && py >= y && py < (y + h);
    }
};

enum class AuroraIcon {
    None = 0,
    AuroraPrism,
    Sun,
    Moon,
    Sidebar,
    Minimize,
    Theater,
    Close,
    Maximize,
    Back10,
    Play,
    Pause,
    Fwd10,
    Next,
    Shuffle,
    Repeat,
    VolumeHigh,
    VolumeMuted,
    BoostBolt,
    Subtitles,
    Snapshot,
    Pip,
    Fullscreen,
    FullscreenExit
};

enum class GlassTier {
    Primary = 0,
    Secondary = 1,
    Interactive = 2,
    SubtleTrack = 3
};

struct CairoButtonVisual {
    ThemeRgb fill{};
    bool hasCustomFill = false;
    bool active = false;
    bool hovered = false;
    bool pressed = false;
    bool accentHighlight = false;  // NeoBrutal lime / accent tint
    bool primaryAccent = false;    // Accent fill in modern themes (Open, Play, Apply)
    bool dangerAccent = false;     // Danger hover/fill (Close)
    bool silentRest = false;       // Transparent at rest unless hovered/active/pressed (Skeuo/Studio nav)
    bool pill = false;
    bool round = false;
    int fontSizePt = 10;
    bool monospace = false;
    bool bold = true;
    AuroraIcon icon = AuroraIcon::None;
    std::string cornerBadge;       // Small sub-badge on icon buttons (e.g. "1", "2x", "+")
};

/** Set Cairo source color from ThemeRgb + normalized alpha [0, 1]. */
inline void cairoSetRgb(cairo_t* cr, const ThemeRgb& c, double alpha = 1.0) {
    cairo_set_source_rgba(cr, c.r / 255.0, c.g / 255.0, c.b / 255.0, alpha);
}

/** Add a rounded (or sharp when radius <= 0.5) rectangle path to Cairo context. */
void addRoundedRectPath(cairo_t* cr, double x, double y, double w, double h, double radius);

/** Provide downsampled ambient BGRA pixels (from cover art or video thumbnail) for Liquid Glass aura. */
void setThemeAmbientSource(const std::uint8_t* bgraPixels, int width, int height);
void clearThemeAmbientSource();

/** Draw the cached window background (Neo-Brutal solid, Studio calm, Skeuo brushed metal, or Liquid Glass aura). */
void drawThemeBackdrop(cairo_t* cr, int width, int height, ThemeMode mode, bool darkMode);

/** Draw a themed container / panel (sidebar, toolbar card, overlay glass dock, tooltip). */
void drawThemePanel(cairo_t* cr, const CairoRect& rect, const ThemeTokenPalette& pal,
                    bool elevated = false, double radiusOverride = -1.0, double glassAlpha = -1.0);

/** Draw a 4-tier iOS Liquid Glass surface matching Windows drawGlassPanel. */
void drawGlassTierPanel(cairo_t* cr, const CairoRect& rect, GlassTier tier, bool darkMode,
                        bool hovered = false, bool pressed = false, bool selected = false,
                        const ThemeRgb* accentTint = nullptr, double radiusOverride = -1.0);

/** Draw a recessed Skeuomorphic / Studio control well (time readout, rotary readout, slider well). */
void drawSkeuoWell(cairo_t* cr, const CairoRect& rect, const ThemeTokenPalette& pal, double radius = 4.0);

/** Draw a crisp monochrome vector icon inside rect. */
void drawAuroraIcon(cairo_t* cr, const CairoRect& rect, AuroraIcon icon, const ThemeRgb& color,
                    double alpha = 1.0, double strokePx = 1.7);

/** Draw a themed tactile button across all 4 design languages (Neo-Brutalist, Skeuomorphic, Liquid Glass, Studio). */
void drawThemeButton(cairo_t* cr, const CairoRect& rect, const std::string& label,
                     const ThemeTokenPalette& pal, const CairoButtonVisual& vis);

/** Draw a technical badge (e.g. 1080P, H264, 60 FPS, STEREO). */
void drawThemeBadge(cairo_t* cr, const CairoRect& rect, const std::string& text,
                    const ThemeRgb& fill, const ThemeRgb& ink, const ThemeTokenPalette& pal);

/** Draw a tactile audio rotary knob (Restrained Skeuomorphic) or stepped/sleek volume bar meter. */
void drawVolumeControl(cairo_t* cr, const CairoRect& rect, int volume0to200, bool muted,
                       bool boostEnabled, bool hovered, const ThemeTokenPalette& pal);

/** Draw the timeline scrubber track, chapter ticks, A->B repeat markers, hover preview head, and active playhead. */
void drawTimelineTrack(cairo_t* cr, const CairoRect& rect, double fraction, double hoverFraction,
                       bool hovering, bool dragging, double abStartFrac, double abEndFrac,
                       const std::vector<double>& chapterFractions, const ThemeTokenPalette& pal);

/** Render Pango text centered or left-aligned inside rect, with automatic ellipsis. */
void drawPangoText(cairo_t* cr, const CairoRect& rect, const std::string& utf8,
                   const ThemeRgb& color, double alpha, double sizePt,
                   bool bold, bool monospace, PangoAlignment align = PANGO_ALIGN_CENTER);

/** Measure text width in device pixels using Pango. */
double measurePangoTextWidth(cairo_t* cr, const std::string& utf8, double sizePt, bool bold, bool monospace);

/** Build or fetch a cached theme-matched GdkCursor for Arrow / Hand / SizeWE. */
GdkCursor* getThemeCursor(ThemeMode mode, bool darkMode, ThemeCursorKind kind);

/** Build and apply a lightweight scoped GtkCssProvider for GTK4 native dialogs & popovers matching ThemeTokenPalette. */
std::string buildGtkDialogCss(const ThemeTokenPalette& pal);

}  // namespace aurora::linux_ui
