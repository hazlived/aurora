#include "dialogs.h"
#include "liquid_glass.h"
#include "../utilities/string_utils.h"

#include <commctrl.h>
#include <commdlg.h>
#include <algorithm>
#include <filesystem>

namespace aurora {
namespace {

constexpr wchar_t VideoPanelClass[] = L"AuroraVideoPanelDlg";

void ensureVideoPanelClass(HINSTANCE inst) {
    static bool registered = false;
    if (registered) return;
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.lpszClassName = VideoPanelClass;
    RegisterClassExW(&wc);
    registered = true;
}

constexpr const wchar_t* HwdecChoices[] = {L"auto-safe", L"d3d11va", L"d3d11va-copy", L"dxva2", L"no"};
constexpr const wchar_t* ScaleChoices[] = {L"bilinear", L"bicubic", L"spline36", L"lanczos", L"ewa_lanczos"};
constexpr const wchar_t* AspectChoices[] = {L"-1", L"16:9", L"4:3", L"21:9", L"1:1"};
constexpr const wchar_t* ToneMapChoices[] = {L"auto", L"clip", L"mobius", L"reinhard", L"hable", L"bt.2390", L"spline"};
constexpr int RotateChoices[] = {0, 90, 180, 270};

struct VideoDlgState {
    PlaybackController* ctrl{};
    AppSettings* settings{};
    HWND brightBar{}, contrastBar{}, satBar{}, gammaBar{}, hueBar{}, sharpenBar{}, denoiseBar{};
    HWND hwdecCombo{}, scaleCombo{}, aspectCombo{}, rotateCombo{}, toneCombo{};
    HWND cropEdit{}, hwdecStatusLabel{};
    HWND deinterlaceCheck{}, hflipCheck{}, vflipCheck{};
    HWND shaderList{};
    bool changed = false;
    bool done = false;
};

void refreshShaderList(VideoDlgState& st) {
    SendMessageW(st.shaderList, LB_RESETCONTENT, 0, 0);
    for (const auto& s : st.settings->activeShaders) {
        SendMessageW(st.shaderList, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(s.c_str()));
    }
}

void applyVideoDlg(VideoDlgState& st) {
    auto& v = st.settings->video;
    v.brightness = static_cast<int>(SendMessageW(st.brightBar, TBM_GETPOS, 0, 0)) - 100;
    v.contrast = static_cast<int>(SendMessageW(st.contrastBar, TBM_GETPOS, 0, 0)) - 100;
    v.saturation = static_cast<int>(SendMessageW(st.satBar, TBM_GETPOS, 0, 0)) - 100;
    v.gamma = static_cast<int>(SendMessageW(st.gammaBar, TBM_GETPOS, 0, 0)) - 100;
    v.hue = static_cast<int>(SendMessageW(st.hueBar, TBM_GETPOS, 0, 0)) - 100;
    v.sharpen = static_cast<int>(SendMessageW(st.sharpenBar, TBM_GETPOS, 0, 0));
    v.denoise = static_cast<int>(SendMessageW(st.denoiseBar, TBM_GETPOS, 0, 0));

    v.deinterlace = SendMessageW(st.deinterlaceCheck, BM_GETCHECK, 0, 0) == BST_CHECKED;
    v.hflip = SendMessageW(st.hflipCheck, BM_GETCHECK, 0, 0) == BST_CHECKED;
    v.vflip = SendMessageW(st.vflipCheck, BM_GETCHECK, 0, 0) == BST_CHECKED;

    auto selIdx = [](HWND combo) { return static_cast<int>(SendMessageW(combo, CB_GETCURSEL, 0, 0)); };
    if (const int i = selIdx(st.hwdecCombo); i >= 0 && i < static_cast<int>(std::size(HwdecChoices))) v.hwdecMode = HwdecChoices[i];
    if (const int i = selIdx(st.scaleCombo); i >= 0 && i < static_cast<int>(std::size(ScaleChoices))) v.scaleAlgorithm = ScaleChoices[i];
    if (const int i = selIdx(st.aspectCombo); i >= 0 && i < static_cast<int>(std::size(AspectChoices))) v.aspectOverride = AspectChoices[i];
    if (const int i = selIdx(st.rotateCombo); i >= 0 && i < static_cast<int>(std::size(RotateChoices))) v.rotateDegrees = RotateChoices[i];
    if (const int i = selIdx(st.toneCombo); i >= 0 && i < static_cast<int>(std::size(ToneMapChoices))) v.toneMapping = ToneMapChoices[i];

    wchar_t cropBuf[128]{};
    GetWindowTextW(st.cropEdit, cropBuf, static_cast<int>(std::size(cropBuf)));
    v.cropRect = trim(cropBuf);

    st.ctrl->applyVideoAdjustments(v);
    const auto shaderRes = st.ctrl->setShaders(st.settings->activeShaders);
    if (!shaderRes.succeeded()) {
        MessageBoxW(GetParent(st.shaderList), shaderRes.error.formatFull().c_str(), L"Shader failed (reverted safely)", MB_OK | MB_ICONWARNING);
        st.settings->activeShaders.clear();
        refreshShaderList(st);
    }
    const std::wstring activeHw = L"Active hwdec: " + st.ctrl->currentHardwareDecoder();
    SetWindowTextW(st.hwdecStatusLabel, activeHw.c_str());
    st.changed = true;
}

void resetVideoDlg(VideoDlgState& st) {
    st.settings->video = VideoAdjustments{};
    st.settings->activeShaders.clear();
    for (HWND b : {st.brightBar, st.contrastBar, st.satBar, st.gammaBar, st.hueBar}) {
        SendMessageW(b, TBM_SETPOS, TRUE, 100);
    }
    SendMessageW(st.sharpenBar, TBM_SETPOS, TRUE, 0);
    SendMessageW(st.denoiseBar, TBM_SETPOS, TRUE, 0);
    SendMessageW(st.deinterlaceCheck, BM_SETCHECK, BST_UNCHECKED, 0);
    SendMessageW(st.hflipCheck, BM_SETCHECK, BST_UNCHECKED, 0);
    SendMessageW(st.vflipCheck, BM_SETCHECK, BST_UNCHECKED, 0);
    SendMessageW(st.hwdecCombo, CB_SETCURSEL, 0, 0);
    SendMessageW(st.scaleCombo, CB_SETCURSEL, 2, 0);
    SendMessageW(st.aspectCombo, CB_SETCURSEL, 0, 0);
    SendMessageW(st.rotateCombo, CB_SETCURSEL, 0, 0);
    SendMessageW(st.toneCombo, CB_SETCURSEL, 0, 0);
    SetWindowTextW(st.cropEdit, L"");
    refreshShaderList(st);
    applyVideoDlg(st);
}

LRESULT CALLBACK videoDlgProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* st = reinterpret_cast<VideoDlgState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!st) return DefWindowProcW(hwnd, msg, wParam, lParam);

