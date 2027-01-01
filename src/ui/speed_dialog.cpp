#include "dialogs.h"
#include "liquid_glass.h"
#include "studio_skeuo.h"
#include "theme.h"
#include "../utilities/string_utils.h"

#include <windowsx.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

namespace aurora {
namespace {

constexpr wchar_t SpeedPopupClass[] = L"AuroraSpeedPopup";
constexpr double SpeedDialogPresets[] = {0.25, 0.50, 0.75, 1.00, 1.25, 1.50, 2.00, 3.00, 4.00};

void ensureSpeedPopupClass(HINSTANCE inst) {
    static bool registered = false;
    if (registered) return;
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = SpeedPopupClass;
    RegisterClassExW(&wc);
    registered = true;
}

int S(UINT dpi, int px) { return MulDiv(px, static_cast<int>(dpi), 96); }

struct SpeedPopupState {
    double currentSpeed = 1.0;
    ThemeMode theme = ThemeMode::NeoBrutal;
    bool darkMode = false;
    UINT dpi = 96;
    std::function<void(double)> onChange;

    HWND customEdit{};
    HWND applyBtn{};
    HFONT fontBold{};
    HFONT fontMono{};
    HFONT fontSmall{};
    HBRUSH editBrush{};

    int popW = 300;
    int popH = 210;
    RECT closeBtnRect{};
    RECT resetBtnRect{};
    RECT sliderTrackRect{};
    RECT statusRect{};
    std::vector<RECT> presetRects;

    bool draggingSlider = false;
    int hoveredPreset = -1;
    bool closeHovered = false;
    bool resetHovered = false;
    bool invalidInput = false;
    bool done = false;
    int targetX = 0;
    int targetY = 0;
    int animFrame = 0;
    HDC memDc{};
    HBITMAP memBmp{};
    HGDIOBJ oldBmp{};
    int bufW = 0;
    int bufH = 0;
    GlassRenderer glass;
};

void ensureSpeedBuffer(SpeedPopupState& st, HDC refDc, int w, int h, bool dib32 = false) {
    if (w <= 0 || h <= 0) return;
    if (st.memDc && st.bufW == w && st.bufH == h) return;
    if (st.memDc) {
        if (st.oldBmp) SelectObject(st.memDc, st.oldBmp);
        if (st.memBmp) DeleteObject(st.memBmp);
        DeleteDC(st.memDc);
    }
    st.memDc = CreateCompatibleDC(refDc);
    if (dib32) {
        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = w;
        bi.bmiHeader.biHeight = -h;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        st.memBmp = CreateDIBSection(refDc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    } else {
        st.memBmp = CreateCompatibleBitmap(refDc, w, h);
    }
    st.oldBmp = SelectObject(st.memDc, st.memBmp);
    st.bufW = w;
    st.bufH = h;
}

void releaseSpeedBuffer(SpeedPopupState& st) {
    if (st.memDc) {
        if (st.oldBmp) SelectObject(st.memDc, st.oldBmp);
        if (st.memBmp) DeleteObject(st.memBmp);
        DeleteDC(st.memDc);
    }
    st.memDc = nullptr;
    st.memBmp = nullptr;
    st.oldBmp = nullptr;
    st.bufW = 0;
    st.bufH = 0;
}

double speedFromSliderX(const SpeedPopupState& st, int x) {
    const int w = (std::max)(1L, st.sliderTrackRect.right - st.sliderTrackRect.left);
    const double t = std::clamp(static_cast<double>(x - st.sliderTrackRect.left) / static_cast<double>(w), 0.0, 1.0);
    // 0.25x .. 4.00x rounded to 0.05x increments
    const double raw = 0.25 + t * 3.75;
    return std::clamp(std::round(raw * 20.0) / 20.0, 0.25, 4.00);
}

void syncSpeedUi(HWND hwnd, SpeedPopupState& st, double speed, bool updateEditText) {
    st.currentSpeed = std::clamp(speed, 0.10, 8.00);
    st.invalidInput = false;
    if (updateEditText && st.customEdit) {
        wchar_t buf[32]{};
        std::swprintf(buf, std::size(buf), L"%.2f", st.currentSpeed);
        SetWindowTextW(st.customEdit, buf);
    }
    if (st.onChange) st.onChange(st.currentSpeed);
    InvalidateRect(hwnd, nullptr, FALSE);
}

void applyCustomInput(HWND hwnd, SpeedPopupState& st) {
    wchar_t buf[64]{};
    GetWindowTextW(st.customEdit, buf, static_cast<int>(std::size(buf)));
    const std::wstring text = trim(buf);
    try {
        size_t idx = 0;
        const double val = std::stod(text, &idx);
        if (idx == text.size() && std::isfinite(val) && val >= 0.10 && val <= 8.00) {
            syncSpeedUi(hwnd, st, val, true);
            return;
        }
    } catch (...) {}
    st.invalidInput = true;
    InvalidateRect(hwnd, nullptr, FALSE);
}

void closePopup(HWND hwnd, SpeedPopupState* st) {
    if (st) st->done = true;
    if (hwnd && IsWindow(hwnd)) DestroyWindow(hwnd);
    PostThreadMessageW(GetCurrentThreadId(), WM_NULL, 0, 0);
}

LRESULT CALLBACK speedPopupProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* st = reinterpret_cast<SpeedPopupState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!st) return DefWindowProcW(hwnd, msg, wParam, lParam);

