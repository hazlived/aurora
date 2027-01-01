#include "studio_skeuo.h"

#include <commctrl.h>
#include <dwmapi.h>
#include <uxtheme.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cwchar>

namespace aurora {
namespace {

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif

D2D1_COLOR_F rgbF(int r, int g, int b, float a = 1.0f) {
    return D2D1::ColorF(static_cast<float>(r) / 255.0f,
                        static_cast<float>(g) / 255.0f,
                        static_cast<float>(b) / 255.0f, a);
}

D2D1_COLOR_F mixC(const D2D1_COLOR_F& a, const D2D1_COLOR_F& b, float t) {
    const float u = std::clamp(t, 0.0f, 1.0f);
    return D2D1::ColorF(a.r + (b.r - a.r) * u,
                        a.g + (b.g - a.g) * u,
                        a.b + (b.b - a.b) * u,
                        a.a + (b.a - a.a) * u);
}

void fillVerticalGrad(ID2D1DCRenderTarget* rt, const D2D1_ROUNDED_RECT& rr,
                      const D2D1_COLOR_F& topCol, const D2D1_COLOR_F& botCol) {
    if (std::abs(topCol.r - botCol.r) < 0.002f &&
        std::abs(topCol.g - botCol.g) < 0.002f &&
        std::abs(topCol.b - botCol.b) < 0.002f &&
        std::abs(topCol.a - botCol.a) < 0.002f) {
        ID2D1SolidColorBrush* br = nullptr;
        if (SUCCEEDED(rt->CreateSolidColorBrush(topCol, &br))) {
            rt->FillRoundedRectangle(rr, br);
            br->Release();
        }
        return;
    }
    D2D1_GRADIENT_STOP stops[2]{{0.0f, topCol}, {1.0f, botCol}};
    ID2D1GradientStopCollection* sc = nullptr;
    ID2D1LinearGradientBrush* lg = nullptr;
    if (SUCCEEDED(rt->CreateGradientStopCollection(stops, 2, &sc))) {
        if (SUCCEEDED(rt->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties({rr.rect.left, rr.rect.top}, {rr.rect.left, rr.rect.bottom}), sc, &lg))) {
            rt->FillRoundedRectangle(rr, lg);
            lg->Release();
        }
        sc->Release();
    }
}

struct SsDlgState {
    ThemeMode mode = ThemeMode::Skeuomorphic;
    bool darkMode = false;
    HBRUSH bgBrush{};
    HBRUSH panelBrush{};
    HBRUSH editBrush{};
};

LRESULT CALLBACK ssButtonSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR uId, DWORD_PTR dwRefData) {
    const ThemeMode mode = static_cast<ThemeMode>(dwRefData & 0xFF);
    const bool darkMode = ((dwRefData >> 8) & 1) != 0;
    if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(hwnd, ssButtonSubclassProc, uId);
        return DefSubclassProc(hwnd, msg, wParam, lParam);
    }
    if (msg == WM_PAINT) {
        const LONG_PTR type = GetWindowLongPtrW(hwnd, GWL_STYLE) & BS_TYPEMASK;
        if (type == BS_PUSHBUTTON || type == BS_DEFPUSHBUTTON) {
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(hwnd, &ps);
            RECT cr{};
            GetClientRect(hwnd, &cr);
            POINT pt{};
            GetCursorPos(&pt);
            RECT wr{};
            GetWindowRect(hwnd, &wr);
            const bool hovered = IsWindowEnabled(hwnd) && PtInRect(&wr, pt) != FALSE;
            const bool pressed = (SendMessageW(hwnd, BM_GETSTATE, 0, 0) & BST_PUSHED) != 0;
            const bool isDef = (type == BS_DEFPUSHBUTTON);

            wchar_t txt[128]{};
            GetWindowTextW(hwnd, txt, static_cast<int>(std::size(txt)));

            const auto& tok = getStudioSkeuoTokens(mode, darkMode);
            const COLORREF backRgb = RGB(
                static_cast<int>(tok.panelBot.r * 255.0f),
                static_cast<int>(tok.panelBot.g * 255.0f),
                static_cast<int>(tok.panelBot.b * 255.0f));
            HBRUSH bg = CreateSolidBrush(backRgb);
            FillRect(dc, &cr, bg);
            DeleteObject(bg);

            static thread_local GlassRenderer btnR;
            const UINT dpi = GetDpiForWindow(hwnd);
            const float sc = static_cast<float>(dpi > 0 ? dpi : 96) / 96.0f;
            if (btnR.beginDraw(dc, cr, sc)) {
                drawStudioSkeuoButton(btnR, cr, txt, GlassIcon::None, mode, darkMode,
                                      hovered ? 1.0f : 0.0f, pressed, isDef, sc, isDef, false, false);
                btnR.endDraw();
            }
            EndPaint(hwnd, &ps);
            return 0;
        }
    }
    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

