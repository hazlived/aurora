#include "cairo_theme.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <map>
#include <sstream>
#include <vector>

namespace aurora::linux_ui {
namespace {

ThemeRgb adjustRgb(const ThemeRgb& c, int delta) {
    return {
        static_cast<std::uint8_t>(std::clamp<int>(static_cast<int>(c.r) + delta, 0, 255)),
        static_cast<std::uint8_t>(std::clamp<int>(static_cast<int>(c.g) + delta, 0, 255)),
        static_cast<std::uint8_t>(std::clamp<int>(static_cast<int>(c.b) + delta, 0, 255))
    };
}

ThemeRgb blendRgb(const ThemeRgb& a, const ThemeRgb& b, double t) {
    const double u = std::clamp(t, 0.0, 1.0);
    return {
        static_cast<std::uint8_t>(std::lround(a.r * (1.0 - u) + b.r * u)),
        static_cast<std::uint8_t>(std::lround(a.g * (1.0 - u) + b.g * u)),
        static_cast<std::uint8_t>(std::lround(a.b * (1.0 - u) + b.b * u))
    };
}

std::string hexCss(const ThemeRgb& c) {
    char buf[16]{};
    std::snprintf(buf, sizeof(buf), "#%02x%02x%02x", c.r, c.g, c.b);
    return buf;
}

std::string rgbaCss(const ThemeRgb& c, double alpha) {
    char buf[48]{};
    std::snprintf(buf, sizeof(buf), "rgba(%u,%u,%u,%.3f)", c.r, c.g, c.b, std::clamp(alpha, 0.0, 1.0));
    return buf;
}

struct BackdropCache {
    cairo_surface_t* surface = nullptr;
    int width = 0;
    int height = 0;
    ThemeMode mode = ThemeMode::NeoBrutal;
    bool darkMode = false;

