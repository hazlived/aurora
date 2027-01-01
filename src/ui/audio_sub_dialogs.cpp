#include "dialogs.h"
#include "liquid_glass.h"
#include "../utilities/string_utils.h"

#include <commctrl.h>
#include <commdlg.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <sstream>

namespace aurora {
namespace {

constexpr wchar_t PanelClass[] = L"AuroraControlPanelDlg";

void ensurePanelClass(HINSTANCE inst) {
    static bool registered = false;
    if (registered) return;
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.lpszClassName = PanelClass;
    RegisterClassExW(&wc);
    registered = true;
}

HFONT createDialogFont(UINT dpi) {
    return CreateFontW(
        -MulDiv(13, static_cast<int>(dpi), 96), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH,
        L"Segoe UI Variable");
}

void setControlFont(HWND hwnd, HFONT font) {
    EnumChildWindows(hwnd, [](HWND child, LPARAM lp) -> BOOL {
        SendMessageW(child, WM_SETFONT, static_cast<WPARAM>(lp), TRUE);
        return TRUE;
    }, reinterpret_cast<LPARAM>(font));
}

void runModal(HWND parent, HWND dlg, bool& done) {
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

std::wstring formatTrackLabel(const TrackInfo& t) {
    std::wostringstream ss;
    ss << L"#" << t.id << L" ";
    if (!t.title.empty()) ss << t.title << L" ";
    if (!t.language.empty()) ss << L"[" << t.language << L"] ";
    if (!t.codec.empty()) ss << L"(" << t.codec;
    if (t.type == TrackType::Audio && t.channels > 0) {
        ss << L", " << t.channels << L"ch";
        if (t.sampleRate > 0) ss << L" " << t.sampleRate << L"Hz";
    }
    if (!t.codec.empty()) ss << L")";
    if (t.external) ss << L" [External]";
    if (t.selected) ss << L" *";
    return ss.str();
}

// ---------- Audio Tracks & Output Dialog ----------

struct AudioDlgState {
    PlaybackController* ctrl{};
    AppSettings* settings{};
    std::vector<TrackInfo> audioTracks;
    std::vector<AudioDeviceInfo> devices;
    HWND trackList{};
    HWND addExtBtn{};
    HWND deviceCombo{};
    HWND layoutCombo{};
    HWND passthroughCombo{};
    HWND replaygainCombo{};
    HWND delayEdit{};
    HWND balanceBar{};
    HWND balanceLabel{};
    HWND applyBtn{};
    HWND closeBtn{};
    bool changed = false;
    bool done = false;
};

constexpr const wchar_t* LayoutChoices[] = {L"auto-safe", L"stereo", L"5.1", L"7.1", L"mono"};
constexpr const wchar_t* PassthroughChoices[] = {L"", L"ac3,eac3", L"ac3,eac3,dts,truehd,dts-hd"};
constexpr const wchar_t* ReplayGainChoices[] = {L"no", L"track", L"album"};

void populateAudioTracks(AudioDlgState& st) {
    SendMessageW(st.trackList, LB_RESETCONTENT, 0, 0);
    st.audioTracks.clear();
    for (const auto& t : st.ctrl->tracks()) {
        if (t.type == TrackType::Audio) {
            st.audioTracks.push_back(t);
            const int idx = static_cast<int>(SendMessageW(st.trackList, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(formatTrackLabel(t).c_str())));
            if (t.selected) SendMessageW(st.trackList, LB_SETCURSEL, idx, 0);
        }
    }
}

void applyAudioSettings(AudioDlgState& st) {
    const int trkSel = static_cast<int>(SendMessageW(st.trackList, LB_GETCURSEL, 0, 0));
    if (trkSel >= 0 && trkSel < static_cast<int>(st.audioTracks.size())) {
        st.ctrl->setAudioTrack(st.audioTracks[static_cast<size_t>(trkSel)].id);
    }

    const int devSel = static_cast<int>(SendMessageW(st.deviceCombo, CB_GETCURSEL, 0, 0));
    if (devSel >= 0 && devSel < static_cast<int>(st.devices.size())) {
        st.settings->audioDevice = st.devices[static_cast<size_t>(devSel)].name;
        st.ctrl->setAudioDevice(st.settings->audioDevice);
    }

    const int laySel = static_cast<int>(SendMessageW(st.layoutCombo, CB_GETCURSEL, 0, 0));
    if (laySel >= 0 && laySel < static_cast<int>(std::size(LayoutChoices))) {
        st.settings->audioChannelLayout = LayoutChoices[laySel];
        st.ctrl->setAudioChannelLayout(st.settings->audioChannelLayout);
    }

    const int passSel = static_cast<int>(SendMessageW(st.passthroughCombo, CB_GETCURSEL, 0, 0));
    if (passSel >= 0 && passSel < static_cast<int>(std::size(PassthroughChoices))) {
        st.settings->audioPassthrough = PassthroughChoices[passSel];
        st.ctrl->setAudioPassthrough(st.settings->audioPassthrough);
    }

    const int rgSel = static_cast<int>(SendMessageW(st.replaygainCombo, CB_GETCURSEL, 0, 0));
    if (rgSel >= 0 && rgSel < static_cast<int>(std::size(ReplayGainChoices))) {
        st.settings->replayGain = ReplayGainChoices[rgSel];
        st.ctrl->setReplayGain(st.settings->replayGain);
    }

    wchar_t delayBuf[64]{};
    GetWindowTextW(st.delayEdit, delayBuf, static_cast<int>(std::size(delayBuf)));
    try {
        st.settings->audioDelaySeconds = std::clamp(std::stod(delayBuf), -30.0, 30.0);
        st.ctrl->setAudioDelay(st.settings->audioDelaySeconds);
    } catch (...) {}

    const int balPos = static_cast<int>(SendMessageW(st.balanceBar, TBM_GETPOS, 0, 0));
    st.settings->audioBalance = std::clamp((balPos - 100) / 100.0, -1.0, 1.0);
    st.ctrl->setAudioBalance(st.settings->audioBalance);
    st.changed = true;
}

LRESULT CALLBACK audioDlgProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* st = reinterpret_cast<AudioDlgState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!st) return DefWindowProcW(hwnd, msg, wParam, lParam);

