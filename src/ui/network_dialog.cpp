#include "dialogs.h"
#include "../streaming/credential_store.h"
#include "../utilities/string_utils.h"

#include <algorithm>

namespace aurora {
namespace {

constexpr wchar_t NetDlgClass[] = L"AuroraNetworkDialog";

void ensureNetDlgClass(HINSTANCE inst) {
    static bool registered = false;
    if (registered) return;
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.lpszClassName = NetDlgClass;
    RegisterClassExW(&wc);
    registered = true;
}

struct NetDlgState {
    AppSettings* settings{};
    HWND urlEdit{}, cacheEdit{}, timeoutEdit{}, proxyEdit{}, uaEdit{}, refEdit{};
    HWND userEdit{}, passEdit{}, saveCredCheck{}, ytdlpCheck{};
    OpenUrlDialogResult result{};
    bool done = false;
};

std::wstring readEdit(HWND h) {
    wchar_t buf[2048]{};
    GetWindowTextW(h, buf, static_cast<int>(std::size(buf)));
    return trim(buf);
}

std::wstring injectCredentialsIfProvided(const std::wstring& url, const std::wstring& user, const std::wstring& pass) {
    if (user.empty()) return url;
    const size_t pos = url.find(L"://");
    if (pos == std::wstring::npos) return url;
    return url.substr(0, pos + 3) + user + (pass.empty() ? L"" : (L":" + pass)) + L"@" + url.substr(pos + 3);
}

LRESULT CALLBACK netDlgProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* st = reinterpret_cast<NetDlgState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!st) return DefWindowProcW(hwnd, msg, wParam, lParam);