    ~BackdropCache() {
        if (surface) cairo_surface_destroy(surface);
    }
};

BackdropCache g_backdropCache;

void renderLiquidGlassSurface(cairo_surface_t* surf, int w, int h, const ThemeTokenPalette& pal) {
    const int lw = std::clamp(w / 4, 64, 360);
    const int lh = std::clamp(h / 4, 48, 220);

    cairo_surface_t* small = cairo_image_surface_create(CAIRO_FORMAT_RGB24, lw, lh);
    if (!small || cairo_surface_status(small) != CAIRO_STATUS_SUCCESS) {
        if (small) cairo_surface_destroy(small);
        return;
    }

    unsigned char* data = cairo_image_surface_get_data(small);
    const int stride = cairo_image_surface_get_stride(small);

    struct Blob { double cx, cy, rx, ry, r, g, b, str; };
    const Blob blobsLight[4] = {
        {0.18, 0.14, 0.44, 0.36, 255.0, 255.0, 255.0, 0.56},
        {0.84, 0.18, 0.40, 0.38, 198.0, 214.0, 238.0, 0.46},
        {0.72, 0.84, 0.48, 0.38, 214.0, 224.0, 238.0, 0.40},
        {0.14, 0.82, 0.42, 0.36, 238.0, 242.0, 248.0, 0.38}
    };
    const Blob blobsDark[4] = {
        {0.18, 0.16, 0.45, 0.36, 36.0, 44.0, 62.0, 0.55},
        {0.84, 0.22, 0.40, 0.36, 48.0, 56.0, 74.0, 0.42},
        {0.72, 0.84, 0.48, 0.38, 24.0, 29.0, 40.0, 0.45},
        {0.14, 0.82, 0.42, 0.36, 30.0, 36.0, 50.0, 0.38}
    };
    const Blob* blobs = pal.darkMode ? blobsDark : blobsLight;

    for (int y = 0; y < lh; ++y) {
        const double ny = static_cast<double>(y) / std::max(1, lh - 1);
        const double baseR = pal.background.r + (pal.gradientBottom.r - pal.background.r) * ny;
        const double baseG = pal.background.g + (pal.gradientBottom.g - pal.background.g) * ny;
        const double baseB = pal.background.b + (pal.gradientBottom.b - pal.background.b) * ny;
        auto* row = reinterpret_cast<std::uint32_t*>(data + y * stride);
        for (int x = 0; x < lw; ++x) {
            const double nx = static_cast<double>(x) / std::max(1, lw - 1);
            double r = baseR, g = baseG, b = baseB;
            for (int k = 0; k < 4; ++k) {
                const double dx = (nx - blobs[k].cx) / blobs[k].rx;
                const double dy = (ny - blobs[k].cy) / blobs[k].ry;
                const double d2 = dx * dx + dy * dy;
                if (d2 < 3.6) {
                    const double wt = std::exp(-d2 * 1.35) * blobs[k].str;
                    r += (blobs[k].r - r) * wt;
                    g += (blobs[k].g - g) * wt;
                    b += (blobs[k].b - b) * wt;
                }
            }
            const double wave1 = std::sin(nx * 5.8 + ny * 3.4) * std::cos(nx * 2.7 - ny * 4.9);
            const double wave2 = std::sin(nx * 9.2 - ny * 5.5 + 1.1);
            if (wave1 > 0.0) {
                const double cw = wave1 * (pal.darkMode ? 24.0 : 32.0);
                r += cw * 0.56;
                g += cw * 0.88;
                b += cw;
            }
            if (wave2 > 0.45) {
                const double cw2 = (wave2 - 0.45) * (pal.darkMode ? 20.0 : 22.0);
                r += cw2 * 0.72;
                g += cw2 * 0.96;
                b += cw2;
            }
            const std::uint32_t cr = static_cast<std::uint32_t>(std::clamp<int>(static_cast<int>(r), 0, 255));
            const std::uint32_t cg = static_cast<std::uint32_t>(std::clamp<int>(static_cast<int>(g), 0, 255));
            const std::uint32_t cb = static_cast<std::uint32_t>(std::clamp<int>(static_cast<int>(b), 0, 255));
            row[x] = (cr << 16) | (cg << 8) | cb;
        }
    }
    cairo_surface_mark_dirty(small);

    cairo_t* cr = cairo_create(surf);
    cairo_save(cr);
    cairo_scale(cr, static_cast<double>(w) / lw, static_cast<double>(h) / lh);
    cairo_set_source_surface(cr, small, 0, 0);
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
    cairo_paint(cr);
    cairo_restore(cr);
    cairo_destroy(cr);
    cairo_surface_destroy(small);
}

void renderSkeuomorphicSurface(cairo_surface_t* surf, int w, int h, const ThemeTokenPalette& pal) {
    cairo_t* cr = cairo_create(surf);
    cairo_pattern_t* pat = cairo_pattern_create_linear(0, 0, 0, h);
    cairo_pattern_add_color_stop_rgb(pat, 0.0, pal.background.r / 255.0, pal.background.g / 255.0, pal.background.b / 255.0);
    cairo_pattern_add_color_stop_rgb(pat, 1.0, pal.gradientBottom.r / 255.0, pal.gradientBottom.g / 255.0, pal.gradientBottom.b / 255.0);
    cairo_set_source(cr, pat);
    cairo_paint(cr);
    cairo_pattern_destroy(pat);

    const ThemeRgb sheen1 = adjustRgb(pal.background, pal.darkMode ? 4 : 5);
    const ThemeRgb sheen2 = adjustRgb(pal.gradientBottom, pal.darkMode ? -3 : -4);
    for (int yy = 0; yy < h; yy += 4) {
        cairoSetRgb(cr, (yy % 8 == 0) ? sheen1 : sheen2, 0.55);
        cairo_rectangle(cr, 0, yy, w, 1);
        cairo_fill(cr);
    }
    cairo_destroy(cr);
}

float sdSegment(float px, float py, float ax, float ay, float bx, float by) {
    const float pax = px - ax, pay = py - ay;
    const float bax = bx - ax, bay = by - ay;
    const float denom = bax * bax + bay * bay;
    const float h = denom > 1e-6f ? std::clamp((pax * bax + pay * bay) / denom, 0.0f, 1.0f) : 0.0f;
    const float dx = pax - bax * h;
    const float dy = pay - bay * h;
    return std::sqrt(dx * dx + dy * dy);
}

float sdPointInTriangle(float px, float py, const float vx[3], const float vy[3]) {
    float minD = 1e6f;
    bool inside = true;
    for (int i = 0; i < 3; ++i) {
        const int j = (i + 1) % 3;
        const float ex = vx[j] - vx[i], ey = vy[j] - vy[i];
        const float cross = ex * (py - vy[i]) - ey * (px - vx[i]);
        if (cross < 0.0f) inside = false;
        minD = std::min(minD, sdSegment(px, py, vx[i], vy[i], vx[j], vy[j]));
    }
    return inside ? -minD : minD;
}

float evalCursorSdf(float u, float v, ThemeCursorKind kind, float roundness) {
    if (kind == ThemeCursorKind::Hand) {
        const float palm = std::hypot((u - 15.0f) * 0.92f, (v - 18.2f) * 0.95f) - 6.6f;
        const float indexF = sdSegment(u, v, 11.5f, 4.4f, 12.2f, 16.0f) - 2.35f;
        const float midF = sdSegment(u, v, 15.6f, 9.6f, 15.6f, 15.5f) - 2.1f;
        const float ringF = sdSegment(u, v, 19.2f, 10.6f, 18.6f, 15.8f) - 2.0f;
        const float thumbF = sdSegment(u, v, 7.6f, 14.5f, 12.4f, 18.8f) - 2.25f;
        return std::min({palm, indexF, midF, ringF, thumbF}) - roundness * 0.25f;
    }
    if (kind == ThemeCursorKind::SizeWE) {
        const float shaft = sdSegment(u, v, 8.0f, 16.0f, 24.0f, 16.0f) - 1.55f;
        const float lx[3] = {3.2f, 10.0f, 10.0f}, ly[3] = {16.0f, 10.8f, 21.2f};
        const float rx[3] = {28.8f, 22.0f, 22.0f}, ry[3] = {16.0f, 10.8f, 21.2f};
        return std::min({shaft, sdPointInTriangle(u, v, lx, ly), sdPointInTriangle(u, v, rx, ry)}) - roundness * 0.25f;
    }
    const float vx1[3] = {4.0f, 4.0f, 12.2f}, vy1[3] = {3.2f, 24.0f, 18.6f};
    const float vx2[3] = {4.0f, 12.2f, 20.4f}, vy2[3] = {3.2f, 18.6f, 18.4f};
    const float stem = sdSegment(u, v, 10.8f, 17.5f, 15.8f, 27.6f) - 1.85f;
    return std::min({sdPointInTriangle(u, v, vx1, vy1), sdPointInTriangle(u, v, vx2, vy2), stem}) - roundness * 0.2f;
}

struct CursorKey {
    ThemeMode mode;
    bool darkMode;
    ThemeCursorKind kind;
    bool operator<(const CursorKey& o) const {
        if (mode != o.mode) return mode < o.mode;
        if (darkMode != o.darkMode) return darkMode < o.darkMode;
        return kind < o.kind;
    }
};

std::map<CursorKey, GdkCursor*> g_cursorCache;

}  // namespace

void addRoundedRectPath(cairo_t* cr, double x, double y, double w, double h, double radius) {
    if (w <= 0.0 || h <= 0.0) return;
    const double r = std::clamp(radius, 0.0, std::min(w, h) * 0.5);
    if (r <= 0.5) {
        cairo_rectangle(cr, x, y, w, h);
        return;
    }
    constexpr double deg = 3.14159265358979323846 / 180.0;
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -90.0 * deg, 0.0 * deg);
    cairo_arc(cr, x + w - r, y + h - r, r, 0.0 * deg, 90.0 * deg);
    cairo_arc(cr, x + r, y + h - r, r, 90.0 * deg, 180.0 * deg);
    cairo_arc(cr, x + r, y + r, r, 180.0 * deg, 270.0 * deg);
    cairo_close_path(cr);
}

void drawThemeBackdrop(cairo_t* cr, int width, int height, ThemeMode mode, bool darkMode) {
    if (width <= 0 || height <= 0) return;
    const ThemeTokenPalette& pal = getThemeTokenPalette(mode, darkMode);

    if (pal.style == ThemeSurfaceStyle::NeoBrutal || pal.style == ThemeSurfaceStyle::Studio) {
        cairoSetRgb(cr, pal.background);
        cairo_rectangle(cr, 0, 0, width, height);
        cairo_fill(cr);
        return;
    }

    if (!g_backdropCache.surface || g_backdropCache.width != width || g_backdropCache.height != height ||
        g_backdropCache.mode != mode || g_backdropCache.darkMode != darkMode) {
        if (g_backdropCache.surface) cairo_surface_destroy(g_backdropCache.surface);
        g_backdropCache.surface = cairo_image_surface_create(CAIRO_FORMAT_RGB24, width, height);
        g_backdropCache.width = width;
        g_backdropCache.height = height;
        g_backdropCache.mode = mode;
        g_backdropCache.darkMode = darkMode;
        if (pal.style == ThemeSurfaceStyle::LiquidGlass) {
            renderLiquidGlassSurface(g_backdropCache.surface, width, height, pal);
        } else {
            renderSkeuomorphicSurface(g_backdropCache.surface, width, height, pal);
        }
    }

    cairo_set_source_surface(cr, g_backdropCache.surface, 0, 0);
    cairo_paint(cr);
}