LRESULT CALLBACK ssDialogSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR uId, DWORD_PTR dwRefData) {
    auto* st = reinterpret_cast<SsDlgState*>(dwRefData);
    switch (msg) {
    case WM_NCDESTROY:
        if (st) {
            if (st->bgBrush) DeleteObject(st->bgBrush);
            if (st->panelBrush) DeleteObject(st->panelBrush);
            if (st->editBrush) DeleteObject(st->editBrush);
            delete st;
        }
        RemoveWindowSubclass(hwnd, ssDialogSubclassProc, uId);
        break;
    case WM_ERASEBKGND:
        if (st) {
            HDC dc = reinterpret_cast<HDC>(wParam);
            RECT r{};
            GetClientRect(hwnd, &r);
            const UINT dpi = GetDpiForWindow(hwnd);
            const float sc = static_cast<float>(dpi > 0 ? dpi : 96) / 96.0f;
            static thread_local GlassRenderer dlgR;
            if (dlgR.beginDraw(dc, r, sc)) {
                drawStudioSkeuoBackdrop(dlgR, r, st->mode, st->darkMode);
                RECT inner{r.left + 8, r.top + 8, r.right - 8, r.bottom - 8};
                if (inner.right > inner.left && inner.bottom > inner.top) {
                    drawStudioSkeuoPanel(dlgR, inner, st->mode, st->darkMode, false, 6.0f * sc);
                }
                dlgR.endDraw();
                return 1;
            }
        }
        break;
    case WM_CTLCOLORDLG:
        if (st && st->bgBrush) return reinterpret_cast<LRESULT>(st->bgBrush);
        break;
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN:
        if (st) {
            HDC dc = reinterpret_cast<HDC>(wParam);
            const auto& tok = getStudioSkeuoTokens(st->mode, st->darkMode);
            SetBkMode(dc, TRANSPARENT);
            SetBkColor(dc, RGB(static_cast<int>(tok.panelBot.r * 255), static_cast<int>(tok.panelBot.g * 255), static_cast<int>(tok.panelBot.b * 255)));
            SetTextColor(dc, RGB(static_cast<int>(tok.textPrimary.r * 255), static_cast<int>(tok.textPrimary.g * 255), static_cast<int>(tok.textPrimary.b * 255)));
            return reinterpret_cast<LRESULT>(st->panelBrush);
        }
        break;
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX:
        if (st) {
            HDC dc = reinterpret_cast<HDC>(wParam);
            const auto& tok = getStudioSkeuoTokens(st->mode, st->darkMode);
            const COLORREF eb = st->darkMode
                ? (st->mode == ThemeMode::Skeuomorphic ? RGB(20, 22, 27) : RGB(24, 26, 32))
                : RGB(255, 255, 255);
            SetBkMode(dc, OPAQUE);
            SetBkColor(dc, eb);
            SetTextColor(dc, RGB(static_cast<int>(tok.textPrimary.r * 255), static_cast<int>(tok.textPrimary.g * 255), static_cast<int>(tok.textPrimary.b * 255)));
            return reinterpret_cast<LRESULT>(st->editBrush);
        }
        break;
    }
    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

}  // namespace