    if (msg == WM_COMMAND) {
        const int id = LOWORD(wParam);
        if (id == 5101) {
            if (OpenClipboard(hwnd)) {
                HANDLE hData = GetClipboardData(CF_UNICODETEXT);
                if (hData) {
                    if (const auto* clipText = static_cast<const wchar_t*>(GlobalLock(hData))) {
                        const std::wstring pasted = trim(clipText);
                        SetWindowTextW(st->urlEdit, pasted.c_str());
                        GlobalUnlock(hData);
                    }
                }
                CloseClipboard();
            }
            SetFocus(st->urlEdit);
            return 0;
        }
        if (id == IDOK) {
            const std::wstring rawUrl = MediaSource::normalizeUrlInput(readEdit(st->urlEdit));
            const auto parsed = MediaSource::parse(rawUrl);
            if (!parsed.succeeded() || !parsed.value.isNetwork()) {
                MessageBoxW(hwnd,
                            parsed.succeeded() ? L"Enter a valid network URL (YouTube, Twitch, Vimeo, http, https, rtsp, rtmp, udp, tcp, srt)." : parsed.error.formatFull().c_str(),
                            L"Invalid URL", MB_OK | MB_ICONWARNING);
                return 0;
            }
            try { st->settings->networkCacheMs = std::clamp(std::stoi(readEdit(st->cacheEdit)), 500, 60000); } catch (...) {}
            try { st->settings->networkTimeoutSec = std::clamp(std::stoi(readEdit(st->timeoutEdit)), 2, 120); } catch (...) {}
            st->settings->proxyUrl = readEdit(st->proxyEdit);
            st->settings->userAgent = readEdit(st->uaEdit);

            const std::wstring user = readEdit(st->userEdit);
            const std::wstring pass = readEdit(st->passEdit);
            const std::wstring key = CredentialStore::targetKeyForUrl(rawUrl);
            if (SendMessageW(st->saveCredCheck, BM_GETCHECK, 0, 0) == BST_CHECKED && !user.empty()) {
                CredentialStore::save(key, {user, pass});
            }

            st->result.accepted = true;
            st->result.useYtdlpResolver = SendMessageW(st->ytdlpCheck, BM_GETCHECK, 0, 0) == BST_CHECKED;
            st->result.source = parsed.value;
            if (!user.empty()) {
                st->result.source.location = injectCredentialsIfProvided(rawUrl, user, pass);
            } else {
                const auto stored = CredentialStore::load(key);
                if (stored.succeeded()) {
                    st->result.source.location = injectCredentialsIfProvided(rawUrl, stored.value.username, stored.value.password);
                }
            }
            st->result.source.networkCacheMs = st->settings->networkCacheMs;
            st->result.source.proxy = st->settings->proxyUrl;
            st->result.source.userAgent = st->settings->userAgent;
            st->result.source.referrer = readEdit(st->refEdit);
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

OpenUrlDialogResult showOpenUrlDialog(HWND parent, AppSettings& settings) {
    HINSTANCE inst = GetModuleHandleW(nullptr);
    ensureNetDlgClass(inst);
    const UINT dpi = parent ? GetDpiForWindow(parent) : 96;
    auto S = [&](int px) { return MulDiv(px, static_cast<int>(dpi), 96); };

    HWND dlg = CreateWindowExW(
        WS_EX_DLGMODALFRAME, NetDlgClass, L"Open Network Stream / URL",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
        CW_USEDEFAULT, CW_USEDEFAULT, S(560), S(420), parent, nullptr, inst, nullptr);
    if (!dlg) return {};

    NetDlgState st;
    st.settings = &settings;
    SetWindowLongPtrW(dlg, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&st));
    SetWindowLongPtrW(dlg, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(netDlgProc));

    auto addRow = [&](int y, const wchar_t* label, const std::wstring& val, DWORD extraStyle = 0, int customWidth = 374) {
        CreateWindowExW(0, L"STATIC", label, WS_CHILD | WS_VISIBLE, S(14), S(y + 3), S(140), S(20), dlg, nullptr, inst, nullptr);
        return CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", val.c_str(),
                               WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL | extraStyle,
                               S(158), S(y), S(customWidth), S(24), dlg, nullptr, inst, nullptr);
    };

    st.urlEdit = addRow(14, L"Media / Stream URL:", L"", 0, 304);
    CreateWindowExW(0, L"BUTTON", L"Paste", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                    S(468), S(13), S(64), S(25), dlg, reinterpret_cast<HMENU>(5101), inst, nullptr);
    st.cacheEdit = addRow(48, L"Network Cache (ms):", std::to_wstring(settings.networkCacheMs));
    st.timeoutEdit = addRow(82, L"Timeout (seconds):", std::to_wstring(settings.networkTimeoutSec));
    st.proxyEdit = addRow(116, L"HTTP Proxy (optional):", settings.proxyUrl);
    st.uaEdit = addRow(150, L"User-Agent (optional):", settings.userAgent);
    st.refEdit = addRow(184, L"Referer (optional):", L"");
    st.userEdit = addRow(218, L"Username (optional):", L"");
    st.passEdit = addRow(252, L"Password (optional):", L"", ES_PASSWORD);

    st.saveCredCheck = CreateWindowExW(0, L"BUTTON", L"Save credentials securely (Windows Credential Manager)",
                                       WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                                       S(158), S(286), S(374), S(22), dlg, nullptr, inst, nullptr);
    st.ytdlpCheck = CreateWindowExW(0, L"BUTTON", L"Auto-resolve web pages (YouTube, Twitch, Vimeo, etc.)",
                                    WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                                    S(158), S(312), S(374), S(22), dlg, nullptr, inst, nullptr);
    SendMessageW(st.ytdlpCheck, BM_SETCHECK, BST_CHECKED, 0);

    CreateWindowExW(0, L"BUTTON", L"Open", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON, S(336), S(346), S(94), S(28), dlg, reinterpret_cast<HMENU>(IDOK), inst, nullptr);
    CreateWindowExW(0, L"BUTTON", L"Cancel", WS_CHILD | WS_VISIBLE | WS_TABSTOP, S(438), S(346), S(94), S(28), dlg, reinterpret_cast<HMENU>(IDCANCEL), inst, nullptr);

    HFONT font = CreateFontW(
        -MulDiv(13, static_cast<int>(dpi), 96), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH,
        L"Segoe UI Variable");
    EnumChildWindows(dlg, [](HWND child, LPARAM lp) -> BOOL {
        SendMessageW(child, WM_SETFONT, static_cast<WPARAM>(lp), TRUE);
        return TRUE;
    }, reinterpret_cast<LPARAM>(font));

    if (parent) EnableWindow(parent, FALSE);
    ShowWindow(dlg, SW_SHOW);
    UpdateWindow(dlg);
    SetFocus(st.urlEdit);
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
    return st.result;
}

}  // namespace aurora
