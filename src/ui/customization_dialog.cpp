#include "dialogs.h"
#include "liquid_glass.h"
#include "../plugins/plugin_manager.h"
#include "../plugins/profile_manager.h"
#include "../utilities/logger.h"
#include "../utilities/string_utils.h"

#include <commdlg.h>
#include <sstream>

namespace aurora {
namespace {

constexpr wchar_t CustClass[] = L"AuroraCustomizationDlg";

void ensureCustClass(HINSTANCE inst) {
    static bool registered = false;
    if (registered) return;
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.lpszClassName = CustClass;
    RegisterClassExW(&wc);
    registered = true;
}

HFONT createCustFont(UINT dpi) {
    return CreateFontW(
        -MulDiv(13, static_cast<int>(dpi), 96), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH,
        L"Segoe UI Variable");
}

void applyFont(HWND dlg, HFONT f) {
    EnumChildWindows(dlg, [](HWND child, LPARAM lp) -> BOOL {
        SendMessageW(child, WM_SETFONT, static_cast<WPARAM>(lp), TRUE);
        return TRUE;
    }, reinterpret_cast<LPARAM>(f));
}

void runCustModal(HWND parent, HWND dlg, bool& done) {
    if (parent) EnableWindow(parent, FALSE);
    ShowWindow(dlg, SW_SHOW);
    UpdateWindow(dlg);
    MSG msg{};
    while (!done && IsWindow(dlg) && GetMessageW(&msg, nullptr, 0, 0) > 0) {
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
}

// ---------- Command Palette ----------

struct PaletteState {
    const std::vector<PaletteAction>* all{};
    std::vector<PaletteAction> filtered;
    HWND filterEdit{}, list{};
    int selectedCommand = 0;
    bool done = false;
};

void refreshPalette(PaletteState& st) {
    wchar_t buf[128]{};
    GetWindowTextW(st.filterEdit, buf, static_cast<int>(std::size(buf)));
    const std::wstring q = toLower(trim(buf));
    SendMessageW(st.list, LB_RESETCONTENT, 0, 0);
    st.filtered.clear();
    for (const auto& act : *st.all) {
        if (q.empty() || toLower(act.label).find(q) != std::wstring::npos) {
            st.filtered.push_back(act);
            SendMessageW(st.list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(act.label.c_str()));
        }
    }
    if (!st.filtered.empty()) SendMessageW(st.list, LB_SETCURSEL, 0, 0);
}

LRESULT CALLBACK paletteProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* st = reinterpret_cast<PaletteState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!st) return DefWindowProcW(hwnd, msg, wParam, lParam);
    if (msg == WM_COMMAND) {
        const int id = LOWORD(wParam);
        if (id == 4701 && HIWORD(wParam) == EN_CHANGE) {
            refreshPalette(*st);
            return 0;
        }
        if (id == IDOK || (id == 4702 && HIWORD(wParam) == LBN_DBLCLK)) {
            const int sel = static_cast<int>(SendMessageW(st->list, LB_GETCURSEL, 0, 0));
            if (sel >= 0 && sel < static_cast<int>(st->filtered.size())) {
                st->selectedCommand = st->filtered[static_cast<size_t>(sel)].commandId;
            }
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

// ---------- Profiles & Plugins ----------

struct ProfPlugState {
    PlaybackController* ctrl{};
    AppSettings* settings{};
    ProfileManager profMgr;
    PluginManager plugMgr;
    std::vector<PlaybackProfile> profiles;
    std::vector<PluginManifest> plugins;
    HWND profList{}, profNameEdit{}, plugList{};
    bool changed = false;
    bool done = false;
};

void refreshProfPlug(ProfPlugState& st) {
    SendMessageW(st.profList, LB_RESETCONTENT, 0, 0);
    st.profiles = st.profMgr.listProfiles();
    for (const auto& p : st.profiles) {
        const std::wstring active = (p.name == st.settings->activeProfile) ? L" [Active]" : L"";
        SendMessageW(st.profList, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>((p.name + active + L" — " + p.description).c_str()));
    }

    SendMessageW(st.plugList, LB_RESETCONTENT, 0, 0);
    st.plugins = st.plugMgr.discoverPlugins();
    for (const auto& pl : st.plugins) {
        const std::wstring status = pl.enabled ? L"[Enabled] " : (pl.trusted ? L"[Disabled] " : L"[Untrusted] ");
        SendMessageW(st.plugList, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>((status + pl.name + L" v" + pl.version + L" (API " + pl.apiVersion + L")").c_str()));
    }
}

LRESULT CALLBACK profPlugProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* st = reinterpret_cast<ProfPlugState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!st) return DefWindowProcW(hwnd, msg, wParam, lParam);

    if (msg == WM_COMMAND) {
        const int id = LOWORD(wParam);
        if (id == 4801) {  // Apply profile
            const int sel = static_cast<int>(SendMessageW(st->profList, LB_GETCURSEL, 0, 0));
            if (sel >= 0 && sel < static_cast<int>(st->profiles.size())) {
                const auto& p = st->profiles[static_cast<size_t>(sel)];
                st->profMgr.applyProfileToSettings(p, *st->settings);
                st->ctrl->applyVideoAdjustments(st->settings->video);
                st->ctrl->setEqualizer(st->settings->equalizerBands, st->settings->equalizerEnabled);
                st->changed = true;
                refreshProfPlug(*st);
            }
            return 0;
        }
        if (id == 4802) {  // Save current as custom profile
            wchar_t buf[128]{};
            GetWindowTextW(st->profNameEdit, buf, static_cast<int>(std::size(buf)));
            const std::wstring name = trim(buf);
            if (name.empty()) return 0;
            PlaybackProfile custom;
            custom.name = name;
            custom.description = L"User custom profile";
            custom.video = st->settings->video;
            custom.equalizerEnabled = st->settings->equalizerEnabled;
            custom.equalizerBands = st->settings->equalizerBands;
            custom.networkCacheMs = st->settings->networkCacheMs;
            st->profMgr.saveCustomProfile(custom);
            st->settings->activeProfile = name;
            st->changed = true;
            refreshProfPlug(*st);
            return 0;
        }
        if (id == 4803) {  // Export settings/profile
            wchar_t path[MAX_PATH] = L"aurora-config.ini";
            OPENFILENAMEW ofn{sizeof(ofn)};
            ofn.hwndOwner = hwnd;
            ofn.lpstrFile = path;
            ofn.nMaxFile = MAX_PATH;
            ofn.lpstrFilter = L"INI Config (*.ini)\0*.ini\0";
            ofn.lpstrDefExt = L"ini";
            ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
            if (GetSaveFileNameW(&ofn)) {
                SettingsStore::exportToFile(*st->settings, path);
            }
            return 0;
        }
        if (id == 4804) {  // Import settings
            wchar_t path[MAX_PATH]{};
            OPENFILENAMEW ofn{sizeof(ofn)};
            ofn.hwndOwner = hwnd;
            ofn.lpstrFile = path;
            ofn.nMaxFile = MAX_PATH;
            ofn.lpstrFilter = L"INI Config (*.ini)\0*.ini\0";
            ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
            if (GetOpenFileNameW(&ofn) && SettingsStore::importFromFile(path, *st->settings)) {
                st->ctrl->applyVideoAdjustments(st->settings->video);
                st->ctrl->setEqualizer(st->settings->equalizerBands, st->settings->equalizerEnabled);
                st->changed = true;
                refreshProfPlug(*st);
            }
            return 0;
        }
        if (id == 4805) {  // Toggle plugin enable/disable with security prompt
            const int sel = static_cast<int>(SendMessageW(st->plugList, LB_GETCURSEL, 0, 0));
            if (sel >= 0 && sel < static_cast<int>(st->plugins.size())) {
                const auto& pl = st->plugins[static_cast<size_t>(sel)];
                if (!pl.enabled) {
                    const std::wstring prompt = L"Enable plugin '" + pl.name + L"'?\nPermissions: " +
                        (pl.permissions.empty() ? L"unspecified" : pl.permissions) +
                        L"\n\nOnly enable plugins from sources you trust.";
                    if (MessageBoxW(hwnd, prompt.c_str(), L"Plugin Security Warning", MB_YESNO | MB_ICONWARNING) == IDYES) {
                        st->plugMgr.setPluginEnabled(pl.id, true, true);
                    }
                } else {
                    st->plugMgr.setPluginEnabled(pl.id, false, pl.trusted);
                }
                refreshProfPlug(*st);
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

// ---------- Property Inspector ----------

struct PropState {
    PlaybackController* ctrl{};
    HWND nameEdit{}, valEdit{}, status{};
    bool done = false;
};

LRESULT CALLBACK propProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* st = reinterpret_cast<PropState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!st) return DefWindowProcW(hwnd, msg, wParam, lParam);
    if (msg == WM_COMMAND) {
        const int id = LOWORD(wParam);
        wchar_t nbuf[128]{}, vbuf[256]{};
        GetWindowTextW(st->nameEdit, nbuf, static_cast<int>(std::size(nbuf)));
        GetWindowTextW(st->valEdit, vbuf, static_cast<int>(std::size(vbuf)));
        if (id == 4901) {  // Get
            const std::wstring val = st->ctrl->getSafeProperty(trim(nbuf));
            SetWindowTextW(st->valEdit, val.c_str());
            SetWindowTextW(st->status, val.empty() ? L"(empty or non-allowlisted property)" : L"Read property successfully.");
            return 0;
        }
        if (id == 4902) {  // Set
            const auto res = st->ctrl->setSafeProperty(trim(nbuf), trim(vbuf));
            SetWindowTextW(st->status, res.succeeded() ? L"Updated property." : res.error.userMessage.c_str());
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

int showCommandPaletteDialog(HWND parent, const std::vector<PaletteAction>& actions, ThemeMode theme, bool darkMode) {
    HINSTANCE inst = GetModuleHandleW(nullptr);
    ensureCustClass(inst);
    const UINT dpi = parent ? GetDpiForWindow(parent) : 96;
    auto S = [&](int px) { return MulDiv(px, static_cast<int>(dpi), 96); };

    HWND dlg = CreateWindowExW(
        WS_EX_DLGMODALFRAME, CustClass, L"Command Palette",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
        CW_USEDEFAULT, CW_USEDEFAULT, S(480), S(380), parent, nullptr, inst, nullptr);
    if (!dlg) return 0;

    PaletteState st;
    st.all = &actions;
    SetWindowLongPtrW(dlg, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&st));
    SetWindowLongPtrW(dlg, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(paletteProc));

    st.filterEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, S(12), S(12), S(440), S(26), dlg, reinterpret_cast<HMENU>(4701), inst, nullptr);
    st.list = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", L"", WS_CHILD | WS_VISIBLE | WS_VSCROLL | LBS_NOTIFY, S(12), S(46), S(440), S(246), dlg, reinterpret_cast<HMENU>(4702), inst, nullptr);
    CreateWindowExW(0, L"BUTTON", L"Run", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON, S(260), S(304), S(90), S(28), dlg, reinterpret_cast<HMENU>(IDOK), inst, nullptr);
    CreateWindowExW(0, L"BUTTON", L"Cancel", WS_CHILD | WS_VISIBLE | WS_TABSTOP, S(360), S(304), S(90), S(28), dlg, reinterpret_cast<HMENU>(IDCANCEL), inst, nullptr);

    refreshPalette(st);
    HFONT font = createCustFont(dpi);
    applyFont(dlg, font);
    applyGlassDialogTheme(dlg, theme, darkMode);
    SetFocus(st.filterEdit);
    runCustModal(parent, dlg, st.done);
    DeleteObject(font);
    return st.selectedCommand;
}

bool showProfilesAndPluginsDialog(HWND parent, PlaybackController& controller, AppSettings& settings) {
    HINSTANCE inst = GetModuleHandleW(nullptr);
    ensureCustClass(inst);
    const UINT dpi = parent ? GetDpiForWindow(parent) : 96;
    auto S = [&](int px) { return MulDiv(px, static_cast<int>(dpi), 96); };

    HWND dlg = CreateWindowExW(
        WS_EX_DLGMODALFRAME, CustClass, L"Playback Profiles, Config & Plugins",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
        CW_USEDEFAULT, CW_USEDEFAULT, S(600), S(490), parent, nullptr, inst, nullptr);
    if (!dlg) return false;

    ProfPlugState st;
    st.ctrl = &controller;
    st.settings = &settings;
    SetWindowLongPtrW(dlg, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&st));
    SetWindowLongPtrW(dlg, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(profPlugProc));

    CreateWindowExW(0, L"STATIC", L"Playback Profiles:", WS_CHILD | WS_VISIBLE, S(14), S(12), S(200), S(20), dlg, nullptr, inst, nullptr);
    st.profList = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", L"", WS_CHILD | WS_VISIBLE | WS_VSCROLL | LBS_NOTIFY, S(14), S(34), S(556), S(120), dlg, nullptr, inst, nullptr);
    CreateWindowExW(0, L"BUTTON", L"Apply Profile", WS_CHILD | WS_VISIBLE | WS_TABSTOP, S(14), S(162), S(110), S(28), dlg, reinterpret_cast<HMENU>(4801), inst, nullptr);
    st.profNameEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, S(134), S(164), S(170), S(24), dlg, nullptr, inst, nullptr);
    CreateWindowExW(0, L"BUTTON", L"Save Custom", WS_CHILD | WS_VISIBLE | WS_TABSTOP, S(312), S(162), S(104), S(28), dlg, reinterpret_cast<HMENU>(4802), inst, nullptr);
    CreateWindowExW(0, L"BUTTON", L"Export...", WS_CHILD | WS_VISIBLE | WS_TABSTOP, S(424), S(162), S(70), S(28), dlg, reinterpret_cast<HMENU>(4803), inst, nullptr);
    CreateWindowExW(0, L"BUTTON", L"Import...", WS_CHILD | WS_VISIBLE | WS_TABSTOP, S(500), S(162), S(70), S(28), dlg, reinterpret_cast<HMENU>(4804), inst, nullptr);

    CreateWindowExW(0, L"STATIC", L"Plugins (%APPDATA%\\AuroraPlayer\\plugins, disabled by default):", WS_CHILD | WS_VISIBLE, S(14), S(208), S(520), S(20), dlg, nullptr, inst, nullptr);
    st.plugList = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", L"", WS_CHILD | WS_VISIBLE | WS_VSCROLL | LBS_NOTIFY, S(14), S(230), S(556), S(140), dlg, nullptr, inst, nullptr);
    CreateWindowExW(0, L"BUTTON", L"Enable / Disable Plugin", WS_CHILD | WS_VISIBLE | WS_TABSTOP, S(14), S(380), S(180), S(28), dlg, reinterpret_cast<HMENU>(4805), inst, nullptr);
    CreateWindowExW(0, L"BUTTON", L"Close", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON, S(466), S(408), S(104), S(28), dlg, reinterpret_cast<HMENU>(IDOK), inst, nullptr);

    refreshProfPlug(st);
    HFONT font = createCustFont(dpi);
    applyFont(dlg, font);
    applyGlassDialogTheme(dlg, settings.theme, settings.darkMode);
    runCustModal(parent, dlg, st.done);
    DeleteObject(font);
    return st.changed;
}

void showPropertyInspectorDialog(HWND parent, PlaybackController& controller, ThemeMode theme, bool darkMode) {
    HINSTANCE inst = GetModuleHandleW(nullptr);
    ensureCustClass(inst);
    const UINT dpi = parent ? GetDpiForWindow(parent) : 96;
    auto S = [&](int px) { return MulDiv(px, static_cast<int>(dpi), 96); };

    HWND dlg = CreateWindowExW(
        WS_EX_DLGMODALFRAME, CustClass, L"Engine Safe Property Inspector",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
        CW_USEDEFAULT, CW_USEDEFAULT, S(480), S(220), parent, nullptr, inst, nullptr);
    if (!dlg) return;

    PropState st;
    st.ctrl = &controller;
    SetWindowLongPtrW(dlg, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&st));
    SetWindowLongPtrW(dlg, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(propProc));

    CreateWindowExW(0, L"STATIC", L"Property (e.g. hwdec, scale, sub-pos, volume):", WS_CHILD | WS_VISIBLE, S(14), S(14), S(440), S(20), dlg, nullptr, inst, nullptr);
    st.nameEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"hwdec", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, S(14), S(38), S(320), S(24), dlg, nullptr, inst, nullptr);
    CreateWindowExW(0, L"BUTTON", L"Get", WS_CHILD | WS_VISIBLE | WS_TABSTOP, S(346), S(37), S(100), S(26), dlg, reinterpret_cast<HMENU>(4901), inst, nullptr);