const StudioSkeuoTokens& getStudioSkeuoTokens(ThemeMode mode, bool darkMode) {
    // 1. Restrained Skeuomorphic Light: Brushed aluminium and warm studio surfaces
    static const StudioSkeuoTokens skeuoLight{
        true, false,
        rgbF(229, 231, 235), rgbF(216, 220, 226),  // canvas top/bot (warm silver aluminium)
        rgbF(239, 241, 244), rgbF(227, 230, 235),  // panel console faceplates
        rgbF(234, 236, 240),                       // secondary surface (sidebar tray)
        rgbF(208, 213, 221),                       // recessed slider/dial well
        rgbF(0, 0, 0, 0.16f),                      // top inner well shadow
        rgbF(255, 255, 255, 0.78f),                // bottom inner catchlight rim
        rgbF(249, 250, 252), rgbF(226, 230, 236),  // raised machined keycap
        rgbF(254, 254, 255), rgbF(234, 237, 242),  // hover keycap
        rgbF(212, 217, 225), rgbF(232, 235, 240),  // depressed keycap
        rgbF(132, 140, 152, 0.55f),                // machined outer border
        rgbF(158, 166, 178, 0.35f),                // hairline divider
        rgbF(255, 255, 255, 0.88f),                // crisp upper specular bevel
        rgbF(24, 32, 44, 0.16f),                   // soft tactile bottom shadow
        rgbF(27, 31, 38), rgbF(90, 98, 112), rgbF(130, 138, 150),
        rgbF(46, 94, 168), rgbF(58, 110, 188),     // restrained studio steel blue accent
        rgbF(218, 224, 234),                       // tactile active selection
        rgbF(46, 138, 92),                         // subtle studio green LED
        rgbF(192, 108, 36),                        // warm studio amber LED
        6.0f, 5.0f, 2.0f, 165
    };

    // 2. Restrained Skeuomorphic Dark: Graphite and professional studio hardware
    static const StudioSkeuoTokens skeuoDark{
        true, true,
        rgbF(27, 29, 34), rgbF(21, 23, 27),        // deep graphite layered background
        rgbF(36, 39, 46), rgbF(30, 32, 38),        // hardware console panels
        rgbF(32, 35, 41),                          // sidebar console plate
        rgbF(18, 20, 25),                          // recessed track/knob well
        rgbF(0, 0, 0, 0.55f),
        rgbF(255, 255, 255, 0.08f),
        rgbF(50, 54, 64), rgbF(38, 41, 50),        // raised graphite button
        rgbF(58, 63, 75), rgbF(44, 48, 59),        // hover graphite button
        rgbF(26, 28, 35), rgbF(38, 42, 50),        // depressed physical state
        rgbF(10, 12, 16, 0.90f),
        rgbF(255, 255, 255, 0.07f),
        rgbF(255, 255, 255, 0.12f),
        rgbF(0, 0, 0, 0.44f),
        rgbF(232, 236, 242), rgbF(150, 158, 170), rgbF(104, 112, 124),
        rgbF(75, 131, 214), rgbF(94, 148, 230),    // restrained cobalt studio highlight
        rgbF(46, 52, 64),
        rgbF(62, 168, 109),                        // subtle emerald hardware LED
        rgbF(217, 132, 43),                        // subtle amber hardware LED
        6.0f, 5.0f, 2.0f, 165
    };

    // 3. Minimal Studio Light: Clean neutral off-white studio workspace
    static const StudioSkeuoTokens studioLight{
        false, false,
        rgbF(244, 245, 247), rgbF(244, 245, 247),  // warm neutral off-white (#F4F5F7)
        rgbF(255, 255, 255), rgbF(255, 255, 255),  // primary surface
        rgbF(249, 250, 251),                       // secondary surface (sidebar)
        rgbF(224, 228, 235),                       // thin track
        rgbF(0, 0, 0, 0.0f),
        rgbF(0, 0, 0, 0.0f),
        rgbF(246, 247, 249), rgbF(246, 247, 249),
        rgbF(235, 237, 241), rgbF(235, 237, 241),
        rgbF(224, 227, 233), rgbF(224, 227, 233),
        rgbF(225, 228, 234),                       // fine 1px border (#E1E4EA)
        rgbF(236, 238, 242),
        rgbF(255, 255, 255, 0.0f),
        rgbF(0, 0, 0, 0.04f),                      // almost imperceptible elevation
        rgbF(24, 26, 31), rgbF(94, 100, 114), rgbF(143, 150, 163),
        rgbF(37, 99, 235), rgbF(29, 78, 216),      // single precision cobalt accent (#2563EB)
        rgbF(237, 242, 253),                       // clean selected row fill
        rgbF(37, 99, 235),
        rgbF(220, 38, 38),
        5.0f, 4.0f, 0.0f, 150
    };

    // 4. Minimal Studio Dark: Professional deep charcoal & graphite editing workspace
    static const StudioSkeuoTokens studioDark{
        false, true,
        rgbF(22, 23, 27), rgbF(22, 23, 27),        // deep neutral charcoal (#16171B, never pure black)
        rgbF(29, 31, 37), rgbF(29, 31, 37),        // primary surface (#1D1F25)
        rgbF(26, 27, 32),                          // secondary surface (#1A1B20)
        rgbF(46, 50, 61),                          // thin track
        rgbF(0, 0, 0, 0.0f),
        rgbF(0, 0, 0, 0.0f),
        rgbF(34, 37, 45), rgbF(34, 37, 45),
        rgbF(42, 46, 56), rgbF(42, 46, 56),
        rgbF(50, 55, 67), rgbF(50, 55, 67),
        rgbF(44, 47, 56),                          // fine 1px hairline (#2C2F38)
        rgbF(36, 39, 48),
        rgbF(255, 255, 255, 0.0f),
        rgbF(0, 0, 0, 0.14f),
        rgbF(236, 238, 242), rgbF(155, 162, 174), rgbF(101, 108, 120),
        rgbF(76, 130, 247), rgbF(96, 145, 250),    // single precision studio blue (#4C82F7)
        rgbF(35, 42, 58),                          // clean selected fill
        rgbF(76, 130, 247),
        rgbF(239, 68, 68),
        5.0f, 4.0f, 0.0f, 150
    };

    if (mode == ThemeMode::Skeuomorphic) return darkMode ? skeuoDark : skeuoLight;
    return darkMode ? studioDark : studioLight;
}

void drawStudioSkeuoBackdrop(GlassRenderer& g, const RECT& r, ThemeMode mode, bool darkMode) {
    auto* rt = g.rt();
    if (!rt || r.right <= r.left || r.bottom <= r.top) return;
    const auto& tok = getStudioSkeuoTokens(mode, darkMode);
    const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(
        D2D1::RectF(static_cast<float>(r.left), static_cast<float>(r.top),
                    static_cast<float>(r.right), static_cast<float>(r.bottom)),
        0.0f, 0.0f);
    fillVerticalGrad(rt, rr, tok.canvasTop, tok.canvasBot);

    if (tok.isSkeuomorphic) {
        // Ultra-subtle precision brushed-metal tonal lines (kept sparse and delicate so backdrop never distracts)
        ID2D1SolidColorBrush* br = nullptr;
        if (SUCCEEDED(rt->CreateSolidColorBrush(
                darkMode ? D2D1::ColorF(1, 1, 1, 0.015f) : D2D1::ColorF(1, 1, 1, 0.12f), &br))) {
            for (int y = r.top; y < r.bottom; y += 4) {
                rt->DrawLine({static_cast<float>(r.left), static_cast<float>(y)},
                             {static_cast<float>(r.right), static_cast<float>(y)}, br, 1.0f);
            }
            br->Release();
        }
    }
}