    if (msg == WM_HSCROLL && reinterpret_cast<HWND>(lParam) == st->balanceBar) {
        const int pos = static_cast<int>(SendMessageW(st->balanceBar, TBM_GETPOS, 0, 0));
        wchar_t lbl[64]{};
        std::swprintf(lbl, std::size(lbl), L"Balance: %+d%%", pos - 100);
        SetWindowTextW(st->balanceLabel, lbl);
        return 0;
    }
    if (msg == WM_COMMAND) {
        const int id = LOWORD(wParam);
        if (id == 4002) {  // Add external audio
            wchar_t path[MAX_PATH]{};
            OPENFILENAMEW ofn{sizeof(ofn)};
            ofn.hwndOwner = hwnd;
            ofn.lpstrFile = path;
            ofn.nMaxFile = MAX_PATH;
            ofn.lpstrFilter = L"Audio files\0*.mp3;*.aac;*.m4a;*.flac;*.ogg;*.opus;*.wav;*.ac3;*.dts\0All files\0*.*\0";
            ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
            if (GetOpenFileNameW(&ofn)) {
                const auto res = st->ctrl->addExternalAudio(path);
                if (res.succeeded()) {
                    populateAudioTracks(*st);
                    st->changed = true;
                } else {
                    MessageBoxW(hwnd, res.error.formatFull().c_str(), L"External audio failed", MB_OK | MB_ICONWARNING);
                }
            }
            return 0;
        }
        if (id == IDOK) {
            applyAudioSettings(*st);
            st->done = true;
            DestroyWindow(hwnd);
            return 0;
        }
        if (id == IDCANCEL) {
            st->done = true;
            DestroyWindow(hwnd);
            return 0;
        }
        if (id == 4009) {  // Apply without closing
            applyAudioSettings(*st);
            populateAudioTracks(*st);
            return 0;
        }
    }
    if (msg == WM_CLOSE) {
        st->done = true;
        DestroyWindow(hwnd);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

// ---------- Equalizer Dialog ----------

struct EqDlgState {
    PlaybackController* ctrl{};
    AppSettings* settings{};
    HWND enableCheck{};
    HWND presetCombo{};
    std::array<HWND, 10> sliders{};
    std::array<HWND, 10> valLabels{};
    bool changed = false;
    bool done = false;
};

void syncEqLabelsAndEngine(EqDlgState& st, bool applyEngine) {
    const bool enabled = SendMessageW(st.enableCheck, BM_GETCHECK, 0, 0) == BST_CHECKED;
    st.settings->equalizerEnabled = enabled;
    for (size_t i = 0; i < 10; ++i) {
        const int pos = static_cast<int>(SendMessageW(st.sliders[i], TBM_GETPOS, 0, 0));
        const double db = (120 - pos) / 10.0;  // top= +12 dB, bottom= -12 dB
        st.settings->equalizerBands[i] = db;
        wchar_t buf[16]{};
        std::swprintf(buf, std::size(buf), L"%+.1f", db);
        SetWindowTextW(st.valLabels[i], buf);
    }
    if (applyEngine && st.ctrl) {
        st.ctrl->setEqualizer(st.settings->equalizerBands, enabled);
        st.changed = true;
    }
}

LRESULT CALLBACK eqDlgProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* st = reinterpret_cast<EqDlgState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!st) return DefWindowProcW(hwnd, msg, wParam, lParam);

