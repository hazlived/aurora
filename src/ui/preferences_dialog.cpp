#include "dialogs.h"
#include "liquid_glass.h"
#include "theme.h"
#include "../utilities/logger.h"
#include "../utilities/string_utils.h"
#include "../windows/windows_integration.h"

#include <commdlg.h>
#include <algorithm>
#include <array>
#include <commdlg.h>

namespace aurora {
namespace {

constexpr wchar_t PrefClass[] = L"AuroraPreferencesDlg";

void ensurePrefClass(HINSTANCE inst) {
    static bool registered = false;
    if (registered) return;
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.lpszClassName = PrefClass;
    RegisterClassExW(&wc);
    registered = true;
}

struct PrefState {
    AppSettings* settings{};
    std::vector<ShortcutBinding> bindings;
    HWND themeCombo{}, darkModeCheck{}, logCombo{}, resumeCheck{}, autoSubCheck{}, singleInstCheck{}, trayCheck{}, minTrayCheck{};
    HWND crashDumpCheck{}, updateCheck{}, ytdlpEdit{}, cookiesBrowserCombo{}, cookiesFileEdit{}, shotEdit{}, assocStatus{};
    HWND shortcutList{}, shortcutEdit{};
    bool changed = false;
    bool done = false;
};

constexpr std::array<const wchar_t*, 7> PrefCookieBrowserIds = {
    L"", L"firefox", L"edge", L"chrome", L"brave", L"opera", L"vivaldi"
};
constexpr std::array<const wchar_t*, 7> PrefCookieBrowserLabels = {
    L"None", L"Firefox", L"Microsoft Edge", L"Google Chrome", L"Brave", L"Opera", L"Vivaldi"
};

void refreshShortcutList(PrefState& st) {
    SendMessageW(st.shortcutList, LB_RESETCONTENT, 0, 0);
    for (const auto& b : st.bindings) {
        const std::wstring row = b.commandId + L"  ->  " + b.keyText;
        SendMessageW(st.shortcutList, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(row.c_str()));
    }
}

void refreshAssocStatus(PrefState& st) {
    const bool reg = WindowsIntegration::areFileAssociationsRegistered();
    SetWindowTextW(st.assocStatus, reg ? L"Status: Per-user file associations registered." : L"Status: Not registered.");
}

LRESULT CALLBACK prefDlgProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* st = reinterpret_cast<PrefState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!st) return DefWindowProcW(hwnd, msg, wParam, lParam);

