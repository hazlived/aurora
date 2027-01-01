#include "dialogs.h"
#include "liquid_glass.h"
#include "studio_skeuo.h"
#include "theme.h"
#include "../utilities/string_utils.h"

#include <commdlg.h>
#include <windowsx.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cwctype>
#include <functional>
#include <string>
#include <vector>

namespace aurora {
namespace {

constexpr wchar_t SubPopupClass[] = L"AuroraSubtitlePopup";

void ensureSubPopupClass(HINSTANCE inst) {
    static bool registered = false;
    if (registered) return;
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = SubPopupClass;
    RegisterClassExW(&wc);
    registered = true;
}

int S(UINT dpi, int px) { return MulDiv(px, static_cast<int>(dpi), 96); }

std::wstring toUpper(std::wstring s) {
    for (auto& ch : s) ch = static_cast<wchar_t>(std::towupper(ch));
    return s;
}

struct SubChip {
    RECT rc{};
    std::wstring label;
    COLORREF customFill{};
    bool hasCustomFill = false;
    bool active = false;
    std::function<void()> onClick;
};

struct SubPopupState {
    PlaybackController* ctrl{};
    AppSettings* settings{};
    std::function<void()> onAutoScan;
    ThemeMode theme = ThemeMode::NeoBrutal;
    bool darkMode = false;
    UINT dpi = 96;
    int popW = 420;
    int popH = 440;

    std::vector<TrackInfo> subTracks;
    std::vector<RECT> trackRects;
    RECT addFileBtn{};
    RECT scanBtn{};
    RECT resetBtn{};
    RECT closeBtn{};

    // Section labels & chip rows
    std::vector<SubChip> delayChips;
    std::vector<SubChip> sizeChips;
    std::vector<SubChip> colorChips;
    std::vector<SubChip> borderChips;
    std::vector<SubChip> posChips;
    std::vector<SubChip> fontChips;
    std::vector<SubChip> codepageChips;

    RECT delayHdr{};
    RECT sizeHdr{};
    RECT colorHdr{};
    RECT borderHdr{};
    RECT posHdr{};
    RECT fontHdr{};
    RECT codepageHdr{};