void drawThemePanel(cairo_t* cr, const CairoRect& rect, const ThemeTokenPalette& pal,
                    bool elevated, double radiusOverride, double glassAlpha) {
    if (rect.w <= 0.0 || rect.h <= 0.0) return;
    const double rad = radiusOverride >= 0.0 ? radiusOverride : static_cast<double>(pal.cornerRadius);

    if (pal.style == ThemeSurfaceStyle::NeoBrutal) {
        if (pal.shadowSize > 0) {
            cairoSetRgb(cr, pal.shadow);
            cairo_rectangle(cr, rect.x + pal.shadowSize, rect.y + pal.shadowSize, rect.w, rect.h);
            cairo_fill(cr);
        }
        cairoSetRgb(cr, elevated ? pal.panel : pal.sidebar);
        cairo_rectangle(cr, rect.x, rect.y, rect.w, rect.h);
        cairo_fill(cr);
        cairoSetRgb(cr, pal.border);
        cairo_set_line_width(cr, pal.borderWidth);
        cairo_rectangle(cr, rect.x + pal.borderWidth * 0.5, rect.y + pal.borderWidth * 0.5,
                        rect.w - pal.borderWidth, rect.h - pal.borderWidth);
        cairo_stroke(cr);
        return;
    }

    if (pal.style == ThemeSurfaceStyle::LiquidGlass) {
        // Soft ambient drop shadow layers
        for (int s = 3; s >= 1; --s) {
            addRoundedRectPath(cr, rect.x, rect.y + s * 1.2, rect.w, rect.h, rad);
            cairoSetRgb(cr, pal.shadow, (pal.darkMode ? 0.16 : 0.08) / s);
            cairo_fill(cr);
        }
        const double alpha = (glassAlpha >= 0.0)
            ? glassAlpha
            : (elevated ? (pal.darkMode ? 0.62 : 0.72) : (pal.darkMode ? 0.52 : 0.64));
        addRoundedRectPath(cr, rect.x, rect.y, rect.w, rect.h, rad);
        cairoSetRgb(cr, elevated ? pal.panel : pal.sidebar, alpha);
        cairo_fill(cr);

        // Top specular glass highlight gradient
        cairo_save(cr);
        addRoundedRectPath(cr, rect.x, rect.y, rect.w, rect.h, rad);
        cairo_clip(cr);
        cairo_pattern_t* sheen = cairo_pattern_create_linear(rect.x, rect.y, rect.x, rect.y + std::min(rect.h * 0.45, 28.0));
        cairo_pattern_add_color_stop_rgba(sheen, 0.0, 1.0, 1.0, 1.0, pal.darkMode ? 0.12 : 0.34);
        cairo_pattern_add_color_stop_rgba(sheen, 1.0, 1.0, 1.0, 1.0, 0.0);
        cairo_set_source(cr, sheen);
        cairo_rectangle(cr, rect.x, rect.y, rect.w, rect.h * 0.5);
        cairo_fill(cr);
        cairo_pattern_destroy(sheen);
        cairo_restore(cr);

        // Outer neutral translucent rim + brighter top edge catchlight
        addRoundedRectPath(cr, rect.x + 0.5, rect.y + 0.5, rect.w - 1.0, rect.h - 1.0, rad);
        cairoSetRgb(cr, pal.border, pal.darkMode ? 0.58 : 0.72);
        cairo_set_line_width(cr, 1.0);
        cairo_stroke(cr);

        cairoSetRgb(cr, pal.bevelLight, pal.darkMode ? 0.40 : 0.85);
        cairo_set_line_width(cr, 1.0);
        cairo_move_to(cr, rect.x + std::max(4.0, rad), rect.y + 1.0);
        cairo_line_to(cr, rect.x + rect.w - std::max(4.0, rad), rect.y + 1.0);
        cairo_stroke(cr);
        return;
    }

    if (pal.style == ThemeSurfaceStyle::Skeuomorphic) {
        addRoundedRectPath(cr, rect.x, rect.y + 2.0, rect.w, rect.h, rad);
        cairoSetRgb(cr, pal.shadow, 0.42);
        cairo_fill(cr);

        addRoundedRectPath(cr, rect.x, rect.y, rect.w, rect.h, rad);
        const ThemeRgb topCol = elevated ? adjustRgb(pal.panel, 6) : adjustRgb(pal.sidebar, 4);
        const ThemeRgb botCol = elevated ? adjustRgb(pal.panel, -5) : adjustRgb(pal.sidebar, -4);
        cairo_pattern_t* pat = cairo_pattern_create_linear(rect.x, rect.y, rect.x, rect.y + rect.h);
        cairo_pattern_add_color_stop_rgb(pat, 0.0, topCol.r / 255.0, topCol.g / 255.0, topCol.b / 255.0);
        cairo_pattern_add_color_stop_rgb(pat, 1.0, botCol.r / 255.0, botCol.g / 255.0, botCol.b / 255.0);
        cairo_set_source(cr, pat);
        cairo_fill(cr);
        cairo_pattern_destroy(pat);

        addRoundedRectPath(cr, rect.x + 0.5, rect.y + 0.5, rect.w - 1.0, rect.h - 1.0, rad);
        cairoSetRgb(cr, pal.border, 0.90);
        cairo_set_line_width(cr, 1.0);
        cairo_stroke(cr);

        cairoSetRgb(cr, pal.bevelLight, pal.darkMode ? 0.45 : 0.90);
        cairo_move_to(cr, rect.x + rad + 2.0, rect.y + 1.5);
        cairo_line_to(cr, rect.x + rect.w - rad - 2.0, rect.y + 1.5);
        cairo_stroke(cr);
        return;
    }

    // Minimal Studio
    addRoundedRectPath(cr, rect.x, rect.y, rect.w, rect.h, rad);
    cairoSetRgb(cr, elevated ? pal.panel : pal.sidebar);
    cairo_fill(cr);
    addRoundedRectPath(cr, rect.x + 0.5, rect.y + 0.5, rect.w - 1.0, rect.h - 1.0, rad);
    cairoSetRgb(cr, pal.border);
    cairo_set_line_width(cr, 1.0);
    cairo_stroke(cr);
}