    if (msg == WM_VSCROLL) {
        syncEqLabelsAndEngine(*st, true);
        return 0;
    }
    if (msg == WM_COMMAND) {
        const int id = LOWORD(wParam);
        if (id == 4101) {  // Enable checkbox
            syncEqLabelsAndEngine(*st, true);
            return 0;
        }
        if (id == 4102 && HIWORD(wParam) == CBN_SELCHANGE) {
            static constexpr std::array<double, 10> presets[5] = {
                {0, 0, 0, 0, 0, 0, 0, 0, 0, 0},                    // Flat
                {6, 5, 4, 2, 0, 0, 0, 0, 1, 2},                    // Bass Boost
                {-2, -1, 0, 2, 4, 5, 4, 2, 0, -1},                 // Vocal
                {0, 0, 0, 0, 0, 1, 3, 5, 6, 6},                    // Treble
                {4, 3, 1, 0, -1, 0, 2, 3, 4, 3}                    // Cinema
            };
            const int sel = static_cast<int>(SendMessageW(st->presetCombo, CB_GETCURSEL, 0, 0));
            if (sel >= 0 && sel < 5) {
                for (size_t i = 0; i < 10; ++i) {
                    const int pos = static_cast<int>(std::lround(120.0 - presets[sel][i] * 10.0));
                    SendMessageW(st->sliders[i], TBM_SETPOS, TRUE, pos);
                }
                SendMessageW(st->enableCheck, BM_SETCHECK, sel == 0 ? BST_UNCHECKED : BST_CHECKED, 0);
                syncEqLabelsAndEngine(*st, true);
            }
            return 0;
        }
        if (id == 4103) {  // Reset Flat
            for (size_t i = 0; i < 10; ++i) SendMessageW(st->sliders[i], TBM_SETPOS, TRUE, 120);
            SendMessageW(st->presetCombo, CB_SETCURSEL, 0, 0);
            syncEqLabelsAndEngine(*st, true);
            return 0;
        }
        if (id == IDOK) {
            syncEqLabelsAndEngine(*st, true);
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

bool showAudioSettingsDialog(HWND parent, PlaybackController& controller, AppSettings& settings) {
    HINSTANCE inst = GetModuleHandleW(nullptr);
    ensurePanelClass(inst);
    const UINT dpi = parent ? GetDpiForWindow(parent) : 96;
    auto S = [&](int px) { return MulDiv(px, static_cast<int>(dpi), 96); };

    HWND dlg = CreateWindowExW(
        WS_EX_DLGMODALFRAME, PanelClass, L"Audio Tracks & Output",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
        CW_USEDEFAULT, CW_USEDEFAULT, S(540), S(470), parent, nullptr, inst, nullptr);
    if (!dlg) return false;

    AudioDlgState st;
    st.ctrl = &controller;
    st.settings = &settings;
    SetWindowLongPtrW(dlg, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&st));
    SetWindowLongPtrW(dlg, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(audioDlgProc));

    CreateWindowExW(0, L"STATIC", L"Audio Tracks:", WS_CHILD | WS_VISIBLE, S(14), S(12), S(200), S(20), dlg, nullptr, inst, nullptr);
    st.trackList = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", L"", WS_CHILD | WS_VISIBLE | WS_VSCROLL | LBS_NOTIFY, S(14), S(34), S(496), S(110), dlg, reinterpret_cast<HMENU>(4001), inst, nullptr);
    st.addExtBtn = CreateWindowExW(0, L"BUTTON", L"Load External Audio...", WS_CHILD | WS_VISIBLE | WS_TABSTOP, S(14), S(150), S(170), S(28), dlg, reinterpret_cast<HMENU>(4002), inst, nullptr);

    CreateWindowExW(0, L"STATIC", L"Output Device:", WS_CHILD | WS_VISIBLE, S(14), S(190), S(130), S(20), dlg, nullptr, inst, nullptr);
    st.deviceCombo = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL, S(150), S(186), S(360), S(200), dlg, nullptr, inst, nullptr);

    CreateWindowExW(0, L"STATIC", L"Channel Layout:", WS_CHILD | WS_VISIBLE, S(14), S(224), S(130), S(20), dlg, nullptr, inst, nullptr);
    st.layoutCombo = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST, S(150), S(220), S(160), S(160), dlg, nullptr, inst, nullptr);