    if (msg == WM_COMMAND) {
        const int id = LOWORD(wParam);
        if (id == 5001) {  // Register file associations
            const auto res = WindowsIntegration::registerFileAssociations();
            if (!res.succeeded()) MessageBoxW(hwnd, res.error.formatFull().c_str(), L"File Associations", MB_OK | MB_ICONWARNING);
            refreshAssocStatus(*st);
            return 0;
        }
        if (id == 5002) {  // Unregister file associations
            WindowsIntegration::unregisterFileAssociations();
            refreshAssocStatus(*st);
            return 0;
        }
        if (id == 5003 && HIWORD(wParam) == LBN_SELCHANGE) {
            const int sel = static_cast<int>(SendMessageW(st->shortcutList, LB_GETCURSEL, 0, 0));
            if (sel >= 0 && sel < static_cast<int>(st->bindings.size())) {
                SetWindowTextW(st->shortcutEdit, st->bindings[static_cast<size_t>(sel)].keyText.c_str());
            }
            return 0;
        }
        if (id == 5004) {  // Update shortcut binding
            const int sel = static_cast<int>(SendMessageW(st->shortcutList, LB_GETCURSEL, 0, 0));
            if (sel >= 0 && sel < static_cast<int>(st->bindings.size())) {
                wchar_t buf[64]{};
                GetWindowTextW(st->shortcutEdit, buf, static_cast<int>(std::size(buf)));
                const std::wstring key = trim(buf);
                ACCEL testAccel{};
                if (!WindowsIntegration::parseShortcutString(key, testAccel, 1)) {
                    MessageBoxW(hwnd, L"Unrecognized key format. Examples: Space, Ctrl+O, Shift+Left, F11, [",
                                L"Invalid Shortcut", MB_OK | MB_ICONWARNING);
                    return 0;
                }
                st->bindings[static_cast<size_t>(sel)].keyText = key;
                refreshShortcutList(*st);
                SendMessageW(st->shortcutList, LB_SETCURSEL, sel, 0);
            }
            return 0;
        }
        if (id == 5005) {  // Reset shortcuts
            st->bindings = WindowsIntegration::defaultShortcutBindings();
            refreshShortcutList(*st);
            return 0;
        }
        if (id == 5006) {  // Browse cookies.txt
            wchar_t fileBuf[MAX_PATH]{};
            OPENFILENAMEW ofn{sizeof(ofn)};
            ofn.hwndOwner = hwnd;
            ofn.lpstrFilter = L"Cookies Files (*.txt)\0*.txt\0All Files (*.*)\0*.*\0";
            ofn.lpstrFile = fileBuf;
            ofn.nMaxFile = MAX_PATH;
            ofn.lpstrTitle = L"Select Netscape cookies.txt File";
            ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
            if (GetOpenFileNameW(&ofn)) {
                SetWindowTextW(st->cookiesFileEdit, fileBuf);
            }
            return 0;
        }
        if (id == IDOK) {
            const int themeIdx = static_cast<int>(SendMessageW(st->themeCombo, CB_GETCURSEL, 0, 0));
            const auto modes = allThemeModes();
            if (themeIdx >= 0 && themeIdx < static_cast<int>(modes.size())) {
                st->settings->theme = modes[static_cast<size_t>(themeIdx)];
            } else {
                st->settings->theme = ThemeMode::NeoBrutal;
            }
            const int lvl = std::clamp<int>(static_cast<int>(SendMessageW(st->logCombo, CB_GETCURSEL, 0, 0)), 0, 3);
            st->settings->logLevel = static_cast<LogLevel>(lvl);
            Logger::setLevel(st->settings->logLevel);

            auto isChecked = [](HWND h) { return SendMessageW(h, BM_GETCHECK, 0, 0) == BST_CHECKED; };
            st->settings->darkMode = isChecked(st->darkModeCheck);
            st->settings->resumeLastPlayback = isChecked(st->resumeCheck);
            st->settings->autoDiscoverSubtitles = isChecked(st->autoSubCheck);
            st->settings->singleInstance = isChecked(st->singleInstCheck);
            st->settings->showTrayIcon = isChecked(st->trayCheck);
            st->settings->minimizeToTray = isChecked(st->minTrayCheck);
            st->settings->optInCrashDumps = isChecked(st->crashDumpCheck);
            st->settings->optInUpdateCheck = isChecked(st->updateCheck);
            WindowsIntegration::setCrashDumpsEnabled(st->settings->optInCrashDumps);

            wchar_t buf[1024]{};
            GetWindowTextW(st->ytdlpEdit, buf, static_cast<int>(std::size(buf)));
            st->settings->ytdlpPath = trim(buf);
            const int cbIdx = static_cast<int>(SendMessageW(st->cookiesBrowserCombo, CB_GETCURSEL, 0, 0));
            st->settings->ytdlpCookiesBrowser = (cbIdx >= 0 && cbIdx < static_cast<int>(PrefCookieBrowserIds.size()))
                ? PrefCookieBrowserIds[static_cast<size_t>(cbIdx)] : L"";
            GetWindowTextW(st->cookiesFileEdit, buf, static_cast<int>(std::size(buf)));
            st->settings->ytdlpCookiesFile = trim(buf);
            GetWindowTextW(st->shotEdit, buf, static_cast<int>(std::size(buf)));
            st->settings->screenshotDir = trim(buf);
            st->settings->customShortcuts = st->bindings;

            st->changed = true;
            st->done = true;
            DestroyWindow(hwnd);
            return 0;
        }
        if (id == IDCANCEL) {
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

bool showPreferencesDialog(HWND parent, AppSettings& settings) {
    HINSTANCE inst = GetModuleHandleW(nullptr);
    ensurePrefClass(inst);
    const UINT dpi = parent ? GetDpiForWindow(parent) : 96;
    auto S = [&](int px) { return MulDiv(px, static_cast<int>(dpi), 96); };

    HWND dlg = CreateWindowExW(
        WS_EX_DLGMODALFRAME, PrefClass, L"Aurora Player Preferences",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
        CW_USEDEFAULT, CW_USEDEFAULT, S(680), S(626), parent, nullptr, inst, nullptr);
    if (!dlg) return false;

    PrefState st;
    st.settings = &settings;
    st.bindings = WindowsIntegration::defaultShortcutBindings();
    for (const auto& c : settings.customShortcuts) {
        auto it = std::find_if(st.bindings.begin(), st.bindings.end(), [&](const ShortcutBinding& b) {
            return b.commandId == c.commandId;
        });
        if (it != st.bindings.end()) it->keyText = c.keyText;
    }

    SetWindowLongPtrW(dlg, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&st));
    SetWindowLongPtrW(dlg, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(prefDlgProc));

    CreateWindowExW(0, L"STATIC", L"Theme:", WS_CHILD | WS_VISIBLE, S(14), S(17), S(60), S(20), dlg, nullptr, inst, nullptr);
    st.themeCombo = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST, S(78), S(13), S(174), S(160), dlg, nullptr, inst, nullptr);
    const auto themeModes = allThemeModes();
    int curThemeSel = 0;
    for (size_t i = 0; i < themeModes.size(); ++i) {
        SendMessageW(st.themeCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(themeDisplayName(themeModes[i])));
        if (themeModes[i] == settings.theme) curThemeSel = static_cast<int>(i);
    }
    SendMessageW(st.themeCombo, CB_SETCURSEL, curThemeSel, 0);

    st.darkModeCheck = CreateWindowExW(0, L"BUTTON", L"Dark Mode", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX, S(264), S(15), S(96), S(22), dlg, nullptr, inst, nullptr);
    SendMessageW(st.darkModeCheck, BM_SETCHECK, settings.darkMode ? BST_CHECKED : BST_UNCHECKED, 0);

    CreateWindowExW(0, L"STATIC", L"Log Level:", WS_CHILD | WS_VISIBLE, S(374), S(17), S(76), S(20), dlg, nullptr, inst, nullptr);
    st.logCombo = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST, S(456), S(13), S(130), S(140), dlg, nullptr, inst, nullptr);
    for (const wchar_t* l : {L"Error", L"Warning", L"Info", L"Debug"}) {
        SendMessageW(st.logCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(l));
    }
    SendMessageW(st.logCombo, CB_SETCURSEL, static_cast<int>(settings.logLevel), 0);

