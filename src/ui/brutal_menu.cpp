#include "brutal_menu.h"
#include "theme.h"

#include <windowsx.h>
#include <algorithm>

namespace aurora {
namespace {

constexpr wchar_t BrutalMenuClass[] = L"AuroraBrutalPopupMenu";

void ensureBrutalMenuClass(HINSTANCE inst) {
    static bool registered = false;
    if (registered) return;
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = BrutalMenuClass;
    RegisterClassExW(&wc);
    registered = true;
}

struct MenuState {
    const std::vector<BrutalMenuAction>* items{};
    ThemeMode theme = ThemeMode::Dark;
    UINT dpi = 96;
    int menuW = 320;
    int menuH = 200;
    std::vector<RECT> rowRects;
    std::vector<std::vector<RECT>> chipRects;
    int hoveredRow = -1;
    int hoveredChip = -1;
    int pressedRow = -1;
    int pressedChip = -1;
    int chosenCommand = 0;
    bool done = false;
    int targetX = 0;
    int targetY = 0;
    int animFrame = 0;
    HDC memDc{};
    HBITMAP memBmp{};
    HGDIOBJ oldBmp{};
    int bufW = 0;
    int bufH = 0;
    HFONT fontBold{};
    HFONT fontMono{};
};

void ensureMenuBuffer(MenuState& st, HDC refDc, int w, int h) {
    if (w <= 0 || h <= 0) return;
    if (st.memDc && st.bufW == w && st.bufH == h) return;
    if (st.memDc) {
        if (st.oldBmp) SelectObject(st.memDc, st.oldBmp);
        if (st.memBmp) DeleteObject(st.memBmp);
        DeleteDC(st.memDc);
    }
    st.memDc = CreateCompatibleDC(refDc);
    st.memBmp = CreateCompatibleBitmap(refDc, w, h);
    st.oldBmp = SelectObject(st.memDc, st.memBmp);
    st.bufW = w;
    st.bufH = h;
}

void releaseMenuBuffer(MenuState& st) {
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

int S(UINT dpi, int px) { return MulDiv(px, static_cast<int>(dpi), 96); }

void computeMenuGeometry(MenuState& st) {
    const int pad = S(st.dpi, 8);
    const int border = S(st.dpi, 3);
    const int shadow = S(st.dpi, 6);
    st.menuW = S(st.dpi, 360);
    st.rowRects.resize(st.items->size());
    st.chipRects.resize(st.items->size());

    int y = border + pad;
    for (size_t i = 0; i < st.items->size(); ++i) {
        const auto& it = (*st.items)[i];
        if (it.separator) {
            st.rowRects[i] = {border + pad, y + S(st.dpi, 3), st.menuW - shadow - border - pad, y + S(st.dpi, 6)};
            y += S(st.dpi, 9);
            continue;
        }
        const int rowH = it.inlineChips.empty() ? S(st.dpi, 32) : S(st.dpi, 60);
        st.rowRects[i] = {border + pad, y, st.menuW - shadow - border - pad, y + rowH};
        if (!it.inlineChips.empty()) {
            const int count = static_cast<int>(it.inlineChips.size());
            const int avail = (st.rowRects[i].right - st.rowRects[i].left) - S(st.dpi, 12);
            const int gap = S(st.dpi, 4);
            const int cw = (std::max)(S(st.dpi, 30), (avail - gap * (count - 1)) / count);
            int cx = st.rowRects[i].left + S(st.dpi, 6);
            const int cy = st.rowRects[i].top + S(st.dpi, 28);
            const int ch = S(st.dpi, 26);
            st.chipRects[i].resize(it.inlineChips.size());
            for (size_t c = 0; c < it.inlineChips.size(); ++c) {
                st.chipRects[i][c] = {cx, cy, cx + cw, cy + ch};
                cx += cw + gap;
            }
        }
        y += rowH + S(st.dpi, 3);
    }
    st.menuH = y + pad + border + shadow;
}

LRESULT CALLBACK brutalMenuProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* st = reinterpret_cast<MenuState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!st) return DefWindowProcW(hwnd, msg, wParam, lParam);