    CreateWindowExW(0, L"STATIC", L"Passthrough:", WS_CHILD | WS_VISIBLE, S(14), S(258), S(130), S(20), dlg, nullptr, inst, nullptr);
    st.passthroughCombo = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST, S(150), S(254), S(220), S(160), dlg, nullptr, inst, nullptr);

    CreateWindowExW(0, L"STATIC", L"ReplayGain:", WS_CHILD | WS_VISIBLE, S(14), S(292), S(130), S(20), dlg, nullptr, inst, nullptr);
    st.replaygainCombo = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST, S(150), S(288), S(160), S(140), dlg, nullptr, inst, nullptr);

    CreateWindowExW(0, L"STATIC", L"Audio Delay (sec):", WS_CHILD | WS_VISIBLE, S(14), S(326), S(130), S(20), dlg, nullptr, inst, nullptr);
    st.delayEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", std::to_wstring(settings.audioDelaySeconds).c_str(), WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, S(150), S(322), S(100), S(24), dlg, nullptr, inst, nullptr);

    wchar_t balText[64]{};
    std::swprintf(balText, std::size(balText), L"Balance: %+d%%", static_cast<int>(std::lround(settings.audioBalance * 100.0)));
    st.balanceLabel = CreateWindowExW(0, L"STATIC", balText, WS_CHILD | WS_VISIBLE, S(14), S(360), S(130), S(20), dlg, nullptr, inst, nullptr);
    st.balanceBar = CreateWindowExW(0, TRACKBAR_CLASSW, L"", WS_CHILD | WS_VISIBLE | TBS_HORZ | TBS_NOTICKS, S(150), S(356), S(240), S(28), dlg, nullptr, inst, nullptr);
    SendMessageW(st.balanceBar, TBM_SETRANGE, TRUE, MAKELPARAM(0, 200));
    SendMessageW(st.balanceBar, TBM_SETPOS, TRUE, static_cast<LPARAM>(std::lround(settings.audioBalance * 100.0) + 100));

    st.applyBtn = CreateWindowExW(0, L"BUTTON", L"Apply", WS_CHILD | WS_VISIBLE | WS_TABSTOP, S(220), S(396), S(90), S(28), dlg, reinterpret_cast<HMENU>(4009), inst, nullptr);
    CreateWindowExW(0, L"BUTTON", L"OK", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON, S(320), S(396), S(90), S(28), dlg, reinterpret_cast<HMENU>(IDOK), inst, nullptr);
    st.closeBtn = CreateWindowExW(0, L"BUTTON", L"Cancel", WS_CHILD | WS_VISIBLE | WS_TABSTOP, S(420), S(396), S(90), S(28), dlg, reinterpret_cast<HMENU>(IDCANCEL), inst, nullptr);

    populateAudioTracks(st);
    st.devices = controller.audioDevices();
    if (st.devices.empty()) st.devices.push_back({L"auto", L"Default Windows Audio"});
    int devSel = 0;
    for (size_t i = 0; i < st.devices.size(); ++i) {
        const std::wstring label = st.devices[i].description.empty() ? st.devices[i].name : (st.devices[i].description + L" (" + st.devices[i].name + L")");
        SendMessageW(st.deviceCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
        if (st.devices[i].name == settings.audioDevice) devSel = static_cast<int>(i);
    }
    SendMessageW(st.deviceCombo, CB_SETCURSEL, devSel, 0);

    int laySel = 0;
    for (size_t i = 0; i < std::size(LayoutChoices); ++i) {
        SendMessageW(st.layoutCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(LayoutChoices[i]));
        if (settings.audioChannelLayout == LayoutChoices[i]) laySel = static_cast<int>(i);
    }
    SendMessageW(st.layoutCombo, CB_SETCURSEL, laySel, 0);

    const wchar_t* passLabels[] = {L"Off (PCM)", L"AC3 / E-AC3", L"AC3 / E-AC3 / DTS / TrueHD"};
    int passSel = 0;
    for (size_t i = 0; i < std::size(PassthroughChoices); ++i) {
        SendMessageW(st.passthroughCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(passLabels[i]));
        if (settings.audioPassthrough == PassthroughChoices[i]) passSel = static_cast<int>(i);
    }
    SendMessageW(st.passthroughCombo, CB_SETCURSEL, passSel, 0);

    int rgSel = 0;
    for (size_t i = 0; i < std::size(ReplayGainChoices); ++i) {
        SendMessageW(st.replaygainCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(ReplayGainChoices[i]));
        if (settings.replayGain == ReplayGainChoices[i]) rgSel = static_cast<int>(i);
    }
    SendMessageW(st.replaygainCombo, CB_SETCURSEL, rgSel, 0);

    HFONT font = createDialogFont(dpi);
    setControlFont(dlg, font);
    applyGlassDialogTheme(dlg, settings.theme, settings.darkMode);
    runModal(parent, dlg, st.done);
    DeleteObject(font);
    return st.changed;
}

