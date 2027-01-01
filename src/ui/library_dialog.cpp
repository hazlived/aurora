#include "dialogs.h"
#include "liquid_glass.h"
#include "../library/database.h"
#include "../utilities/string_utils.h"

#include <algorithm>
#include <vector>

namespace aurora {
namespace {

constexpr wchar_t BookmarksClass[] = L"AuroraBookmarksDlg";

void ensureBookmarksClass(HINSTANCE inst) {
    static bool registered = false;
    if (registered) return;
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.lpszClassName = BookmarksClass;
    RegisterClassExW(&wc);
    registered = true;
}

struct BookmarksDlgState {
    Database* db{};
    std::wstring currentLocation;
    double currentPosSec = 0.0;
    std::wstring currentTitle;
    std::function<void(const std::wstring&, double)> onJump;
    std::vector<BookmarkRecord> records;
    HWND list{};
    HWND noteEdit{};
    bool done = false;
};

void refreshBookmarks(BookmarksDlgState& st) {
    SendMessageW(st.list, LB_RESETCONTENT, 0, 0);
    st.records = st.db->listBookmarks();
    for (const auto& b : st.records) {
        const std::wstring label = L"[" + formatDuration(b.positionSeconds) + L"] " + b.title +
                                   (b.note.empty() ? L"" : (L" — " + b.note));
        SendMessageW(st.list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
    }
}

LRESULT CALLBACK bookmarksDlgProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* st = reinterpret_cast<BookmarksDlgState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!st) return DefWindowProcW(hwnd, msg, wParam, lParam);

    if (msg == WM_COMMAND) {
        const int id = LOWORD(wParam);
        if (id == 4501) {  // Add bookmark
            if (st->currentLocation.empty()) {
                MessageBoxW(hwnd, L"Play a media item before adding a bookmark.", L"Bookmarks", MB_OK | MB_ICONINFORMATION);
                return 0;
            }
            wchar_t noteBuf[256]{};
            GetWindowTextW(st->noteEdit, noteBuf, static_cast<int>(std::size(noteBuf)));
            st->db->addBookmark(st->currentLocation, st->currentTitle.empty() ? st->currentLocation : st->currentTitle,
                                st->currentPosSec, trim(noteBuf));
            SetWindowTextW(st->noteEdit, L"");
            refreshBookmarks(*st);
            return 0;
        }
        if (id == 4502 || (id == 4500 && HIWORD(wParam) == LBN_DBLCLK)) {  // Jump
            const int sel = static_cast<int>(SendMessageW(st->list, LB_GETCURSEL, 0, 0));
            if (sel >= 0 && sel < static_cast<int>(st->records.size()) && st->onJump) {
                const auto& rec = st->records[static_cast<size_t>(sel)];
                st->onJump(rec.location, rec.positionSeconds);
                st->done = true;
                DestroyWindow(hwnd);
            }
            return 0;
        }
        if (id == 4503) {  // Delete
            const int sel = static_cast<int>(SendMessageW(st->list, LB_GETCURSEL, 0, 0));
            if (sel >= 0 && sel < static_cast<int>(st->records.size())) {
                st->db->removeBookmark(st->records[static_cast<size_t>(sel)].id);
                refreshBookmarks(*st);
            }
            return 0;
        }
        if (id == IDOK || id == IDCANCEL) {
            st->done = true;
            DestroyWindow(hwnd);
            return 0;
        }
    }
    if (msg == WM_CLOSE) {
        st->done = true;
        DestroyWindow(hwnd);
        return 0;
    }
    if (msg == WM_DESTROY) {
        st->done = true;
        PostThreadMessageW(GetCurrentThreadId(), WM_NULL, 0, 0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

}  // namespace

void showBookmarksDialog(HWND parent, Database& db, const std::wstring& currentLocation, double currentPosSec,
                         const std::wstring& currentTitle, std::function<void(const std::wstring&, double)> onJump,
                         ThemeMode theme, bool darkMode) {
    HINSTANCE inst = GetModuleHandleW(nullptr);
    ensureBookmarksClass(inst);
    const UINT dpi = parent ? GetDpiForWindow(parent) : 96;
    auto S = [&](int px) { return MulDiv(px, static_cast<int>(dpi), 96); };

    HWND dlg = CreateWindowExW(
        WS_EX_DLGMODALFRAME, BookmarksClass, L"Bookmarks",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
        CW_USEDEFAULT, CW_USEDEFAULT, S(560), S(420), parent, nullptr, inst, nullptr);
    if (!dlg) return;

    BookmarksDlgState st;
    st.db = &db;
    st.currentLocation = currentLocation;
    st.currentPosSec = currentPosSec;
    st.currentTitle = currentTitle;
    st.onJump = std::move(onJump);
    SetWindowLongPtrW(dlg, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&st));
    SetWindowLongPtrW(dlg, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(bookmarksDlgProc));

    CreateWindowExW(0, L"STATIC", L"Note:", WS_CHILD | WS_VISIBLE, S(14), S(16), S(50), S(20), dlg, nullptr, inst, nullptr);
    st.noteEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, S(68), S(13), S(310), S(24), dlg, nullptr, inst, nullptr);
    CreateWindowExW(0, L"BUTTON", L"Add Current Pos", WS_CHILD | WS_VISIBLE | WS_TABSTOP, S(388), S(12), S(144), S(26), dlg, reinterpret_cast<HMENU>(4501), inst, nullptr);

    st.list = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", L"", WS_CHILD | WS_VISIBLE | WS_VSCROLL | LBS_NOTIFY, S(14), S(48), S(518), S(276), dlg, reinterpret_cast<HMENU>(4500), inst, nullptr);
    CreateWindowExW(0, L"BUTTON", L"Jump To", WS_CHILD | WS_VISIBLE | WS_TABSTOP, S(14), S(336), S(110), S(28), dlg, reinterpret_cast<HMENU>(4502), inst, nullptr);
    CreateWindowExW(0, L"BUTTON", L"Delete", WS_CHILD | WS_VISIBLE | WS_TABSTOP, S(134), S(336), S(110), S(28), dlg, reinterpret_cast<HMENU>(4503), inst, nullptr);
    CreateWindowExW(0, L"BUTTON", L"Close", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON, S(422), S(336), S(110), S(28), dlg, reinterpret_cast<HMENU>(IDOK), inst, nullptr);

    refreshBookmarks(st);

    HFONT font = CreateFontW(
        -MulDiv(13, static_cast<int>(dpi), 96), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH,
        L"Segoe UI Variable");
    EnumChildWindows(dlg, [](HWND child, LPARAM lp) -> BOOL {
        SendMessageW(child, WM_SETFONT, static_cast<WPARAM>(lp), TRUE);
        return TRUE;
    }, reinterpret_cast<LPARAM>(font));

    applyGlassDialogTheme(dlg, theme, darkMode);
    if (parent) EnableWindow(parent, FALSE);
    ShowWindow(dlg, SW_SHOW);
    UpdateWindow(dlg);
    MSG msg{};
    while (!st.done && IsWindow(dlg) && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) {
            PostMessageW(dlg, WM_CLOSE, 0, 0);
            continue;
        }
        if (!IsDialogMessageW(dlg, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    if (parent) {
        EnableWindow(parent, TRUE);
        SetForegroundWindow(parent);
    }
    DeleteObject(font);
}

}  // namespace aurora