    if (msg == WM_HSCROLL) {
        applyVideoDlg(*st);
        return 0;
    }
    if (msg == WM_COMMAND) {
        const int id = LOWORD(wParam);
        if (id == 4301) {  // Add shader
            wchar_t path[MAX_PATH]{};
            OPENFILENAMEW ofn{sizeof(ofn)};
            ofn.hwndOwner = hwnd;
            ofn.lpstrFile = path;
            ofn.nMaxFile = MAX_PATH;
            ofn.lpstrFilter = L"GLSL Shaders (*.glsl;*.hook)\0*.glsl;*.hook\0All files\0*.*\0";
            ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
            if (GetOpenFileNameW(&ofn)) {
                st->settings->activeShaders.emplace_back(path);
                refreshShaderList(*st);
                applyVideoDlg(*st);
            }
            return 0;
        }
        if (id == 4302) {  // Remove shader
            const int sel = static_cast<int>(SendMessageW(st->shaderList, LB_GETCURSEL, 0, 0));
            if (sel >= 0 && sel < static_cast<int>(st->settings->activeShaders.size())) {
                st->settings->activeShaders.erase(st->settings->activeShaders.begin() + sel);
                refreshShaderList(*st);
                applyVideoDlg(*st);
            }
            return 0;
        }
        if (id == 4303) {  // Reset
            resetVideoDlg(*st);
            return 0;
        }
        if (id == 4309) {  // Apply
            applyVideoDlg(*st);
            return 0;
        }
        if (id == IDOK) {
            applyVideoDlg(*st);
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

bool showVideoAdjustmentsDialog(HWND parent, PlaybackController& controller, AppSettings& settings) {
    HINSTANCE inst = GetModuleHandleW(nullptr);
    ensureVideoPanelClass(inst);
    const UINT dpi = parent ? GetDpiForWindow(parent) : 96;
    auto S = [&](int px) { return MulDiv(px, static_cast<int>(dpi), 96); };

    HWND dlg = CreateWindowExW(
        WS_EX_DLGMODALFRAME, VideoPanelClass, L"Video Rendering, Color & Shaders",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
        CW_USEDEFAULT, CW_USEDEFAULT, S(640), S(560), parent, nullptr, inst, nullptr);
    if (!dlg) return false;

    VideoDlgState st;
    st.ctrl = &controller;
    st.settings = &settings;
    SetWindowLongPtrW(dlg, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&st));
    SetWindowLongPtrW(dlg, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(videoDlgProc));

    auto addSlider = [&](int y, const wchar_t* label, int minV, int maxV, int initV) {
        CreateWindowExW(0, L"STATIC", label, WS_CHILD | WS_VISIBLE, S(14), S(y + 4), S(120), S(20), dlg, nullptr, inst, nullptr);
        HWND bar = CreateWindowExW(0, TRACKBAR_CLASSW, L"", WS_CHILD | WS_VISIBLE | TBS_HORZ | TBS_NOTICKS, S(138), S(y), S(180), S(26), dlg, nullptr, inst, nullptr);
        SendMessageW(bar, TBM_SETRANGE, TRUE, MAKELPARAM(minV, maxV));
        SendMessageW(bar, TBM_SETPOS, TRUE, initV);
        return bar;
    };

    const auto& v = settings.video;
    st.brightBar = addSlider(14, L"Brightness:", 0, 200, v.brightness + 100);
    st.contrastBar = addSlider(46, L"Contrast:", 0, 200, v.contrast + 100);
    st.satBar = addSlider(78, L"Saturation:", 0, 200, v.saturation + 100);
    st.gammaBar = addSlider(110, L"Gamma:", 0, 200, v.gamma + 100);
    st.hueBar = addSlider(142, L"Hue:", 0, 200, v.hue + 100);
    st.sharpenBar = addSlider(174, L"Sharpen:", 0, 100, v.sharpen);
    st.denoiseBar = addSlider(206, L"Denoise:", 0, 100, v.denoise);

    auto addCombo = [&](int y, const wchar_t* label) {
        CreateWindowExW(0, L"STATIC", label, WS_CHILD | WS_VISIBLE, S(340), S(y + 3), S(120), S(20), dlg, nullptr, inst, nullptr);
        return CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST, S(464), S(y), S(150), S(160), dlg, nullptr, inst, nullptr);
    };

    st.hwdecCombo = addCombo(14, L"Hardware Dec:");
    st.scaleCombo = addCombo(46, L"Scaling Filter:");
    st.aspectCombo = addCombo(78, L"Aspect Ratio:");
    st.rotateCombo = addCombo(110, L"Rotation:");
    st.toneCombo = addCombo(142, L"HDR Tone Map:");

    CreateWindowExW(0, L"STATIC", L"Crop (W:H:X:Y):", WS_CHILD | WS_VISIBLE, S(340), S(177), S(120), S(20), dlg, nullptr, inst, nullptr);
    st.cropEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", v.cropRect.c_str(), WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, S(464), S(174), S(150), S(24), dlg, nullptr, inst, nullptr);

    st.deinterlaceCheck = CreateWindowExW(0, L"BUTTON", L"Deinterlace", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX, S(340), S(210), S(100), S(22), dlg, nullptr, inst, nullptr);
    st.hflipCheck = CreateWindowExW(0, L"BUTTON", L"H-Flip", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX, S(448), S(210), S(74), S(22), dlg, nullptr, inst, nullptr);
    st.vflipCheck = CreateWindowExW(0, L"BUTTON", L"V-Flip", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX, S(530), S(210), S(74), S(22), dlg, nullptr, inst, nullptr);
    SendMessageW(st.deinterlaceCheck, BM_SETCHECK, v.deinterlace ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(st.hflipCheck, BM_SETCHECK, v.hflip ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(st.vflipCheck, BM_SETCHECK, v.vflip ? BST_CHECKED : BST_UNCHECKED, 0);

    const std::wstring hwText = L"Active hwdec: " + controller.currentHardwareDecoder();
    st.hwdecStatusLabel = CreateWindowExW(0, L"STATIC", hwText.c_str(), WS_CHILD | WS_VISIBLE, S(14), S(248), S(590), S(20), dlg, nullptr, inst, nullptr);

    CreateWindowExW(0, L"STATIC", L"GLSL User Shaders (mpv hook format):", WS_CHILD | WS_VISIBLE, S(14), S(278), S(320), S(20), dlg, nullptr, inst, nullptr);
    st.shaderList = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", L"", WS_CHILD | WS_VISIBLE | WS_VSCROLL | LBS_NOTIFY, S(14), S(300), S(596), S(120), dlg, nullptr, inst, nullptr);
    CreateWindowExW(0, L"BUTTON", L"Add Shader...", WS_CHILD | WS_VISIBLE | WS_TABSTOP, S(14), S(430), S(120), S(28), dlg, reinterpret_cast<HMENU>(4301), inst, nullptr);
    CreateWindowExW(0, L"BUTTON", L"Remove Shader", WS_CHILD | WS_VISIBLE | WS_TABSTOP, S(142), S(430), S(120), S(28), dlg, reinterpret_cast<HMENU>(4302), inst, nullptr);

    CreateWindowExW(0, L"BUTTON", L"Reset Defaults", WS_CHILD | WS_VISIBLE | WS_TABSTOP, S(14), S(480), S(120), S(28), dlg, reinterpret_cast<HMENU>(4303), inst, nullptr);
    CreateWindowExW(0, L"BUTTON", L"Apply", WS_CHILD | WS_VISIBLE | WS_TABSTOP, S(310), S(480), S(92), S(28), dlg, reinterpret_cast<HMENU>(4309), inst, nullptr);
    CreateWindowExW(0, L"BUTTON", L"OK", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON, S(412), S(480), S(92), S(28), dlg, reinterpret_cast<HMENU>(IDOK), inst, nullptr);
    CreateWindowExW(0, L"BUTTON", L"Cancel", WS_CHILD | WS_VISIBLE | WS_TABSTOP, S(514), S(480), S(96), S(28), dlg, reinterpret_cast<HMENU>(IDCANCEL), inst, nullptr);

    auto fillCombo = [](HWND c, const auto& items, const std::wstring& cur) {
        int sel = 0;
        for (size_t i = 0; i < std::size(items); ++i) {
            SendMessageW(c, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(items[i]));
            if (cur == items[i]) sel = static_cast<int>(i);
        }
        SendMessageW(c, CB_SETCURSEL, sel, 0);
    };
    fillCombo(st.hwdecCombo, HwdecChoices, v.hwdecMode);
    fillCombo(st.scaleCombo, ScaleChoices, v.scaleAlgorithm);
    fillCombo(st.aspectCombo, AspectChoices, v.aspectOverride);
    fillCombo(st.toneCombo, ToneMapChoices, v.toneMapping);

    int rotSel = 0;
    for (size_t i = 0; i < std::size(RotateChoices); ++i) {
        const std::wstring s = std::to_wstring(RotateChoices[i]) + L" deg";
        SendMessageW(st.rotateCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(s.c_str()));
        if (v.rotateDegrees == RotateChoices[i]) rotSel = static_cast<int>(i);
    }
    SendMessageW(st.rotateCombo, CB_SETCURSEL, rotSel, 0);
    refreshShaderList(st);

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
