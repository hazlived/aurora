#include "theme.h"

namespace aurora {

const ThemePalette& getThemePalette(ThemeMode mode) {
    static const ThemePalette neoBrutalLight{
        RGB(242, 239, 233),  // #F2EFE9 concrete canvas
        RGB(255, 255, 255),  // #FFFFFF drawer/cards
        RGB(0, 0, 0),        // #000000 pitch-black video stage
        RGB(255, 255, 255),  // #FFFFFF button fill
        RGB(255, 210, 63),   // #FFD23F safety yellow hover
        RGB(0, 0, 0),        // #000000 3px border
        RGB(0, 0, 0),        // #000000 hard offset shadow
        RGB(0, 0, 0),        // #000000 ink
        RGB(64, 62, 58),     // muted ink
        RGB(59, 91, 255),    // #3B5BFF electric blue
        RGB(255, 210, 63),   // #FFD23F safety yellow
        RGB(198, 249, 31),   // #C6F91F acid lime
        RGB(255, 77, 77)     // #FF4D4D vermilion
    };
    static const ThemePalette neoBrutalDark{
        RGB(28, 28, 30),     // dark concrete
        RGB(38, 38, 42),     // drawer
        RGB(0, 0, 0),        // #000000 pitch-black video stage
        RGB(46, 46, 52),     // button fill
        RGB(255, 210, 63),   // #FFD23F safety yellow
        RGB(0, 0, 0),        // #000000 3px border
        RGB(0, 0, 0),        // #000000 hard offset shadow
        RGB(242, 239, 233),  // off-white text
        RGB(175, 172, 166),  // muted
        RGB(59, 91, 255),    // #3B5BFF electric blue
        RGB(255, 210, 63),   // #FFD23F safety yellow
        RGB(198, 249, 31),   // #C6F91F acid lime
        RGB(255, 77, 77)     // #FF4D4D vermilion
    };
    return mode == ThemeMode::Dark ? neoBrutalDark : neoBrutalLight;
}

void fillSolidRect(HDC dc, const RECT& r, COLORREF color) {
    if (r.right <= r.left || r.bottom <= r.top) return;
    HGDIOBJ dcBrush = GetStockObject(DC_BRUSH);
    SetDCBrushColor(dc, color);
    FillRect(dc, &r, static_cast<HBRUSH>(dcBrush));
}

void drawBrutalBox(HDC dc, const RECT& r, COLORREF fill, COLORREF border, int borderPx, COLORREF shadow, int shadowOffset) {
    if (r.right <= r.left || r.bottom <= r.top) return;
    if (shadowOffset > 0) {
        RECT sr{r.left + shadowOffset, r.top + shadowOffset, r.right + shadowOffset, r.bottom + shadowOffset};
        fillSolidRect(dc, sr, shadow);
    }
    fillSolidRect(dc, r, fill);
    if (borderPx > 0) {
        HGDIOBJ dcBrush = GetStockObject(DC_BRUSH);
        SetDCBrushColor(dc, border);
        auto b = static_cast<HBRUSH>(dcBrush);
        RECT top{r.left, r.top, r.right, r.top + borderPx};
        RECT bottom{r.left, r.bottom - borderPx, r.right, r.bottom};
        RECT left{r.left, r.top, r.left + borderPx, r.bottom};
        RECT right{r.right - borderPx, r.top, r.right, r.bottom};
        FillRect(dc, &top, b);
        FillRect(dc, &bottom, b);
        FillRect(dc, &left, b);
        FillRect(dc, &right, b);
    }
}

void drawBrutalButton(HDC dc, const RECT& r, const wchar_t* text, HFONT font,
                      COLORREF fill, COLORREF textColor, COLORREF border,
                      int borderPx, int shadowOffset, bool pressed, bool hovered) {
    const int shift = pressed ? (shadowOffset > 0 ? shadowOffset - 1 : 2) : 0;
    const int activeShadow = pressed ? 1 : shadowOffset;
    RECT btnRect{r.left + shift, r.top + shift, r.right + shift, r.bottom + shift};
    COLORREF actualFill = fill;
    COLORREF actualText = textColor;
    const bool isNeutralPanel = (fill == RGB(255, 255, 255)) || (fill == RGB(46, 46, 52));
    if (hovered && !pressed && isNeutralPanel) {
        actualFill = RGB(255, 210, 63);
        actualText = RGB(0, 0, 0);
    }
    drawBrutalBox(dc, btnRect, actualFill, border, borderPx, border, activeShadow);
    if (text && *text) {
        HGDIOBJ oldFont = font ? SelectObject(dc, font) : nullptr;
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, actualText);
        RECT tr = btnRect;
        DrawTextW(dc, text, -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        if (oldFont) SelectObject(dc, oldFont);
    }
}

}  // namespace aurora