void drawStudioSkeuoPanel(GlassRenderer& g, const RECT& r, ThemeMode mode, bool darkMode,
                          bool recessed, float radiusOverride) {
    auto* rt = g.rt();
    if (!rt || r.right <= r.left || r.bottom <= r.top) return;
    const auto& tok = getStudioSkeuoTokens(mode, darkMode);
    const float rad = (radiusOverride >= 0.0f) ? radiusOverride : tok.cornerRadiusPanel;
    const D2D1_RECT_F rf{static_cast<float>(r.left), static_cast<float>(r.top),
                         static_cast<float>(r.right), static_cast<float>(r.bottom)};
    const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(rf, rad, rad);

    ID2D1SolidColorBrush* br = nullptr;
    if (FAILED(rt->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 1), &br))) return;

    if (tok.isSkeuomorphic) {
        if (!recessed && tok.bottomShadow.a > 0.01f) {
            br->SetColor(tok.bottomShadow);
            rt->FillRoundedRectangle(D2D1::RoundedRect(
                {rf.left, rf.top + 1.5f, rf.right, rf.bottom + 2.5f}, rad, rad), br);
        }
        if (recessed) {
            br->SetColor(tok.wellFill);
            rt->FillRoundedRectangle(rr, br);
            // Recessed inner top shadow + bottom lip catchlight
            br->SetColor(tok.wellInnerShadow);
            rt->DrawLine({rf.left + rad, rf.top + 1.0f}, {rf.right - rad, rf.top + 1.0f}, br, 1.0f);
            br->SetColor(tok.wellBottomRim);
            rt->DrawLine({rf.left + rad, rf.bottom - 0.5f}, {rf.right - rad, rf.bottom - 0.5f}, br, 1.0f);
        } else {
            fillVerticalGrad(rt, rr, tok.panelTop, tok.panelBot);
            br->SetColor(tok.topHighlight);
            rt->DrawLine({rf.left + rad, rf.top + 1.2f}, {rf.right - rad, rf.top + 1.2f}, br, 1.0f);
        }
        br->SetColor(tok.border);
        rt->DrawRoundedRectangle(D2D1::RoundedRect(
            {rf.left + 0.5f, rf.top + 0.5f, rf.right - 0.5f, rf.bottom - 0.5f},
            (std::max)(0.0f, rad - 0.5f), (std::max)(0.0f, rad - 0.5f)), br, 1.0f);
    } else {
        // Minimal Studio: crisp neutral container with 1px hairline and imperceptible elevation
        if (!recessed && tok.bottomShadow.a > 0.005f) {
            br->SetColor(tok.bottomShadow);
            rt->FillRoundedRectangle(D2D1::RoundedRect(
                {rf.left, rf.top + 1.0f, rf.right, rf.bottom + 1.5f}, rad, rad), br);
        }
        br->SetColor(recessed ? tok.secondarySurface : tok.panelTop);
        rt->FillRoundedRectangle(rr, br);
        br->SetColor(tok.border);
        rt->DrawRoundedRectangle(D2D1::RoundedRect(
            {rf.left + 0.5f, rf.top + 0.5f, rf.right - 0.5f, rf.bottom - 0.5f},
            (std::max)(0.0f, rad - 0.5f), (std::max)(0.0f, rad - 0.5f)), br, 1.0f);
    }
    br->Release();
}

