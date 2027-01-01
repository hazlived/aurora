#pragma once

#include "../settings/settings_store.h"
#include <array>
#include <windows.h>

namespace aurora {

enum class ThemeSurfaceStyle {
    NeoBrutal = 0,
    Skeuomorphic = 1,
    LiquidGlass = 2,
    Studio = 3
};

enum class ThemeCursorKind {
    Arrow = 0,
    Hand = 1,
    SizeWE = 2
};

struct ThemePalette {
    COLORREF background;     // Main window canvas top/base
    COLORREF gradientBottom; // Canvas bottom tone for soft atmospheric themes
    COLORREF sidebar;        // Drawer / toolbar / container surface
    COLORREF surface;        // Video stage surface
    COLORREF panel;          // Card / button fill
    COLORREF panelHover;     // Hover fill
    COLORREF border;         // Frame / hairline border
    COLORREF shadow;         // Offset or ambient shadow tint
    COLORREF bevelLight;     // Inner top highlight / glass meniscus
    COLORREF bevelDark;      // Inner bottom bevel / glass caustic
    COLORREF text;           // Primary ink
    COLORREF muted;          // Secondary ink
    COLORREF activeText;     // Ink on accentDeep / lime active fills
    COLORREF accent;         // Primary accent (progress bar / open / slider)
    COLORREF accentDeep;     // Secondary accent (active tabs / playhead trim)
    COLORREF lime;           // Play / active confirmation accent
    COLORREF danger;         // Close / error / boost danger accent

    ThemeSurfaceStyle style = ThemeSurfaceStyle::NeoBrutal;
    bool darkMode = false;
    int cornerRadius = 0;    // 0px (Neo-Brutal), 5px (Skeuomorphic), 15px (Liquid Glass), 4px (Studio)
    int borderWidth = 3;     // Unscaled base border stroke
    int shadowSize = 6;      // Unscaled base shadow depth
};

const ThemePalette& getThemePalette(ThemeMode mode, bool darkMode = false);
const wchar_t* themeDisplayName(ThemeMode mode);
std::array<ThemeMode, 4> allThemeModes();

// Thread-local active render theme context so drawing primitives style boxes/buttons cleanly
void setActiveRenderTheme(ThemeMode mode, bool darkMode = false);
ThemeMode getActiveRenderTheme();
bool getActiveRenderDarkMode();

class ScopedRenderTheme {
public:
    explicit ScopedRenderTheme(ThemeMode mode, bool darkMode = false)
        : prevMode_(getActiveRenderTheme()), prevDark_(getActiveRenderDarkMode()) {
        setActiveRenderTheme(mode, darkMode);
    }
    ~ScopedRenderTheme() {
        setActiveRenderTheme(prevMode_, prevDark_);
    }
private:
    ThemeMode prevMode_;
    bool prevDark_;
};

// Cached high-speed surface & primitive drawing
void fillSolidRect(HDC dc, const RECT& r, COLORREF color);
void drawThemeCanvas(HDC dc, const RECT& r, const ThemePalette& pal, bool fastStretch = false);
void drawTranslucentPane(HDC dc, const RECT& r, COLORREF tint, int alpha0to255, COLORREF border,
                         int borderPx, COLORREF shadow, int shadowOffset);
void drawBrutalBox(HDC dc, const RECT& r, COLORREF fill, COLORREF border, int borderPx, COLORREF shadow, int shadowOffset);
void drawBrutalButton(HDC dc, const RECT& r, const wchar_t* text, HFONT font,
                      COLORREF fill, COLORREF textColor, COLORREF border,
                      int borderPx, int shadowOffset, bool pressed, bool hovered);

// Theme-matched DPI-aware cached custom cursors
HCURSOR getThemeCursor(ThemeMode mode, bool darkMode, UINT dpi, ThemeCursorKind kind);

}  // namespace aurora