bool showAudioEqualizerDialog(HWND parent, PlaybackController& controller, AppSettings& settings) {
    HINSTANCE inst = GetModuleHandleW(nullptr);
    ensurePanelClass(inst);
    const UINT dpi = parent ? GetDpiForWindow(parent) : 96;
    auto S = [&](int px) { return MulDiv(px, static_cast<int>(dpi), 96); };

    HWND dlg = CreateWindowExW(
        WS_EX_DLGMODALFRAME, PanelClass, L"10-Band Audio Equalizer",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
        CW_USEDEFAULT, CW_USEDEFAULT, S(640), S(350), parent, nullptr, inst, nullptr);
    if (!dlg) return false;

    EqDlgState st;
    st.ctrl = &controller;
    st.settings = &settings;
    SetWindowLongPtrW(dlg, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&st));
    SetWindowLongPtrW(dlg, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(eqDlgProc));

    st.enableCheck = CreateWindowExW(0, L"BUTTON", L"Enable Equalizer", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX, S(14), S(14), S(160), S(24), dlg, reinterpret_cast<HMENU>(4101), inst, nullptr);
    SendMessageW(st.enableCheck, BM_SETCHECK, settings.equalizerEnabled ? BST_CHECKED : BST_UNCHECKED, 0);

    CreateWindowExW(0, L"STATIC", L"Preset:", WS_CHILD | WS_VISIBLE, S(210), S(17), S(60), S(20), dlg, nullptr, inst, nullptr);
    st.presetCombo = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST, S(270), S(13), S(180), S(180), dlg, reinterpret_cast<HMENU>(4102), inst, nullptr);
    for (const wchar_t* p : {L"Flat", L"Bass Boost", L"Vocal", L"Treble", L"Cinema"}) {
        SendMessageW(st.presetCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(p));
    }
    SendMessageW(st.presetCombo, CB_SETCURSEL, 0, 0);
    CreateWindowExW(0, L"BUTTON", L"Reset", WS_CHILD | WS_VISIBLE | WS_TABSTOP, S(470), S(13), S(90), S(26), dlg, reinterpret_cast<HMENU>(4103), inst, nullptr);

    static constexpr const wchar_t* freqLabels[10] = {L"31", L"62", L"125", L"250", L"500", L"1k", L"2k", L"4k", L"8k", L"16k"};
    for (size_t i = 0; i < 10; ++i) {
        const int x = S(22 + static_cast<int>(i) * 58);
        st.valLabels[i] = CreateWindowExW(0, L"STATIC", L"+0.0", WS_CHILD | WS_VISIBLE | SS_CENTER, x, S(52), S(50), S(18), dlg, nullptr, inst, nullptr);
        st.sliders[i] = CreateWindowExW(0, TRACKBAR_CLASSW, L"", WS_CHILD | WS_VISIBLE | TBS_VERT | TBS_NOTICKS, x + S(10), S(74), S(30), S(160), dlg, nullptr, inst, nullptr);
        SendMessageW(st.sliders[i], TBM_SETRANGE, TRUE, MAKELPARAM(0, 240));
        SendMessageW(st.sliders[i], TBM_SETPOS, TRUE, static_cast<LPARAM>(std::lround(120.0 - settings.equalizerBands[i] * 10.0)));
        CreateWindowExW(0, L"STATIC", freqLabels[i], WS_CHILD | WS_VISIBLE | SS_CENTER, x, S(238), S(50), S(18), dlg, nullptr, inst, nullptr);
    }
    CreateWindowExW(0, L"BUTTON", L"Close", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON, S(518), S(272), S(90), S(28), dlg, reinterpret_cast<HMENU>(IDOK), inst, nullptr);

    syncEqLabelsAndEngine(st, false);
    HFONT font = createDialogFont(dpi);
    setControlFont(dlg, font);
    applyGlassDialogTheme(dlg, settings.theme, settings.darkMode);
    runModal(parent, dlg, st.done);
    DeleteObject(font);
    return st.changed;
}

}  // namespace aurora
