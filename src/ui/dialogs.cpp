#include "dialogs.h"
#include "liquid_glass.h"
#include "theme.h"
#include "../utilities/string_utils.h"

#include <commctrl.h>
#include <sstream>

namespace aurora {
namespace {

constexpr wchar_t DialogClass[] = L"AuroraToolDialog";

void ensureDialogClassRegistered(HINSTANCE instance) {
    static bool registered = false;
    if (registered) return;
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wc.lpszClassName = DialogClass;
    RegisterClassExW(&wc);
    registered = true;
}

HFONT createUiFont(UINT dpi, int pt = 14) {
    return CreateFontW(
        -MulDiv(pt, static_cast<int>(dpi), 96), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH,
        L"Segoe UI Variable");
}

struct TextDialogState {
    HWND edit{};
    HWND closeBtn{};
    bool done = false;
};

LRESULT CALLBACK textDialogProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* state = reinterpret_cast<TextDialogState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_COMMAND && LOWORD(wParam) == IDOK && state) {
        state->done = true;
        DestroyWindow(hwnd);
        return 0;
    }
    if (msg == WM_CLOSE && state) {
        state->done = true;
        DestroyWindow(hwnd);
        return 0;
    }
    if (msg == WM_SIZE && state && state->edit && state->closeBtn) {
        RECT r{};
        GetClientRect(hwnd, &r);
        MoveWindow(state->edit, 12, 12, r.right - 24, r.bottom - 58, TRUE);
        MoveWindow(state->closeBtn, r.right - 104, r.bottom - 38, 92, 28, TRUE);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void runModalWindow(HWND parent, HWND dlg, bool& doneFlag) {
    if (parent) EnableWindow(parent, FALSE);
    ShowWindow(dlg, SW_SHOW);
    UpdateWindow(dlg);
    MSG msg{};
    while (!doneFlag && IsWindow(dlg) && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) {
            PostMessageW(dlg, WM_CLOSE, 0, 0);
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (parent) {
        EnableWindow(parent, TRUE);
        SetForegroundWindow(parent);
    }
}

}  // namespace

void showTextInspectorDialog(HWND parent, const std::wstring& title, const std::wstring& body, ThemeMode theme, bool darkMode) {
    HINSTANCE inst = GetModuleHandleW(nullptr);
    ensureDialogClassRegistered(inst);
    const UINT dpi = parent ? GetDpiForWindow(parent) : 96;
    const int w = MulDiv(660, static_cast<int>(dpi), 96);
    const int h = MulDiv(480, static_cast<int>(dpi), 96);

    HWND dlg = CreateWindowExW(
        WS_EX_DLGMODALFRAME, DialogClass, title.c_str(),
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME,
        CW_USEDEFAULT, CW_USEDEFAULT, w, h, parent, nullptr, inst, nullptr);
    if (!dlg) return;

    TextDialogState state;
    SetWindowLongPtrW(dlg, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&state));
    SetWindowLongPtrW(dlg, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(textDialogProc));

    state.edit = CreateWindowExW(
        WS_EX_CLIENTEDGE, L"EDIT", body.c_str(),
        WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_HSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
        12, 12, w - 40, h - 98, dlg, nullptr, inst, nullptr);
    state.closeBtn = CreateWindowExW(
        0, L"BUTTON", L"Close", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
        w - 120, h - 78, 92, 28, dlg, reinterpret_cast<HMENU>(IDOK), inst, nullptr);

    HFONT font = createUiFont(dpi, 13);
    SendMessageW(state.edit, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    SendMessageW(state.closeBtn, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);

    RECT r{};
    GetClientRect(dlg, &r);
    SendMessageW(dlg, WM_SIZE, 0, MAKELPARAM(r.right, r.bottom));

    applyGlassDialogTheme(dlg, theme, darkMode);
    runModalWindow(parent, dlg, state.done);
    DeleteObject(font);
}

void showMediaInfoDialog(HWND parent, const MediaInfo& info, const std::wstring& sourceLocation, ThemeMode theme, bool darkMode) {
    std::wostringstream ss;
    ss << L"Source: " << (sourceLocation.empty() ? L"(none)" : sanitizeUrlForLog(sourceLocation)) << L"\r\n";
    ss << L"Container: " << (info.container.empty() ? L"Unknown" : info.container);
    if (!info.containerLongName.empty()) ss << L" (" << info.containerLongName << L")";
    ss << L"\r\nDuration: " << formatDuration100ns(info.duration100ns) << L"\r\n";
    if (info.fileSizeBytes > 0) ss << L"File size: " << formatBytes(info.fileSizeBytes) << L"\r\n";
    if (info.overallBitrate > 0) ss << L"Overall bitrate: " << (info.overallBitrate / 1000) << L" kbps\r\n";
    ss << L"Seekable: " << (info.isSeekable ? L"Yes" : L"No") << L"\r\n";
    ss << L"HDR: " << (info.isHdr ? L"Yes" : L"No") << L"\r\n";
    ss << L"Tracks: " << info.videoTrackCount << L" video, " << info.audioTrackCount << L" audio, " << info.subtitleTrackCount << L" subtitle\r\n";

    if (!info.streams.empty()) {
        ss << L"\r\n--- Streams ---\r\n";
        for (const auto& s : info.streams) {
            ss << L"Stream #" << s.index << L" [";
            if (s.type == TrackType::Video) ss << L"Video";
            else if (s.type == TrackType::Audio) ss << L"Audio";
            else ss << L"Subtitle";
            ss << L"] " << s.codec;
            if (!s.profile.empty()) ss << L" (" << s.profile << L")";
            if (s.type == TrackType::Video) {
                ss << L" " << s.width << L"x" << s.height;
                if (s.frameRate > 0.0) ss << L" @ " << s.frameRate << L" fps";
                if (!s.pixelFormat.empty()) ss << L" " << s.pixelFormat;
                if (!s.colorPrimaries.empty() && s.colorPrimaries != L"unknown") ss << L" [" << s.colorPrimaries << L"]";
            } else if (s.type == TrackType::Audio) {
                ss << L" " << s.sampleRate << L" Hz, " << s.channels << L" ch";
                if (!s.channelLayout.empty()) ss << L" (" << s.channelLayout << L")";
            }
            if (s.bitrate > 0) ss << L", " << (s.bitrate / 1000) << L" kbps";
            if (!s.language.empty()) ss << L", lang=" << s.language;
            if (!s.title.empty()) ss << L", title=\"" << s.title << L"\"";
            ss << L"\r\n";
        }
    }

    if (!info.chapters.empty()) {
        ss << L"\r\n--- Chapters ---\r\n";
        for (const auto& ch : info.chapters) {
            ss << L"#" << (ch.index + 1) << L" [" << formatDuration(ch.startSeconds) << L"] " << ch.title << L"\r\n";
        }
    }

    if (!info.metadata.empty()) {
        ss << L"\r\n--- Container Metadata ---\r\n";
        for (const auto& kv : info.metadata) {
            ss << kv.first << L": " << kv.second << L"\r\n";
        }
    }

    showTextInspectorDialog(parent, L"Media Information", ss.str(), theme, darkMode);
}

void showPlaybackStatsDialog(HWND parent, PlaybackController& controller, ThemeMode theme, bool darkMode) {
    const PlaybackStats st = controller.playbackStats();
    std::wostringstream ss;
    ss << L"Playback State: ";
    switch (controller.state()) {
    case PlaybackState::Playing: ss << L"Playing"; break;
    case PlaybackState::Paused: ss << L"Paused"; break;
    case PlaybackState::Buffering: ss << L"Buffering"; break;
    case PlaybackState::Loading: ss << L"Loading"; break;
    case PlaybackState::Stopped: ss << L"Stopped"; break;
    case PlaybackState::Ended: ss << L"Ended"; break;
    case PlaybackState::Error: ss << L"Error"; break;
    default: ss << L"Idle"; break;
    }
    ss << L"\r\n\r\n--- Video Pipeline ---\r\n";
    ss << L"Video Codec: " << (st.videoCodec.empty() ? L"None" : st.videoCodec) << L"\r\n";
    ss << L"Hardware Decoder: " << st.hwdecCurrent << L"\r\n";
    ss << L"Source Resolution: " << st.width << L" x " << st.height << L"\r\n";
    ss << L"Output Surface: " << st.outWidth << L" x " << st.outHeight << L"\r\n";
    ss << L"Pixel Format: " << (st.pixelFormat.empty() ? L"n/a" : st.pixelFormat) << L"\r\n";
    ss << L"Color Primaries / Gamma: " << (st.colorPrimaries.empty() ? L"n/a" : st.colorPrimaries)
       << L" / " << (st.colorTransfer.empty() ? L"n/a" : st.colorTransfer) << L"\r\n";
    ss << L"Video FPS: " << st.videoFps << L"\r\n";
    ss << L"Display FPS: " << st.estimatedDisplayFps << L"\r\n";
    ss << L"Dropped Frames (VO / Decoder): " << st.droppedFrames << L" / " << st.decoderDroppedFrames << L"\r\n";
    ss << L"A/V Sync: " << st.avSyncSeconds << L" s\r\n";

    ss << L"\r\n--- Audio & Cache ---\r\n";
    ss << L"Audio Codec: " << (st.audioCodec.empty() ? L"None" : st.audioCodec) << L"\r\n";
    ss << L"Sample Rate / Channels: " << st.audioSampleRate << L" Hz / " << st.audioChannels << L" ch\r\n";
    ss << L"Demuxer Cache Duration: " << st.cacheDurationSeconds << L" s\r\n";
    ss << L"Demuxer Cache Used: " << formatBytes(static_cast<std::uint64_t>(std::max<std::int64_t>(0, st.cacheUsedBytes))) << L"\r\n";

    showTextInspectorDialog(parent, L"Playback Statistics", ss.str(), theme, darkMode);
}

void showErrorDetailsDialog(HWND parent, const MediaError& err, ThemeMode theme, bool darkMode) {
    showTextInspectorDialog(parent, L"Error Details", err.formatFull(), theme, darkMode);
}

}  // namespace aurora