void drawThemeButton(cairo_t* cr, const CairoRect& rect, const std::string& label,
                     const ThemeTokenPalette& pal, const CairoButtonVisual& vis) {
    if (rect.w <= 0.0 || rect.h <= 0.0) return;
    const double rad = vis.pill ? (rect.h * 0.5) : static_cast<double>(pal.cornerRadius);

    ThemeRgb fill = vis.hasCustomFill ? vis.fill : pal.panel;
    if (vis.active && !vis.hasCustomFill) {
        fill = vis.accentHighlight ? pal.lime : pal.accentDeep;
    }
    if (vis.hovered && !vis.active) {
        fill = (pal.style == ThemeSurfaceStyle::NeoBrutal) ? pal.panelHover : pal.panelHover;
    }
    if (vis.pressed && pal.style != ThemeSurfaceStyle::NeoBrutal) {
        fill = adjustRgb(fill, pal.darkMode ? 12 : -14);
    }

    ThemeRgb ink = pal.text;
    if (vis.active || (vis.hovered && pal.style == ThemeSurfaceStyle::NeoBrutal)) {
        ink = pal.activeText;
    }
    if (vis.hasCustomFill) {
        const int luma = (static_cast<int>(fill.r) * 299 + static_cast<int>(fill.g) * 587 + static_cast<int>(fill.b) * 114) / 1000;
        ink = (luma < 128) ? ThemeRgb{248, 250, 254} : ThemeRgb{14, 16, 22};
    }

    if (pal.style == ThemeSurfaceStyle::NeoBrutal) {
        const double ox = vis.pressed ? 2.0 : 0.0;
        const double oy = vis.pressed ? 2.0 : 0.0;
        const double sh = vis.pressed ? 1.0 : std::min<double>(3.0, pal.shadowSize);
        cairoSetRgb(cr, pal.shadow);
        cairo_rectangle(cr, rect.x + ox + sh, rect.y + oy + sh, rect.w, rect.h);
        cairo_fill(cr);

        cairoSetRgb(cr, fill);
        cairo_rectangle(cr, rect.x + ox, rect.y + oy, rect.w, rect.h);
        cairo_fill(cr);

        cairoSetRgb(cr, pal.border);
        cairo_set_line_width(cr, 2.2);
        cairo_rectangle(cr, rect.x + ox + 1.1, rect.y + oy + 1.1, rect.w - 2.2, rect.h - 2.2);
        cairo_stroke(cr);

        drawPangoText(cr, {rect.x + ox, rect.y + oy, rect.w, rect.h}, label, ink, 1.0,
                      vis.fontSizePt, vis.bold, vis.monospace, PANGO_ALIGN_CENTER);
        return;
    }

    if (pal.style == ThemeSurfaceStyle::LiquidGlass) {
        const double baseAlpha = vis.active ? (pal.darkMode ? 0.56 : 0.86)
                               : vis.pressed ? (pal.darkMode ? 0.44 : 0.80)
                               : vis.hovered ? (pal.darkMode ? 0.36 : 0.72)
                               : (pal.darkMode ? 0.18 : 0.42);
        addRoundedRectPath(cr, rect.x, rect.y, rect.w, rect.h, rad);
        cairoSetRgb(cr, fill, baseAlpha);
        cairo_fill(cr);

        if (vis.hovered || vis.active || vis.pressed) {
            cairo_save(cr);
            addRoundedRectPath(cr, rect.x, rect.y, rect.w, rect.h, rad);
            cairo_clip(cr);
            cairo_pattern_t* bloom = cairo_pattern_create_linear(rect.x, rect.y, rect.x, rect.y + rect.h * 0.55);
            cairo_pattern_add_color_stop_rgba(bloom, 0.0, 1.0, 1.0, 1.0, vis.active ? 0.24 : 0.18);
            cairo_pattern_add_color_stop_rgba(bloom, 1.0, 1.0, 1.0, 1.0, 0.0);
            cairo_set_source(cr, bloom);
            cairo_rectangle(cr, rect.x, rect.y, rect.w, rect.h * 0.6);
            cairo_fill(cr);
            cairo_pattern_destroy(bloom);
            cairo_restore(cr);
        }

        addRoundedRectPath(cr, rect.x + 0.5, rect.y + 0.5, rect.w - 1.0, rect.h - 1.0, rad);
        cairoSetRgb(cr, (vis.active || vis.hovered) ? pal.bevelLight : pal.border,
                    vis.active ? 0.82 : (vis.hovered ? 0.68 : 0.42));
        cairo_set_line_width(cr, 1.0);
        cairo_stroke(cr);

        drawPangoText(cr, rect, label, ink, 0.98, vis.fontSizePt, vis.bold, vis.monospace, PANGO_ALIGN_CENTER);
        return;
    }

    if (pal.style == ThemeSurfaceStyle::Skeuomorphic) {
        const double oy = vis.pressed ? 1.0 : 0.0;
        if (!vis.pressed) {
            addRoundedRectPath(cr, rect.x, rect.y + 1.5, rect.w, rect.h, rad);
            cairoSetRgb(cr, pal.shadow, 0.48);
            cairo_fill(cr);
        }
        const ThemeRgb topCol = vis.pressed ? adjustRgb(fill, -8) : adjustRgb(fill, 7);
        const ThemeRgb botCol = vis.pressed ? adjustRgb(fill, 4) : adjustRgb(fill, -8);
        addRoundedRectPath(cr, rect.x, rect.y + oy, rect.w, rect.h, rad);
        cairo_pattern_t* pat = cairo_pattern_create_linear(rect.x, rect.y + oy, rect.x, rect.y + oy + rect.h);
        cairo_pattern_add_color_stop_rgb(pat, 0.0, topCol.r / 255.0, topCol.g / 255.0, topCol.b / 255.0);
        cairo_pattern_add_color_stop_rgb(pat, 1.0, botCol.r / 255.0, botCol.g / 255.0, botCol.b / 255.0);
        cairo_set_source(cr, pat);
        cairo_fill(cr);
        cairo_pattern_destroy(pat);

        addRoundedRectPath(cr, rect.x + 0.5, rect.y + oy + 0.5, rect.w - 1.0, rect.h - 1.0, rad);
        cairoSetRgb(cr, pal.border);
        cairo_set_line_width(cr, 1.0);
        cairo_stroke(cr);

        if (!vis.pressed) {
            cairoSetRgb(cr, pal.bevelLight, pal.darkMode ? 0.35 : 0.85);
            cairo_move_to(cr, rect.x + rad + 1.5, rect.y + 1.5);
            cairo_line_to(cr, rect.x + rect.w - rad - 1.5, rect.y + 1.5);
            cairo_stroke(cr);
        }
        drawPangoText(cr, {rect.x, rect.y + oy, rect.w, rect.h}, label, ink, 1.0,
                      vis.fontSizePt, vis.bold, vis.monospace, PANGO_ALIGN_CENTER);
        return;
    }

    // Minimal Studio
    const ThemeRgb studioFill = vis.hasCustomFill ? fill
                              : vis.active ? pal.accent
                              : vis.hovered ? pal.panelHover
                              : pal.panel;
    const ThemeRgb studioInk = (vis.active && !vis.hasCustomFill) ? ThemeRgb{255, 255, 255} : ink;
    addRoundedRectPath(cr, rect.x, rect.y, rect.w, rect.h, rad);
    cairoSetRgb(cr, studioFill);
    cairo_fill(cr);
    addRoundedRectPath(cr, rect.x + 0.5, rect.y + 0.5, rect.w - 1.0, rect.h - 1.0, rad);
    cairoSetRgb(cr, vis.active ? pal.accent : pal.border);
    cairo_set_line_width(cr, 1.0);
    cairo_stroke(cr);
    drawPangoText(cr, rect, label, studioInk, 1.0, vis.fontSizePt, vis.bold, vis.monospace, PANGO_ALIGN_CENTER);
}

