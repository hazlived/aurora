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
    int chosenCommand = 0;
    bool done = false;
    HFONT fontBold{};
    HFONT fontMono{};
};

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
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(hwnd, &ps);
        RECT cr{};
        GetClientRect(hwnd, &cr);
        HDC mem = CreateCompatibleDC(dc);
        HBITMAP bmp = CreateCompatibleBitmap(dc, cr.right, cr.bottom);
        HGDIOBJ oldBmp = SelectObject(mem, bmp);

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
            const COLORREF fill = it.checked ? pal.lime : (hov ? pal.accentDeep : pal.panel);
            drawBrutalBox(mem, rr, fill, pal.border, S(st->dpi, 2), pal.shadow, 0);

            HGDIOBJ oldF = SelectObject(mem, st->fontBold);
            SetTextColor(mem, it.disabled ? pal.muted : RGB(0, 0, 0));
            std::wstring title = it.label;
            if (it.dynamicValue) {
                const std::wstring dv = it.dynamicValue();
                if (!dv.empty()) title += L"  [" + dv + L"]";
            }
            RECT textR{rr.left + S(st->dpi, 8), rr.top + S(st->dpi, 4), rr.right - S(st->dpi, 8),
                       it.inlineChips.empty() ? rr.bottom - S(st->dpi, 4) : rr.top + S(st->dpi, 26)};
            DrawTextW(mem, title.c_str(), -1, &textR, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);

            if (!it.shortcut.empty() && it.inlineChips.empty()) {
                SelectObject(mem, st->fontMono);
                SetTextColor(mem, pal.muted);
                DrawTextW(mem, it.shortcut.c_str(), -1, &textR, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            }

            if (!it.inlineChips.empty()) {
                SelectObject(mem, st->fontMono);
                for (size_t c = 0; c < it.inlineChips.size(); ++c) {
                    const bool chipHov = (st->hoveredRow == static_cast<int>(i) && st->hoveredChip == static_cast<int>(c));
                    const COLORREF cFill = it.inlineChips[c].highlight ? pal.lime : (chipHov ? pal.accentDeep : pal.background);
                    drawBrutalButton(mem, st->chipRects[i][c], it.inlineChips[c].text.c_str(), st->fontMono,
                                     cFill, RGB(0, 0, 0), pal.border, S(st->dpi, 2), 0, false, chipHov);
                }
            }
            SelectObject(mem, oldF);
        }

        BitBlt(dc, 0, 0, cr.right, cr.bottom, mem, 0, 0, SRCCOPY);
        SelectObject(mem, oldBmp);
        DeleteObject(bmp);
        DeleteDC(mem);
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
        return 0;
    }
    if (msg == WM_LBUTTONUP) {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        for (size_t i = 0; i < st->rowRects.size(); ++i) {
            const auto& it = (*st->items)[i];
            if (it.separator || it.disabled || !PtInRect(&st->rowRects[i], pt)) continue;
            if (!it.inlineChips.empty()) {
                for (size_t c = 0; c < st->chipRects[i].size(); ++c) {
                    if (PtInRect(&st->chipRects[i][c], pt) && it.inlineChips[c].onClick) {
                        it.inlineChips[c].onClick();
                        InvalidateRect(hwnd, nullptr, FALSE);
                        return 0;
                    }
                }
                return 0;
            }
            st->chosenCommand = it.commandId;
            st->done = true;
            DestroyWindow(hwnd);
            PostThreadMessageW(GetCurrentThreadId(), WM_NULL, 0, 0);
            return 0;
        }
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

    HWND popup = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW, BrutalMenuClass, L"",
        WS_POPUP, x, y, st.menuW, st.menuH, parent, nullptr, inst, nullptr);
    if (!popup) {
        DeleteObject(st.fontBold);
        DeleteObject(st.fontMono);
        return 0;
    }

    SetWindowLongPtrW(popup, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&st));
    SetWindowLongPtrW(popup, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(brutalMenuProc));
    ShowWindow(popup, SW_SHOW);
    SetForegroundWindow(popup);

    MSG msg{};
    while (!st.done && IsWindow(popup) && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    DeleteObject(st.fontBold);
    DeleteObject(st.fontMono);
    if (parent && IsWindow(parent)) SetForegroundWindow(parent);
    return st.chosenCommand;
}

}  // namespace aurora