void drawStudioSkeuoButton(GlassRenderer& g, const RECT& r, const wchar_t* label, GlassIcon icon,
                           ThemeMode mode, bool darkMode, float hoverAmt, bool pressed,
                           bool selected, float dpiScale, bool primaryAccent,
                           bool dangerAccent, bool silentRest, float radiusOverride) {
    auto* rt = g.rt();
    if (!rt || r.right <= r.left || r.bottom <= r.top) return;
    const auto& tok = getStudioSkeuoTokens(mode, darkMode);
    const float rad = (radiusOverride >= 0.0f) ? radiusOverride : tok.cornerRadiusButton;

    ID2D1SolidColorBrush* br = nullptr;
    if (FAILED(rt->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 1), &br))) return;

    RECT drawR = r;
    if (tok.isSkeuomorphic && pressed) {
        drawR.top += static_cast<LONG>(std::lround(1.0f * dpiScale));
        drawR.bottom += static_cast<LONG>(std::lround(1.0f * dpiScale));
    }
    const D2D1_RECT_F rf{static_cast<float>(drawR.left), static_cast<float>(drawR.top),
                         static_cast<float>(drawR.right), static_cast<float>(drawR.bottom)};
    const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(rf, rad, rad);

    D2D1_COLOR_F fg = tok.textPrimary;

    if (tok.isSkeuomorphic) {
        const bool drawChrome = !silentRest || hoverAmt > 0.02f || pressed || selected || primaryAccent || dangerAccent;
        if (drawChrome) {
            if (!pressed && !silentRest) {
                br->SetColor(tok.bottomShadow);
                rt->FillRoundedRectangle(D2D1::RoundedRect(
                    {rf.left, rf.top + 1.2f * dpiScale, rf.right, rf.bottom + 2.0f * dpiScale}, rad, rad), br);
            }
            D2D1_COLOR_F tCol = mixC(tok.btnTop, tok.btnHoverTop, hoverAmt);
            D2D1_COLOR_F bCol = mixC(tok.btnBot, tok.btnHoverBot, hoverAmt);
            if (pressed) {
                tCol = tok.btnPressedTop;
                bCol = tok.btnPressedBot;
            } else if (primaryAccent) {
                tCol = mixC(tCol, tok.accentHover, 0.85f);
                bCol = mixC(bCol, tok.accent, 0.90f);
                fg = D2D1::ColorF(0.98f, 0.99f, 1.0f, 0.98f);
            } else if (selected) {
                tCol = mixC(tCol, tok.selectedFill, 0.55f);
                bCol = mixC(bCol, tok.selectedFill, 0.45f);
            }
            fillVerticalGrad(rt, rr, tCol, bCol);

            // Top specular highlight bevel (flips to inner shadow when physically depressed)
            br->SetColor(pressed ? tok.wellInnerShadow : (primaryAccent ? D2D1::ColorF(1, 1, 1, 0.28f) : tok.topHighlight));
            rt->DrawLine({rf.left + rad * 0.7f, rf.top + 1.2f}, {rf.right - rad * 0.7f, rf.top + 1.2f}, br, 1.0f);

            br->SetColor(primaryAccent ? mixC(tok.accent, D2D1::ColorF(0, 0, 0, 1), 0.25f) : tok.border);
            rt->DrawRoundedRectangle(D2D1::RoundedRect(
                {rf.left + 0.5f, rf.top + 0.5f, rf.right - 0.5f, rf.bottom - 0.5f},
                (std::max)(0.0f, rad - 0.5f), (std::max)(0.0f, rad - 0.5f)), br, 1.0f);

            // Subtle physical hardware LED status dot on active toggle buttons
            if (selected && !primaryAccent) {
                br->SetColor(dangerAccent ? tok.ledAlert : tok.ledActive);
                const float ledR = 2.1f * dpiScale;
                rt->FillEllipse(D2D1::Ellipse({rf.right - 5.5f * dpiScale, rf.top + 5.5f * dpiScale}, ledR, ledR), br);
            }
        }
    } else {
        // Minimal Studio: flat clean buttons, transparent/minimal rest, subtle hover, single accent when primary/selected
        const bool drawBg = !silentRest || hoverAmt > 0.02f || pressed || selected || primaryAccent || dangerAccent;
        if (drawBg) {
            D2D1_COLOR_F fill = mixC(tok.btnTop, tok.btnHoverTop, hoverAmt);
            if (silentRest && hoverAmt > 0.01f) {
                fill = tok.btnHoverTop;
                fill.a = hoverAmt;
            }
            if (pressed) fill = tok.btnPressedTop;
            if (dangerAccent) {
                fill = D2D1::ColorF(0.86f, 0.22f, 0.22f, 0.16f);
                fg = tok.ledAlert;
            } else if (primaryAccent) {
                fill = hoverAmt > 0.2f ? tok.accentHover : tok.accent;
                fg = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.98f);
            } else if (selected) {
                fill = tok.selectedFill;
                fg = tok.accent;
            }
            br->SetColor(fill);
            rt->FillRoundedRectangle(rr, br);

            if (!silentRest || selected) {
                br->SetColor(selected && !primaryAccent ? mixC(tok.accent, tok.border, 0.55f) : tok.border);
                rt->DrawRoundedRectangle(D2D1::RoundedRect(
                    {rf.left + 0.5f, rf.top + 0.5f, rf.right - 0.5f, rf.bottom - 0.5f},
                    (std::max)(0.0f, rad - 0.5f), (std::max)(0.0f, rad - 0.5f)), br, 1.0f);
            }
        }
    }
    br->Release();

    const bool hasText = (label && *label);
    const bool hasIcon = (icon != GlassIcon::None);
    if (hasIcon && hasText) {
        const float iconBox = std::clamp(static_cast<float>(drawR.bottom - drawR.top) * 0.58f, 11.0f * dpiScale, 16.0f * dpiScale);
        RECT iconR{drawR.left + static_cast<LONG>(7.0f * dpiScale),
                   (drawR.top + drawR.bottom - static_cast<LONG>(iconBox)) / 2,
                   drawR.left + static_cast<LONG>(7.0f * dpiScale + iconBox),
                   (drawR.top + drawR.bottom + static_cast<LONG>(iconBox)) / 2};
        RECT textR{iconR.right + static_cast<LONG>(4.0f * dpiScale), drawR.top, drawR.right - static_cast<LONG>(6.0f * dpiScale), drawR.bottom};
        g.drawIcon(iconR, icon, fg, dpiScale);
        g.drawText(textR, label, GlassTextRole::Button, fg, DWRITE_TEXT_ALIGNMENT_LEADING);
    } else if (hasIcon) {
        g.drawIcon(drawR, icon, fg, dpiScale);
    } else if (hasText) {
        g.drawText(drawR, label, GlassTextRole::Button, fg, DWRITE_TEXT_ALIGNMENT_CENTER);
    }
}