    st.valEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, S(14), S(74), S(320), S(24), dlg, nullptr, inst, nullptr);
    CreateWindowExW(0, L"BUTTON", L"Set", WS_CHILD | WS_VISIBLE | WS_TABSTOP, S(346), S(73), S(100), S(26), dlg, reinterpret_cast<HMENU>(4902), inst, nullptr);

    st.status = CreateWindowExW(0, L"STATIC", L"Safe allowlist enforced.", WS_CHILD | WS_VISIBLE, S(14), S(112), S(432), S(22), dlg, nullptr, inst, nullptr);
    CreateWindowExW(0, L"BUTTON", L"Close", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON, S(346), S(142), S(100), S(28), dlg, reinterpret_cast<HMENU>(IDOK), inst, nullptr);

    HFONT font = createCustFont(dpi);
    applyFont(dlg, font);
    applyGlassDialogTheme(dlg, theme, darkMode);
    runCustModal(parent, dlg, st.done);
    DeleteObject(font);
}

void showDiagnosticsLogDialog(HWND parent, const MediaError& lastError, ThemeMode theme, bool darkMode) {
    std::wostringstream ss;
    ss << L"Log file: " << Logger::logFilePath().wstring() << L"\r\n";
    if (!lastError.ok()) {
        ss << L"\r\n--- Last Error ---\r\n" << lastError.formatFull() << L"\r\n";
    }
    ss << L"\r\n--- Recent Log Entries ---\r\n";
    for (const auto& entry : Logger::recentEntries()) {
        ss << entry << L"\r\n";
    }
    showTextInspectorDialog(parent, L"Diagnostics & Logs", ss.str(), theme, darkMode);
}

}  // namespace aurora