    auto addCheck = [&](int x, int y, int w, const wchar_t* text, bool val) {
        HWND c = CreateWindowExW(0, L"BUTTON", text, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX, S(x), S(y), S(w), S(22), dlg, nullptr, inst, nullptr);
        SendMessageW(c, BM_SETCHECK, val ? BST_CHECKED : BST_UNCHECKED, 0);
        return c;
    };

    st.resumeCheck = addCheck(14, 48, 290, L"Resume playback from last position", settings.resumeLastPlayback);
    st.autoSubCheck = addCheck(320, 48, 320, L"Auto-discover local subtitle files", settings.autoDiscoverSubtitles);
    st.singleInstCheck = addCheck(14, 74, 290, L"Single-instance mode (handoff CLI files)", settings.singleInstance);
    st.trayCheck = addCheck(320, 74, 320, L"Show system tray icon", settings.showTrayIcon);
    st.minTrayCheck = addCheck(14, 100, 290, L"Minimize to system tray", settings.minimizeToTray);
    st.crashDumpCheck = addCheck(320, 100, 320, L"Opt-in local crash minidumps", settings.optInCrashDumps);
    st.updateCheck = addCheck(14, 126, 400, L"Allow manual update checks (never automatic)", settings.optInUpdateCheck);

    CreateWindowExW(0, L"STATIC", L"yt-dlp.exe path:", WS_CHILD | WS_VISIBLE, S(14), S(162), S(120), S(20), dlg, nullptr, inst, nullptr);
    st.ytdlpEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", settings.ytdlpPath.c_str(), WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, S(140), S(158), S(510), S(24), dlg, nullptr, inst, nullptr);