void drawStudioSkeuoSeekbar(GlassRenderer& g, const RECT& trackRect, double progress01, double hoverAnim,
                            double hoverRatio, bool showHoverTick, bool abActive,
                            double aRatio, double bRatio, ThemeMode mode, bool darkMode, float dpiScale) {
    auto* rt = g.rt();
    if (!rt || trackRect.right <= trackRect.left || trackRect.bottom <= trackRect.top) return;
    const auto& tok = getStudioSkeuoTokens(mode, darkMode);

    const float cy = (trackRect.top + trackRect.bottom) * 0.5f;
    const float left = static_cast<float>(trackRect.left);
    const float right = static_cast<float>(trackRect.right);
    const float span = (std::max)(1.0f, right - left);
    const float halfH = tok.isSkeuomorphic
        ? (2.4f + 1.1f * static_cast<float>(hoverAnim)) * dpiScale
        : (1.6f + 1.0f * static_cast<float>(hoverAnim)) * dpiScale;

    ID2D1SolidColorBrush* br = nullptr;
    if (FAILED(rt->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 1), &br))) return;

    const D2D1_ROUNDED_RECT groove = D2D1::RoundedRect(
        D2D1::RectF(left, cy - halfH, right, cy + halfH), halfH, halfH);
    br->SetColor(tok.wellFill);
    rt->FillRoundedRectangle(groove, br);

    if (tok.isSkeuomorphic) {
        br->SetColor(tok.wellInnerShadow);
        rt->DrawLine({left + halfH, cy - halfH + 0.5f}, {right - halfH, cy - halfH + 0.5f}, br, 1.0f);
        br->SetColor(tok.wellBottomRim);
        rt->DrawLine({left + halfH, cy + halfH + 0.5f}, {right - halfH, cy + halfH + 0.5f}, br, 1.0f);
    }

    if (abActive) {
        const float ax = left + span * static_cast<float>(std::clamp(aRatio, 0.0, 1.0));
        const float bx = left + span * static_cast<float>(std::clamp(bRatio, 0.0, 1.0));
        br->SetColor(D2D1::ColorF(tok.accent.r, tok.accent.g, tok.accent.b, 0.28f));
        rt->FillRoundedRectangle(D2D1::RoundedRect(
            {(std::min)(ax, bx), cy - halfH, (std::max)(ax + 3.0f, bx), cy + halfH}, halfH, halfH), br);
    }

    if (showHoverTick) {
        const float hx = left + span * static_cast<float>(std::clamp(hoverRatio, 0.0, 1.0));
        if (hx > left + 1.0f) {
            br->SetColor(D2D1::ColorF(tok.textPrimary.r, tok.textPrimary.g, tok.textPrimary.b, 0.14f));
            rt->FillRoundedRectangle(D2D1::RoundedRect({left, cy - halfH, hx, cy + halfH}, halfH, halfH), br);
        }
    }

    const float fillX = left + span * static_cast<float>(std::clamp(progress01, 0.0, 1.0));
    if (fillX > left + 1.0f) {
        br->SetColor(tok.accent);
        rt->FillRoundedRectangle(D2D1::RoundedRect({left, cy - halfH, fillX, cy + halfH}, halfH, halfH), br);
    }

    // Thumb: precision machined rectangular/chamfered fader cap (Skeuomorphic) or clean small dot (Studio)
    if (tok.isSkeuomorphic) {
        const float tw = 5.5f * dpiScale;
        const float th = (7.2f + 1.2f * static_cast<float>(hoverAnim)) * dpiScale;
        const float tx = std::clamp(fillX, left + tw, right - tw);
        const D2D1_RECT_F tr{tx - tw, cy - th, tx + tw, cy + th};
        br->SetColor(tok.bottomShadow);
        rt->FillRoundedRectangle(D2D1::RoundedRect({tr.left, tr.top + 1.0f, tr.right, tr.bottom + 2.0f}, 3.0f, 3.0f), br);
        fillVerticalGrad(rt, D2D1::RoundedRect(tr, 3.0f * dpiScale, 3.0f * dpiScale), tok.btnTop, tok.btnBot);
        br->SetColor(tok.border);
        rt->DrawRoundedRectangle(D2D1::RoundedRect(tr, 3.0f * dpiScale, 3.0f * dpiScale), br, 1.0f);
        // Center tactile knurl grip line
        br->SetColor(tok.textTertiary);
        rt->DrawLine({tx, cy - th * 0.45f}, {tx, cy + th * 0.45f}, br, 1.2f * dpiScale);
    } else {
        const float rThumb = (4.0f + 1.8f * static_cast<float>(hoverAnim)) * dpiScale;
        const float tx = std::clamp(fillX, left + rThumb, right - rThumb);
        br->SetColor(tok.accent);
        rt->FillEllipse(D2D1::Ellipse({tx, cy}, rThumb, rThumb), br);
        br->SetColor(tok.panelTop);
        rt->DrawEllipse(D2D1::Ellipse({tx, cy}, rThumb, rThumb), br, 1.2f * dpiScale);
    }
    br->Release();
}

