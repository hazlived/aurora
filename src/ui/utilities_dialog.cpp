#include "dialogs.h"
#include "liquid_glass.h"
#include "../utilities/media_tasks.h"
#include "../utilities/string_utils.h"

#include <commctrl.h>
#include <commdlg.h>
#include <filesystem>
#include <thread>

namespace aurora {
namespace {

constexpr wchar_t UtilClass[] = L"AuroraUtilitiesDlg";

void ensureUtilClass(HINSTANCE inst) {
    static bool registered = false;
    if (registered) return;
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.lpszClassName = UtilClass;
    RegisterClassExW(&wc);
    registered = true;
}

struct UtilDlgState {
    MediaTaskRunner runner;
    double expectedDur = 0.0;
    HWND modeCombo{}, inputEdit{}, outputEdit{}, overwriteCheck{}, progressBar{}, statusLabel{}, startBtn{}, cancelBtn{};
    bool done = false;
};

std::wstring readEditText(HWND h) {
    wchar_t buf[2048]{};
    GetWindowTextW(h, buf, static_cast<int>(std::size(buf)));
    return trim(buf);
}

LRESULT CALLBACK utilDlgProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* st = reinterpret_cast<UtilDlgState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!st) return DefWindowProcW(hwnd, msg, wParam, lParam);

    if (msg == WM_APP + 20) {
        std::unique_ptr<MediaTaskProgress> prog(reinterpret_cast<MediaTaskProgress*>(lParam));
        if (!prog) return 0;
        SendMessageW(st->progressBar, PBM_SETPOS, static_cast<WPARAM>(static_cast<int>(prog->progressPercent)), 0);
        if (prog->finished) {
            EnableWindow(st->startBtn, TRUE);
            EnableWindow(st->cancelBtn, FALSE);
            if (prog->cancelled) {
                SetWindowTextW(st->statusLabel, L"Cancelled.");
            } else if (!prog->error.ok()) {
                SetWindowTextW(st->statusLabel, prog->error.userMessage.c_str());
                MessageBoxW(hwnd, prog->error.formatFull().c_str(), L"Utility failed", MB_OK | MB_ICONWARNING);
            } else {
                SetWindowTextW(st->statusLabel, L"Completed successfully!");
            }
        } else {
            const std::wstring msgText = L"Processing: " + formatDuration(prog->processedSeconds) +
                                         L" (" + std::to_wstring(static_cast<int>(prog->progressPercent)) + L"%)";
            SetWindowTextW(st->statusLabel, msgText.c_str());
        }
        return 0;
    }