void drawThemeBadge(cairo_t* cr, const CairoRect& rect, const std::string& text,
                    const ThemeRgb& fill, const ThemeRgb& ink, const ThemeTokenPalette& pal) {
    CairoButtonVisual vis;
    vis.fill = fill;
    vis.hasCustomFill = true;
    vis.fontSizePt = 9;
    vis.monospace = true;
    vis.bold = true;
    vis.pill = (pal.style == ThemeSurfaceStyle::LiquidGlass);
    drawThemeButton(cr, rect, text, pal, vis);
    (void)ink;
}

void drawVolumeControl(cairo_t* cr, const CairoRect& rect, int volume0to200, bool muted,
                       bool boostEnabled, bool hovered, const ThemeTokenPalette& pal) {
    if (rect.w <= 8.0 || rect.h <= 8.0) return;
    const int maxVol = boostEnabled ? 200 : 100;
    const double ratio = muted ? 0.0 : std::clamp(static_cast<double>(volume0to200) / maxVol, 0.0, 1.0);

    // Rotary precision dial for Restrained Skeuomorphic when enough space exists
    if (pal.style == ThemeSurfaceStyle::Skeuomorphic && rect.w >= 34.0) {
        const double r = std::min(rect.h * 0.44, 15.0);
        const double cx = rect.x + rect.w * 0.5;
        const double cy = rect.y + rect.h * 0.5;

        // LED arc ticks
        const double startAngle = 135.0 * 3.14159265 / 180.0;
        const double sweep = 270.0 * 3.14159265 / 180.0;
        for (int i = 0; i < 9; ++i) {
            const double f = i / 8.0;
            const double a = startAngle + sweep * f;
            const double px = cx + std::cos(a) * (r + 5.0);
            const double py = cy + std::sin(a) * (r + 5.0);
            const bool lit = !muted && (f <= ratio + 0.02);
            const ThemeRgb ledCol = (f > 0.72 && boostEnabled) ? pal.danger : (lit ? pal.accentDeep : pal.muted);
            cairoSetRgb(cr, ledCol, lit ? 0.96 : 0.28);
            cairo_arc(cr, px, py, 1.6, 0, 6.2831853);
            cairo_fill(cr);
        }

        // Machined knob body + drop shadow
        cairoSetRgb(cr, pal.shadow, 0.55);
        cairo_arc(cr, cx, cy + 1.5, r, 0, 6.2831853);
        cairo_fill(cr);

        cairo_pattern_t* kpat = cairo_pattern_create_linear(cx, cy - r, cx, cy + r);
        const ThemeRgb ktop = adjustRgb(pal.panel, hovered ? 16 : 8);
        const ThemeRgb kbot = adjustRgb(pal.panel, -12);
        cairo_pattern_add_color_stop_rgb(kpat, 0.0, ktop.r / 255.0, ktop.g / 255.0, ktop.b / 255.0);
        cairo_pattern_add_color_stop_rgb(kpat, 1.0, kbot.r / 255.0, kbot.g / 255.0, kbot.b / 255.0);
        cairo_set_source(cr, kpat);
        cairo_arc(cr, cx, cy, r, 0, 6.2831853);
        cairo_fill(cr);
        cairo_pattern_destroy(kpat);

        cairoSetRgb(cr, pal.border);
        cairo_set_line_width(cr, 1.1);
        cairo_arc(cr, cx, cy, r, 0, 6.2831853);
        cairo_stroke(cr);

        const double pointerAngle = startAngle + sweep * ratio;
        cairoSetRgb(cr, muted ? pal.danger : (boostEnabled && volume0to200 > 100 ? pal.danger : pal.accent));
        cairo_set_line_width(cr, 2.0);
        cairo_move_to(cr, cx + std::cos(pointerAngle) * (r * 0.35), cy + std::sin(pointerAngle) * (r * 0.35));
        cairo_line_to(cr, cx + std::cos(pointerAngle) * (r * 0.85), cy + std::sin(pointerAngle) * (r * 0.85));
        cairo_stroke(cr);
        return;
    }

    // Stepped neo-brutalist volume bars or sleek Studio/Liquid Glass volume bar
    if (pal.style == ThemeSurfaceStyle::NeoBrutal) {
        constexpr int kBars = 10;
        const double gap = 3.0;
        const double bw = std::max(3.0, (rect.w - gap * (kBars - 1)) / kBars);
        for (int i = 0; i < kBars; ++i) {
            const double f = static_cast<double>(i + 1) / kBars;
            const double bh = rect.h * (0.35 + 0.65 * f);
            const double bx = rect.x + i * (bw + gap);
            const double by = rect.y + rect.h - bh;
            const bool active = !muted && (ratio >= (static_cast<double>(i) / kBars) + 0.02);
            const ThemeRgb col = !active ? pal.panel
                               : (volume0to200 > 100 && i >= 7) ? pal.danger
                               : (i >= 8) ? pal.accentDeep : pal.accent;
            cairoSetRgb(cr, col);
            cairo_rectangle(cr, bx, by, bw, bh);
            cairo_fill(cr);
            cairoSetRgb(cr, pal.border);
            cairo_set_line_width(cr, 1.5);
            cairo_rectangle(cr, bx, by, bw, bh);
            cairo_stroke(cr);
        }
        return;
    }

    // Sleek translucent / precision volume track
    const double trackH = hovered ? 6.0 : 4.0;
    const double ty = rect.y + (rect.h - trackH) * 0.5;
    addRoundedRectPath(cr, rect.x, ty, rect.w, trackH, trackH * 0.5);
    cairoSetRgb(cr, pal.border, pal.darkMode ? 0.50 : 0.45);
    cairo_fill(cr);

    const double fillW = rect.w * ratio;
    if (fillW > 0.5) {
        addRoundedRectPath(cr, rect.x, ty, fillW, trackH, trackH * 0.5);
        cairoSetRgb(cr, (volume0to200 > 100) ? pal.danger : pal.accent, 0.95);
        cairo_fill(cr);
    }

    const double kx = rect.x + std::clamp(fillW, 4.0, std::max(4.0, rect.w - 4.0));
    const double kr = hovered ? 6.0 : 4.5;
    cairoSetRgb(cr, pal.bevelLight);
    cairo_arc(cr, kx, rect.y + rect.h * 0.5, kr, 0, 6.2831853);
    cairo_fill(cr);
}