    int hoveredTrack = -1;
    int hoveredBtn = -1;  // -1 none, 1=add, 2=scan, 3=reset, 4=close, 100+=chip index
    bool changed = false;
    bool modalFileOpen = false;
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
    GlassRenderer glass;
};

void ensureSubBuffer(SubPopupState& st, HDC refDc, int w, int h, bool dib32 = false) {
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

void releaseSubBuffer(SubPopupState& st) {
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

void refreshSubTracks(SubPopupState& st) {
    st.subTracks.clear();
    for (const auto& t : st.ctrl->tracks()) {
        if (t.type == TrackType::Subtitle) st.subTracks.push_back(t);
    }
}

void rebuildChipsAndLayout(SubPopupState& st) {
    const UINT dpi = st.dpi;
    const ThemePalette& pal = getThemePalette(st.theme, st.darkMode);
    const int shadow = (st.theme != ThemeMode::NeoBrutal) ? 0 : S(dpi, pal.shadowSize);
    const int pad = S(dpi, 10);
    st.popW = S(dpi, 424) + shadow;
    const int contentW = st.popW - shadow - pad * 2;

    int y = pad;
    st.closeBtn = {pad + contentW - S(dpi, 28), y, pad + contentW, y + S(dpi, 24)};
    st.resetBtn = {st.closeBtn.left - S(dpi, 66), y, st.closeBtn.left - S(dpi, 4), y + S(dpi, 24)};
    y += S(dpi, 32);

    // Track buttons (max 4 visible slots + disable row)
    st.trackRects.clear();
    const int trackCount = (std::min)(4, static_cast<int>(st.subTracks.size()));
    for (int i = 0; i < 1 + trackCount; ++i) {
        st.trackRects.push_back({pad, y, pad + contentW, y + S(dpi, 26)});
        y += S(dpi, 28);
    }
    if (st.subTracks.empty()) {
        // Reserve clean status row below Disable if no tracks
        st.trackRects.push_back({pad, y, pad + contentW, y + S(dpi, 24)});
        y += S(dpi, 26);
    }

    // Add / Scan row
    const int halfW = (contentW - S(dpi, 6)) / 2;
    st.addFileBtn = {pad, y, pad + halfW, y + S(dpi, 28)};
    st.scanBtn = {pad + halfW + S(dpi, 6), y, pad + contentW, y + S(dpi, 28)};
    y += S(dpi, 36);

    auto placeRow = [&](RECT& hdrR, std::vector<SubChip>& chips) {
        hdrR = {pad, y, pad + S(dpi, 96), y + S(dpi, 26)};
        const int rx = hdrR.right + S(dpi, 6);
        const int avail = pad + contentW - rx;
        const int gap = S(dpi, 4);
        const int n = static_cast<int>(chips.size());
        const int cw = (avail - gap * (n - 1)) / (std::max)(1, n);
        int cx = rx;
        for (int i = 0; i < n; ++i) {
            const int right = (i == n - 1) ? (pad + contentW) : (cx + cw);
            chips[static_cast<size_t>(i)].rc = {cx, y, right, y + S(dpi, 26)};
            cx = right + gap;
        }
        y += S(dpi, 32);
    };

    // Delay
    st.delayChips.clear();
    for (double d : {-0.5, -0.1, 0.0, 0.1, 0.5}) {
        wchar_t lbl[16]{};
        if (d == 0.0) std::swprintf(lbl, std::size(lbl), L"0.0S");
        else std::swprintf(lbl, std::size(lbl), L"%+.1f", d);
        st.delayChips.push_back({{}, lbl, 0, false, (d == 0.0 && std::abs(st.settings->subtitleDelaySeconds) < 0.05), [&, d]() {
            st.settings->subtitleDelaySeconds = (d == 0.0) ? 0.0 : std::clamp(st.settings->subtitleDelaySeconds + d, -60.0, 60.0);
            st.ctrl->setSubtitleDelay(st.settings->subtitleDelaySeconds);
            st.changed = true;
        }});
    }
    placeRow(st.delayHdr, st.delayChips);

    // Size
    st.sizeChips.clear();
    st.sizeChips.push_back({{}, L"-4", 0, false, false, [&]() {
        st.settings->subtitleStyle.fontSize = std::clamp(st.settings->subtitleStyle.fontSize - 4, 12, 120);
        st.ctrl->setSubtitleStyle(st.settings->subtitleStyle);
        st.changed = true;
    }});
    for (int sz : {26, 36, 46, 56}) {
        st.sizeChips.push_back({{}, std::to_wstring(sz), 0, false, st.settings->subtitleStyle.fontSize == sz, [&, sz]() {
            st.settings->subtitleStyle.fontSize = sz;
            st.ctrl->setSubtitleStyle(st.settings->subtitleStyle);
            st.changed = true;
        }});
    }
    st.sizeChips.push_back({{}, L"+4", 0, false, false, [&]() {
        st.settings->subtitleStyle.fontSize = std::clamp(st.settings->subtitleStyle.fontSize + 4, 12, 120);
        st.ctrl->setSubtitleStyle(st.settings->subtitleStyle);
        st.changed = true;
    }});
    placeRow(st.sizeHdr, st.sizeChips);

    // Color
    st.colorChips.clear();
    struct ColorOpt { const wchar_t* name; const wchar_t* hex; COLORREF preview; };
    const ColorOpt colors[] = {
        {L"YELLOW", L"#FFFFD23F", RGB(255, 210, 63)},
        {L"WHITE", L"#FFFFFFFF", RGB(255, 255, 255)},
        {L"LIME", L"#FFC6F91F", RGB(198, 249, 31)},
        {L"CYAN", L"#FF00E5FF", RGB(0, 229, 255)}
    };
    for (const auto& c : colors) {
        const std::wstring hex = c.hex;
        st.colorChips.push_back({{}, c.name, c.preview, true, toUpper(st.settings->subtitleStyle.colorHex) == hex, [&, hex]() {
            st.settings->subtitleStyle.colorHex = hex;
            st.ctrl->setSubtitleStyle(st.settings->subtitleStyle);
            st.changed = true;
        }});
    }
    placeRow(st.colorHdr, st.colorChips);

    // Border outline
    st.borderChips.clear();
    for (double b : {0.0, 2.0, 3.5, 5.0}) {
        wchar_t lbl[16]{};
        std::swprintf(lbl, std::size(lbl), L"%.1fPX", b);
        st.borderChips.push_back({{}, lbl, 0, false, std::abs(st.settings->subtitleStyle.borderSize - b) < 0.2, [&, b]() {
            st.settings->subtitleStyle.borderSize = b;
            st.ctrl->setSubtitleStyle(st.settings->subtitleStyle);
            st.changed = true;
        }});
    }
    placeRow(st.borderHdr, st.borderChips);

    // Position
    st.posChips.clear();
    struct PosOpt { const wchar_t* name; int yPos; };
    for (const auto& p : {PosOpt{L"TOP", 10}, PosOpt{L"MID", 50}, PosOpt{L"LOW", 82}, PosOpt{L"BOT", 92}}) {
        const int py = p.yPos;
        st.posChips.push_back({{}, p.name, 0, false, std::abs(st.settings->subtitleStyle.positionY - py) <= 4, [&, py]() {
            st.settings->subtitleStyle.positionY = py;
            st.ctrl->setSubtitleStyle(st.settings->subtitleStyle);
            st.changed = true;
        }});
    }
    placeRow(st.posHdr, st.posChips);

    // Font
    st.fontChips.clear();
    struct FontOpt { const wchar_t* lbl; const wchar_t* family; };
    for (const auto& f : {FontOpt{L"BAHN", L"Bahnschrift SemiBold"}, FontOpt{L"ARIAL BLK", L"Arial Black"},
                          FontOpt{L"MONO", L"Cascadia Mono"}, FontOpt{L"SEGOE", L"Segoe UI"}}) {
        const std::wstring fam = f.family;
        st.fontChips.push_back({{}, f.lbl, 0, false, st.settings->subtitleStyle.fontName == fam, [&, fam]() {
            st.settings->subtitleStyle.fontName = fam;
            st.ctrl->setSubtitleStyle(st.settings->subtitleStyle);
            st.changed = true;
        }});
    }
    placeRow(st.fontHdr, st.fontChips);

    // Codepage
    st.codepageChips.clear();
    for (const wchar_t* cp : {L"auto", L"utf-8", L"windows-1252", L"shift_jis"}) {
        const std::wstring c = cp;
        const std::wstring lbl = (c == L"windows-1252") ? L"WIN1252" : toUpper(c);
        st.codepageChips.push_back({{}, lbl, 0, false, toLower(st.settings->subtitleStyle.codepage) == c, [&, c]() {
            st.settings->subtitleStyle.codepage = c;
            st.ctrl->setSubtitleStyle(st.settings->subtitleStyle);
            st.changed = true;
        }});
    }
    placeRow(st.codepageHdr, st.codepageChips);

    st.popH = y + pad + shadow;
}

std::vector<SubChip*> allChips(SubPopupState& st) {
    std::vector<SubChip*> out;
    auto pushAll = [&](std::vector<SubChip>& v) {
        for (auto& c : v) out.push_back(&c);
    };
    pushAll(st.delayChips);
    pushAll(st.sizeChips);
    pushAll(st.colorChips);
    pushAll(st.borderChips);
    pushAll(st.posChips);
    pushAll(st.fontChips);
    pushAll(st.codepageChips);
    return out;
}

void closeSubPopup(HWND hwnd, SubPopupState* st) {
    if (st) st->done = true;
    if (hwnd && IsWindow(hwnd)) DestroyWindow(hwnd);
    PostThreadMessageW(GetCurrentThreadId(), WM_NULL, 0, 0);
}

LRESULT CALLBACK subPopupProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* st = reinterpret_cast<SubPopupState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!st) return DefWindowProcW(hwnd, msg, wParam, lParam);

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
    if (msg == WM_ACTIVATE && LOWORD(wParam) == WA_INACTIVE && !st->modalFileOpen) {
        closeSubPopup(hwnd, st);
        return 0;
    }
    if (msg == WM_SETCURSOR && LOWORD(lParam) == HTCLIENT) {
        const bool interactive = (st->hoveredTrack >= 0 || st->hoveredBtn >= 0);
        SetCursor(getThemeCursor(st->theme, st->darkMode, st->dpi,
                                 interactive ? ThemeCursorKind::Hand : ThemeCursorKind::Arrow));
        return TRUE;
    }
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_MOUSEMOVE) {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        int ht = -1, hb = -1;
        for (size_t i = 0; i < st->trackRects.size(); ++i) {
            if (PtInRect(&st->trackRects[i], pt)) { ht = static_cast<int>(i); break; }
        }
        if (PtInRect(&st->addFileBtn, pt)) hb = 1;
        else if (PtInRect(&st->scanBtn, pt)) hb = 2;
        else if (PtInRect(&st->resetBtn, pt)) hb = 3;
        else if (PtInRect(&st->closeBtn, pt)) hb = 4;
        else {
            auto chips = allChips(*st);
            for (size_t i = 0; i < chips.size(); ++i) {
                if (PtInRect(&chips[i]->rc, pt)) { hb = 100 + static_cast<int>(i); break; }
            }
        }
        if (ht != st->hoveredTrack || hb != st->hoveredBtn) {
            st->hoveredTrack = ht;
            st->hoveredBtn = hb;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
        TrackMouseEvent(&tme);
        return 0;
    }
    if (msg == WM_MOUSELEAVE) {
        if (st->hoveredTrack != -1 || st->hoveredBtn != -1) {
            st->hoveredTrack = -1;
            st->hoveredBtn = -1;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    if (msg == WM_LBUTTONUP) {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        if (PtInRect(&st->closeBtn, pt)) {
            closeSubPopup(hwnd, st);
            return 0;
        }
        if (PtInRect(&st->resetBtn, pt)) {
            st->settings->subtitleDelaySeconds = 0.0;
            st->settings->subtitleStyle = SubtitleStyle{};
            st->ctrl->setSubtitleDelay(0.0);
            st->ctrl->setSubtitleStyle(st->settings->subtitleStyle);
            st->changed = true;
            rebuildChipsAndLayout(*st);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        if (PtInRect(&st->addFileBtn, pt)) {
            wchar_t path[MAX_PATH]{};
            OPENFILENAMEW ofn{sizeof(ofn)};
            ofn.hwndOwner = hwnd;
            ofn.lpstrFile = path;
            ofn.nMaxFile = MAX_PATH;
            ofn.lpstrFilter = L"Subtitle files\0*.srt;*.ass;*.ssa;*.vtt;*.sub;*.idx\0All files\0*.*\0";
            ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
            st->modalFileOpen = true;
            const BOOL picked = GetOpenFileNameW(&ofn);
            st->modalFileOpen = false;
            SetForegroundWindow(hwnd);
            if (picked) {
                st->ctrl->addExternalSubtitle(path);
                st->changed = true;
                refreshSubTracks(*st);
                rebuildChipsAndLayout(*st);
                SetWindowPos(hwnd, nullptr, 0, 0, st->popW, st->popH, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        if (PtInRect(&st->scanBtn, pt)) {
            if (st->onAutoScan) st->onAutoScan();
            refreshSubTracks(*st);
            rebuildChipsAndLayout(*st);
            SetWindowPos(hwnd, nullptr, 0, 0, st->popW, st->popH, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        for (size_t i = 0; i < st->trackRects.size(); ++i) {
            if (PtInRect(&st->trackRects[i], pt)) {
                if (i == 0) {
                    st->ctrl->disableSubtitles();
                    st->changed = true;
                } else if (!st->subTracks.empty() && i - 1 < st->subTracks.size()) {
                    st->ctrl->setSubtitleTrack(st->subTracks[i - 1].id);
                    st->changed = true;
                }
                refreshSubTracks(*st);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
        }
        for (SubChip* chip : allChips(*st)) {
            if (PtInRect(&chip->rc, pt) && chip->onClick) {
                chip->onClick();
                rebuildChipsAndLayout(*st);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
        }
        return 0;
    }
    if (msg == WM_KEYDOWN && wParam == VK_ESCAPE) {
        closeSubPopup(hwnd, st);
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
        ensureSubBuffer(*st, dc, cr.right, cr.bottom, isGlass);
        HDC mem = st->memDc;

        if (isGlass) {
            const UINT dpi = st->dpi;
            const float sc = static_cast<float>(dpi) / 96.0f;
            if (st->glass.beginDraw(mem, cr, sc)) {
                st->glass.clearTransparent();
                st->glass.drawGlassPanel(cr, GlassTier::Secondary, st->darkMode, 14.0f * sc, 0.0f, false, false, nullptr, false);

                const D2D1_COLOR_F txtMain = st->darkMode ? D2D1::ColorF(0.96f, 0.97f, 0.99f, 0.95f)
                                                          : D2D1::ColorF(0.08f, 0.10f, 0.14f, 0.94f);
                const D2D1_COLOR_F txtMuted = st->darkMode ? D2D1::ColorF(0.64f, 0.68f, 0.76f, 0.85f)
                                                           : D2D1::ColorF(0.36f, 0.41f, 0.50f, 0.86f);
                const int pad = S(dpi, 10);
                RECT hdr{pad, pad, st->resetBtn.left - S(dpi, 6), pad + S(dpi, 24)};
                st->glass.drawText(hdr, L"Subtitles & Styling", GlassTextRole::Title, txtMain, DWRITE_TEXT_ALIGNMENT_LEADING);
                st->glass.drawGlassButton(st->resetBtn, L"Reset", GlassIcon::None, st->darkMode, 6.0f * sc,
                                          st->hoveredBtn == 3 ? 1.0f : 0.0f, false, false, sc, false, false, true);
                st->glass.drawGlassButton(st->closeBtn, nullptr, GlassIcon::Close, st->darkMode, 6.0f * sc,
                                          st->hoveredBtn == 4 ? 1.0f : 0.0f, false, false, sc, false, st->hoveredBtn == 4, false);

                bool anySubSelected = false;
                for (const auto& t : st->subTracks) if (t.selected) anySubSelected = true;
                for (size_t i = 0; i < st->trackRects.size(); ++i) {
                    std::wstring label;
                    bool selected = false;
                    if (i == 0) {
                        label = L"Off (Disable Subtitles)";
                        selected = !anySubSelected;
                    } else if (st->subTracks.empty()) {
                        label = L"No Subtitle Tracks Detected";
                    } else {
                        const auto& t = st->subTracks[i - 1];
                        selected = t.selected;
                        label = L"#" + std::to_wstring(t.id) + L" ";
                        if (!t.language.empty()) label += L"[" + toUpper(t.language) + L"] ";
                        label += t.title.empty() ? (t.external ? L"External Subtitle" : L"Subtitle Track") : t.title;
                    }
                    const bool hov = (st->hoveredTrack == static_cast<int>(i));
                    st->glass.drawGlassButton(st->trackRects[i], label.c_str(), GlassIcon::None, st->darkMode,
                                              7.0f * sc, hov ? 1.0f : 0.0f, selected, selected, sc, selected, false, true);
                }

                st->glass.drawGlassButton(st->addFileBtn, L"Add Sub File", GlassIcon::PlusFile, st->darkMode, 7.0f * sc,
                                          st->hoveredBtn == 1 ? 1.0f : 0.0f, false, false, sc, true, false, true);
                st->glass.drawGlassButton(st->scanBtn, L"Auto-Scan", GlassIcon::ScanFolder, st->darkMode, 7.0f * sc,
                                          st->hoveredBtn == 2 ? 1.0f : 0.0f, false, false, sc, false, false, true);

                wchar_t delayLbl[32]{};
                std::swprintf(delayLbl, std::size(delayLbl), L"Delay %+.1fs", st->settings->subtitleDelaySeconds);
                st->glass.drawText(st->delayHdr, delayLbl, GlassTextRole::Caption, txtMuted);
                st->glass.drawText(st->sizeHdr, (L"Size " + std::to_wstring(st->settings->subtitleStyle.fontSize) + L"pt").c_str(), GlassTextRole::Caption, txtMuted);
                st->glass.drawText(st->colorHdr, L"Color", GlassTextRole::Caption, txtMuted);
                wchar_t bLbl[32]{};
                std::swprintf(bLbl, std::size(bLbl), L"Border %.1f", st->settings->subtitleStyle.borderSize);
                st->glass.drawText(st->borderHdr, bLbl, GlassTextRole::Caption, txtMuted);
                st->glass.drawText(st->posHdr, (L"Position " + std::to_wstring(st->settings->subtitleStyle.positionY) + L"%").c_str(), GlassTextRole::Caption, txtMuted);
                st->glass.drawText(st->fontHdr, L"Font", GlassTextRole::Caption, txtMuted);
                st->glass.drawText(st->codepageHdr, L"Encoding", GlassTextRole::Caption, txtMuted);

                int chipIdx = 0;
                for (const SubChip* c : allChips(*st)) {
                    const bool hov = (st->hoveredBtn == 100 + chipIdx);
                    if (c->hasCustomFill) {
                        const D2D1_COLOR_F swatch = D2D1::ColorF(
                            GetRValue(c->customFill) / 255.0f,
                            GetGValue(c->customFill) / 255.0f,
                            GetBValue(c->customFill) / 255.0f,
                            0.85f);
                        st->glass.drawGlassPanel(c->rc, GlassTier::Interactive, st->darkMode, 6.0f * sc, hov ? 1.0f : 0.0f, c->active, c->active, &swatch, c->active);
                        st->glass.drawText(c->rc, c->label.c_str(), GlassTextRole::SmallMono, D2D1::ColorF(0.06f, 0.08f, 0.12f, 0.96f), DWRITE_TEXT_ALIGNMENT_CENTER);
                    } else {
                        st->glass.drawGlassButton(c->rc, c->label.c_str(), GlassIcon::None, st->darkMode, 6.0f * sc,
                                                  hov ? 1.0f : 0.0f, c->active, c->active, sc, false, false, true);
                    }
                    ++chipIdx;
                }
                st->glass.endDraw();
            }
            BitBlt(dc, 0, 0, cr.right, cr.bottom, mem, 0, 0, SRCCOPY);
            EndPaint(hwnd, &ps);
            return 0;
        }

        if (st->theme == ThemeMode::Skeuomorphic || st->theme == ThemeMode::Studio) {
            const UINT dpi = st->dpi;
            const float sc = static_cast<float>(dpi) / 96.0f;
            const auto& tok = getStudioSkeuoTokens(st->theme, st->darkMode);
            if (st->glass.beginDraw(mem, cr, sc)) {
                drawStudioSkeuoBackdrop(st->glass, cr, st->theme, st->darkMode);
                drawStudioSkeuoPanel(st->glass, cr, st->theme, st->darkMode, false, tok.cornerRadiusPanel * sc);

                const int pad = S(dpi, 10);
                RECT hdr{pad, pad, st->resetBtn.left - S(dpi, 6), pad + S(dpi, 24)};
                st->glass.drawText(hdr, L"Subtitles & Styling", GlassTextRole::Title, tok.textPrimary, DWRITE_TEXT_ALIGNMENT_LEADING);
                drawStudioSkeuoButton(st->glass, st->resetBtn, L"Reset", GlassIcon::None, st->theme, st->darkMode,
                                      st->hoveredBtn == 3 ? 1.0f : 0.0f, false, false, sc);
                drawStudioSkeuoButton(st->glass, st->closeBtn, nullptr, GlassIcon::Close, st->theme, st->darkMode,
                                      st->hoveredBtn == 4 ? 1.0f : 0.0f, false, false, sc, false, st->hoveredBtn == 4, true);

                bool anySubSelected = false;
                for (const auto& t : st->subTracks) if (t.selected) anySubSelected = true;
                for (size_t i = 0; i < st->trackRects.size(); ++i) {
                    std::wstring label;
                    bool selected = false;
                    if (i == 0) {
                        label = L"Off (Disable Subtitles)";
                        selected = !anySubSelected;
                    } else if (st->subTracks.empty()) {
                        label = L"No Subtitle Tracks Detected";
                    } else {
                        const auto& t = st->subTracks[i - 1];
                        selected = t.selected;
                        label = L"#" + std::to_wstring(t.id) + L" ";
                        if (!t.language.empty()) label += L"[" + toUpper(t.language) + L"] ";
                        label += t.title.empty() ? (t.external ? L"External Subtitle" : L"Subtitle Track") : t.title;
                    }
                    const bool hov = (st->hoveredTrack == static_cast<int>(i));
                    drawStudioSkeuoButton(st->glass, st->trackRects[i], label.c_str(), GlassIcon::None, st->theme, st->darkMode,
                                          hov ? 1.0f : 0.0f, selected, selected, sc, selected);
                }

                drawStudioSkeuoButton(st->glass, st->addFileBtn, L"Add Sub File", GlassIcon::PlusFile, st->theme, st->darkMode,
                                      st->hoveredBtn == 1 ? 1.0f : 0.0f, false, false, sc, true);
                drawStudioSkeuoButton(st->glass, st->scanBtn, L"Auto-Scan", GlassIcon::ScanFolder, st->theme, st->darkMode,
                                      st->hoveredBtn == 2 ? 1.0f : 0.0f, false, false, sc);

                wchar_t delayLbl[32]{};
                std::swprintf(delayLbl, std::size(delayLbl), L"Delay %+.1fs", st->settings->subtitleDelaySeconds);
                st->glass.drawText(st->delayHdr, delayLbl, GlassTextRole::Caption, tok.textSecondary);
                st->glass.drawText(st->sizeHdr, (L"Size " + std::to_wstring(st->settings->subtitleStyle.fontSize) + L"pt").c_str(), GlassTextRole::Caption, tok.textSecondary);
                st->glass.drawText(st->colorHdr, L"Color", GlassTextRole::Caption, tok.textSecondary);
                wchar_t bLbl[32]{};
                std::swprintf(bLbl, std::size(bLbl), L"Border %.1f", st->settings->subtitleStyle.borderSize);
                st->glass.drawText(st->borderHdr, bLbl, GlassTextRole::Caption, tok.textSecondary);
                st->glass.drawText(st->posHdr, (L"Position " + std::to_wstring(st->settings->subtitleStyle.positionY) + L"%").c_str(), GlassTextRole::Caption, tok.textSecondary);
                st->glass.drawText(st->fontHdr, L"Font", GlassTextRole::Caption, tok.textSecondary);
                st->glass.drawText(st->codepageHdr, L"Encoding", GlassTextRole::Caption, tok.textSecondary);

                int chipIdx = 0;
                for (const SubChip* c : allChips(*st)) {
                    const bool hov = (st->hoveredBtn == 100 + chipIdx);
                    if (c->hasCustomFill) {
                        const D2D1_COLOR_F swatch = D2D1::ColorF(
                            GetRValue(c->customFill) / 255.0f,
                            GetGValue(c->customFill) / 255.0f,
                            GetBValue(c->customFill) / 255.0f, 1.0f);
                        ID2D1SolidColorBrush* br = nullptr;
                        if (st->glass.rt() && SUCCEEDED(st->glass.rt()->CreateSolidColorBrush(swatch, &br))) {
                            const float rPx = 4.0f * sc;
                            const D2D1_RECT_F rf{static_cast<float>(c->rc.left), static_cast<float>(c->rc.top),
                                                 static_cast<float>(c->rc.right), static_cast<float>(c->rc.bottom)};
                            st->glass.rt()->FillRoundedRectangle(D2D1::RoundedRect(rf, rPx, rPx), br);
                            br->SetColor(c->active ? tok.accent : tok.border);
                            st->glass.rt()->DrawRoundedRectangle(D2D1::RoundedRect(rf, rPx, rPx), br, c->active ? 2.0f : 1.0f);
                            br->Release();
                        }
                        st->glass.drawText(c->rc, c->label.c_str(), GlassTextRole::SmallMono, D2D1::ColorF(0.06f, 0.08f, 0.12f, 0.96f), DWRITE_TEXT_ALIGNMENT_CENTER);
                    } else {
                        drawStudioSkeuoButton(st->glass, c->rc, c->label.c_str(), GlassIcon::None, st->theme, st->darkMode,
                                              hov ? 1.0f : 0.0f, c->active, c->active, sc);
                    }
                    ++chipIdx;
                }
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

        RECT hdr{pad, pad, st->resetBtn.left - S(dpi, 6), pad + S(dpi, 24)};
        SetTextColor(mem, pal.text);
        DrawTextW(mem, L"SUBTITLES & STYLING", -1, &hdr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        drawBrutalButton(mem, st->resetBtn, L"RESET", st->fontMono, pal.accentDeep, pal.activeText, pal.border, S(dpi, 2), 0, false, st->hoveredBtn == 3);
        drawBrutalButton(mem, st->closeBtn, L"X", st->fontMono, pal.danger, RGB(255, 255, 255), pal.border, S(dpi, 2), 0, false, st->hoveredBtn == 4);

        // Track rows
        bool anySubSelected = false;
        for (const auto& t : st->subTracks) if (t.selected) anySubSelected = true;

        for (size_t i = 0; i < st->trackRects.size(); ++i) {
            std::wstring label;
            bool selected = false;
            if (i == 0) {
                label = L"OFF // DISABLE SUBTITLES";
                selected = !anySubSelected;
            } else if (st->subTracks.empty()) {
                label = L"NO SUBTITLE TRACKS DETECTED";
            } else {
                const auto& t = st->subTracks[i - 1];
                selected = t.selected;
                label = L"#" + std::to_wstring(t.id) + L" ";
                if (!t.language.empty()) label += L"[" + toUpper(t.language) + L"] ";
                label += t.title.empty() ? (t.external ? L"EXTERNAL SUBTITLE" : L"SUBTITLE TRACK") : toUpper(t.title);
            }
            const bool hov = (st->hoveredTrack == static_cast<int>(i));
            const COLORREF fill = selected ? pal.lime : (hov ? pal.accentDeep : pal.panel);
            const COLORREF txtCol = (selected || hov) ? pal.activeText : pal.text;
            drawBrutalButton(mem, st->trackRects[i], label.c_str(), st->fontMono, fill, txtCol, pal.border, S(dpi, 2), 0, selected, hov);
        }

        drawBrutalButton(mem, st->addFileBtn, L"+ ADD SUB FILE", st->fontMono, pal.accent, RGB(255, 255, 255), pal.border, S(dpi, 2), 0, false, st->hoveredBtn == 1);
        drawBrutalButton(mem, st->scanBtn, L"AUTO-SCAN", st->fontMono, pal.accentDeep, pal.activeText, pal.border, S(dpi, 2), 0, false, st->hoveredBtn == 2);

        auto drawRowLabel = [&](const RECT& r, const std::wstring& txt) {
            SelectObject(mem, st->fontMono);
            SetTextColor(mem, pal.text);
            RECT lr = r;
            DrawTextW(mem, txt.c_str(), -1, &lr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        };

        wchar_t delayLbl[32]{};
        std::swprintf(delayLbl, std::size(delayLbl), L"DELAY %+.1fS", st->settings->subtitleDelaySeconds);
        drawRowLabel(st->delayHdr, delayLbl);
        drawRowLabel(st->sizeHdr, L"SIZE " + std::to_wstring(st->settings->subtitleStyle.fontSize) + L"PT");
        drawRowLabel(st->colorHdr, L"COLOR");
        wchar_t bLbl[32]{};
        std::swprintf(bLbl, std::size(bLbl), L"BORDER %.1f", st->settings->subtitleStyle.borderSize);
        drawRowLabel(st->borderHdr, bLbl);
        drawRowLabel(st->posHdr, L"POS " + std::to_wstring(st->settings->subtitleStyle.positionY) + L"%");
        drawRowLabel(st->fontHdr, L"FONT");
        drawRowLabel(st->codepageHdr, L"ENCODING");

        int chipIdx = 0;
        for (const SubChip* c : allChips(*st)) {
            const bool hov = (st->hoveredBtn == 100 + chipIdx);
            COLORREF fill = c->hasCustomFill ? c->customFill : (c->active ? pal.lime : (hov ? pal.accentDeep : pal.panel));
            const COLORREF txtCol = c->hasCustomFill ? RGB(0, 0, 0) : ((c->active || hov) ? pal.activeText : pal.text);
            const int bdr = (c->hasCustomFill && c->active) ? S(dpi, 3) : S(dpi, 2);
            drawBrutalButton(mem, c->rc, c->label.c_str(), st->fontMono, fill, txtCol, pal.border, bdr, 0, c->active, hov);
            ++chipIdx;
        }

        SelectObject(mem, oldF);
        BitBlt(dc, 0, 0, cr.right, cr.bottom, mem, 0, 0, SRCCOPY);
        EndPaint(hwnd, &ps);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

}  // namespace

bool showSubtitleSettingsDialog(HWND parent, PlaybackController& controller, AppSettings& settings,
                                POINT anchorScreenPt, std::function<void()> onAutoScan) {
    HINSTANCE inst = GetModuleHandleW(nullptr);
    ensureSubPopupClass(inst);

    SubPopupState st;
    st.ctrl = &controller;
    st.settings = &settings;
    st.theme = settings.theme;
    st.darkMode = settings.darkMode;
    st.onAutoScan = std::move(onAutoScan);
    st.dpi = parent ? GetDpiForWindow(parent) : 96;
    if (st.dpi == 0) st.dpi = 96;

    st.fontBold = CreateFontW(-S(st.dpi, 13), 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                              OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Bahnschrift SemiBold");
    st.fontMono = CreateFontW(-S(st.dpi, 11), 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                              OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, FIXED_PITCH, L"Cascadia Mono");

    refreshSubTracks(st);
    rebuildChipsAndLayout(st);

    if (anchorScreenPt.x < 0 && parent) {
        RECT wr{};
        GetWindowRect(parent, &wr);
        anchorScreenPt = {(wr.left + wr.right - st.popW) / 2, wr.bottom - S(st.dpi, 70)};
    }

    HMONITOR mon = MonitorFromPoint(anchorScreenPt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(mon, &mi);
    const int x = std::clamp<int>(anchorScreenPt.x - st.popW / 3, mi.rcWork.left + S(st.dpi, 6),
                                  (std::max)(mi.rcWork.left, mi.rcWork.right - st.popW - S(st.dpi, 6)));
    int y = anchorScreenPt.y - st.popH - S(st.dpi, 6);
    if (y < mi.rcWork.top + S(st.dpi, 6)) y = anchorScreenPt.y + S(st.dpi, 36);
    y = std::clamp<int>(y, mi.rcWork.top + S(st.dpi, 6), (std::max)(mi.rcWork.top, mi.rcWork.bottom - st.popH - S(st.dpi, 6)));

    st.targetX = x;
    st.targetY = y;
    const bool isGlass = (settings.theme == ThemeMode::LiquidGlass);
    HWND popup = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | (isGlass ? WS_EX_LAYERED : 0), SubPopupClass, L"",
        WS_POPUP, x, y + S(st.dpi, 8), st.popW, st.popH, parent, nullptr, inst, nullptr);
    if (!popup) {
        DeleteObject(st.fontBold);
        DeleteObject(st.fontMono);
        return false;
    }

    SetWindowLongPtrW(popup, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&st));
    SetWindowLongPtrW(popup, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(subPopupProc));
    if (isGlass) {
        SetLayeredWindowAttributes(popup, 0, 255, LWA_ALPHA);
        configureGlassPopupWindow(popup, true, settings.darkMode, true);
    } else if (settings.theme == ThemeMode::Skeuomorphic || settings.theme == ThemeMode::Studio) {
        configureGlassDialogWindow(popup, true, settings.darkMode);
    }
    ShowWindow(popup, SW_SHOW);
    SetForegroundWindow(popup);
    SetTimer(popup, 99, 16, nullptr);

    MSG msg{};
    while (!st.done && IsWindow(popup) && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    releaseSubBuffer(st);
    DeleteObject(st.fontBold);
    DeleteObject(st.fontMono);
    if (parent && IsWindow(parent)) SetForegroundWindow(parent);
    return st.changed;
}

}  // namespace aurora
