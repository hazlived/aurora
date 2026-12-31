#pragma once

#include "../settings/settings_store.h"
#include <windows.h>

namespace aurora {

struct ThemePalette {
    COLORREF background;   // Off-white concrete canvas (#F2EFE9)
    COLORREF sidebar;      // Drawer / panel surface (#FFFFFF / #EAE5DC)
    COLORREF surface;      // Pitch-black video stage (#000000)
    COLORREF panel;        // Card / button fill (#FFFFFF)
    COLORREF panelHover;   // Hover fill (#FFD23F)
    COLORREF border;       // 3px solid #000000
    COLORREF shadow;       // Hard offset shadow #000000
    COLORREF text;         // Primary ink (#000000)
    COLORREF muted;        // Secondary text (#3A3A3A)
    COLORREF accent;       // Electric Blue (#3B5BFF)
    COLORREF accentDeep;   // Safety Yellow (#FFD23F)
    COLORREF lime;         // Acid Lime (#C6F91F)
    COLORREF danger;       // Vermilion (#FF4D4D)
};

const ThemePalette& getThemePalette(ThemeMode mode);

// Sharp 0px-corner neo-brutalist primitives
void fillSolidRect(HDC dc, const RECT& r, COLORREF color);
void drawBrutalBox(HDC dc, const RECT& r, COLORREF fill, COLORREF border, int borderPx, COLORREF shadow, int shadowOffset);
void drawBrutalButton(HDC dc, const RECT& r, const wchar_t* text, HFONT font,
                      COLORREF fill, COLORREF textColor, COLORREF border,
                      int borderPx, int shadowOffset, bool pressed, bool hovered);

}  // namespace aurora