void drawTimelineTrack(cairo_t* cr, const CairoRect& rect, double fraction, double hoverFraction,
                       bool hovering, bool dragging, double abStartFrac, double abEndFrac,
                       const std::vector<double>& chapterFractions, const ThemeTokenPalette& pal) {
    if (rect.w <= 4.0 || rect.h <= 4.0) return;
    const double prog = std::clamp(fraction, 0.0, 1.0);

    if (pal.style == ThemeSurfaceStyle::NeoBrutal) {
        const double barH = std::min(16.0, rect.h - 8.0);
        const double by = rect.y + (rect.h - barH) * 0.5;

        cairoSetRgb(cr, pal.shadow);
        cairo_rectangle(cr, rect.x + 3.0, by + 3.0, rect.w, barH);
        cairo_fill(cr);

        cairoSetRgb(cr, pal.panel);
        cairo_rectangle(cr, rect.x, by, rect.w, barH);
        cairo_fill(cr);

        // Chapter ticks
        cairoSetRgb(cr, pal.muted);
        cairo_set_line_width(cr, 1.5);
        for (double cf : chapterFractions) {
            if (cf > 0.0 && cf < 1.0) {
                const double cx = rect.x + rect.w * cf;
                cairo_move_to(cr, cx, by);
                cairo_line_to(cr, cx, by + barH);
                cairo_stroke(cr);
            }
        }

        // Progress fill
        if (prog > 0.0) {
            cairoSetRgb(cr, pal.accent);
            cairo_rectangle(cr, rect.x, by, rect.w * prog, barH);
            cairo_fill(cr);
        }

        // A -> B span
        if (abStartFrac >= 0.0 && abEndFrac > abStartFrac) {
            const double ax = rect.x + rect.w * std::clamp(abStartFrac, 0.0, 1.0);
            const double bx = rect.x + rect.w * std::clamp(abEndFrac, 0.0, 1.0);
            cairoSetRgb(cr, pal.lime, 0.55);
            cairo_rectangle(cr, ax, by + 2.0, std::max(2.0, bx - ax), barH - 4.0);
            cairo_fill(cr);
        }

        // Hover vertical marker
        if (hovering && hoverFraction >= 0.0 && hoverFraction <= 1.0) {
            const double hx = rect.x + rect.w * hoverFraction;
            cairoSetRgb(cr, pal.accentDeep);
            cairo_set_line_width(cr, 2.0);
            cairo_move_to(cr, hx, by - 3.0);
            cairo_line_to(cr, hx, by + barH + 3.0);
            cairo_stroke(cr);
        }

        cairoSetRgb(cr, pal.border);
        cairo_set_line_width(cr, 2.5);
        cairo_rectangle(cr, rect.x, by, rect.w, barH);
        cairo_stroke(cr);

        // Chunky draggable rectangular playhead
        const double pw = 12.0;
        const double ph = barH + 10.0;
        const double px = std::clamp(rect.x + rect.w * prog - pw * 0.5, rect.x, rect.x + rect.w - pw);
        const double py = rect.y + (rect.h - ph) * 0.5;
        cairoSetRgb(cr, pal.lime);
        cairo_rectangle(cr, px, py, pw, ph);
        cairo_fill(cr);
        cairoSetRgb(cr, pal.border);
        cairo_set_line_width(cr, 2.5);
        cairo_rectangle(cr, px, py, pw, ph);
        cairo_stroke(cr);
        return;
    }

    // Precision rounded track for Liquid Glass, Skeuomorphic, Minimal Studio
    const double trackH = (hovering || dragging) ? 7.0 : 4.5;
    const double ty = rect.y + (rect.h - trackH) * 0.5;
    const double r = trackH * 0.5;

    addRoundedRectPath(cr, rect.x, ty, rect.w, trackH, r);
    cairoSetRgb(cr, pal.border, pal.style == ThemeSurfaceStyle::LiquidGlass ? (pal.darkMode ? 0.42 : 0.45) : 0.55);
    cairo_fill(cr);

    if (abStartFrac >= 0.0 && abEndFrac > abStartFrac) {
        const double ax = rect.x + rect.w * std::clamp(abStartFrac, 0.0, 1.0);
        const double bx = rect.x + rect.w * std::clamp(abEndFrac, 0.0, 1.0);
        addRoundedRectPath(cr, ax, ty, std::max(3.0, bx - ax), trackH, r);
        cairoSetRgb(cr, pal.lime, 0.48);
        cairo_fill(cr);
    }

    if (prog > 0.0) {
        addRoundedRectPath(cr, rect.x, ty, std::max(trackH, rect.w * prog), trackH, r);
        cairoSetRgb(cr, pal.accent, 0.96);
        cairo_fill(cr);
    }

    for (double cf : chapterFractions) {
        if (cf > 0.0 && cf < 1.0) {
            const double cx = rect.x + rect.w * cf;
            cairoSetRgb(cr, pal.bevelLight, 0.72);
            cairo_rectangle(cr, cx - 0.75, ty - 1.0, 1.5, trackH + 2.0);
            cairo_fill(cr);
        }
    }

    const double tx = rect.x + rect.w * prog;
    const double tr = (hovering || dragging) ? 7.0 : 5.0;
    if (pal.style == ThemeSurfaceStyle::LiquidGlass && (hovering || dragging)) {
        cairoSetRgb(cr, pal.accent, 0.28);
        cairo_arc(cr, tx, rect.y + rect.h * 0.5, tr + 4.0, 0, 6.2831853);
        cairo_fill(cr);
    }
    cairoSetRgb(cr, pal.shadow, 0.35);
    cairo_arc(cr, tx, rect.y + rect.h * 0.5 + 1.0, tr, 0, 6.2831853);
    cairo_fill(cr);

    cairoSetRgb(cr, pal.bevelLight);
    cairo_arc(cr, tx, rect.y + rect.h * 0.5, tr, 0, 6.2831853);
    cairo_fill(cr);
    cairoSetRgb(cr, pal.accent);
    cairo_set_line_width(cr, 1.5);
    cairo_arc(cr, tx, rect.y + rect.h * 0.5, tr, 0, 6.2831853);
    cairo_stroke(cr);
}