    CreateWindowExW(0, L"STATIC", L"Browser cookies:", WS_CHILD | WS_VISIBLE, S(14), S(194), S(120), S(20), dlg, nullptr, inst, nullptr);
    st.cookiesBrowserCombo = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST, S(140), S(190), S(190), S(180), dlg, nullptr, inst, nullptr);
    int curCbSel = 0;
    const std::wstring curBrowser = toLower(trim(settings.ytdlpCookiesBrowser));
    for (size_t i = 0; i < PrefCookieBrowserLabels.size(); ++i) {
        SendMessageW(st.cookiesBrowserCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(PrefCookieBrowserLabels[i]));
        if (curBrowser == PrefCookieBrowserIds[i]) curCbSel = static_cast<int>(i);
    }
    SendMessageW(st.cookiesBrowserCombo, CB_SETCURSEL, curCbSel, 0);

    CreateWindowExW(0, L"STATIC", L"Cookies file:", WS_CHILD | WS_VISIBLE, S(14), S(226), S(120), S(20), dlg, nullptr, inst, nullptr);
    st.cookiesFileEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", settings.ytdlpCookiesFile.c_str(), WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, S(140), S(222), S(424), S(24), dlg, nullptr, inst, nullptr);
    CreateWindowExW(0, L"BUTTON", L"Browse...", WS_CHILD | WS_VISIBLE | WS_TABSTOP, S(572), S(221), S(78), S(25), dlg, reinterpret_cast<HMENU>(5006), inst, nullptr);

    CreateWindowExW(0, L"STATIC", L"Screenshots dir:", WS_CHILD | WS_VISIBLE, S(14), S(258), S(120), S(20), dlg, nullptr, inst, nullptr);
    st.shotEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", settings.screenshotDir.c_str(), WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, S(140), S(254), S(510), S(24), dlg, nullptr, inst, nullptr);

    CreateWindowExW(0, L"BUTTON", L"Register File Associations", WS_CHILD | WS_VISIBLE | WS_TABSTOP, S(14), S(292), S(190), S(28), dlg, reinterpret_cast<HMENU>(5001), inst, nullptr);
    CreateWindowExW(0, L"BUTTON", L"Remove Associations", WS_CHILD | WS_VISIBLE | WS_TABSTOP, S(214), S(292), S(160), S(28), dlg, reinterpret_cast<HMENU>(5002), inst, nullptr);
    st.assocStatus = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE, S(386), S(297), S(270), S(20), dlg, nullptr, inst, nullptr);
    refreshAssocStatus(st);

    CreateWindowExW(0, L"STATIC", L"Keyboard Shortcuts:", WS_CHILD | WS_VISIBLE, S(14), S(334), S(200), S(20), dlg, nullptr, inst, nullptr);
    st.shortcutList = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", L"", WS_CHILD | WS_VISIBLE | WS_VSCROLL | LBS_NOTIFY, S(14), S(358), S(636), S(130), dlg, reinterpret_cast<HMENU>(5003), inst, nullptr);
    st.shortcutEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, S(14), S(498), S(200), S(24), dlg, nullptr, inst, nullptr);
    CreateWindowExW(0, L"BUTTON", L"Set Key", WS_CHILD | WS_VISIBLE | WS_TABSTOP, S(224), S(496), S(100), S(28), dlg, reinterpret_cast<HMENU>(5004), inst, nullptr);
    CreateWindowExW(0, L"BUTTON", L"Reset Defaults", WS_CHILD | WS_VISIBLE | WS_TABSTOP, S(334), S(496), S(120), S(28), dlg, reinterpret_cast<HMENU>(5005), inst, nullptr);

    CreateWindowExW(0, L"BUTTON", L"Save", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON, S(450), S(542), S(96), S(30), dlg, reinterpret_cast<HMENU>(IDOK), inst, nullptr);
    CreateWindowExW(0, L"BUTTON", L"Cancel", WS_CHILD | WS_VISIBLE | WS_TABSTOP, S(554), S(542), S(96), S(30), dlg, reinterpret_cast<HMENU>(IDCANCEL), inst, nullptr);

    refreshShortcutList(st);

    HFONT font = CreateFontW(
        -MulDiv(13, static_cast<int>(dpi), 96), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH,
        L"Segoe UI Variable");
    EnumChildWindows(dlg, [](HWND child, LPARAM lp) -> BOOL {
        SendMessageW(child, WM_SETFONT, static_cast<WPARAM>(lp), TRUE);
        return TRUE;
    }, reinterpret_cast<LPARAM>(font));

    applyGlassDialogTheme(dlg, settings.theme, settings.darkMode);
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
    return st.changed;
}

}  // namespace aurora