    if (msg == WM_COMMAND) {
        const int id = LOWORD(wParam);
        if (id == 4601) {  // Browse input
            wchar_t path[MAX_PATH]{};
            OPENFILENAMEW ofn{sizeof(ofn)};
            ofn.hwndOwner = hwnd;
            ofn.lpstrFile = path;
            ofn.nMaxFile = MAX_PATH;
            ofn.lpstrFilter = L"Media files\0*.*\0";
            ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
            if (GetOpenFileNameW(&ofn)) SetWindowTextW(st->inputEdit, path);
            return 0;
        }
        if (id == 4602) {  // Browse output
            wchar_t path[MAX_PATH] = L"output.mp4";
            OPENFILENAMEW ofn{sizeof(ofn)};
            ofn.hwndOwner = hwnd;
            ofn.lpstrFile = path;
            ofn.nMaxFile = MAX_PATH;
            ofn.lpstrFilter = L"All files\0*.*\0";
            ofn.Flags = OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
            if (GetSaveFileNameW(&ofn)) SetWindowTextW(st->outputEdit, path);
            return 0;
        }
        if (id == 4603) {  // Start
            const int mode = static_cast<int>(SendMessageW(st->modeCombo, CB_GETCURSEL, 0, 0));
            const std::wstring input = readEditText(st->inputEdit);
            const std::wstring output = readEditText(st->outputEdit);
            const bool overwrite = SendMessageW(st->overwriteCheck, BM_GETCHECK, 0, 0) == BST_CHECKED;
            if (output.empty()) {
                MessageBoxW(hwnd, L"Specify an output file path.", L"Media Utilities", MB_OK | MB_ICONINFORMATION);
                return 0;
            }
            if (mode == 7) {  // Contact Sheet (3x3 PNG) — run off UI thread
                EnableWindow(st->startBtn, FALSE);
                EnableWindow(st->cancelBtn, FALSE);
                SendMessageW(st->progressBar, PBM_SETPOS, 20, 0);
                SetWindowTextW(st->statusLabel, L"Generating 3x3 contact sheet...");
                const HWND dlgHwnd = hwnd;
                std::thread([dlgHwnd, input, output, overwrite]() {
                    const auto res = MediaTaskRunner::generateContactSheet(input, output, 3, 3, 320, overwrite);
                    auto copy = std::make_unique<MediaTaskProgress>();
                    copy->finished = true;
                    copy->progressPercent = res.succeeded() ? 100.0 : 0.0;
                    if (!res.succeeded()) copy->error = res.error;
                    if (!PostMessageW(dlgHwnd, WM_APP + 20, 0, reinterpret_cast<LPARAM>(copy.release()))) {
                        // Window already closed
                    }
                }).detach();
                return 0;
            }

            MediaTaskRequest req;
            req.kind = static_cast<MediaTaskKind>(mode);
            req.inputSource = input;
            req.outputPath = output;
            req.allowOverwrite = overwrite;
            req.expectedDurationSec = st->expectedDur;
            if (req.kind == MediaTaskKind::ScreenCapture && req.inputSource.empty()) {
                req.inputSource = L"desktop";
            }

            EnableWindow(st->startBtn, FALSE);
            EnableWindow(st->cancelBtn, TRUE);
            SendMessageW(st->progressBar, PBM_SETPOS, 0, 0);
            SetWindowTextW(st->statusLabel, L"Starting FFmpeg task...");

            const HWND dlgHwnd = hwnd;
            const auto startRes = st->runner.start(req, [dlgHwnd](const MediaTaskProgress& p) {
                auto* copy = new MediaTaskProgress(p);
                if (!PostMessageW(dlgHwnd, WM_APP + 20, 0, reinterpret_cast<LPARAM>(copy))) {
                    delete copy;
                }
            });
            if (!startRes.succeeded()) {
                EnableWindow(st->startBtn, TRUE);
                EnableWindow(st->cancelBtn, FALSE);
                SetWindowTextW(st->statusLabel, startRes.error.userMessage.c_str());
                MessageBoxW(hwnd, startRes.error.formatFull().c_str(), L"Cannot start task", MB_OK | MB_ICONWARNING);
            }
            return 0;
        }
        if (id == 4604) {  // Cancel running task
            st->runner.cancel();
            return 0;
        }
        if (id == IDOK || id == IDCANCEL) {
            st->runner.cancel();
            st->done = true;
            DestroyWindow(hwnd);
            return 0;
        }
    }
    if (msg == WM_CLOSE) {
        st->runner.cancel();
        st->done = true;
        DestroyWindow(hwnd);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

}  // namespace

void showUtilitiesDialog(HWND parent, const std::wstring& currentSource, double expectedDurationSec,
                         ThemeMode theme, bool darkMode) {
    HINSTANCE inst = GetModuleHandleW(nullptr);
    ensureUtilClass(inst);
    const UINT dpi = parent ? GetDpiForWindow(parent) : 96;
    auto S = [&](int px) { return MulDiv(px, static_cast<int>(dpi), 96); };

    HWND dlg = CreateWindowExW(
        WS_EX_DLGMODALFRAME, UtilClass, L"Media Conversion, Recording & Utilities",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
        CW_USEDEFAULT, CW_USEDEFAULT, S(600), S(360), parent, nullptr, inst, nullptr);
    if (!dlg) return;

    UtilDlgState st;
    st.expectedDur = expectedDurationSec;
    SetWindowLongPtrW(dlg, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&st));
    SetWindowLongPtrW(dlg, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(utilDlgProc));