namespace {

PangoFontDescription* createFontDesc(double sizePt, bool bold, bool monospace) {
    PangoFontDescription* desc = pango_font_description_new();
    if (monospace) {
        pango_font_description_set_family(desc, "JetBrains Mono, DejaVu Sans Mono, Liberation Mono, monospace");
    } else {
        pango_font_description_set_family(desc, "Inter, Cantarell, Noto Sans, Ubuntu, sans-serif");
    }
    pango_font_description_set_weight(desc, bold ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL);
    pango_font_description_set_absolute_size(desc, sizePt * PANGO_SCALE);
    return desc;
}

}  // namespace

void drawPangoText(cairo_t* cr, const CairoRect& rect, const std::string& utf8,
                   const ThemeRgb& color, double alpha, double sizePt,
                   bool bold, bool monospace, PangoAlignment align) {
    if (rect.w <= 2.0 || rect.h <= 2.0 || utf8.empty()) return;
    PangoLayout* layout = pango_cairo_create_layout(cr);
    PangoFontDescription* desc = createFontDesc(sizePt, bold, monospace);
    pango_layout_set_font_description(layout, desc);
    pango_layout_set_text(layout, utf8.c_str(), static_cast<int>(utf8.size()));
    pango_layout_set_width(layout, static_cast<int>((rect.w - 4.0) * PANGO_SCALE));
    pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
    pango_layout_set_alignment(layout, align);

    int lw = 0, lh = 0;
    pango_layout_get_pixel_size(layout, &lw, &lh);
    const double ty = rect.y + std::max(0.0, (rect.h - lh) * 0.5);
    const double tx = (align == PANGO_ALIGN_LEFT) ? (rect.x + 2.0) : (rect.x + 2.0);

    cairo_save(cr);
    cairoSetRgb(cr, color, alpha);
    cairo_move_to(cr, tx, ty);
    pango_cairo_show_layout(cr, layout);
    cairo_restore(cr);

    pango_font_description_free(desc);
    g_object_unref(layout);
}

double measurePangoTextWidth(cairo_t* cr, const std::string& utf8, double sizePt, bool bold, bool monospace) {
    if (utf8.empty()) return 0.0;
    PangoLayout* layout = pango_cairo_create_layout(cr);
    PangoFontDescription* desc = createFontDesc(sizePt, bold, monospace);
    pango_layout_set_font_description(layout, desc);
    pango_layout_set_text(layout, utf8.c_str(), static_cast<int>(utf8.size()));
    int lw = 0, lh = 0;
    pango_layout_get_pixel_size(layout, &lw, &lh);
    pango_font_description_free(desc);
    g_object_unref(layout);
    return static_cast<double>(lw);
}