void drawStudioSkeuoVolume(GlassRenderer& g, const RECT& areaRect, int volume, bool boost, bool muted,
                           ThemeMode mode, bool darkMode, float dpiScale) {
    auto* rt = g.rt();
    if (!rt || areaRect.right <= areaRect.left || areaRect.bottom <= areaRect.top) return;
    const auto& tok = getStudioSkeuoTokens(mode, darkMode);

    const int maxVol = boost ? 200 : 100;
    const float ratio = muted ? 0.0f : std::clamp(static_cast<float>(volume) / static_cast<float>(maxVol), 0.0f, 1.0f);

    if (!tok.isSkeuomorphic) {
        // Minimal Studio: crisp thin horizontal volume slider
        const float cy = (areaRect.top + areaRect.bottom) * 0.5f;
        const float left = static_cast<float>(areaRect.left);
        const float right = static_cast<float>(areaRect.right);
        const float span = (std::max)(1.0f, right - left);
        const float halfH = 1.6f * dpiScale;
        ID2D1SolidColorBrush* br = nullptr;
        if (FAILED(rt->CreateSolidColorBrush(tok.wellFill, &br))) return;
        rt->FillRoundedRectangle(D2D1::RoundedRect({left, cy - halfH, right, cy + halfH}, halfH, halfH), br);
        const float fillX = left + span * ratio;
        if (fillX > left + 1.0f) {
            br->SetColor(boost && volume > 100 ? tok.ledAlert : tok.accent);
            rt->FillRoundedRectangle(D2D1::RoundedRect({left, cy - halfH, fillX, cy + halfH}, halfH, halfH), br);
        }
        const float tr = 3.8f * dpiScale;
        const float tx = std::clamp(fillX, left + tr, right - tr);
        br->SetColor(tok.textPrimary);
        rt->FillEllipse(D2D1::Ellipse({tx, cy}, tr, tr), br);
        br->Release();
        return;
    }

    // Restrained Skeuomorphic: Precision Rotary Hardware Volume Dial + calibrated LED arc ticks + level readout
    const float cy = (areaRect.top + areaRect.bottom) * 0.5f;
    const float availH = static_cast<float>(areaRect.bottom - areaRect.top);
    const float knobR = std::clamp(availH * 0.44f, 11.0f * dpiScale, 15.0f * dpiScale);
    const float cx = static_cast<float>(areaRect.left) + knobR + 6.0f * dpiScale;

    ID2D1SolidColorBrush* br = nullptr;
    if (FAILED(rt->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 1), &br))) return;

    // 1. Recessed circular dial bezel well
    br->SetColor(tok.wellFill);
    rt->FillEllipse(D2D1::Ellipse({cx, cy}, knobR + 3.0f * dpiScale, knobR + 3.0f * dpiScale), br);
    br->SetColor(tok.bottomShadow);
    rt->FillEllipse(D2D1::Ellipse({cx, cy + 1.8f * dpiScale}, knobR, knobR), br);

    // 2. Machined metallic rotary dial cap
    const D2D1_ROUNDED_RECT knobRect = D2D1::RoundedRect(
        {cx - knobR, cy - knobR, cx + knobR, cy + knobR}, knobR, knobR);
    fillVerticalGrad(rt, knobRect, tok.btnTop, tok.btnBot);
    br->SetColor(tok.border);
    rt->DrawEllipse(D2D1::Ellipse({cx, cy}, knobR, knobR), br, 1.0f * dpiScale);
    br->SetColor(tok.topHighlight);
    rt->DrawEllipse(D2D1::Ellipse({cx, cy}, knobR - 1.2f * dpiScale, knobR - 1.2f * dpiScale), br, 0.8f * dpiScale);

    // 3. Graduated 11-dot arc scale around the rotary dial (-135 deg .. +135 deg)
    constexpr double Pi = 3.141592653589793;
    const float startDeg = 135.0f;  // 7:30 o'clock in screen coords (0 deg = 3 o'clock, CW+)
    const int tickCount = 11;
    const float tickR = knobR + 3.6f * dpiScale;
    for (int i = 0; i < tickCount; ++i) {
        const float frac = static_cast<float>(i) / static_cast<float>(tickCount - 1);
        const double ang = (startDeg + frac * 270.0) * (Pi / 180.0);
        const float tx = cx + static_cast<float>(std::cos(ang)) * tickR;
        const float ty = cy + static_cast<float>(std::sin(ang)) * tickR;
        const bool lit = !muted && (frac <= ratio + 0.03f) && (ratio > 0.01f);
        br->SetColor(lit ? (boost && volume > 100 && i >= 6 ? tok.ledAlert : tok.accent) : tok.textTertiary);
        rt->FillEllipse(D2D1::Ellipse({tx, ty}, 1.25f * dpiScale, 1.25f * dpiScale), br);
    }

    // 4. Engraved machined pointer line on dial face
    const double pointerAng = (startDeg + ratio * 270.0) * (Pi / 180.0);
    const float px0 = cx + static_cast<float>(std::cos(pointerAng)) * (knobR * 0.28f);
    const float py0 = cy + static_cast<float>(std::sin(pointerAng)) * (knobR * 0.28f);
    const float px1 = cx + static_cast<float>(std::cos(pointerAng)) * (knobR * 0.78f);
    const float py1 = cy + static_cast<float>(std::sin(pointerAng)) * (knobR * 0.78f);
    br->SetColor(muted ? tok.textTertiary : tok.accent);
    rt->DrawLine({px0, py0}, {px1, py1}, br, 2.0f * dpiScale);
    br->Release();

    // 5. Recessed precision dB/level window right of dial when space allows
    const int labelLeft = static_cast<int>(cx + knobR + 7.0f * dpiScale);
    if (areaRect.right - labelLeft >= static_cast<int>(28.0f * dpiScale)) {
        RECT readR{labelLeft, areaRect.top + static_cast<LONG>(3.0f * dpiScale),
                   areaRect.right, areaRect.bottom - static_cast<LONG>(3.0f * dpiScale)};
        drawStudioSkeuoPanel(g, readR, mode, darkMode, true, 4.0f * dpiScale);
        wchar_t buf[16]{};
        if (muted) std::swprintf(buf, std::size(buf), L"MUTE");
        else std::swprintf(buf, std::size(buf), L"%d%%", volume);
        g.drawText(readR, buf, GlassTextRole::SmallMono, muted ? tok.textTertiary : tok.textPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);
    }
}