    CreateWindowExW(0, L"STATIC", L"Operation:", WS_CHILD | WS_VISIBLE, S(14), S(17), S(110), S(20), dlg, nullptr, inst, nullptr);
    st.modeCombo = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST, S(128), S(13), S(444), S(220), dlg, nullptr, inst, nullptr);
    for (const wchar_t* label : {
             L"Convert to MP4 (H.264 + AAC)",
             L"Remux to MKV (Stream Copy)",
             L"Extract Audio (FLAC Lossless)",
             L"Extract Audio (AAC)",
             L"Extract Audio (MP3)",
             L"Record Network Stream (Stream Copy)",
             L"Capture Desktop Screen (gdigrab)",
             L"Generate 3x3 Video Contact Sheet (PNG)"}) {
        SendMessageW(st.modeCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label));
    }
    SendMessageW(st.modeCombo, CB_SETCURSEL, 0, 0);

    CreateWindowExW(0, L"STATIC", L"Input Source:", WS_CHILD | WS_VISIBLE, S(14), S(54), S(110), S(20), dlg, nullptr, inst, nullptr);
    st.inputEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", currentSource.c_str(), WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, S(128), S(50), S(356), S(24), dlg, nullptr, inst, nullptr);
    CreateWindowExW(0, L"BUTTON", L"Browse...", WS_CHILD | WS_VISIBLE | WS_TABSTOP, S(492), S(49), S(80), S(26), dlg, reinterpret_cast<HMENU>(4601), inst, nullptr);

    CreateWindowExW(0, L"STATIC", L"Output File:", WS_CHILD | WS_VISIBLE, S(14), S(90), S(110), S(20), dlg, nullptr, inst, nullptr);
    std::wstring defaultOut;
    if (!currentSource.empty() && currentSource.find(L"://") == std::wstring::npos) {
        const std::filesystem::path p(currentSource);
        defaultOut = (p.parent_path() / (p.stem().wstring() + L"-converted.mp4")).wstring();
    }
    st.outputEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", defaultOut.c_str(), WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, S(128), S(86), S(356), S(24), dlg, nullptr, inst, nullptr);
    CreateWindowExW(0, L"BUTTON", L"Save As...", WS_CHILD | WS_VISIBLE | WS_TABSTOP, S(492), S(85), S(80), S(26), dlg, reinterpret_cast<HMENU>(4602), inst, nullptr);

    st.overwriteCheck = CreateWindowExW(0, L"BUTTON", L"Allow overwriting existing output file", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX, S(128), S(122), S(320), S(22), dlg, nullptr, inst, nullptr);

    st.progressBar = CreateWindowExW(0, PROGRESS_CLASSW, L"", WS_CHILD | WS_VISIBLE, S(14), S(162), S(558), S(22), dlg, nullptr, inst, nullptr);
    SendMessageW(st.progressBar, PBM_SETRANGE, 0, MAKELPARAM(0, 100));

    st.statusLabel = CreateWindowExW(0, L"STATIC", L"Ready", WS_CHILD | WS_VISIBLE, S(14), S(194), S(558), S(40), dlg, nullptr, inst, nullptr);

    st.startBtn = CreateWindowExW(0, L"BUTTON", L"Start", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON, S(14), S(276), S(110), S(30), dlg, reinterpret_cast<HMENU>(4603), inst, nullptr);
    st.cancelBtn = CreateWindowExW(0, L"BUTTON", L"Stop / Cancel", WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_DISABLED, S(134), S(276), S(120), S(30), dlg, reinterpret_cast<HMENU>(4604), inst, nullptr);
    CreateWindowExW(0, L"BUTTON", L"Close", WS_CHILD | WS_VISIBLE | WS_TABSTOP, S(462), S(276), S(110), S(30), dlg, reinterpret_cast<HMENU>(IDOK), inst, nullptr);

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