GdkCursor* getThemeCursor(ThemeMode mode, bool darkMode, ThemeCursorKind kind) {
    const CursorKey key{mode, darkMode, kind};
    auto it = g_cursorCache.find(key);
    if (it != g_cursorCache.end()) return it->second;

    const ThemeTokenPalette& pal = getThemeTokenPalette(mode, darkMode);
    constexpr int sz = 32;
    std::vector<std::uint8_t> rgba(sz * sz * 4, 0);

    ThemeRgb fillTop{255, 255, 255}, fillBot{230, 230, 230}, rimCol{0, 0, 0}, shCol{0, 0, 0};
    float borderT = 1.6f, roundness = 0.0f, baseAlpha = 1.0f, shAlpha = 0.5f, shDx = 1.8f, shDy = 1.8f;

    if (pal.style == ThemeSurfaceStyle::NeoBrutal) {
        fillTop = (kind == ThemeCursorKind::Hand) ? pal.accentDeep : (darkMode ? ThemeRgb{248, 245, 238} : ThemeRgb{255, 255, 255});
        if (kind == ThemeCursorKind::SizeWE) fillTop = pal.lime;
        fillBot = fillTop;
        rimCol = {0, 0, 0};
        shDx = 2.6f; shDy = 2.6f;
        shAlpha = 0.94f;
    } else if (pal.style == ThemeSurfaceStyle::Skeuomorphic) {
        fillTop = darkMode ? ThemeRgb{108, 118, 136} : ThemeRgb{255, 255, 255};
        fillBot = darkMode ? ThemeRgb{42, 48, 58} : ThemeRgb{192, 200, 212};
        rimCol = darkMode ? ThemeRgb{14, 16, 22} : ThemeRgb{78, 86, 98};
        if (kind == ThemeCursorKind::Hand) fillTop = blendRgb(fillTop, pal.accent, 0.25);
        shAlpha = 0.42f;
        roundness = 0.7f;
    } else if (pal.style == ThemeSurfaceStyle::LiquidGlass) {
        fillTop = darkMode ? ThemeRgb{230, 236, 246} : ThemeRgb{255, 255, 255};
        fillBot = darkMode ? ThemeRgb{148, 162, 184} : ThemeRgb{214, 224, 238};
        rimCol = darkMode ? ThemeRgb{255, 255, 255} : ThemeRgb{158, 174, 198};
        baseAlpha = 0.78f;
        shAlpha = 0.36f;
        roundness = 1.0f;
    } else {
        fillTop = darkMode ? ThemeRgb{242, 245, 252} : ThemeRgb{20, 24, 34};
        fillBot = (kind == ThemeCursorKind::Hand) ? pal.accent : fillTop;
        rimCol = darkMode ? ThemeRgb{12, 14, 18} : ThemeRgb{255, 255, 255};
        shAlpha = 0.30f;
        roundness = 0.4f;
    }

    const float aa = 1.0f;
    for (int y = 0; y < sz; ++y) {
        const float v = static_cast<float>(y) + 0.5f;
        for (int x = 0; x < sz; ++x) {
            const float u = static_cast<float>(x) + 0.5f;
            const float dMain = evalCursorSdf(u, v, kind, roundness);
            const float dSh = evalCursorSdf(u - shDx, v - shDy, kind, roundness);

            float sa = 0.0f;
            if (pal.style == ThemeSurfaceStyle::NeoBrutal) {
                sa = std::clamp(1.0f - (dSh - borderT + aa) / (1.4f * aa), 0.0f, 1.0f) * shAlpha;
            } else {
                const float blur = 1.9f;
                sa = std::clamp(1.0f - (dSh - borderT * 0.6f + blur) / (blur * 2.0f), 0.0f, 1.0f);
                sa = sa * sa * shAlpha;
            }

            float outR = shCol.r * sa, outG = shCol.g * sa, outB = shCol.b * sa, outA = sa;
            const float cov = std::clamp((borderT + aa - dMain) / (2.0f * aa), 0.0f, 1.0f);
            if (cov > 0.0f) {
                const float gradT = std::clamp((v - 3.0f) / 25.0f, 0.0f, 1.0f);
                ThemeRgb body = blendRgb(fillTop, fillBot, gradT);
                const float fillWeight = std::clamp((-aa - dMain) / (2.0f * aa), 0.0f, 1.0f);
                const float rimMix = 1.0f - fillWeight;
                const float fgA = cov * (fillWeight * baseAlpha + rimMix * 0.98f);
                const float fgR = body.r * fillWeight + rimCol.r * rimMix;
                const float fgG = body.g * fillWeight + rimCol.g * rimMix;
                const float fgB = body.b * fillWeight + rimCol.b * rimMix;

                outR = fgR * fgA + outR * (1.0f - fgA);
                outG = fgG * fgA + outG * (1.0f - fgA);
                outB = fgB * fgA + outB * (1.0f - fgA);
                outA = fgA + outA * (1.0f - fgA);
            }

            const size_t idx = static_cast<size_t>(y * sz + x) * 4;
            const std::uint8_t a8 = static_cast<std::uint8_t>(std::clamp<int>(static_cast<int>(std::lround(outA * 255.0f)), 0, 255));
            const std::uint8_t r8 = static_cast<std::uint8_t>(std::clamp<int>(static_cast<int>(std::lround(outR)), 0, 255));
            const std::uint8_t g8 = static_cast<std::uint8_t>(std::clamp<int>(static_cast<int>(std::lround(outG)), 0, 255));
            const std::uint8_t b8 = static_cast<std::uint8_t>(std::clamp<int>(static_cast<int>(std::lround(outB)), 0, 255));
            rgba[idx + 0] = std::min(r8, a8);
            rgba[idx + 1] = std::min(g8, a8);
            rgba[idx + 2] = std::min(b8, a8);
            rgba[idx + 3] = a8;
        }
    }

    GBytes* bytes = g_bytes_new(rgba.data(), rgba.size());
    GdkTexture* texture = gdk_memory_texture_new(sz, sz, GDK_MEMORY_R8G8B8A8_PREMULTIPLIED, bytes, sz * 4);
    g_bytes_unref(bytes);

    int hx = 4, hy = 3;
    if (kind == ThemeCursorKind::Hand) { hx = 12; hy = 4; }
    else if (kind == ThemeCursorKind::SizeWE) { hx = sz / 2; hy = sz / 2; }

    GdkCursor* fallback = gdk_cursor_new_from_name(
        kind == ThemeCursorKind::Hand ? "pointer" : (kind == ThemeCursorKind::SizeWE ? "ew-resize" : "default"), nullptr);
    GdkCursor* cursor = texture ? gdk_cursor_new_from_texture(texture, hx, hy, fallback) : fallback;
    if (texture) g_object_unref(texture);
    if (fallback && cursor != fallback) g_object_unref(fallback);

    g_cursorCache[key] = cursor;
    return cursor;
}

std::string buildGtkDialogCss(const ThemeTokenPalette& pal) {
    const int rad = pal.style == ThemeSurfaceStyle::NeoBrutal ? 0 : pal.cornerRadius;
    const int bw = pal.style == ThemeSurfaceStyle::NeoBrutal ? 2 : 1;
    std::ostringstream css;
    css << "window.aurora-dialog, dialog.aurora-dialog, popover.aurora-popover contents {\n"
        << "  background-color: " << rgbaCss(pal.background, pal.style == ThemeSurfaceStyle::LiquidGlass ? 0.90 : 0.98) << ";\n"
        << "  color: " << hexCss(pal.text) << ";\n"
        << "  border: " << bw << "px solid " << hexCss(pal.border) << ";\n"
        << "  border-radius: " << rad << "px;\n"
        << "}\n"
        << "window.aurora-dialog label, dialog.aurora-dialog label { color: " << hexCss(pal.text) << "; }\n"
        << "window.aurora-dialog .dim-label { color: " << hexCss(pal.muted) << "; }\n"
        << "window.aurora-dialog entry, window.aurora-dialog spinbutton, window.aurora-dialog textview text {\n"
        << "  background-color: " << hexCss(pal.panel) << ";\n"
        << "  color: " << hexCss(pal.text) << ";\n"
        << "  border: " << bw << "px solid " << hexCss(pal.border) << ";\n"
        << "  border-radius: " << rad << "px;\n"
        << "  padding: 5px 8px;\n"
        << "}\n"
        << "window.aurora-dialog button, popover.aurora-popover modelbutton {\n"
        << "  background-color: " << hexCss(pal.panel) << ";\n"
        << "  color: " << hexCss(pal.text) << ";\n"
        << "  border: " << bw << "px solid " << hexCss(pal.border) << ";\n"
        << "  border-radius: " << rad << "px;\n"
        << "  padding: 6px 12px;\n"
        << "}\n"
        << "window.aurora-dialog button:hover, popover.aurora-popover modelbutton:hover {\n"
        << "  background-color: " << hexCss(pal.panelHover) << ";\n"
        << "  color: " << hexCss(pal.style == ThemeSurfaceStyle::NeoBrutal ? pal.activeText : pal.text) << ";\n"
        << "}\n"
        << "window.aurora-dialog button.suggested-action {\n"
        << "  background-color: " << hexCss(pal.accent) << ";\n"
        << "  color: #ffffff;\n"
        << "}\n"
        << "window.aurora-dialog button.destructive-action {\n"
        << "  background-color: " << hexCss(pal.danger) << ";\n"
        << "  color: #ffffff;\n"
        << "}\n"
        << "window.aurora-dialog scale trough {\n"
        << "  background-color: " << hexCss(pal.border) << ";\n"
        << "  min-height: 6px;\n"
        << "  border-radius: " << rad << "px;\n"
        << "}\n"
        << "window.aurora-dialog scale highlight {\n"
        << "  background-color: " << hexCss(pal.accent) << ";\n"
        << "}\n";
    return css.str();
}

}  // namespace aurora::linux_ui
