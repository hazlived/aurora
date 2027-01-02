#pragma once

#include "../ui/theme_tokens.h"
#include <cairo.h>
#include <gtk/gtk.h>
#include <pango/pangocairo.h>
#include <string>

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

struct CairoButtonVisual {
    ThemeRgb fill{};
    bool hasCustomFill = false;
    bool active = false;
    bool hovered = false;
    bool pressed = false;
    bool accentHighlight = false;
    bool pill = false;
    int fontSizePt = 10;
    bool monospace = false;
    bool bold = true;
};

/** Set Cairo source color from ThemeRgb + normalized alpha [0, 1]. */
inline void cairoSetRgb(cairo_t* cr, const ThemeRgb& c, double alpha = 1.0) {
    cairo_set_source_rgba(cr, c.r / 255.0, c.g / 255.0, c.b / 255.0, alpha);
}

/** Add a rounded (or sharp when radius <= 0.5) rectangle path to Cairo context. */
void addRoundedRectPath(cairo_t* cr, double x, double y, double w, double h, double radius);

/** Draw the cached window background (Neo-Brutal solid, Studio calm, Skeuo brushed metal, or Liquid Glass caustics). */
void drawThemeBackdrop(cairo_t* cr, int width, int height, ThemeMode mode, bool darkMode);

/** Draw a themed container / panel (sidebar, toolbar card, overlay glass dock, tooltip). */
void drawThemePanel(cairo_t* cr, const CairoRect& rect, const ThemeTokenPalette& pal,
                    bool elevated = false, double radiusOverride = -1.0, double glassAlpha = -1.0);

/** Draw a themed tactile button across all 4 design languages (Neo-Brutal, Skeuomorphic, Liquid Glass, Studio). */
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