    if (msg == WM_ACTIVATE && LOWORD(wParam) == WA_INACTIVE) {
        HWND other = reinterpret_cast<HWND>(lParam);
        if (!other || (other != hwnd && !IsChild(hwnd, other))) {
            closePopup(hwnd, st);
            return 0;
        }
    }
    if (msg == WM_TIMER && wParam == 99) {
        ++st->animFrame;
        constexpr int TotalFrames = 6;
        if (st->animFrame >= TotalFrames) {
            KillTimer(hwnd, 99);
            SetWindowPos(hwnd, nullptr, st->targetX, st->targetY, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        } else {
            const double t = static_cast<double>(st->animFrame) / static_cast<double>(TotalFrames);
            const double ease = 1.0 - (1.0 - t) * (1.0 - t) * (1.0 - t);
            const int offset = static_cast<int>(std::lround(S(st->dpi, 8) * (1.0 - ease)));
            SetWindowPos(hwnd, nullptr, st->targetX, st->targetY + offset, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
        return 0;
    }
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_CTLCOLOREDIT) {
        HDC hdc = reinterpret_cast<HDC>(wParam);
        const ThemePalette& pal = getThemePalette(st->theme, st->darkMode);
        SetBkColor(hdc, pal.background);
        SetTextColor(hdc, pal.text);
        return reinterpret_cast<LRESULT>(st->editBrush);
    }
    if (msg == WM_SETCURSOR && LOWORD(lParam) == HTCLIENT) {
        const bool interactive = (st->hoveredPreset >= 0 || st->closeHovered || st->resetHovered || st->draggingSlider);
        SetCursor(getThemeCursor(st->theme, st->darkMode, st->dpi,
                                 interactive ? ThemeCursorKind::Hand : ThemeCursorKind::Arrow));
        return TRUE;
    }
    if (msg == WM_COMMAND) {
        if (LOWORD(wParam) == 5120) {
            applyCustomInput(hwnd, *st);
            return 0;
        }
    }
    if (msg == WM_MOUSEMOVE) {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        if (st->draggingSlider) {
            syncSpeedUi(hwnd, *st, speedFromSliderX(*st, pt.x), true);
            return 0;
        }
        int np = -1;
        for (size_t i = 0; i < st->presetRects.size(); ++i) {
            if (PtInRect(&st->presetRects[i], pt)) { np = static_cast<int>(i); break; }
        }
        const bool hc = PtInRect(&st->closeBtnRect, pt) != FALSE;
        const bool hr = PtInRect(&st->resetBtnRect, pt) != FALSE;
        if (np != st->hoveredPreset || hc != st->closeHovered || hr != st->resetHovered) {
            st->hoveredPreset = np;
            st->closeHovered = hc;
            st->resetHovered = hr;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
        TrackMouseEvent(&tme);
        return 0;
    }
    if (msg == WM_MOUSELEAVE) {
        if (st->hoveredPreset != -1 || st->closeHovered || st->resetHovered) {
            st->hoveredPreset = -1;
            st->closeHovered = false;
            st->resetHovered = false;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    if (msg == WM_LBUTTONDOWN) {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        if (PtInRect(&st->sliderTrackRect, pt)) {
            st->draggingSlider = true;
            SetCapture(hwnd);
            syncSpeedUi(hwnd, *st, speedFromSliderX(*st, pt.x), true);
            return 0;
        }
        return 0;
    }
    if (msg == WM_LBUTTONUP) {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        if (st->draggingSlider) {
            ReleaseCapture();
            st->draggingSlider = false;
            syncSpeedUi(hwnd, *st, speedFromSliderX(*st, pt.x), true);
            return 0;
        }
        if (PtInRect(&st->closeBtnRect, pt)) {
            closePopup(hwnd, st);
            return 0;
        }
        if (PtInRect(&st->resetBtnRect, pt)) {
            syncSpeedUi(hwnd, *st, 1.0, true);
            return 0;
        }
        for (size_t i = 0; i < st->presetRects.size(); ++i) {
            if (PtInRect(&st->presetRects[i], pt)) {
                syncSpeedUi(hwnd, *st, SpeedDialogPresets[i], true);
                return 0;
            }
        }
        return 0;
    }
    if (msg == WM_KEYDOWN && wParam == VK_ESCAPE) {
        closePopup(hwnd, st);
        return 0;
    }
    if (msg == WM_CLOSE || msg == WM_DESTROY) {
        st->done = true;
        PostThreadMessageW(GetCurrentThreadId(), WM_NULL, 0, 0);
        if (msg == WM_CLOSE) DestroyWindow(hwnd);
        return 0;
    }
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(hwnd, &ps);
        RECT cr{};
        GetClientRect(hwnd, &cr);
        const bool isGlass = (st->theme == ThemeMode::LiquidGlass);
        ensureSpeedBuffer(*st, dc, cr.right, cr.bottom, isGlass);
        HDC mem = st->memDc;

        if (isGlass) {
            const float sc = static_cast<float>(st->dpi) / 96.0f;
            if (st->glass.beginDraw(mem, cr, sc)) {
                st->glass.clearTransparent();
                st->glass.drawGlassPanel(cr, GlassTier::Secondary, st->darkMode, 14.0f * sc, 0.0f, false, false, nullptr, false);

                const D2D1_COLOR_F txtMain = st->darkMode ? D2D1::ColorF(0.96f, 0.97f, 0.99f, 0.95f)
                                                          : D2D1::ColorF(0.08f, 0.10f, 0.14f, 0.94f);
                const D2D1_COLOR_F txtMuted = st->darkMode ? D2D1::ColorF(0.64f, 0.68f, 0.76f, 0.85f)
                                                           : D2D1::ColorF(0.36f, 0.41f, 0.50f, 0.86f);
                const D2D1_COLOR_F txtDanger = D2D1::ColorF(0.94f, 0.36f, 0.36f, 0.96f);

                const int pad = S(st->dpi, 10);
                wchar_t head[64]{};
                std::swprintf(head, std::size(head), L"Speed  %.2fx", st->currentSpeed);
                RECT hdrR{pad, pad, st->resetBtnRect.left - S(st->dpi, 6), pad + S(st->dpi, 24)};
                st->glass.drawText(hdrR, head, GlassTextRole::Title, txtMain, DWRITE_TEXT_ALIGNMENT_LEADING);

                st->glass.drawGlassButton(st->resetBtnRect, L"1x", GlassIcon::None, st->darkMode, 6.0f * sc,
                                          st->resetHovered ? 1.0f : 0.0f, false, false, sc, false, false, true);
                st->glass.drawGlassButton(st->closeBtnRect, nullptr, GlassIcon::Close, st->darkMode, 6.0f * sc,
                                          st->closeHovered ? 1.0f : 0.0f, false, false, sc, false, st->closeHovered, false);

                for (size_t i = 0; i < st->presetRects.size(); ++i) {
                    const bool active = std::abs(SpeedDialogPresets[i] - st->currentSpeed) < 0.015;
                    const bool hov = (st->hoveredPreset == static_cast<int>(i));
                    wchar_t lbl[16]{};
                    std::swprintf(lbl, std::size(lbl), L"%.3gx", SpeedDialogPresets[i]);
                    st->glass.drawGlassButton(st->presetRects[i], lbl, GlassIcon::None, st->darkMode, 7.0f * sc,
                                              hov ? 1.0f : 0.0f, active, active, sc, active, false, true);
                }

                const double t = std::clamp((st->currentSpeed - 0.25) / 3.75, 0.0, 1.0);
                st->glass.drawSeekbar(st->sliderTrackRect, t, st->draggingSlider ? 1.0 : 0.4, t, false, false, 0.0, 0.0, st->darkMode, sc);
                st->glass.drawText(st->statusRect, st->invalidInput ? L"Range 0.1–8.0" : L"Custom (0.1–8):",
                                   GlassTextRole::Caption, st->invalidInput ? txtDanger : txtMuted, DWRITE_TEXT_ALIGNMENT_LEADING);
                st->glass.endDraw();
            }
            BitBlt(dc, 0, 0, cr.right, cr.bottom, mem, 0, 0, SRCCOPY);
            EndPaint(hwnd, &ps);
            return 0;
        }

        if (st->theme == ThemeMode::Skeuomorphic || st->theme == ThemeMode::Studio) {
            const float sc = static_cast<float>(st->dpi) / 96.0f;
            const auto& tok = getStudioSkeuoTokens(st->theme, st->darkMode);
            if (st->glass.beginDraw(mem, cr, sc)) {
                drawStudioSkeuoBackdrop(st->glass, cr, st->theme, st->darkMode);
                drawStudioSkeuoPanel(st->glass, cr, st->theme, st->darkMode, false, tok.cornerRadiusPanel * sc);

                const int pad = S(st->dpi, 10);
                wchar_t head[64]{};
                std::swprintf(head, std::size(head), L"Speed  %.2fx", st->currentSpeed);
                RECT hdrR{pad, pad, st->resetBtnRect.left - S(st->dpi, 6), pad + S(st->dpi, 24)};
                st->glass.drawText(hdrR, head, GlassTextRole::Title, tok.textPrimary, DWRITE_TEXT_ALIGNMENT_LEADING);

                drawStudioSkeuoButton(st->glass, st->resetBtnRect, L"1x", GlassIcon::None, st->theme, st->darkMode,
                                      st->resetHovered ? 1.0f : 0.0f, false, false, sc);
                drawStudioSkeuoButton(st->glass, st->closeBtnRect, nullptr, GlassIcon::Close, st->theme, st->darkMode,
                                      st->closeHovered ? 1.0f : 0.0f, false, false, sc, false, st->closeHovered, true);

                for (size_t i = 0; i < st->presetRects.size(); ++i) {
                    const bool active = std::abs(SpeedDialogPresets[i] - st->currentSpeed) < 0.015;
                    const bool hov = (st->hoveredPreset == static_cast<int>(i));
                    wchar_t lbl[16]{};
                    std::swprintf(lbl, std::size(lbl), L"%.3gx", SpeedDialogPresets[i]);
                    drawStudioSkeuoButton(st->glass, st->presetRects[i], lbl, GlassIcon::None, st->theme, st->darkMode,
                                          hov ? 1.0f : 0.0f, active, active, sc, active);
                }

                const double t = std::clamp((st->currentSpeed - 0.25) / 3.75, 0.0, 1.0);
                drawStudioSkeuoSeekbar(st->glass, st->sliderTrackRect, t, st->draggingSlider ? 1.0 : 0.35, t,
                                       false, false, 0.0, 0.0, st->theme, st->darkMode, sc);
                st->glass.drawText(st->statusRect, st->invalidInput ? L"Range 0.1–8.0" : L"Custom (0.1–8):",
                                   GlassTextRole::Caption, st->invalidInput ? tok.ledAlert : tok.textSecondary, DWRITE_TEXT_ALIGNMENT_LEADING);
                st->glass.endDraw();
            }
            BitBlt(dc, 0, 0, cr.right, cr.bottom, mem, 0, 0, SRCCOPY);
            EndPaint(hwnd, &ps);
            return 0;
        }

        ScopedRenderTheme themeGuard(st->theme, st->darkMode);
        const ThemePalette& pal = getThemePalette(st->theme, st->darkMode);
        const UINT dpi = st->dpi;
        const int shadow = S(dpi, pal.shadowSize);
        const int border = S(dpi, pal.borderWidth);
        const int pad = S(dpi, 10);

        drawThemeCanvas(mem, cr, pal);
        RECT box{0, 0, cr.right - shadow, cr.bottom - shadow};
        drawTranslucentPane(mem, box, pal.sidebar, st->darkMode ? 205 : 210, pal.border, border, pal.shadow, shadow);

        SetBkMode(mem, TRANSPARENT);
        HGDIOBJ oldF = SelectObject(mem, st->fontBold);

        // Header title + speed badge + 1x reset + close X
        wchar_t head[64]{};
        std::swprintf(head, std::size(head), L"SPEED // %.2fX", st->currentSpeed);
        RECT hdrR{pad, pad, st->resetBtnRect.left - S(dpi, 6), pad + S(dpi, 24)};
        SetTextColor(mem, pal.text);
        DrawTextW(mem, head, -1, &hdrR, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

        drawBrutalButton(mem, st->resetBtnRect, L"1X", st->fontSmall, pal.accentDeep, pal.activeText,
                         pal.border, S(dpi, 2), 0, false, st->resetHovered);
        drawBrutalButton(mem, st->closeBtnRect, L"X", st->fontSmall, pal.danger, RGB(255, 255, 255),
                         pal.border, S(dpi, 2), 0, false, st->closeHovered);

        // Preset speed grid
        for (size_t i = 0; i < st->presetRects.size(); ++i) {
            const bool active = std::abs(SpeedDialogPresets[i] - st->currentSpeed) < 0.015;
            const bool hov = (st->hoveredPreset == static_cast<int>(i));
            const COLORREF fill = active ? pal.lime : (hov ? pal.accentDeep : pal.panel);
            const COLORREF txtCol = active ? pal.activeText : (hov ? pal.activeText : pal.text);
            wchar_t lbl[16]{};
            std::swprintf(lbl, std::size(lbl), L"%.2gX", SpeedDialogPresets[i]);
            drawBrutalButton(mem, st->presetRects[i], lbl, st->fontMono, fill, txtCol,
                             pal.border, S(dpi, 2), 0, active, hov);
        }

        // Custom neo-brutalist drag bar (0.25x .. 4.00x)
        drawBrutalBox(mem, st->sliderTrackRect, pal.background, pal.border, S(dpi, 2), pal.shadow, 0);
        const double t = std::clamp((st->currentSpeed - 0.25) / 3.75, 0.0, 1.0);
        const int innerW = (std::max)(1L, st->sliderTrackRect.right - st->sliderTrackRect.left - S(dpi, 4));
        const int fillW = static_cast<int>(std::lround(innerW * t));
        if (fillW > 0) {
            RECT prog{st->sliderTrackRect.left + S(dpi, 2), st->sliderTrackRect.top + S(dpi, 2),
                      st->sliderTrackRect.left + S(dpi, 2) + fillW, st->sliderTrackRect.bottom - S(dpi, 2)};
            fillSolidRect(mem, prog, pal.accent);
        }
        const int knobW = S(dpi, 12);
        const int kx = std::clamp<int>(st->sliderTrackRect.left + S(dpi, 2) + fillW - knobW / 2,
                                      st->sliderTrackRect.left, st->sliderTrackRect.right - knobW);
        RECT knob{kx, st->sliderTrackRect.top - S(dpi, 3), kx + knobW, st->sliderTrackRect.bottom + S(dpi, 3)};
        drawBrutalBox(mem, knob, pal.lime, pal.border, S(dpi, 2), pal.shadow, 0);

        // Status / label left of custom input box
        SelectObject(mem, st->fontSmall);
        SetTextColor(mem, st->invalidInput ? pal.danger : pal.muted);
        DrawTextW(mem, st->invalidInput ? L"ERR: 0.1-8.0" : L"CUSTOM (0.1-8):", -1, &st->statusRect,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

        SelectObject(mem, oldF);
        BitBlt(dc, 0, 0, cr.right, cr.bottom, mem, 0, 0, SRCCOPY);
        EndPaint(hwnd, &ps);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

}  // namespace

void showSpeedControlDialog(HWND parent, POINT anchorScreenPt, ThemeMode theme, bool darkMode,
                            double initialSpeed, std::function<void(double)> onSpeedChanged) {
    HINSTANCE inst = GetModuleHandleW(nullptr);
    ensureSpeedPopupClass(inst);

    SpeedPopupState st;
    st.currentSpeed = std::clamp(initialSpeed, 0.10, 8.00);
    st.theme = theme;
    st.darkMode = darkMode;
    st.dpi = parent ? GetDpiForWindow(parent) : 96;
    if (st.dpi == 0) st.dpi = 96;
    st.onChange = std::move(onSpeedChanged);

    const ThemePalette& pal = getThemePalette(theme, darkMode);
    const UINT dpi = st.dpi;
    const bool isGlass = (theme == ThemeMode::LiquidGlass);
    const bool isD2D = (theme != ThemeMode::NeoBrutal);
    const int shadow = isD2D ? 0 : S(dpi, pal.shadowSize);
    const int pad = S(dpi, 10);
    st.popW = S(dpi, 306) + shadow;
    st.popH = S(dpi, 206) + shadow;

    // Position popup directly above anchor (e.g. above SPEED button), clamped to monitor work area
    HMONITOR mon = MonitorFromPoint(anchorScreenPt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(mon, &mi);
    const int x = std::clamp<int>(anchorScreenPt.x - S(dpi, 80), mi.rcWork.left + S(dpi, 4),
                                  (std::max)(mi.rcWork.left, mi.rcWork.right - st.popW - S(dpi, 4)));
    int y = anchorScreenPt.y - st.popH - S(dpi, 6);
    if (y < mi.rcWork.top + S(dpi, 4)) y = anchorScreenPt.y + S(dpi, 42);
    y = std::clamp<int>(y, mi.rcWork.top + S(dpi, 4), (std::max)(mi.rcWork.top, mi.rcWork.bottom - st.popH - S(dpi, 4)));

    st.editBrush = CreateSolidBrush(isGlass ? (darkMode ? RGB(26, 30, 40) : RGB(246, 249, 253)) : pal.background);
    st.fontBold = CreateFontW(-S(dpi, 13), 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                              OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Bahnschrift SemiBold");
    st.fontMono = CreateFontW(-S(dpi, 11), 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                              OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, FIXED_PITCH, L"Cascadia Mono");
    st.fontSmall = CreateFontW(-S(dpi, 11), 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                               OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Bahnschrift SemiBold");

    const int contentW = st.popW - shadow - pad * 2;
    st.closeBtnRect = {pad + contentW - S(dpi, 26), pad, pad + contentW, pad + S(dpi, 24)};
    st.resetBtnRect = {st.closeBtnRect.left - S(dpi, 36), pad, st.closeBtnRect.left - S(dpi, 4), pad + S(dpi, 24)};

    // 3x3 preset grid? Or 5+4 presets across 2 crisp rows
    st.presetRects.resize(std::size(SpeedDialogPresets));
    const int cols = 5;
    const int gap = S(dpi, 4);
    const int pw = (contentW - gap * (cols - 1)) / cols;
    const int ph = S(dpi, 28);
    int py = pad + S(dpi, 32);
    for (int i = 0; i < static_cast<int>(std::size(SpeedDialogPresets)); ++i) {
        const int r = i / cols;
        const int c = i % cols;
        const int rx = pad + c * (pw + gap);
        const int ry = py + r * (ph + gap);
        st.presetRects[static_cast<size_t>(i)] = {rx, ry, rx + pw, ry + ph};
    }

    const int barY = py + 2 * (ph + gap) + S(dpi, 6);
    st.sliderTrackRect = {pad, barY, pad + contentW, barY + S(dpi, 22)};

    const int rowY = barY + S(dpi, 34);
    st.statusRect = {pad, rowY, pad + S(dpi, 112), rowY + S(dpi, 26)};

    st.targetX = x;
    st.targetY = y;
    HWND popup = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | (isGlass ? WS_EX_LAYERED : 0), SpeedPopupClass, L"",
        WS_POPUP | WS_CLIPCHILDREN, x, y + S(dpi, 8), st.popW, st.popH, parent, nullptr, inst, nullptr);
    if (!popup) {
        DeleteObject(st.fontBold);
        DeleteObject(st.fontMono);
        DeleteObject(st.fontSmall);
        DeleteObject(st.editBrush);
        return;
    }

    SetWindowLongPtrW(popup, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&st));
    SetWindowLongPtrW(popup, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(speedPopupProc));

    wchar_t initBuf[32]{};
    std::swprintf(initBuf, std::size(initBuf), L"%.2f", st.currentSpeed);
    st.customEdit = CreateWindowExW(
        WS_EX_CLIENTEDGE, L"EDIT", initBuf,
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
        pad + S(dpi, 116), rowY, S(dpi, 84), S(dpi, 26), popup, reinterpret_cast<HMENU>(5121), inst, nullptr);
    st.applyBtn = CreateWindowExW(
        0, L"BUTTON", L"SET",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
        pad + S(dpi, 206), rowY, contentW - S(dpi, 206), S(dpi, 26), popup, reinterpret_cast<HMENU>(5120), inst, nullptr);

    SendMessageW(st.customEdit, WM_SETFONT, reinterpret_cast<WPARAM>(st.fontMono), TRUE);
    SendMessageW(st.applyBtn, WM_SETFONT, reinterpret_cast<WPARAM>(st.fontMono), TRUE);

    if (isGlass) {
        SetLayeredWindowAttributes(popup, 0, 255, LWA_ALPHA);
        configureGlassPopupWindow(popup, true, darkMode, true);
        applyGlassDialogTheme(popup, theme, darkMode);
    } else if (theme == ThemeMode::Skeuomorphic || theme == ThemeMode::Studio) {
        applyStudioSkeuoDialogTheme(popup, theme, darkMode);
    }
    ShowWindow(popup, SW_SHOW);
    SetForegroundWindow(popup);
    SetTimer(popup, 99, 16, nullptr);

    MSG msg{};
    while (!st.done && IsWindow(popup) && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) {
            closePopup(popup, &st);
            break;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN &&
            (msg.hwnd == st.customEdit || msg.hwnd == popup)) {
            applyCustomInput(popup, st);
            continue;
        }
        if (!IsDialogMessageW(popup, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    releaseSpeedBuffer(st);
    DeleteObject(st.fontBold);
    DeleteObject(st.fontMono);
    DeleteObject(st.fontSmall);
    DeleteObject(st.editBrush);
    if (parent && IsWindow(parent)) SetForegroundWindow(parent);
}

}  // namespace aurora