void drawStudioSkeuoDivider(GlassRenderer& g, const RECT& r, ThemeMode mode, bool darkMode) {
    auto* rt = g.rt();
    if (!rt) return;
    const auto& tok = getStudioSkeuoTokens(mode, darkMode);
    ID2D1SolidColorBrush* br = nullptr;
    if (SUCCEEDED(rt->CreateSolidColorBrush(tok.subtleBorder, &br))) {
        const float y = (r.top + r.bottom) * 0.5f;
        rt->DrawLine({static_cast<float>(r.left), y}, {static_cast<float>(r.right), y}, br, 1.0f);
        br->Release();
    }
}

void applyStudioSkeuoDialogTheme(HWND dlg, ThemeMode mode, bool darkMode) {
    if ((mode != ThemeMode::Skeuomorphic && mode != ThemeMode::Studio) || !dlg || !IsWindow(dlg)) return;

    const BOOL darkFlag = darkMode ? TRUE : FALSE;
    DwmSetWindowAttribute(dlg, DWMWA_USE_IMMERSIVE_DARK_MODE, &darkFlag, sizeof(darkFlag));
    const DWORD cornerPref = 2; /* DWMWCP_ROUND */
    DwmSetWindowAttribute(dlg, DWMWA_WINDOW_CORNER_PREFERENCE, &cornerPref, sizeof(cornerPref));

    const auto& tok = getStudioSkeuoTokens(mode, darkMode);
    auto toRgb = [](const D2D1_COLOR_F& c) {
        return RGB(static_cast<int>(c.r * 255), static_cast<int>(c.g * 255), static_cast<int>(c.b * 255));
    };

    auto* st = new SsDlgState{};
    st->mode = mode;
    st->darkMode = darkMode;
    st->bgBrush = CreateSolidBrush(toRgb(tok.canvasBot));
    st->panelBrush = CreateSolidBrush(toRgb(tok.panelBot));
    st->editBrush = CreateSolidBrush(darkMode ? (mode == ThemeMode::Skeuomorphic ? RGB(20, 22, 27) : RGB(24, 26, 32))
                                              : RGB(255, 255, 255));
    SetWindowSubclass(dlg, ssDialogSubclassProc, 911, reinterpret_cast<DWORD_PTR>(st));

    const DWORD_PTR childTag = static_cast<DWORD_PTR>(static_cast<int>(mode) & 0xFF) |
                               (darkMode ? (static_cast<DWORD_PTR>(1) << 8) : 0);
    EnumChildWindows(dlg, [](HWND child, LPARAM lp) -> BOOL {
        const bool isDark = ((lp >> 8) & 1) != 0;
        wchar_t cls[64]{};
        GetClassNameW(child, cls, static_cast<int>(std::size(cls)));
        SetWindowTheme(child, isDark ? L"DarkMode_Explorer" : L"Explorer", nullptr);
        if (_wcsicmp(cls, L"BUTTON") == 0) {
            SetWindowSubclass(child, ssButtonSubclassProc, 912, lp);
        }
        return TRUE;
    }, static_cast<LPARAM>(childTag));

    InvalidateRect(dlg, nullptr, TRUE);
}

}  // namespace aurora