    if (msg == WM_ACTIVATE && LOWORD(wParam) == WA_INACTIVE) {
        st->done = true;
        DestroyWindow(hwnd);
        PostThreadMessageW(GetCurrentThreadId(), WM_NULL, 0, 0);
        return 0;
    }
    if (msg == WM_CLOSE) {
        st->done = true;
        DestroyWindow(hwnd);
        PostThreadMessageW(GetCurrentThreadId(), WM_NULL, 0, 0);
        return 0;
    }
    if (msg == WM_DESTROY) {
        st->done = true;
        PostThreadMessageW(GetCurrentThreadId(), WM_NULL, 0, 0);
        return 0;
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
            SetWindowPos(hwnd, nullptr, st->targetX, st->targetY - offset, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
        return 0;
    }
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(hwnd, &ps);
        RECT cr{};
        GetClientRect(hwnd, &cr);
        ensureMenuBuffer(*st, dc, cr.right, cr.bottom);
        HDC mem = st->memDc;

        const ThemePalette& pal = getThemePalette(st->theme);
        const int shadow = S(st->dpi, 6);
        const int border = S(st->dpi, 3);
        fillSolidRect(mem, cr, pal.background);
        RECT box{0, 0, cr.right - shadow, cr.bottom - shadow};
        drawBrutalBox(mem, box, pal.sidebar, pal.border, border, pal.shadow, shadow);

        SetBkMode(mem, TRANSPARENT);
        for (size_t i = 0; i < st->items->size(); ++i) {
            const auto& it = (*st->items)[i];
            const RECT& rr = st->rowRects[i];
            if (it.separator) {
                fillSolidRect(mem, rr, pal.border);
                continue;
            }
            const bool hov = (st->hoveredRow == static_cast<int>(i)) && it.inlineChips.empty() && !it.disabled;
            const bool prs = (st->pressedRow == static_cast<int>(i)) && it.inlineChips.empty() && !it.disabled;
            const COLORREF fill = it.checked ? pal.lime : (hov ? pal.accentDeep : pal.panel);
            RECT drawR = rr;
            if (prs) { drawR.left += S(st->dpi, 1); drawR.top += S(st->dpi, 1); drawR.right += S(st->dpi, 1); drawR.bottom += S(st->dpi, 1); }
            drawBrutalBox(mem, drawR, fill, pal.border, S(st->dpi, 2), pal.shadow, 0);

            HGDIOBJ oldF = SelectObject(mem, st->fontBold);
            const COLORREF rowTextCol = it.disabled ? pal.muted : ((it.checked || hov) ? RGB(0, 0, 0) : pal.text);
            SetTextColor(mem, rowTextCol);
            std::wstring title = it.label;
            if (it.dynamicValue) {
                const std::wstring dv = it.dynamicValue();
                if (!dv.empty()) title += L"  [" + dv + L"]";
            }
            RECT textR{drawR.left + S(st->dpi, 8), drawR.top + S(st->dpi, 4), drawR.right - S(st->dpi, 8),
                       it.inlineChips.empty() ? drawR.bottom - S(st->dpi, 4) : drawR.top + S(st->dpi, 26)};
            DrawTextW(mem, title.c_str(), -1, &textR, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);

            if (!it.shortcut.empty() && it.inlineChips.empty()) {
                SelectObject(mem, st->fontMono);
                SetTextColor(mem, (it.checked || hov) ? RGB(32, 32, 32) : pal.muted);
                DrawTextW(mem, it.shortcut.c_str(), -1, &textR, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            }

            if (!it.inlineChips.empty()) {
                SelectObject(mem, st->fontMono);
                for (size_t c = 0; c < it.inlineChips.size(); ++c) {
                    const bool chipHov = (st->hoveredRow == static_cast<int>(i) && st->hoveredChip == static_cast<int>(c));
                    const bool chipPrs = (st->pressedRow == static_cast<int>(i) && st->pressedChip == static_cast<int>(c));
                    const COLORREF cFill = it.inlineChips[c].highlight ? pal.lime : (chipHov ? pal.accentDeep : pal.background);
                    const COLORREF cTxt = (it.inlineChips[c].highlight || chipHov) ? RGB(0, 0, 0) : pal.text;
                    drawBrutalButton(mem, st->chipRects[i][c], it.inlineChips[c].text.c_str(), st->fontMono,
                                     cFill, cTxt, pal.border, S(st->dpi, 2), 0, chipPrs, chipHov);
                }
            }
            SelectObject(mem, oldF);
        }

        BitBlt(dc, 0, 0, cr.right, cr.bottom, mem, 0, 0, SRCCOPY);
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (msg == WM_MOUSEMOVE) {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        int nr = -1, nc = -1;
        for (size_t i = 0; i < st->rowRects.size(); ++i) {
            if (!(*st->items)[i].separator && PtInRect(&st->rowRects[i], pt)) {
                nr = static_cast<int>(i);
                for (size_t c = 0; c < st->chipRects[i].size(); ++c) {
                    if (PtInRect(&st->chipRects[i][c], pt)) {
                        nc = static_cast<int>(c);
                        break;
                    }
                }
                break;
            }
        }
        if (nr != st->hoveredRow || nc != st->hoveredChip) {
            st->hoveredRow = nr;
            st->hoveredChip = nc;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
        TrackMouseEvent(&tme);
        return 0;
    }
    if (msg == WM_MOUSELEAVE) {
        if (st->hoveredRow != -1 || st->hoveredChip != -1 || st->pressedRow != -1 || st->pressedChip != -1) {
            st->hoveredRow = -1;
            st->hoveredChip = -1;
            st->pressedRow = -1;
            st->pressedChip = -1;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    if (msg == WM_LBUTTONDOWN) {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        st->pressedRow = -1;
        st->pressedChip = -1;
        for (size_t i = 0; i < st->rowRects.size(); ++i) {
            if (!(*st->items)[i].separator && !(*st->items)[i].disabled && PtInRect(&st->rowRects[i], pt)) {
                st->pressedRow = static_cast<int>(i);
                for (size_t c = 0; c < st->chipRects[i].size(); ++c) {
                    if (PtInRect(&st->chipRects[i][c], pt)) {
                        st->pressedChip = static_cast<int>(c);
                        break;
                    }
                }
                break;
            }
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    if (msg == WM_LBUTTONUP) {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        const int downRow = st->pressedRow;
        const int downChip = st->pressedChip;
        st->pressedRow = -1;
        st->pressedChip = -1;
        for (size_t i = 0; i < st->rowRects.size(); ++i) {
            const auto& it = (*st->items)[i];
            if (it.separator || it.disabled || !PtInRect(&st->rowRects[i], pt)) continue;
            if (!it.inlineChips.empty()) {
                for (size_t c = 0; c < st->chipRects[i].size(); ++c) {
                    if (PtInRect(&st->chipRects[i][c], pt) && it.inlineChips[c].onClick &&
                        (downRow == -1 || (downRow == static_cast<int>(i) && downChip == static_cast<int>(c)))) {
                        it.inlineChips[c].onClick();
                        InvalidateRect(hwnd, nullptr, FALSE);
                        return 0;
                    }
                }
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (downRow == -1 || downRow == static_cast<int>(i)) {
                st->chosenCommand = it.commandId;
                st->done = true;
                DestroyWindow(hwnd);
                PostThreadMessageW(GetCurrentThreadId(), WM_NULL, 0, 0);
                return 0;
            }
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    if (msg == WM_KEYDOWN && wParam == VK_ESCAPE) {
        st->done = true;
        DestroyWindow(hwnd);
        PostThreadMessageW(GetCurrentThreadId(), WM_NULL, 0, 0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

}  // namespace

int showBrutalPopupMenu(HWND parent, POINT screenPt, const std::vector<BrutalMenuAction>& items, ThemeMode theme) {
    HINSTANCE inst = GetModuleHandleW(nullptr);
    ensureBrutalMenuClass(inst);

    MenuState st;
    st.items = &items;
    st.theme = theme;
    st.dpi = parent ? GetDpiForWindow(parent) : 96;
    if (st.dpi == 0) st.dpi = 96;
    st.fontBold = CreateFontW(-S(st.dpi, 13), 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                              OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Bahnschrift SemiBold");
    st.fontMono = CreateFontW(-S(st.dpi, 11), 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                              OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, FIXED_PITCH, L"Cascadia Mono");
    computeMenuGeometry(st);

    HMONITOR mon = MonitorFromPoint(screenPt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(mon, &mi);
    const int x = std::clamp<int>(screenPt.x, mi.rcWork.left, (std::max)(mi.rcWork.left, mi.rcWork.right - st.menuW));
    const int y = std::clamp<int>(screenPt.y, mi.rcWork.top, (std::max)(mi.rcWork.top, mi.rcWork.bottom - st.menuH));
    st.targetX = x;
    st.targetY = y;

    HWND popup = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW, BrutalMenuClass, L"",
        WS_POPUP, x, y - S(st.dpi, 8), st.menuW, st.menuH, parent, nullptr, inst, nullptr);
    if (!popup) {
        DeleteObject(st.fontBold);
        DeleteObject(st.fontMono);
        return 0;
    }

    SetWindowLongPtrW(popup, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&st));
    SetWindowLongPtrW(popup, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(brutalMenuProc));
    ShowWindow(popup, SW_SHOW);
    SetForegroundWindow(popup);
    SetTimer(popup, 99, 16, nullptr);

    MSG msg{};
    while (!st.done && IsWindow(popup) && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    releaseMenuBuffer(st);
    DeleteObject(st.fontBold);
    DeleteObject(st.fontMono);
    if (parent && IsWindow(parent)) SetForegroundWindow(parent);
    return st.chosenCommand;
}

}  // namespace aurora
