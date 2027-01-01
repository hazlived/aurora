#include "main_window.h"
#include "../engine/mpv_playback_engine.h"
#include "../media/media_prober.h"
#include "../media/media_source.h"
#include "../streaming/ytdlp_resolver.h"
#include "../subtitles/subtitle_helper.h"
#include "../ui/brutal_menu.h"
#include "../ui/dialogs.h"
#include "../ui/theme.h"
#include "../utilities/logger.h"
#include "../utilities/string_utils.h"
#include "../windows/windows_integration.h"

#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <strsafe.h>
#include <windowsx.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cwctype>
#include <filesystem>
#include <thread>

namespace aurora {
namespace {

constexpr int MenuOpenFile = 1001, MenuOpenFolder = 1002, MenuExit = 1003;
constexpr int MenuToggleSidebar = 1101, MenuAbout = 1201;
constexpr int MenuSpeedBase = 1300;
constexpr int MenuChapterBase = 1400;
constexpr int MenuAudioTrackBase = 1500;
constexpr int MenuSubTrackBase = 1600;
constexpr int MenuAutoScanSubs = 1701;
constexpr int ControlFooter = 2006, ControlTime = 2007;

constexpr UINT TimerPlayback = 1;
constexpr UINT TimerVinyl = 2;
constexpr UINT TimerResizeFlush = 3;
constexpr UINT TimerUiAnim = 4;
constexpr UINT TrayCallbackMessage = WM_APP + 10;
constexpr UINT TrayIconId = 1;
constexpr wchar_t PlayerClass[] = L"AuroraPlayerMainWindow";
constexpr wchar_t PipOverlayClass[] = L"AuroraPipOverlayBar";
constexpr wchar_t FsOverlayClass[] = L"AuroraFsControlOverlay";
constexpr wchar_t HoverPreviewClass[] = L"AuroraHoverPreviewBox";
constexpr wchar_t VinylSurfaceClass[] = L"AuroraVinylDeckSurface";
constexpr double SpeedPresets[] = {0.25, 0.50, 0.75, 1.00, 1.25, 1.50, 2.00, 4.00};
constexpr std::array<const wchar_t*, 7> AspectPresets = {L"", L"16:9", L"4:3", L"21:9", L"16:10", L"1:1", L"2.39:1"};

bool isKnownAudioExtension(const std::wstring& path) {
    if (path.empty()) return false;
    std::wstring clean = path;
    const size_t q = clean.find_first_of(L"?#");
    if (q != std::wstring::npos) clean.resize(q);
    const std::wstring ext = toLower(std::filesystem::path(clean).extension().wstring());
    static const std::array<const wchar_t*, 23> AudioExts = {
        L".mp3", L".flac", L".wav", L".ogg", L".opus", L".aac", L".m4a", L".wma",
        L".aiff", L".aif", L".alac", L".ape", L".wv", L".mka", L".ac3", L".dts",
        L".mp2", L".amr", L".caf", L".spx", L".tta", L".dsf", L".dff"
    };
    for (const wchar_t* e : AudioExts) {
        if (ext == e) return true;
    }
    return false;
}

std::wstring pickFolderModern(HWND owner, const wchar_t* title) {
    Microsoft::WRL::ComPtr<IFileOpenDialog> dlg;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg))) || !dlg) {
        return {};
    }
    DWORD opts = 0;
    if (SUCCEEDED(dlg->GetOptions(&opts))) {
        dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR);
    }
    if (title) dlg->SetTitle(title);
    if (FAILED(dlg->Show(owner))) return {};
    Microsoft::WRL::ComPtr<IShellItem> item;
    if (FAILED(dlg->GetResult(&item)) || !item) return {};
    PWSTR psz = nullptr;
    if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &psz)) || !psz) return {};
    std::wstring path(psz);
    CoTaskMemFree(psz);
    return path;
}

struct AlbumArtPayload {
    std::wstring sourcePath;
    VideoFrameBgra art;
    MediaInfo probedInfo;
};

struct UrlResolutionPayload {
    uint64_t generation = 0;
    bool addToPlaylist = true;
    bool directFallback = false;
    std::wstring originalUrl;
    MediaSource fallbackSource;
    Result<ResolvedStream> resolved;
};

std::filesystem::path thumbsDir() {
    wchar_t appData[MAX_PATH]{};
    const DWORD len = GetEnvironmentVariableW(L"APPDATA", appData, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) return {};
    return std::filesystem::path(appData) / L"AuroraPlayer" / L"thumbnails";
}

std::wstring toUpper(std::wstring s) {
    for (auto& ch : s) ch = static_cast<wchar_t>(std::towupper(ch));
    return s;
}

void drawBgraFrameToDc(HDC dc, const RECT& dest, const VideoFrameBgra& frame) {
    if (frame.width <= 0 || frame.height <= 0 || frame.pixels.empty()) return;
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = frame.width;
    bmi.bmiHeader.biHeight = -frame.height;  // top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    SetStretchBltMode(dc, COLORONCOLOR);
    StretchDIBits(dc, dest.left, dest.top, dest.right - dest.left, dest.bottom - dest.top,
                  0, 0, frame.width, frame.height, frame.pixels.data(), &bmi, DIB_RGB_COLORS, SRCCOPY);
}

}  // namespace

MainWindow::MainWindow(HINSTANCE instance)
    : instance_(instance), settings_(settingsStore_.load()) {
    Logger::setLevel(settings_.logLevel);
    const int maxVol = settings_.volumeBoost ? 200 : 100;
    settings_.volume = std::clamp(settings_.volume, 0, maxVol);
    volumeBeforeMute_ = std::clamp(settings_.volume, 1, maxVol);
    muted_ = settings_.muted;
    drawerVisible_ = settings_.sidebarVisible;
    drawerWidthPx_ = std::clamp(settings_.sidebarWidth, 210, 560);
}

MainWindow::~MainWindow() {
    if (hoverPreviewWnd_) {
        DestroyWindow(hoverPreviewWnd_);
        hoverPreviewWnd_ = nullptr;
    }
    if (fullscreenOverlayWnd_) {
        DestroyWindow(fullscreenOverlayWnd_);
        fullscreenOverlayWnd_ = nullptr;
    }
    if (pipOverlayWnd_) {
        DestroyWindow(pipOverlayWnd_);
        pipOverlayWnd_ = nullptr;
    }
    if (vinylSurface_) {
        DestroyWindow(vinylSurface_);
        vinylSurface_ = nullptr;
    }
    releaseAmbientAura();
    releaseVinylBgCache();
    releaseHoverBackBuffer();
    releaseVinylBackBuffer();
    releaseBackBuffer();
    if (fontTitle_) DeleteObject(fontTitle_);
    if (fontButton_) DeleteObject(fontButton_);
    if (fontMono_) DeleteObject(fontMono_);
    if (fontSmallMono_) DeleteObject(fontSmallMono_);
}

int MainWindow::dpiScale(int px) const {
    return MulDiv(px, static_cast<int>(dpi_), 96);
}

void MainWindow::updateFonts() {
    if (fontTitle_) DeleteObject(fontTitle_);
    if (fontButton_) DeleteObject(fontButton_);
    if (fontMono_) DeleteObject(fontMono_);
    if (fontSmallMono_) DeleteObject(fontSmallMono_);

    fontTitle_ = CreateFontW(-dpiScale(16), 0, 0, 0, FW_HEAVY, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                             OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Arial Black");
    fontButton_ = CreateFontW(-dpiScale(13), 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                              OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Bahnschrift SemiBold");
    fontMono_ = CreateFontW(-dpiScale(13), 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, FIXED_PITCH, L"Cascadia Mono");
    fontSmallMono_ = CreateFontW(-dpiScale(11), 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                 OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, FIXED_PITCH, L"Cascadia Mono");
}

void MainWindow::ensureBackBuffer(int width, int height) {
    if (width <= 0 || height <= 0) return;
    if (memDc_ && bufW_ >= width && bufH_ >= height && (bufW_ - width) < 256 && (bufH_ - height) < 256) return;
    const int allocW = ((width + 127) / 128) * 128;
    const int allocH = ((height + 127) / 128) * 128;
    releaseBackBuffer();
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = allocW;
    bi.bmiHeader.biHeight = -allocH;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    HDC screen = GetDC(window_);
    memDc_ = CreateCompatibleDC(screen);
    void* bits = nullptr;
    memBmp_ = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    memOldBmp_ = SelectObject(memDc_, memBmp_);
    ReleaseDC(window_, screen);
    bufW_ = allocW;
    bufH_ = allocH;
}

void MainWindow::releaseBackBuffer() {
    if (memDc_) {
        if (memOldBmp_) SelectObject(memDc_, memOldBmp_);
        if (memBmp_) DeleteObject(memBmp_);
        DeleteDC(memDc_);
    }
    memDc_ = nullptr;
    memBmp_ = nullptr;
    memOldBmp_ = nullptr;
    bufW_ = 0;
    bufH_ = 0;
}

void MainWindow::ensureVinylBackBuffer(int width, int height) {
    if (width <= 0 || height <= 0) return;
    if (vinylMemDc_ && vinylBufW_ == width && vinylBufH_ == height && vinylBits_) return;
    releaseVinylBackBuffer();
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = width;
    bmi.bmiHeader.biHeight = -height;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    HDC screen = GetDC(surface_ ? surface_ : window_);
    vinylMemDc_ = CreateCompatibleDC(screen);
    vinylMemBmp_ = CreateDIBSection(screen, &bmi, DIB_RGB_COLORS, &vinylBits_, nullptr, 0);
    if (vinylMemBmp_) vinylOldBmp_ = SelectObject(vinylMemDc_, vinylMemBmp_);
    ReleaseDC(surface_ ? surface_ : window_, screen);
    vinylBufW_ = width;
    vinylBufH_ = height;
}

void MainWindow::releaseVinylBackBuffer() {
    if (vinylMemDc_) {
        if (vinylOldBmp_) SelectObject(vinylMemDc_, vinylOldBmp_);
        if (vinylMemBmp_) DeleteObject(vinylMemBmp_);
        DeleteDC(vinylMemDc_);
    }
    vinylMemDc_ = nullptr;
    vinylMemBmp_ = nullptr;
    vinylOldBmp_ = nullptr;
    vinylBits_ = nullptr;
    vinylBufW_ = 0;
    vinylBufH_ = 0;
}

void MainWindow::ensureVinylBgCache(int width, int height, int maxR, bool wideLayout) {
    if (width <= 0 || height <= 0) return;
    if (vinylBgDc_ && vinylBgW_ == width && vinylBgH_ == height &&
        vinylBgMaxR_ == maxR && vinylBgWide_ == wideLayout &&
        vinylBgDpi_ == dpi_ && vinylBgTheme_ == settings_.theme &&
        vinylBgDarkMode_ == settings_.darkMode) {
        return;
    }
    releaseVinylBgCache();
    HDC screen = GetDC(surface_ ? surface_ : window_);
    vinylBgDc_ = CreateCompatibleDC(screen);
    vinylBgBmp_ = CreateCompatibleBitmap(screen, width, height);
    if (vinylBgBmp_) vinylBgOldBmp_ = SelectObject(vinylBgDc_, vinylBgBmp_);
    ReleaseDC(surface_ ? surface_ : window_, screen);

    ScopedRenderTheme themeGuard(settings_.theme, settings_.darkMode);
    const ThemePalette& pal = getThemePalette(settings_.theme, settings_.darkMode);
    const int border = dpiScale(pal.borderWidth);
    const COLORREF bgCol = (pal.style == ThemeSurfaceStyle::LiquidGlass)
        ? (settings_.darkMode ? RGB(8, 17, 32) : RGB(24, 48, 82))
        : ((pal.style == ThemeSurfaceStyle::Skeuomorphic)
            ? (settings_.darkMode ? RGB(18, 20, 25) : RGB(30, 34, 40))
            : ((pal.style == ThemeSurfaceStyle::Studio)
                ? (settings_.darkMode ? RGB(11, 12, 16) : RGB(26, 30, 38))
                : RGB(16, 16, 18)));
    const COLORREF gridCol = (pal.style == ThemeSurfaceStyle::LiquidGlass)
        ? (settings_.darkMode ? RGB(20, 44, 74) : RGB(38, 72, 114))
        : ((pal.style == ThemeSurfaceStyle::Skeuomorphic) ? RGB(42, 46, 54) : RGB(28, 28, 32));
    fillSolidRect(vinylBgDc_, {0, 0, width, height}, bgCol);
    const int gridStep = dpiScale(36);
    for (int gx = 0; gx < width; gx += gridStep) {
        fillSolidRect(vinylBgDc_, {gx, 0, gx + 1, height}, gridCol);
    }
    for (int gy = 0; gy < height; gy += gridStep) {
        fillSolidRect(vinylBgDc_, {0, gy, width, gy + 1}, gridCol);
    }

    const int diskAreaW = wideLayout ? (width * 52) / 100 : width;
    const int cx = diskAreaW / 2;
    const int cy = height / 2;
    const int sleevePad = dpiScale(12);
    RECT platterBox{cx - maxR - sleevePad, cy - maxR - sleevePad, cx + maxR + sleevePad, cy + maxR + sleevePad};
    drawBrutalBox(vinylBgDc_, platterBox, RGB(34, 34, 38), pal.accentDeep, border, RGB(0, 0, 0), dpiScale(pal.shadowSize));

    // Pre-draw static outer dark disc and concentric grooves so per-frame updates only touch the rotating label + specular sheen
    const int outerDia = maxR * 2;
    HBRUSH discBrush = CreateSolidBrush(RGB(16, 16, 18));
    HPEN rimPen = CreatePen(PS_SOLID, std::max<int>(2, dpiScale(3)), RGB(0, 0, 0));
    HGDIOBJ oldB = SelectObject(vinylBgDc_, discBrush);
    HGDIOBJ oldP = SelectObject(vinylBgDc_, rimPen);
    Ellipse(vinylBgDc_, cx - maxR, cy - maxR, cx + maxR, cy + maxR);
    SelectObject(vinylBgDc_, GetStockObject(HOLLOW_BRUSH));
    HPEN groovePen = CreatePen(PS_SOLID, 1, RGB(34, 34, 38));
    SelectObject(vinylBgDc_, groovePen);
    const int ringStep = std::max<int>(4, dpiScale(5));
    for (int r = static_cast<int>(maxR * 0.56f); r < maxR - dpiScale(4); r += ringStep) {
        Ellipse(vinylBgDc_, cx - r, cy - r, cx + r, cy + r);
    }
    SelectObject(vinylBgDc_, oldP);
    SelectObject(vinylBgDc_, oldB);
    DeleteObject(groovePen);
    DeleteObject(rimPen);
    DeleteObject(discBrush);
    (void)outerDia;

    vinylBgW_ = width;
    vinylBgH_ = height;
    vinylBgMaxR_ = maxR;
    vinylBgWide_ = wideLayout;
    vinylBgDpi_ = dpi_;
    vinylBgTheme_ = settings_.theme;
    vinylBgDarkMode_ = settings_.darkMode;
}

void MainWindow::releaseVinylBgCache() {
    if (vinylBgDc_) {
        if (vinylBgOldBmp_) SelectObject(vinylBgDc_, vinylBgOldBmp_);
        if (vinylBgBmp_) DeleteObject(vinylBgBmp_);
        DeleteDC(vinylBgDc_);
    }
    vinylBgDc_ = nullptr;
    vinylBgBmp_ = nullptr;
    vinylBgOldBmp_ = nullptr;
    vinylBgW_ = 0;
    vinylBgH_ = 0;
    vinylBgMaxR_ = 0;
}

void MainWindow::ensureHoverBackBuffer(int width, int height) {
    if (width <= 0 || height <= 0) return;
    if (hvMemDc_ && hvBufW_ == width && hvBufH_ == height) return;
    releaseHoverBackBuffer();
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = width;
    bi.bmiHeader.biHeight = -height;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    HDC screen = GetDC(window_);
    hvMemDc_ = CreateCompatibleDC(screen);
    void* bits = nullptr;
    hvMemBmp_ = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (hvMemBmp_) hvOldBmp_ = SelectObject(hvMemDc_, hvMemBmp_);
    ReleaseDC(window_, screen);
    hvBufW_ = width;
    hvBufH_ = height;
}

void MainWindow::releaseHoverBackBuffer() {
    if (hvMemDc_) {
        if (hvOldBmp_) SelectObject(hvMemDc_, hvOldBmp_);
        if (hvMemBmp_) DeleteObject(hvMemBmp_);
        DeleteDC(hvMemDc_);
    }
    hvMemDc_ = nullptr;
    hvMemBmp_ = nullptr;
    hvOldBmp_ = nullptr;
    hvBufW_ = 0;
    hvBufH_ = 0;
}

LRESULT CALLBACK MainWindow::pipOverlayProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<MainWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<MainWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (!self) return DefWindowProcW(hwnd, message, wParam, lParam);
    switch (message) {
    case WM_ERASEBKGND:
        return 1;
    case WM_MOUSEMOVE: {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        self->lastPipHoverTick_ = GetTickCount64();
        const bool hp = PtInRect(&self->pipPlayRect_, pt) != FALSE;
        const bool hm = PtInRect(&self->pipMaxRect_, pt) != FALSE;
        if (hp != self->pipPlayHovered_ || hm != self->pipMaxHovered_) {
            self->pipPlayHovered_ = hp;
            self->pipMaxHovered_ = hm;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
        TrackMouseEvent(&tme);
        return 0;
    }
    case WM_MOUSELEAVE:
        self->pipPlayHovered_ = false;
        self->pipMaxHovered_ = false;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_LBUTTONUP: {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        if (PtInRect(&self->pipPlayRect_, pt)) {
            PostMessageW(self->window_, WM_APP + 8, 1, 0);
        } else if (PtInRect(&self->pipMaxRect_, pt)) {
            PostMessageW(self->window_, WM_APP + 8, 2, 0);
        }
        return 0;
    }
    case WM_MOUSEWHEEL:
        SendMessageW(self->window_, WM_MOUSEWHEEL, wParam, lParam);
        return 0;
    case WM_SETCURSOR:
        if (LOWORD(lParam) == HTCLIENT) {
            POINT pt{};
            GetCursorPos(&pt);
            ScreenToClient(hwnd, &pt);
            const bool overBtn = PtInRect(&self->pipPlayRect_, pt) || PtInRect(&self->pipMaxRect_, pt);
            SetCursor(getThemeCursor(self->settings_.theme, self->settings_.darkMode, self->dpi_,
                                     overBtn ? ThemeCursorKind::Hand : ThemeCursorKind::Arrow));
            return TRUE;
        }
        break;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(hwnd, &ps);
        RECT r{};
        GetClientRect(hwnd, &r);
        if (self->settings_.theme == ThemeMode::LiquidGlass) {
            const float sc = static_cast<float>(self->dpi_ > 0 ? self->dpi_ : 96) / 96.0f;
            HDC tmp = CreateCompatibleDC(dc);
            BITMAPINFO bi{};
            bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bi.bmiHeader.biWidth = (std::max)(1L, r.right);
            bi.bmiHeader.biHeight = -(std::max)(1L, r.bottom);
            bi.bmiHeader.biPlanes = 1;
            bi.bmiHeader.biBitCount = 32;
            bi.bmiHeader.biCompression = BI_RGB;
            void* bits = nullptr;
            HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
            HGDIOBJ oldB = tmp && bmp ? SelectObject(tmp, bmp) : nullptr;
            if (tmp && bmp && self->pipGlass_.beginDraw(tmp, r, sc)) {
                self->pipGlass_.clearTransparent();
                self->pipGlass_.drawGlassPanel(r, GlassTier::Primary, self->settings_.darkMode, 10.0f * sc, 0.0f, false, false, nullptr, false);
                const bool isPlaying = self->playback_ && self->playback_->state() == PlaybackState::Playing;
                self->pipGlass_.drawGlassButton(self->pipPlayRect_, nullptr, isPlaying ? GlassIcon::Pause : GlassIcon::Play,
                                                self->settings_.darkMode, 7.0f * sc, self->pipPlayHovered_ ? 1.0f : 0.0f,
                                                false, isPlaying, sc, true, false, true);
                self->pipGlass_.drawGlassButton(self->pipMaxRect_, L"Expand", GlassIcon::Fullscreen,
                                                self->settings_.darkMode, 7.0f * sc, self->pipMaxHovered_ ? 1.0f : 0.0f,
                                                false, false, sc, false, false, true);
                self->pipGlass_.endDraw();
                BitBlt(dc, 0, 0, r.right, r.bottom, tmp, 0, 0, SRCCOPY);
            }
            if (tmp) {
                if (oldB) SelectObject(tmp, oldB);
                if (bmp) DeleteObject(bmp);
                DeleteDC(tmp);
            }
            EndPaint(hwnd, &ps);
            return 0;
        }
        if (self->settings_.theme == ThemeMode::Skeuomorphic || self->settings_.theme == ThemeMode::Studio) {
            const float sc = static_cast<float>(self->dpi_ > 0 ? self->dpi_ : 96) / 96.0f;
            if (self->pipGlass_.beginDraw(dc, r, sc)) {
                drawStudioSkeuoBackdrop(self->pipGlass_, r, self->settings_.theme, self->settings_.darkMode);
                drawStudioSkeuoPanel(self->pipGlass_, r, self->settings_.theme, self->settings_.darkMode, false);
                const bool isPlaying = self->playback_ && self->playback_->state() == PlaybackState::Playing;
                drawStudioSkeuoButton(self->pipGlass_, self->pipPlayRect_, nullptr, isPlaying ? GlassIcon::Pause : GlassIcon::Play,
                                      self->settings_.theme, self->settings_.darkMode, self->pipPlayHovered_ ? 1.0f : 0.0f,
                                      false, isPlaying, sc, true, false, false);
                drawStudioSkeuoButton(self->pipGlass_, self->pipMaxRect_, L"Expand", GlassIcon::Fullscreen,
                                      self->settings_.theme, self->settings_.darkMode, self->pipMaxHovered_ ? 1.0f : 0.0f,
                                      false, false, sc, false, false, false);
                self->pipGlass_.endDraw();
            }
            EndPaint(hwnd, &ps);
            return 0;
        }
        ScopedRenderTheme themeGuard(self->settings_.theme, self->settings_.darkMode);
        const ThemePalette& pal = getThemePalette(self->settings_.theme, self->settings_.darkMode);
        fillSolidRect(dc, r, pal.border);
        const bool isPlaying = self->playback_ && self->playback_->state() == PlaybackState::Playing;
        drawBrutalButton(dc, self->pipPlayRect_, isPlaying ? L"||" : L">", self->fontSmallMono_,
                         pal.lime, pal.activeText, pal.border, self->dpiScale(2), 0, false, self->pipPlayHovered_);
        drawBrutalButton(dc, self->pipMaxRect_, L"MAX", self->fontSmallMono_,
                         pal.accentDeep, pal.activeText, pal.border, self->dpiScale(2), 0, false, self->pipMaxHovered_);
        EndPaint(hwnd, &ps);
        return 0;
    }
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

void MainWindow::syncPipOverlayWindow() {
    if (!pipOverlayWnd_ || !window_) return;
    if (!pipMode_ || !pipControlsVisible_ || !IsWindowVisible(window_)) {
        if (IsWindowVisible(pipOverlayWnd_)) ShowWindow(pipOverlayWnd_, SW_HIDE);
        lastPipRect_ = {};
        return;
    }
    RECT wr{};
    GetWindowRect(window_, &wr);
    const int pad = dpiScale(8);
    const int barW = dpiScale(106);
    const int barH = dpiScale(30);
    const int x = wr.right - barW - pad;
    const int y = wr.top + pad;
    pipPlayRect_ = {dpiScale(3), dpiScale(3), dpiScale(42), barH - dpiScale(3)};
    pipMaxRect_ = {dpiScale(45), dpiScale(3), barW - dpiScale(3), barH - dpiScale(3)};
    RECT target{x, y, x + barW, y + barH};
    if (!IsWindowVisible(pipOverlayWnd_) || !EqualRect(&target, &lastPipRect_)) {
        lastPipRect_ = target;
        SetWindowPos(pipOverlayWnd_, HWND_TOPMOST, x, y, barW, barH, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
    InvalidateRect(pipOverlayWnd_, nullptr, FALSE);
}

void MainWindow::showPipOverlayControls() {
    if (!pipMode_) return;
    lastPipHoverTick_ = GetTickCount64();
    if (!pipControlsVisible_) {
        pipControlsVisible_ = true;
        syncPipOverlayWindow();
    }
}

void MainWindow::onCursorActivity(POINT screenPt, bool fromChildSurface) {
    const bool moved = (std::abs(screenPt.x - lastMouseScreenPt_.x) > 3 ||
                        std::abs(screenPt.y - lastMouseScreenPt_.y) > 3);
    if (moved || !fullscreenControlsVisible_) {
        lastMouseScreenPt_ = screenPt;
        lastMouseActivityTick_ = GetTickCount64();
    }
    if (fullscreen_ && (moved || !fromChildSurface) && (!fullscreenControlsVisible_ || fsHidingFade_)) {
        fullscreenControlsVisible_ = true;
        fsHidingFade_ = false;
        syncFullscreenOverlayWindow();
        ensureUiAnimTimer();
    }
    if (pipMode_) {
        showPipOverlayControls();
    }
}

LRESULT CALLBACK MainWindow::hoverPreviewProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<MainWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<MainWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (!self) return DefWindowProcW(hwnd, message, wParam, lParam);
    if (message == WM_ERASEBKGND) return 1;
    if (message == WM_MOUSEWHEEL) {
        SendMessageW(self->window_, WM_MOUSEWHEEL, wParam, lParam);
        return 0;
    }
    if (message == WM_PAINT) {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(hwnd, &ps);
        RECT cr{};
        GetClientRect(hwnd, &cr);
        self->ensureHoverBackBuffer(cr.right, cr.bottom);
        if (self->hvMemDc_) {
            if (self->settings_.theme == ThemeMode::LiquidGlass) {
                self->paintGlassHoverPreview(self->hvMemDc_, cr);
            } else if (self->settings_.theme == ThemeMode::Skeuomorphic || self->settings_.theme == ThemeMode::Studio) {
                self->paintStudioSkeuoHoverPreview(self->hvMemDc_, cr);
            } else {
                ScopedRenderTheme themeGuard(self->settings_.theme, self->settings_.darkMode);
                const ThemePalette& pal = getThemePalette(self->settings_.theme, self->settings_.darkMode);
                drawThemeCanvas(self->hvMemDc_, cr, pal);
                self->paintHoverPreviewBox(self->hvMemDc_, cr);
            }
            BitBlt(dc, 0, 0, cr.right, cr.bottom, self->hvMemDc_, 0, 0, SRCCOPY);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

LRESULT CALLBACK MainWindow::fullscreenOverlayProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<MainWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<MainWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (!self) return DefWindowProcW(hwnd, message, wParam, lParam);
    switch (message) {
    case WM_SETCURSOR:
        if (LOWORD(lParam) == HTCLIENT) {
            POINT pt{};
            GetCursorPos(&pt);
            ScreenToClient(hwnd, &pt);
            const HitZone z = self->hitTestZone(pt);
            SetCursor(getThemeCursor(self->settings_.theme, self->settings_.darkMode, self->dpi_,
                                     (z != HitNone) ? ThemeCursorKind::Hand : ThemeCursorKind::Arrow));
            return TRUE;
        }
        break;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(hwnd, &ps);
        RECT cr{};
        GetClientRect(hwnd, &cr);
        if (cr.right > 0 && cr.bottom > 0) {
            self->ensureBackBuffer(cr.right, cr.bottom);
            if (self->memDc_) {
                if (self->settings_.theme == ThemeMode::LiquidGlass) {
                    const float sc = static_cast<float>(self->dpi_ > 0 ? self->dpi_ : 96) / 96.0f;
                    if (self->glass_.beginDraw(self->memDc_, cr, sc)) {
                        self->glass_.clearTransparent();
                        self->paintGlassTimelineAndDeck(self->memDc_, cr, true);
                        self->glass_.endDraw();
                    }
                } else if (self->settings_.theme == ThemeMode::Skeuomorphic || self->settings_.theme == ThemeMode::Studio) {
                    const float sc = static_cast<float>(self->dpi_ > 0 ? self->dpi_ : 96) / 96.0f;
                    if (self->glass_.beginDraw(self->memDc_, cr, sc)) {
                        drawStudioSkeuoBackdrop(self->glass_, cr, self->settings_.theme, self->settings_.darkMode);
                        self->paintStudioSkeuoTimelineAndDeck(self->memDc_, cr, true);
                        self->glass_.endDraw();
                    }
                } else {
                    ScopedRenderTheme themeGuard(self->settings_.theme, self->settings_.darkMode);
                    const ThemePalette& pal = getThemePalette(self->settings_.theme, self->settings_.darkMode);
                    drawThemeCanvas(self->memDc_, cr, pal);
                    self->paintTimelineAndDeck(self->memDc_);
                }
                BitBlt(dc, 0, 0, cr.right, cr.bottom, self->memDc_, 0, 0, SRCCOPY);
            }
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_MOUSEMOVE: {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        POINT scr = pt;
        ClientToScreen(hwnd, &scr);
        self->onCursorActivity(scr, true);
        self->hoverPt_ = pt;
        int param = -1;
        const HitZone z = self->hitTestZone(pt, &param);
        const bool inTimeline = (z == HitTimeline) || self->seekDragging_;
        if (self->seekDragging_ && self->cachedDurationSec_ > 0.0) {
            const int span = (std::max)(1L, self->timelineTrackRect_.right - self->timelineTrackRect_.left);
            const double ratio = std::clamp(static_cast<double>(pt.x - self->timelineTrackRect_.left) / static_cast<double>(span), 0.0, 1.0);
            self->hoverSeconds_ = self->cachedDurationSec_ * ratio;
            self->cachedPositionSec_ = self->hoverSeconds_;
            self->requestHoverPreviewAsync(self->hoverSeconds_);
            self->syncFullscreenOverlayWindow();
        } else if (self->volumeDragging_) {
            const int w = (std::max)(1L, self->volumeBlocksRect_.right - self->volumeBlocksRect_.left);
            const int maxVol = self->settings_.volumeBoost ? 200 : 100;
            const int pct = std::clamp<int>((static_cast<int>(pt.x - self->volumeBlocksRect_.left) * maxVol) / w, 0, maxVol);
            self->setVolumePercent(pct);
            InvalidateRect(hwnd, nullptr, FALSE);
        } else if (inTimeline && self->cachedDurationSec_ > 0.0) {
            const int span = (std::max)(1L, self->timelineTrackRect_.right - self->timelineTrackRect_.left);
            const double ratio = std::clamp(static_cast<double>(pt.x - self->timelineTrackRect_.left) / static_cast<double>(span), 0.0, 1.0);
            self->hoverSeconds_ = self->cachedDurationSec_ * ratio;
            self->mouseInsideTimeline_ = true;
            self->requestHoverPreviewAsync(self->hoverSeconds_);
            self->syncFullscreenOverlayWindow();
        } else if (self->mouseInsideTimeline_ || z != self->hoveredZone_) {
            self->mouseInsideTimeline_ = false;
            self->hoveredZone_ = z;
            self->syncFullscreenOverlayWindow();
        }
        TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
        TrackMouseEvent(&tme);
        return 0;
    }
    case WM_MOUSELEAVE:
        self->mouseInsideTimeline_ = false;
        self->hoveredZone_ = HitNone;
        self->syncFullscreenOverlayWindow();
        return 0;
    case WM_LBUTTONDOWN: {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        int param = -1;
        const HitZone z = self->hitTestZone(pt, &param);
        self->pressedZone_ = z;
        if (z == HitTimeline && self->cachedDurationSec_ > 0.0) {
            self->seekDragging_ = true;
            SetCapture(hwnd);
            const int span = (std::max)(1L, self->timelineTrackRect_.right - self->timelineTrackRect_.left);
            const double ratio = std::clamp(static_cast<double>(pt.x - self->timelineTrackRect_.left) / static_cast<double>(span), 0.0, 1.0);
            self->cachedPositionSec_ = self->cachedDurationSec_ * ratio;
            self->hoverSeconds_ = self->cachedPositionSec_;
            self->hoverPt_ = pt;
        } else if (z == HitVolumeBlocks) {
            self->volumeDragging_ = true;
            SetCapture(hwnd);
            self->setVolumePercent(param);
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_LBUTTONUP: {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        if (self->seekDragging_) {
            ReleaseCapture();
            self->seekDragging_ = false;
            if (self->playback_ && self->cachedDurationSec_ > 0.0) {
                const int span = (std::max)(1L, self->timelineTrackRect_.right - self->timelineTrackRect_.left);
                const double ratio = std::clamp(static_cast<double>(pt.x - self->timelineTrackRect_.left) / static_cast<double>(span), 0.0, 1.0);
                const double sec = self->cachedDurationSec_ * ratio;
                self->cachedPositionSec_ = sec;
                self->playback_->seek(sec);
                self->playback_->showOsdMessage(L"SEEK " + formatDuration(sec));
            }
            self->pressedZone_ = HitNone;
            self->syncFullscreenOverlayWindow();
            return 0;
        }
        if (self->volumeDragging_) {
            ReleaseCapture();
            self->volumeDragging_ = false;
            self->pressedZone_ = HitNone;
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        int param = -1;
        const HitZone z = self->hitTestZone(pt, &param);
        const HitZone downZone = self->pressedZone_;
        self->pressedZone_ = HitNone;
        if (z != HitNone && z == downZone) {
            self->handleZoneClick(z, param, pt);
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_MOUSEWHEEL:
        SendMessageW(self->window_, WM_MOUSEWHEEL, wParam, lParam);
        return 0;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

void MainWindow::syncFullscreenOverlayWindow() {
    if (!fullscreenOverlayWnd_ || !window_) return;
    const bool hasFsFade = (settings_.theme != ThemeMode::NeoBrutal);
    if (!fullscreen_ || !IsWindowVisible(window_) || (!fullscreenControlsVisible_ && (!hasFsFade || !fsHidingFade_))) {
        if (IsWindowVisible(fullscreenOverlayWnd_)) ShowWindow(fullscreenOverlayWnd_, SW_HIDE);
        lastFsOverlayRect_ = {};
        fsHidingFade_ = false;
        syncHoverPreviewWindow();
        return;
    }
    RECT wr{};
    GetWindowRect(window_, &wr);
    const int pad = dpiScale(14);
    const int ovW = (std::max)(dpiScale(600), static_cast<int>(wr.right - wr.left) - pad * 2);
    const int ovH = dpiScale(116);
    const int x = wr.left + pad;
    const int y = wr.bottom - ovH - pad;
    RECT target{x, y, x + ovW, y + ovH};
    if (!IsWindowVisible(fullscreenOverlayWnd_) || !EqualRect(&target, &lastFsOverlayRect_)) {
        lastFsOverlayRect_ = target;
        SetWindowPos(fullscreenOverlayWnd_, HWND_TOPMOST, x, y, ovW, ovH, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
    if (hasFsFade) {
        const BYTE a = static_cast<BYTE>(std::clamp<int>(static_cast<int>(std::lround(fsOverlayAlpha_ * 255.0)), 0, 255));
        SetLayeredWindowAttributes(fullscreenOverlayWnd_, 0, a, LWA_ALPHA);
    }
    InvalidateRect(fullscreenOverlayWnd_, nullptr, FALSE);
    syncHoverPreviewWindow();
}

void MainWindow::syncHoverPreviewWindow() {
    if (!hoverPreviewWnd_ || !window_) return;
    const bool wantVisible = !pipMode_ && !activeResizeDrag_ && !drawerResizing_ &&
        (!fullscreen_ || fullscreenControlsVisible_) &&
        IsWindowVisible(window_) &&
        (mouseInsideTimeline_ || seekDragging_) &&
        cachedDurationSec_ > 0.0 && hoverSeconds_ >= 0.0;

    if (!wantVisible) {
        if (IsWindowVisible(hoverPreviewWnd_)) ShowWindow(hoverPreviewWnd_, SW_HIDE);
        lastHoverRect_ = {};
        hoverRevealAnim_ = 0.0;
        return;
    }

    const int prevW = dpiScale(196);
    const int prevH = dpiScale(132);
    const double ease = 1.0 - (1.0 - hoverRevealAnim_) * (1.0 - hoverRevealAnim_) * (1.0 - hoverRevealAnim_);
    const int slideY = static_cast<int>(std::lround(dpiScale(6) * (1.0 - ease)));

    int px = 0, py = 0;
    if (fullscreen_ && fullscreenOverlayWnd_) {
        RECT wr{};
        GetWindowRect(fullscreenOverlayWnd_, &wr);
        const int ovW = wr.right - wr.left;
        px = std::clamp<int>(wr.left + static_cast<int>(hoverPt_.x) - prevW / 2, wr.left, (std::max)(static_cast<int>(wr.left), static_cast<int>(wr.left) + ovW - prevW));
        py = wr.top - prevH - dpiScale(6) + slideY;
    } else {
        POINT tl{timelineCardRect_.left, timelineCardRect_.top};
        POINT tr{timelineCardRect_.right, timelineCardRect_.top};
        ClientToScreen(window_, &tl);
        ClientToScreen(window_, &tr);
        POINT hp{hoverPt_.x, timelineCardRect_.top};
        ClientToScreen(window_, &hp);
        px = std::clamp<int>(hp.x - prevW / 2, tl.x, (std::max)(static_cast<int>(tl.x), static_cast<int>(tr.x) - prevW));
        py = tl.y - prevH - dpiScale(8) + slideY;
    }

    RECT target{px, py, px + prevW, py + prevH};
    if (!IsWindowVisible(hoverPreviewWnd_) || !EqualRect(&target, &lastHoverRect_)) {
        lastHoverRect_ = target;
        SetWindowPos(hoverPreviewWnd_, HWND_TOPMOST, px, py, prevW, prevH, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
    InvalidateRect(hoverPreviewWnd_, nullptr, FALSE);
}

int MainWindow::drawerMaxRows() const {
    const int rowH = dpiScale(52);
    const int rowGap = dpiScale(6);
    const int h = drawerListRect_.bottom - drawerListRect_.top;
    return std::max<int>(1, h / (rowH + rowGap));
}

void MainWindow::ensureUiAnimTimer() {
    if (!window_ || uiAnimTimerActive_) return;
    SetTimer(window_, TimerUiAnim, 16, nullptr);
    uiAnimTimerActive_ = true;
}

void MainWindow::stepUiAnimations() {
    bool keepAlive = false;
    bool needMainRepaint = false;
    bool needVinylRepaint = false;
    bool needHoverUpdate = false;

    // 1. Resolving / Loading / Buffering titlebar sweep
    const PlaybackState st = playback_ ? playback_->state() : PlaybackState::Idle;
    const bool loadingActive = (st == PlaybackState::Loading || st == PlaybackState::Buffering ||
                                statusText_ == L"Resolving URL...");
    if (loadingActive) {
        loadingSweepStep_ = (loadingSweepStep_ + 1) % 60;
        needMainRepaint = true;
        keepAlive = true;
    }

    // 2. Smooth Audio Stage platter rotation inertia, tonearm sweep, and reactive bars
    if (!currentHasVideo_ && st != PlaybackState::Idle) {
        const bool isPlaying = (st == PlaybackState::Playing);
        const double targetSpin = isPlaying ? 0.028 : 0.0;
        const double targetArm = isPlaying ? 1.0 : 0.0;
        vinylSpinSpeed_ += (targetSpin - vinylSpinSpeed_) * (isPlaying ? 0.14 : 0.10);
        tonearmBlend_ += (targetArm - tonearmBlend_) * 0.20;
        if (std::abs(targetSpin - vinylSpinSpeed_) < 0.0004) vinylSpinSpeed_ = targetSpin;
        if (std::abs(targetArm - tonearmBlend_) < 0.005) tonearmBlend_ = targetArm;

        if (vinylSpinSpeed_ > 0.0002 || std::abs(targetArm - tonearmBlend_) > 0.001) {
            vinylAngleRad_ += vinylSpinSpeed_;
            if (vinylAngleRad_ > 6.283185307179586) vinylAngleRad_ -= 6.283185307179586;
            needVinylRepaint = true;
            keepAlive = true;
        }
    }

    // 3. Gliding timeline progress after seeks/jumps
    if (seekDragging_) {
        visualPositionSec_ = cachedPositionSec_;
    } else if (cachedDurationSec_ > 0.0 && std::abs(cachedPositionSec_ - visualPositionSec_) > 0.02) {
        const double diff = cachedPositionSec_ - visualPositionSec_;
        if (std::abs(diff) > 2.5) {
            visualPositionSec_ += diff * 0.35;
            needMainRepaint = true;
            keepAlive = true;
        } else {
            visualPositionSec_ = cachedPositionSec_;
        }
    }

    // 4. Timeline track hover thicken animation
    const double targetTlHover = (mouseInsideTimeline_ || seekDragging_) ? 1.0 : 0.0;
    if (std::abs(targetTlHover - timelineHoverAnim_) > 0.01) {
        timelineHoverAnim_ += (targetTlHover - timelineHoverAnim_) * 0.28;
        if (std::abs(targetTlHover - timelineHoverAnim_) < 0.02) timelineHoverAnim_ = targetTlHover;
        needMainRepaint = true;
        keepAlive = true;
    }

    // 5. Hover preview slide-up pop-in
    if ((mouseInsideTimeline_ || seekDragging_) && cachedDurationSec_ > 0.0 && hoverSeconds_ >= 0.0) {
        if (hoverRevealAnim_ < 0.99) {
            hoverRevealAnim_ = (std::min)(1.0, hoverRevealAnim_ + 0.18);
            needHoverUpdate = true;
            keepAlive = true;
        }
    }

    // 6. Smooth interactive glass hover bloom (~160ms)
    if (hoveredZone_ != prevAnimHoverZone_) {
        prevAnimHoverZone_ = hoveredZone_;
        hoverZoneBlend_ = (hoveredZone_ == HitNone) ? 0.0 : 0.15;
    }
    const double targetHover = (hoveredZone_ != HitNone) ? 1.0 : 0.0;
    if (std::abs(targetHover - hoverZoneBlend_) > 0.02) {
        hoverZoneBlend_ += (targetHover - hoverZoneBlend_) * 0.34;
        if (std::abs(targetHover - hoverZoneBlend_) < 0.03) hoverZoneBlend_ = targetHover;
        needMainRepaint = true;
        keepAlive = true;
    }

    // 7. Smooth fullscreen floating dock fade-in/out under modern themes
    if (settings_.theme != ThemeMode::NeoBrutal && fullscreen_) {
        const double targetFsAlpha = (fullscreenControlsVisible_ && !fsHidingFade_) ? 1.0 : 0.0;
        if (std::abs(targetFsAlpha - fsOverlayAlpha_) > 0.02) {
            fsOverlayAlpha_ += (fullscreenControlsVisible_ && !fsHidingFade_) ? 0.12 : -0.09;
            fsOverlayAlpha_ = std::clamp(fsOverlayAlpha_, 0.0, 1.0);
            if (fsHidingFade_ && fsOverlayAlpha_ <= 0.02) {
                fsHidingFade_ = false;
                fsOverlayAlpha_ = 0.0;
            }
            syncFullscreenOverlayWindow();
            keepAlive = true;
        }
    } else {
        fsOverlayAlpha_ = 1.0;
        fsHidingFade_ = false;
    }

    if (needVinylRepaint && vinylSurface_ && IsWindowVisible(vinylSurface_)) {
        InvalidateRect(vinylSurface_, nullptr, FALSE);
    }
    if (needHoverUpdate) {
        syncHoverPreviewWindow();
    }
    if (needMainRepaint) {
        requestUiRepaint();
    }
    if (!keepAlive && uiAnimTimerActive_) {
        KillTimer(window_, TimerUiAnim);
        uiAnimTimerActive_ = false;
    }
}

bool MainWindow::create() {
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = windowProc;
    wc.hInstance = instance_;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(instance_, MAKEINTRESOURCEW(101));
    if (!wc.hIcon) wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wc.hIconSm = wc.hIcon;
    wc.hbrBackground = nullptr;  // Custom double-buffered paint prevents flicker
    wc.style = CS_DBLCLKS;
    wc.lpszClassName = PlayerClass;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;

    INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_BAR_CLASSES | ICC_PROGRESS_CLASS};
    InitCommonControlsEx(&controls);

    // WS_OVERLAPPEDWINDOW + WS_CLIPCHILDREN keeps native resize/snap/minimize while letting WM_NCCALCSIZE draw the neo-brutalist top bar
    window_ = CreateWindowExW(
        0, PlayerClass, L"AURORA",
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
        CW_USEDEFAULT, CW_USEDEFAULT, settings_.width, settings_.height,
        nullptr, nullptr, instance_, this);
    if (!window_) return false;

    WNDCLASSEXW pipWc{sizeof(pipWc)};
    pipWc.lpfnWndProc = pipOverlayProc;
    pipWc.hInstance = instance_;
    pipWc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    pipWc.hbrBackground = nullptr;
    pipWc.lpszClassName = PipOverlayClass;
    RegisterClassExW(&pipWc);
    pipOverlayWnd_ = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        PipOverlayClass, L"", WS_POPUP,
        0, 0, 120, 32, window_, nullptr, instance_, this);

    WNDCLASSEXW fsWc{sizeof(fsWc)};
    fsWc.lpfnWndProc = fullscreenOverlayProc;
    fsWc.hInstance = instance_;
    fsWc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    fsWc.hbrBackground = nullptr;
    fsWc.lpszClassName = FsOverlayClass;
    RegisterClassExW(&fsWc);
    fullscreenOverlayWnd_ = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        FsOverlayClass, L"", WS_POPUP,
        0, 0, 800, 120, window_, nullptr, instance_, this);

    WNDCLASSEXW hvWc{sizeof(hvWc)};
    hvWc.lpfnWndProc = hoverPreviewProc;
    hvWc.hInstance = instance_;
    hvWc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    hvWc.hbrBackground = nullptr;
    hvWc.lpszClassName = HoverPreviewClass;
    RegisterClassExW(&hvWc);
    hoverPreviewWnd_ = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        HoverPreviewClass, L"", WS_POPUP,
        0, 0, 196, 132, window_, nullptr, instance_, this);

    dpi_ = GetDpiForWindow(window_);
    if (dpi_ == 0) dpi_ = 96;
    updateFonts();

    // Dedicated GDI spinning vinyl child HWND (isolated from D3D11 DXGI FLIP_DISCARD swapchain composition)
    WNDCLASSEXW vinWc{sizeof(vinWc)};
    vinWc.lpfnWndProc = vinylWindowProc;
    vinWc.hInstance = instance_;
    vinWc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    vinWc.hbrBackground = nullptr;
    vinWc.style = CS_DBLCLKS;
    vinWc.lpszClassName = VinylSurfaceClass;
    RegisterClassExW(&vinWc);
    vinylSurface_ = CreateWindowExW(
        0, VinylSurfaceClass, L"",
        WS_CHILD | WS_CLIPSIBLINGS,
        0, 0, 1, 1, window_, nullptr, instance_, this);

    // Only ONE visible video HWND: the pitch-black D3D11 video stage
    surface_ = CreateWindowExW(
        0, L"STATIC", L"",
        WS_CHILD | WS_VISIBLE | SS_NOTIFY | WS_CLIPSIBLINGS,
        0, 0, 1, 1, window_, nullptr, instance_, nullptr);

    // Hidden zero-cost text bridges for automated test harness inspection (IDs 2006, 2007)
    statusBridge_ = CreateWindowExW(0, L"STATIC", L"READY", WS_CHILD, 0, 0, 0, 0,
                                    window_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ControlFooter)), instance_, nullptr);
    timeBridge_ = CreateWindowExW(0, L"STATIC", L"00:00 / 00:00", WS_CHILD, 0, 0, 0, 0,
                                  window_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ControlTime)), instance_, nullptr);

    if (!surface_ || !statusBridge_ || !timeBridge_) return false;

    SetWindowSubclass(surface_, videoWindowProc, 1, reinterpret_cast<DWORD_PTR>(this));
    SetTimer(window_, TimerPlayback, 60, nullptr);

    const auto dbRes = database_.open();
    if (!dbRes.succeeded()) {
        Logger::warn(L"SQLite library open failed: " + dbRes.error.formatFull());
    }

    playback_ = std::make_unique<PlaybackController>(std::make_unique<MpvPlaybackEngine>());
    const PlaybackResult engineResult = playback_->initialize(surface_, window_);
    if (!engineResult.succeeded()) {
        Logger::error(L"Playback engine initialization failed: " + engineResult.error.formatFull());
        MessageBoxW(window_, engineResult.error.formatFull().c_str(), L"Playback initialization failed", MB_OK | MB_ICONERROR);
        return false;
    }

    applySavedAudioSubtitlePrefs();
    playback_->setVolume(muted_ ? 0.0 : static_cast<double>(settings_.volume) / 100.0);
    DragAcceptFiles(window_, TRUE);
    updateTrayIcon();
    syncGlassWindowChrome();
    recomputeLayout();
    SetWindowPos(window_, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
    return true;
}

void MainWindow::setStatusText(const std::wstring& text) {
    if (statusText_ == text) return;
    statusText_ = text;
    if (statusBridge_) SetWindowTextW(statusBridge_, text.c_str());
    requestUiRepaint();
}

void MainWindow::setTimeText(const std::wstring& text) {
    if (timeText_ == text) return;
    timeText_ = text;
    if (timeBridge_) SetWindowTextW(timeBridge_, text.c_str());
}

void MainWindow::updateStageVisibility() {
    if (!surface_ || !vinylSurface_) return;
    const bool showVinyl = playback_ && playback_->state() != PlaybackState::Idle && !currentHasVideo_;
    if (showVinyl) {
        if (IsWindowVisible(surface_)) ShowWindow(surface_, SW_HIDE);
        if (!IsWindowVisible(vinylSurface_)) ShowWindow(vinylSurface_, SW_SHOWNA);
        InvalidateRect(vinylSurface_, nullptr, FALSE);
    } else {
        if (IsWindowVisible(vinylSurface_)) ShowWindow(vinylSurface_, SW_HIDE);
        if (!IsWindowVisible(surface_)) ShowWindow(surface_, SW_SHOWNA);
    }
}

LRESULT CALLBACK MainWindow::vinylWindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<MainWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<MainWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (!self) return DefWindowProcW(hwnd, message, wParam, lParam);
    if (message == WM_ERASEBKGND) return 1;
    if (message == WM_PAINT) {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(hwnd, &ps);
        RECT rc{};
        GetClientRect(hwnd, &rc);
        self->paintVinylDeck(dc, rc.right, rc.bottom);
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (message == WM_NCHITTEST && self->pipMode_) {
        POINT spt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        RECT wr{};
        GetWindowRect(self->window_, &wr);
        const int edge = self->dpiScale(8);
        if (spt.x < wr.left + edge || spt.x >= wr.right - edge ||
            spt.y < wr.top + edge || spt.y >= wr.bottom - edge) {
            return HTTRANSPARENT;
        }
    }
    if (message == WM_SETCURSOR && LOWORD(lParam) == HTCLIENT) {
        if (self->fullscreen_ && !self->fullscreenControlsVisible_ &&
            self->playback_ && self->playback_->state() == PlaybackState::Playing) {
            SetCursor(nullptr);
            return TRUE;
        }
        SetCursor(getThemeCursor(self->settings_.theme, self->settings_.darkMode, self->dpi_,
                                 self->pipMode_ ? ThemeCursorKind::Hand : ThemeCursorKind::Arrow));
        return TRUE;
    }
    if (message == WM_MOUSEMOVE) {
        POINT spt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        ClientToScreen(hwnd, &spt);
        self->onCursorActivity(spt, true);
        return 0;
    }
    if (message == WM_LBUTTONDOWN && self->pipMode_) {
        POINT spt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        ClientToScreen(hwnd, &spt);
        self->onCursorActivity(spt, true);
        if (DragDetect(hwnd, spt)) {
            ReleaseCapture();
            SendMessageW(self->window_, WM_NCLBUTTONDOWN, HTCAPTION, 0);
            return 0;
        }
    }
    if (message == WM_LBUTTONDBLCLK) {
        if (self->pipMode_) {
            self->togglePipMode();
            if (!IsZoomed(self->window_)) ShowWindow(self->window_, SW_MAXIMIZE);
        } else {
            self->toggleFullscreen();
        }
        return 0;
    }
    if (message == WM_MBUTTONDOWN) {
        self->togglePlayback();
        return 0;
    }
    if (message == WM_RBUTTONUP) {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        ClientToScreen(hwnd, &pt);
        self->showVideoContextMenu(pt);
        return 0;
    }
    if (message == WM_MOUSEWHEEL) {
        SendMessageW(self->window_, WM_MOUSEWHEEL, wParam, lParam);
        return 0;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

void MainWindow::requestUiRepaint() {
    if (window_) InvalidateRect(window_, nullptr, FALSE);
    if (fullscreen_ && fullscreenOverlayWnd_ && fullscreenControlsVisible_) {
        InvalidateRect(fullscreenOverlayWnd_, nullptr, FALSE);
    }
}

void MainWindow::recomputeLayout() {
    if (!window_ || !surface_) return;
    RECT r{};
    GetClientRect(window_, &r);
    const int w = r.right;
    const int h = r.bottom;
    if (w <= 0 || h <= 0) return;

    auto resetAllRects = [&]() {
        titleBarRect_ = brandBtnRect_ = tbFileRect_ = tbPlayRect_ = tbAudioRect_ = {};
        tbSubsRect_ = tbVideoRect_ = tbToolsRect_ = tbThemesRect_ = tbDarkModeRect_ = tbSidebarRect_ = openBtnRect_ = {};
        titleTextRect_ = minBtnRect_ = theaterBtnRect_ = closeBtnRect_ = {};
        timelineCardRect_ = timelineTrackRect_ = timecodeRect_ = {};
        controlDeckRect_ = back10Rect_ = playPauseRect_ = fwd10Rect_ = nextBtnRect_ = {};
        abRepeatRect_ = shuffleRect_ = repeatRect_ = muteBtnRect_ = volumeBlocksRect_ = boostBtnRect_ = {};
        subsBtnRect_ = speedBtnRect_ = snapBtnRect_ = pipBtnRect_ = fullBtnRect_ = drawerBtnRect_ = {};
        drawerSplitterRect_ = drawerRect_ = tabQueueRect_ = tabChaptersRect_ = tabLibraryRect_ = {};
        drawerOpenFileRect_ = drawerOpenUrlRect_ = drawerScanRect_ = drawerListRect_ = {};
    };

    auto layoutTimelineAndDeck = [&](int left, int right, int deckBottom, int shadowPad) {
        const bool isGlassDeck = (settings_.theme == ThemeMode::LiquidGlass);
        const bool isSkeuoDeck = (settings_.theme == ThemeMode::Skeuomorphic);
        const bool isStudioDeck = (settings_.theme == ThemeMode::Studio);
        const bool isModernDeck = isGlassDeck || isSkeuoDeck || isStudioDeck;
        const int deckH = dpiScale(isStudioDeck ? 50 : 54);
        const int timelineH = dpiScale(isStudioDeck ? 38 : 44);
        controlDeckRect_ = {left, deckBottom - deckH, right, deckBottom};
        const int ch = dpiScale(isStudioDeck ? 36 : 40);
        const int cy = controlDeckRect_.top + (deckH - ch) / 2;
        const int innerPad = isModernDeck ? dpiScale(10) : 0;
        const int deckWUnscaled = (dpi_ > 0) ? MulDiv(right - left, 96, static_cast<int>(dpi_)) : (right - left);
        const bool showSecondaryModes = (deckWUnscaled >= 880);
        const bool showSnapBtn = (deckWUnscaled >= 730);
        const bool compactDeck = (deckWUnscaled < 780);
        const int gap = compactDeck ? dpiScale(3) : ((deckWUnscaled < 940) ? dpiScale(4) : dpiScale(6));

        int cx = controlDeckRect_.left + innerPad;
        auto placeLeftBtn = [&](RECT& rc, int bw) {
            if (bw <= 0) { rc = {}; return; }
            rc = {cx, cy, cx + dpiScale(bw), cy + ch};
            cx += dpiScale(bw) + gap;
        };
        placeLeftBtn(back10Rect_, compactDeck ? 42 : 46);
        placeLeftBtn(playPauseRect_, compactDeck ? 60 : 70);
        placeLeftBtn(fwd10Rect_, compactDeck ? 42 : 46);
        placeLeftBtn(nextBtnRect_, compactDeck ? 42 : 48);
        placeLeftBtn(abRepeatRect_, showSecondaryModes ? 44 : 0);
        placeLeftBtn(shuffleRect_, showSecondaryModes ? 46 : 0);
        placeLeftBtn(repeatRect_, showSecondaryModes ? 46 : 0);
        placeLeftBtn(muteBtnRect_, isModernDeck ? 36 : (compactDeck ? 50 : 62));

        int rx = right - innerPad;
        auto placeRightBtn = [&](RECT& rc, int bw) {
            if (bw <= 0) { rc = {}; return; }
            rc = {rx - dpiScale(bw), cy, rx, cy + ch};
            rx -= dpiScale(bw) + gap;
        };
        placeRightBtn(drawerBtnRect_, fullscreen_ ? 0 : (compactDeck ? 46 : 52));
        placeRightBtn(fullBtnRect_, compactDeck ? 44 : 48);
        placeRightBtn(pipBtnRect_, compactDeck ? 36 : 40);
        placeRightBtn(snapBtnRect_, showSnapBtn ? 46 : 0);
        placeRightBtn(speedBtnRect_, compactDeck ? 46 : 54);
        placeRightBtn(subsBtnRect_, compactDeck ? 44 : 46);

        const int boostW = dpiScale(isModernDeck ? 40 : (compactDeck ? 48 : 56));
        const int availVol = rx - cx - boostW - gap * 2;
        if (availVol >= dpiScale(36)) {
            const int maxVolW = isSkeuoDeck ? 116 : (isStudioDeck ? 96 : 116);
            const int volW = (std::min)(availVol, dpiScale(maxVolW));
            const int volVPad = isSkeuoDeck ? dpiScale(1) : dpiScale(5);
            volumeBlocksRect_ = {cx, cy + volVPad, cx + volW, cy + ch - volVPad};
            boostBtnRect_ = {volumeBlocksRect_.right + gap, cy, volumeBlocksRect_.right + gap + boostW, cy + ch};
        } else {
            volumeBlocksRect_ = {};
            const int bx = (std::max)(cx, rx - boostW);
            boostBtnRect_ = (bx + boostW <= rx) ? RECT{bx, cy, bx + boostW, cy + ch} : RECT{};
        }

        const int tlBottom = controlDeckRect_.top - dpiScale(isStudioDeck ? 4 : 8) - shadowPad / 2;
        timelineCardRect_ = {left, tlBottom - timelineH, right, tlBottom};
        const int tcW = dpiScale(172);
        timecodeRect_ = {timelineCardRect_.right - dpiScale(8) - tcW, timelineCardRect_.top + dpiScale(6),
                         timelineCardRect_.right - dpiScale(8), timelineCardRect_.bottom - dpiScale(6)};
        timelineTrackRect_ = {timelineCardRect_.left + dpiScale(10), timelineCardRect_.top + dpiScale(10),
                              timecodeRect_.left - dpiScale(10), timelineCardRect_.bottom - dpiScale(10)};
    };

    if (pipMode_) {
        resetAllRects();
        syncFullscreenOverlayWindow();
        const int pad = dpiScale(4);
        videoFrameRect_ = {0, 0, w, h};
        videoStageRect_ = {pad, pad, std::max<int>(pad + 1, w - pad), std::max<int>(pad + 1, h - pad)};
        SetWindowPos(surface_, nullptr, videoStageRect_.left, videoStageRect_.top,
                     videoStageRect_.right - videoStageRect_.left,
                     videoStageRect_.bottom - videoStageRect_.top,
                     SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW);
        if (vinylSurface_) {
            SetWindowPos(vinylSurface_, nullptr, videoStageRect_.left, videoStageRect_.top,
                         videoStageRect_.right - videoStageRect_.left,
                         videoStageRect_.bottom - videoStageRect_.top,
                         SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW);
        }
        syncPipOverlayWindow();
        return;
    }

    syncPipOverlayWindow();

    if (fullscreen_) {
        resetAllRects();
        // Always keep video full-screen so controls overlay cleanly without altering video aspect ratio
        videoFrameRect_ = {0, 0, w, h};
        videoStageRect_ = {0, 0, w, h};
        SetWindowPos(surface_, nullptr, 0, 0, w, h, SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW);
        if (vinylSurface_) SetWindowPos(vinylSurface_, nullptr, 0, 0, w, h, SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW);

        const int pad = dpiScale(14);
        const int ovW = std::max<int>(dpiScale(600), w - pad * 2);
        const int ovH = dpiScale(116);
        layoutTimelineAndDeck(dpiScale(8), ovW - dpiScale(10), ovH - dpiScale(6), dpiScale(4));
        syncFullscreenOverlayWindow();
        return;
    }

    syncFullscreenOverlayWindow();

    const ThemePalette& curPal = getThemePalette(settings_.theme, settings_.darkMode);
    const bool isGlass = (settings_.theme == ThemeMode::LiquidGlass);
    const bool isSkeuo = (settings_.theme == ThemeMode::Skeuomorphic);
    const bool isStudio = (settings_.theme == ThemeMode::Studio);
    const bool isModern = isGlass || isSkeuo || isStudio;
    const int outer = theaterMode_ ? dpiScale(4) : dpiScale(isStudio ? 8 : (isSkeuo ? 10 : 12));
    const int border = isModern ? dpiScale(1) : dpiScale(curPal.borderWidth);
    const int shadow = isModern ? (isGlass ? dpiScale(8) : 0)
        : (theaterMode_ ? (std::min)(dpiScale(2), dpiScale(curPal.shadowSize)) : dpiScale(curPal.shadowSize));

    // 1. Top OS Window Bar + Custom Menu Toolbar
    const int titleH = isStudio ? dpiScale(38) : (isModern ? dpiScale(42) : dpiScale(44));
    titleBarRect_ = isGlass
        ? RECT{outer, dpiScale(8), std::max<int>(outer + dpiScale(100), w - outer), dpiScale(8) + titleH}
        : RECT{0, 0, w, titleH};
    const int ty = isGlass ? (titleBarRect_.top + dpiScale(6)) : dpiScale(isStudio ? 4 : 6);
    const int th = dpiScale(30);
    int tx = isGlass ? (titleBarRect_.left + dpiScale(8)) : outer;
    auto placeTopBtn = [&](RECT& rc, int bw, int gapPx = 4) {
        rc = {tx, ty, tx + dpiScale(bw), ty + th};
        tx += dpiScale(bw) + dpiScale(gapPx);
    };
    if (isModern) {
        placeTopBtn(brandBtnRect_, 32, 6);
        placeTopBtn(tbFileRect_, 40, 2);
        placeTopBtn(tbPlayRect_, 42, 2);
        placeTopBtn(tbAudioRect_, 48, 2);
        placeTopBtn(tbSubsRect_, 44, 2);
        placeTopBtn(tbVideoRect_, 46, 2);
        placeTopBtn(tbToolsRect_, 46, 2);
        placeTopBtn(tbThemesRect_, 56, 6);
        placeTopBtn(tbDarkModeRect_, 32, 4);
        placeTopBtn(tbSidebarRect_, 32, 4);
        placeTopBtn(openBtnRect_, 58, 12);
    } else {
        placeTopBtn(brandBtnRect_, 72, 6);
        placeTopBtn(tbFileRect_, 44);
        placeTopBtn(tbPlayRect_, 46);
        placeTopBtn(tbAudioRect_, 52);
        placeTopBtn(tbSubsRect_, 48);
        placeTopBtn(tbVideoRect_, 50);
        placeTopBtn(tbToolsRect_, 52);
        placeTopBtn(tbThemesRect_, 56);
        placeTopBtn(tbDarkModeRect_, 48);
        placeTopBtn(tbSidebarRect_, 66, 6);
        placeTopBtn(openBtnRect_, 52, 8);
    }

    const int winBtnW = isModern ? dpiScale(30) : dpiScale(34);
    const int rightEdge = isGlass ? (titleBarRect_.right - dpiScale(8)) : (w - outer);
    closeBtnRect_ = {rightEdge - winBtnW, ty, rightEdge, ty + th};
    theaterBtnRect_ = {closeBtnRect_.left - dpiScale(6) - winBtnW, ty, closeBtnRect_.left - dpiScale(6), ty + th};
    minBtnRect_ = {theaterBtnRect_.left - dpiScale(6) - winBtnW, ty, theaterBtnRect_.left - dpiScale(6), ty + th};

    const int titleLeft = tx;
    const int titleRight = static_cast<int>(minBtnRect_.left) - dpiScale(10);
    if (titleRight > titleLeft + dpiScale(60)) {
        titleTextRect_ = {titleLeft, ty, titleRight, ty + th};
    } else {
        titleTextRect_ = {};
    }

    // 5. Collapsible & Resizable Right-Hand Drawer
    const bool showDrawer = drawerVisible_ && !theaterMode_ && w >= dpiScale(880);
    const int maxDrawerScaled = std::max<int>(dpiScale(210), w - outer * 2 - dpiScale(440));
    const int drawerW = showDrawer ? std::clamp<int>(dpiScale(drawerWidthPx_), dpiScale(210), std::min<int>(dpiScale(560), maxDrawerScaled)) : 0;
    const int drawerGap = showDrawer ? (isStudio ? dpiScale(8) : (isModern ? dpiScale(10) : dpiScale(14))) : 0;
    const int mainTop = isGlass ? (titleBarRect_.bottom + dpiScale(10)) : (titleH + outer);
    const int mainBottom = h - outer;
    const int glassPanelShadow = isModern ? 0 : shadow;

    if (showDrawer) {
        drawerRect_ = {w - outer - drawerW - glassPanelShadow, mainTop, w - outer - glassPanelShadow, mainBottom - glassPanelShadow};
        drawerSplitterRect_ = {drawerRect_.left - dpiScale(12), mainTop, drawerRect_.left, mainBottom - glassPanelShadow};
        const int dx = drawerRect_.left + dpiScale(10);
        const int dw = (drawerRect_.right - drawerRect_.left) - dpiScale(20);
        const int tabW = (dw - dpiScale(8)) / 3;
        const int tabY = drawerRect_.top + dpiScale(10);
        const int tabH = dpiScale(28);
        tabQueueRect_ = {dx, tabY, dx + tabW, tabY + tabH};
        tabChaptersRect_ = {tabQueueRect_.right + dpiScale(4), tabY, tabQueueRect_.right + dpiScale(4) + tabW, tabY + tabH};
        tabLibraryRect_ = {tabChaptersRect_.right + dpiScale(4), tabY, dx + dw, tabY + tabH};

        const int actY = tabY + tabH + dpiScale(8);
        const int actH = dpiScale(26);
        const int actW = (dw - dpiScale(8)) / 3;
        drawerOpenFileRect_ = {dx, actY, dx + actW, actY + actH};
        drawerOpenUrlRect_ = {drawerOpenFileRect_.right + dpiScale(4), actY, drawerOpenFileRect_.right + dpiScale(4) + actW, actY + actH};
        drawerScanRect_ = {drawerOpenUrlRect_.right + dpiScale(4), actY, dx + dw, actY + actH};

        drawerListRect_ = {dx, actY + actH + dpiScale(8), dx + dw, drawerRect_.bottom - dpiScale(10)};
    } else {
        drawerSplitterRect_ = drawerRect_ = tabQueueRect_ = tabChaptersRect_ = tabLibraryRect_ = {};
        drawerOpenFileRect_ = drawerOpenUrlRect_ = drawerScanRect_ = drawerListRect_ = {};
    }

    const int leftAreaRight = w - outer - drawerW - drawerGap - glassPanelShadow;

    // 4. Bottom Control Deck & Timeline
    layoutTimelineAndDeck(outer, leftAreaRight, mainBottom, glassPanelShadow);
    if (isModern) {
        // Unified modern playback dock / console bay insets timeline/deck buttons cleanly inside
        timelineCardRect_ = {outer, timelineCardRect_.top - dpiScale(4), leftAreaRight, timelineCardRect_.bottom};
        timelineTrackRect_.left += dpiScale(4);
        timecodeRect_.right -= dpiScale(4);
        timelineTrackRect_.right = timecodeRect_.left - dpiScale(10);
    }

    // 2. Main Video Viewport
    const int vpBottom = timelineCardRect_.top - dpiScale(isStudio ? 8 : 12);
    videoFrameRect_ = {outer, mainTop, leftAreaRight, std::max<int>(mainTop + dpiScale(120), vpBottom)};
    videoStageRect_ = {
        videoFrameRect_.left + border,
        videoFrameRect_.top + border,
        std::max<int>(static_cast<int>(videoFrameRect_.left) + border + 1, static_cast<int>(videoFrameRect_.right) - border),
        std::max<int>(static_cast<int>(videoFrameRect_.top) + border + 1, static_cast<int>(videoFrameRect_.bottom) - border)
    };

    SetWindowPos(surface_, nullptr, videoStageRect_.left, videoStageRect_.top,
                 videoStageRect_.right - videoStageRect_.left,
                 videoStageRect_.bottom - videoStageRect_.top,
                 SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW);
    if (vinylSurface_) {
        SetWindowPos(vinylSurface_, nullptr, videoStageRect_.left, videoStageRect_.top,
                     videoStageRect_.right - videoStageRect_.left,
                     videoStageRect_.bottom - videoStageRect_.top,
                     SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW);
    }
    const int rgnRad = (isGlass && !fullscreen_ && !pipMode_) ? dpiScale(11) : 0;
    setGlassRoundedRegion(surface_, isGlass && !fullscreen_ && !pipMode_, rgnRad);
    setGlassRoundedRegion(vinylSurface_, isGlass && !fullscreen_ && !pipMode_, rgnRad);
}

void MainWindow::paintAll(HDC targetDc, int width, int height) {
    if (width <= 0 || height <= 0) return;
    ensureBackBuffer(width, height);
    if (!memDc_) return;

    if (settings_.theme == ThemeMode::LiquidGlass) {
        paintGlassMainWindow(targetDc, width, height);
        return;
    }
    if (settings_.theme == ThemeMode::Skeuomorphic || settings_.theme == ThemeMode::Studio) {
        paintStudioSkeuoMainWindow(targetDc, width, height);
        return;
    }

    ScopedRenderTheme themeGuard(settings_.theme, settings_.darkMode);
    const ThemePalette& pal = getThemePalette(settings_.theme, settings_.darkMode);
    const int border = dpiScale(pal.borderWidth);
    const int shadow = dpiScale(pal.shadowSize);

    // 1. Canvas background (pure black in fullscreen so no bright strips appear)
    if (fullscreen_) fillSolidRect(memDc_, {0, 0, width, height}, RGB(0, 0, 0));
    else drawThemeCanvas(memDc_, {0, 0, width, height}, pal, activeResizeDrag_);

    if (pipMode_) {
        drawBrutalBox(memDc_, videoFrameRect_, pal.surface, pal.border, border, pal.shadow, 0);
        BitBlt(targetDc, 0, 0, width, height, memDc_, 0, 0, SRCCOPY);
        return;
    }

    if (fullscreen_) {
        BitBlt(targetDc, 0, 0, width, height, memDc_, 0, 0, SRCCOPY);
        return;
    }

    // 2. Top OS Window Bar + Custom Menu Toolbar
    if (pal.style == ThemeSurfaceStyle::LiquidGlass) {
        drawTranslucentPane(memDc_, titleBarRect_, pal.sidebar, settings_.darkMode ? 142 : 152, pal.border, 0, pal.shadow, 0);
    } else {
        fillSolidRect(memDc_, titleBarRect_, pal.sidebar);
    }
    fillSolidRect(memDc_, {0, titleBarRect_.bottom - border, width, titleBarRect_.bottom}, pal.border);

    drawBrutalButton(memDc_, brandBtnRect_, L"AURORA", fontButton_, pal.accentDeep, pal.activeText, pal.border, dpiScale(2), dpiScale(2),
                     pressedZone_ == HitBrandBtn, hoveredZone_ == HitBrandBtn);
    drawBrutalButton(memDc_, tbFileRect_, L"FILE", fontSmallMono_, pal.panel, pal.text, pal.border, dpiScale(2), dpiScale(2),
                     pressedZone_ == HitToolbarFile, hoveredZone_ == HitToolbarFile);
    drawBrutalButton(memDc_, tbPlayRect_, L"PLAY", fontSmallMono_, pal.panel, pal.text, pal.border, dpiScale(2), dpiScale(2),
                     pressedZone_ == HitToolbarPlay, hoveredZone_ == HitToolbarPlay);
    drawBrutalButton(memDc_, tbAudioRect_, L"AUDIO", fontSmallMono_, pal.panel, pal.text, pal.border, dpiScale(2), dpiScale(2),
                     pressedZone_ == HitToolbarAudio, hoveredZone_ == HitToolbarAudio);
    drawBrutalButton(memDc_, tbSubsRect_, L"SUBS", fontSmallMono_, pal.panel, pal.text, pal.border, dpiScale(2), dpiScale(2),
                     pressedZone_ == HitToolbarSubs, hoveredZone_ == HitToolbarSubs);
    drawBrutalButton(memDc_, tbVideoRect_, L"VIDEO", fontSmallMono_, pal.panel, pal.text, pal.border, dpiScale(2), dpiScale(2),
                     pressedZone_ == HitToolbarVideo, hoveredZone_ == HitToolbarVideo);
    drawBrutalButton(memDc_, tbToolsRect_, L"TOOLS", fontSmallMono_, pal.panel, pal.text, pal.border, dpiScale(2), dpiScale(2),
                     pressedZone_ == HitToolbarTools, hoveredZone_ == HitToolbarTools);
    drawBrutalButton(memDc_, tbThemesRect_, L"THEMES", fontSmallMono_, pal.panel, pal.text, pal.border, dpiScale(2), dpiScale(2),
                     pressedZone_ == HitToolbarThemes, hoveredZone_ == HitToolbarThemes);
    drawBrutalButton(memDc_, tbDarkModeRect_, settings_.darkMode ? L"DARK" : L"LIGHT", fontSmallMono_,
                     settings_.darkMode ? pal.accentDeep : pal.panel,
                     settings_.darkMode ? pal.activeText : pal.text,
                     pal.border, dpiScale(2), dpiScale(2),
                     pressedZone_ == HitToolbarDarkMode, hoveredZone_ == HitToolbarDarkMode);
    const bool drawerActuallyShown = (drawerRect_.right > drawerRect_.left);
    drawBrutalButton(memDc_, tbSidebarRect_, drawerActuallyShown ? L"SIDE ON" : L"SIDEBAR", fontSmallMono_,
                     drawerActuallyShown ? pal.lime : pal.panel, drawerActuallyShown ? pal.activeText : pal.text, pal.border, dpiScale(2), dpiScale(2),
                     pressedZone_ == HitToolbarSidebar, hoveredZone_ == HitToolbarSidebar);
    drawBrutalButton(memDc_, openBtnRect_, L"OPEN", fontSmallMono_, pal.accent, RGB(255, 255, 255), pal.border, dpiScale(2), dpiScale(2),
                     pressedZone_ == HitOpenBtn, hoveredZone_ == HitOpenBtn);

    // Filename + metadata badges / loading sweep inside titleTextRect_
    if (titleTextRect_.right > titleTextRect_.left) {
        SetBkMode(memDc_, TRANSPARENT);
        SetTextColor(memDc_, pal.text);
        HGDIOBJ oldF = SelectObject(memDc_, fontButton_);
        RECT fnRect = titleTextRect_;
        SIZE fnSize{};
        GetTextExtentPoint32W(memDc_, displayFileName_.c_str(), static_cast<int>(displayFileName_.size()), &fnSize);
        const int availFnW = static_cast<int>(titleTextRect_.right - titleTextRect_.left);
        const int maxFnW = (availFnW > dpiScale(220)) ? (availFnW - dpiScale(180)) : availFnW;
        fnRect.right = std::min<LONG>(titleTextRect_.right, fnRect.left + maxFnW);
        DrawTextW(memDc_, displayFileName_.c_str(), -1, &fnRect, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);

        int bx = fnRect.left + (std::min)(static_cast<int>(fnSize.cx), maxFnW) + dpiScale(10);
        SelectObject(memDc_, fontSmallMono_);
        const PlaybackState curSt = playback_ ? playback_->state() : PlaybackState::Idle;
        const bool isBusyLoad = (curSt == PlaybackState::Loading || curSt == PlaybackState::Buffering ||
                                 statusText_ == L"Resolving URL...");
        if (isBusyLoad && bx + dpiScale(120) <= titleTextRect_.right) {
            const int barW = dpiScale(116);
            RECT trackR{bx, titleTextRect_.top + dpiScale(6), bx + barW, titleTextRect_.bottom - dpiScale(6)};
            drawBrutalBox(memDc_, trackR, pal.panel, pal.border, dpiScale(2), pal.shadow, 0);
            const int innerW = barW - dpiScale(4);
            const int segW = dpiScale(34);
            const double cyc = static_cast<double>(loadingSweepStep_) / 59.0;
            const double pingPong = (cyc <= 0.5) ? (cyc * 2.0) : ((1.0 - cyc) * 2.0);
            const int segX = trackR.left + dpiScale(2) + static_cast<int>(std::lround((innerW - segW) * pingPong));
            fillSolidRect(memDc_, {segX, trackR.top + dpiScale(2), segX + segW, trackR.bottom - dpiScale(2)},
                          statusText_ == L"Resolving URL..." ? pal.accent : pal.lime);
        } else {
            for (size_t i = 0; i < metaBadges_.size(); ++i) {
                SIZE bs{};
                GetTextExtentPoint32W(memDc_, metaBadges_[i].c_str(), static_cast<int>(metaBadges_[i].size()), &bs);
                const int bw = bs.cx + dpiScale(10);
                if (bx + bw > titleTextRect_.right) break;
                RECT br{bx, titleTextRect_.top + dpiScale(5), bx + bw, titleTextRect_.bottom - dpiScale(5)};
                const COLORREF bFill = (i == 0) ? pal.accentDeep : ((i == 1) ? pal.lime : pal.panel);
                drawBrutalBox(memDc_, br, bFill, pal.border, dpiScale(2), pal.shadow, 0);
                SetTextColor(memDc_, (i == 0 || i == 1) ? pal.activeText : pal.text);
                DrawTextW(memDc_, metaBadges_[i].c_str(), -1, &br, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                bx += bw + dpiScale(5);
            }
        }
        SelectObject(memDc_, oldF);
    }

    drawBrutalButton(memDc_, minBtnRect_, L"_", fontButton_, pal.panel, pal.text, pal.border, border, dpiScale(2),
                     pressedZone_ == HitMinBtn, hoveredZone_ == HitMinBtn);
    drawBrutalButton(memDc_, theaterBtnRect_, theaterMode_ ? L"><" : L"[]", fontButton_,
                     theaterMode_ ? pal.accentDeep : pal.panel, theaterMode_ ? pal.activeText : pal.text, pal.border, border, dpiScale(2),
                     pressedZone_ == HitTheaterBtn, hoveredZone_ == HitTheaterBtn);
    drawBrutalButton(memDc_, closeBtnRect_, L"X", fontButton_, pal.danger, RGB(255, 255, 255), pal.border, border, dpiScale(2),
                     pressedZone_ == HitCloseBtn, hoveredZone_ == HitCloseBtn);

    // 3. Video Viewport Frame + Hard Offset Shadow (no top overlay badges on video)
    drawBrutalBox(memDc_, videoFrameRect_, pal.surface, pal.border, border, pal.shadow, shadow);

    // 4 & 5. Timeline + Control Deck
    paintTimelineAndDeck(memDc_);

    // Resizable Side Drawer Splitter Grip + Drawer Panel
    if (drawerSplitterRect_.right > drawerSplitterRect_.left) {
        const int gx = (drawerSplitterRect_.left + drawerSplitterRect_.right) / 2;
        const int gy = (drawerSplitterRect_.top + drawerSplitterRect_.bottom) / 2;
        const COLORREF gripCol = (hoveredZone_ == HitDrawerSplitter || drawerResizing_) ? pal.accentDeep : pal.muted;
        RECT gripR{gx - dpiScale(2), gy - dpiScale(28), gx + dpiScale(2), gy + dpiScale(28)};
        if (pal.cornerRadius > 0) drawBrutalBox(memDc_, gripR, gripCol, gripCol, 0, pal.shadow, 0);
        else fillSolidRect(memDc_, gripR, gripCol);
    }

    // 6. Collapsible Playlist / Chapters / Library Drawer
    if (drawerRect_.right > drawerRect_.left) {
        drawTranslucentPane(memDc_, drawerRect_, pal.sidebar, settings_.darkMode ? 142 : 152, pal.border, border, pal.shadow, shadow);
        drawBrutalButton(memDc_, tabQueueRect_, L"QUEUE", fontSmallMono_,
                         drawerTab_ == DrawerTab::Queue ? pal.accentDeep : pal.panel, drawerTab_ == DrawerTab::Queue ? pal.activeText : pal.text, pal.border, dpiScale(2), 0,
                         pressedZone_ == HitTabQueue, hoveredZone_ == HitTabQueue);
        drawBrutalButton(memDc_, tabChaptersRect_, L"CHAPS", fontSmallMono_,
                         drawerTab_ == DrawerTab::Chapters ? pal.accentDeep : pal.panel, drawerTab_ == DrawerTab::Chapters ? pal.activeText : pal.text, pal.border, dpiScale(2), 0,
                         pressedZone_ == HitTabChapters, hoveredZone_ == HitTabChapters);
        drawBrutalButton(memDc_, tabLibraryRect_, L"LIB", fontSmallMono_,
                         drawerTab_ == DrawerTab::Library ? pal.accentDeep : pal.panel, drawerTab_ == DrawerTab::Library ? pal.activeText : pal.text, pal.border, dpiScale(2), 0,
                         pressedZone_ == HitTabLibrary, hoveredZone_ == HitTabLibrary);

        drawBrutalButton(memDc_, drawerOpenFileRect_, L"+FILE", fontSmallMono_, pal.lime, pal.activeText, pal.border, dpiScale(2), 0,
                         pressedZone_ == HitDrawerOpenFile, hoveredZone_ == HitDrawerOpenFile);
        drawBrutalButton(memDc_, drawerOpenUrlRect_, L"+URL", fontSmallMono_, pal.accent, RGB(255, 255, 255), pal.border, dpiScale(2), 0,
                         pressedZone_ == HitDrawerOpenUrl, hoveredZone_ == HitDrawerOpenUrl);
        drawBrutalButton(memDc_, drawerScanRect_, L"SCAN", fontSmallMono_, pal.panel, pal.text, pal.border, dpiScale(2), 0,
                         pressedZone_ == HitDrawerScan, hoveredZone_ == HitDrawerScan);

        // Scrollable rows with 16:9 thumbnails & duration tags + scrollbar indicator
        const int rowH = dpiScale(52);
        const int rowGap = dpiScale(6);
        const int maxRows = drawerMaxRows();
        const int totalRows = static_cast<int>(drawerRows_.size());
        const int maxScroll = (std::max)(0, totalRows - maxRows);
        drawerScrollOffset_ = std::clamp(drawerScrollOffset_, 0, maxScroll);
        const bool hasScrollbar = totalRows > maxRows;
        const int sbReserve = hasScrollbar ? dpiScale(10) : 0;

        int ry = drawerListRect_.top;
        for (int i = drawerScrollOffset_; i < totalRows && (i - drawerScrollOffset_) < maxRows; ++i) {
            const auto& item = drawerRows_[static_cast<size_t>(i)];
            RECT rowRect{drawerListRect_.left, ry, drawerListRect_.right - sbReserve, ry + rowH};
            const bool isHov = (hoveredZone_ >= HitDrawerRowBase && hoveredRowIndex_ == i);
            const COLORREF rowFill = item.active ? pal.lime : (isHov ? pal.accentDeep : pal.panel);
            drawBrutalBox(memDc_, rowRect, rowFill, pal.border, dpiScale(2), pal.shadow, 0);

            // 16:9 thumbnail box
            const int thumbH = rowH - dpiScale(10);
            const int thumbW = (thumbH * 16) / 9;
            RECT thumbRect{rowRect.left + dpiScale(5), rowRect.top + dpiScale(5),
                           rowRect.left + dpiScale(5) + thumbW, rowRect.bottom - dpiScale(5)};
            drawBrutalBox(memDc_, thumbRect, RGB(0, 0, 0), pal.border, dpiScale(2), pal.shadow, 0);
            bool drewThumb = false;
            if (!item.location.empty()) {
                std::lock_guard lock(previewMutex_);
                auto it = drawerThumbs_.find(item.location);
                if (it != drawerThumbs_.end()) {
                    RECT innerThumb{thumbRect.left + 2, thumbRect.top + 2, thumbRect.right - 2, thumbRect.bottom - 2};
                    drawBgraFrameToDc(memDc_, innerThumb, it->second);
                    drewThumb = true;
                }
            }
            if (!drewThumb) {
                SetBkMode(memDc_, TRANSPARENT);
                SetTextColor(memDc_, pal.accentDeep);
                HGDIOBJ oldF = SelectObject(memDc_, fontSmallMono_);
                wchar_t idxBuf[16]{};
                std::swprintf(idxBuf, std::size(idxBuf), L"#%02d", i + 1);
                DrawTextW(memDc_, idxBuf, -1, &thumbRect, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                SelectObject(memDc_, oldF);
            }

            // Title & Duration tag (high-contrast across all themes)
            RECT textRect{thumbRect.right + dpiScale(8), rowRect.top + dpiScale(4), rowRect.right - dpiScale(6), rowRect.bottom - dpiScale(20)};
            SetBkMode(memDc_, TRANSPARENT);
            SetTextColor(memDc_, (item.active || isHov) ? pal.activeText : pal.text);
            HGDIOBJ oldF = SelectObject(memDc_, fontButton_);
            DrawTextW(memDc_, item.title.c_str(), -1, &textRect, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);

            if (!item.durationText.empty()) {
                RECT durRect{thumbRect.right + dpiScale(8), rowRect.bottom - dpiScale(20), rowRect.right - dpiScale(6), rowRect.bottom - dpiScale(3)};
                SelectObject(memDc_, fontSmallMono_);
                SetTextColor(memDc_, (item.active || isHov) ? pal.activeText : pal.muted);
                DrawTextW(memDc_, item.durationText.c_str(), -1, &durRect, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            }
            SelectObject(memDc_, oldF);
            ry += rowH + rowGap;
        }
        if (hasScrollbar) {
            RECT sbTrack{drawerListRect_.right - dpiScale(6), drawerListRect_.top, drawerListRect_.right, drawerListRect_.bottom};
            fillSolidRect(memDc_, sbTrack, pal.background);
            const int trackH = sbTrack.bottom - sbTrack.top;
            const int thumbH = std::max<int>(dpiScale(20), (trackH * maxRows) / totalRows);
            const int thumbY = sbTrack.top + (maxScroll > 0 ? ((trackH - thumbH) * drawerScrollOffset_) / maxScroll : 0);
            RECT sbThumb{sbTrack.left, thumbY, sbTrack.right, thumbY + thumbH};
            drawBrutalBox(memDc_, sbThumb, pal.accentDeep, pal.border, dpiScale(1), pal.shadow, 0);
        }
        if (drawerRows_.empty()) {
            SetBkMode(memDc_, TRANSPARENT);
            SetTextColor(memDc_, pal.muted);
            HGDIOBJ oldF = SelectObject(memDc_, fontSmallMono_);
            RECT emptyR = drawerListRect_;
            DrawTextW(memDc_, L"EMPTY // CLICK +FILE OR SCAN", -1, &emptyR, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            SelectObject(memDc_, oldF);
        }
    }

    // Single atomic blit to screen (hover preview floats cleanly via hoverPreviewWnd_)
    BitBlt(targetDc, 0, 0, width, height, memDc_, 0, 0, SRCCOPY);
}

void MainWindow::paintTimelineAndDeck(HDC dc) {
    ScopedRenderTheme themeGuard(settings_.theme, settings_.darkMode);
    const ThemePalette& pal = getThemePalette(settings_.theme, settings_.darkMode);
    const int border = dpiScale(pal.borderWidth);
    const int shadow = dpiScale(pal.shadowSize);
    const int btnShadow = dpiScale((std::min)(4, pal.shadowSize));

    // Timeline & Scrubber Card (tracks smoothly via visualPositionSec_ + subtle hover thickness)
    drawTranslucentPane(dc, timelineCardRect_, pal.panel, settings_.darkMode ? 146 : 156, pal.border, border, pal.shadow, fullscreen_ ? dpiScale(4) : shadow);
    const int hoverGrow = static_cast<int>(std::lround(dpiScale(2) * timelineHoverAnim_));
    RECT trackDrawRect{timelineTrackRect_.left, timelineTrackRect_.top - hoverGrow,
                       timelineTrackRect_.right, timelineTrackRect_.bottom + hoverGrow};
    drawBrutalBox(dc, trackDrawRect, pal.background, pal.border, dpiScale(2), pal.shadow, 0);

    const double displayPos = seekDragging_ ? cachedPositionSec_ : visualPositionSec_;
    const double ratio = (cachedDurationSec_ > 0.0) ? std::clamp(displayPos / cachedDurationSec_, 0.0, 1.0) : 0.0;
    const int trackInnerW = std::max<int>(1, static_cast<int>(trackDrawRect.right - trackDrawRect.left) - dpiScale(4));
    const int fillW = static_cast<int>(std::lround(trackInnerW * ratio));
    if (fillW > 0) {
        RECT progRect{trackDrawRect.left + dpiScale(2), trackDrawRect.top + dpiScale(2),
                      trackDrawRect.left + dpiScale(2) + fillW, trackDrawRect.bottom - dpiScale(2)};
        if (pal.cornerRadius > 0 && fillW >= dpiScale(8)) {
            drawBrutalBox(dc, progRect, pal.accent, pal.accent, 0, pal.shadow, 0);
        } else {
            fillSolidRect(dc, progRect, pal.accent);
        }
    }

    // Chapter tick marks on timeline
    if (cachedDurationSec_ > 0.0 && !cachedChapters_.empty()) {
        for (const auto& ch : cachedChapters_) {
            const double cr = std::clamp(ch.startSeconds / cachedDurationSec_, 0.0, 1.0);
            const int tx = trackDrawRect.left + dpiScale(2) + static_cast<int>(std::lround(trackInnerW * cr));
            fillSolidRect(dc, {tx - 1, trackDrawRect.top, tx + 2, trackDrawRect.bottom}, pal.border);
        }
    }

    // A -> B Repeat loop range + markers
    if (cachedDurationSec_ > 0.0 && abPointA_.has_value()) {
        const double ar = std::clamp(*abPointA_ / cachedDurationSec_, 0.0, 1.0);
        const int ax = trackDrawRect.left + dpiScale(2) + static_cast<int>(std::lround(trackInnerW * ar));
        if (abPointB_.has_value()) {
            const double br = std::clamp(*abPointB_ / cachedDurationSec_, 0.0, 1.0);
            const int bx = trackDrawRect.left + dpiScale(2) + static_cast<int>(std::lround(trackInnerW * br));
            fillSolidRect(dc, {ax, trackDrawRect.top + 2, (std::max)(ax + 3, bx), trackDrawRect.bottom - 2}, pal.accentDeep);
            fillSolidRect(dc, {bx - dpiScale(2), trackDrawRect.top - dpiScale(4), bx + dpiScale(3), trackDrawRect.bottom + dpiScale(4)}, pal.lime);
        }
        fillSolidRect(dc, {ax - dpiScale(2), trackDrawRect.top - dpiScale(4), ax + dpiScale(3), trackDrawRect.bottom + dpiScale(4)}, pal.accentDeep);
    }

    // Hover hairline indicator
    if ((mouseInsideTimeline_ || seekDragging_) && cachedDurationSec_ > 0.0 && hoverSeconds_ >= 0.0) {
        const double hr = std::clamp(hoverSeconds_ / cachedDurationSec_, 0.0, 1.0);
        const int hxTick = trackDrawRect.left + dpiScale(2) + static_cast<int>(std::lround(trackInnerW * hr));
        fillSolidRect(dc, {hxTick - 1, trackDrawRect.top + 2, hxTick + 2, trackDrawRect.bottom - 2}, pal.accentDeep);
    }

    // Rectangular draggable playhead
    const int headW = dpiScale(14);
    const int hx = trackDrawRect.left + dpiScale(2) + fillW - headW / 2;
    const int headX = std::clamp<int>(hx, static_cast<int>(trackDrawRect.left), static_cast<int>(trackDrawRect.right) - headW);
    lastPlayheadPx_ = headX;
    RECT headRect{headX, trackDrawRect.top - dpiScale(4), headX + headW, trackDrawRect.bottom + dpiScale(4)};
    drawBrutalBox(dc, headRect, pal.lime, pal.border, dpiScale(2), pal.shadow, 0);

    // Clickable Elapsed / Remaining Timecode box
    {
        const bool hovTc = (hoveredZone_ == HitTimecodeBtn);
        const COLORREF tcFill = hovTc ? pal.accentDeep : ((pal.style == ThemeSurfaceStyle::NeoBrutal) ? pal.border : pal.surface);
        drawBrutalBox(dc, timecodeRect_, tcFill, pal.border, dpiScale(1), pal.shadow, 0);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, hovTc ? pal.activeText : pal.accentDeep);
        HGDIOBJ oldF = SelectObject(dc, fontMono_);
        RECT tr = timecodeRect_;
        DrawTextW(dc, timeText_.c_str(), -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        SelectObject(dc, oldF);
    }

    // Control Deck
    drawBrutalButton(dc, back10Rect_, L"-10S", fontSmallMono_, pal.panel, pal.text, pal.border, border, btnShadow,
                     pressedZone_ == HitBack10Btn, hoveredZone_ == HitBack10Btn);
    const bool isPlaying = playback_ && playback_->state() == PlaybackState::Playing;
    drawBrutalButton(dc, playPauseRect_, isPlaying ? L"PAUSE" : L"PLAY", fontButton_, pal.lime, pal.activeText, pal.border, border, btnShadow,
                     pressedZone_ == HitPlayPauseBtn, hoveredZone_ == HitPlayPauseBtn);
    drawBrutalButton(dc, fwd10Rect_, L"+10S", fontSmallMono_, pal.panel, pal.text, pal.border, border, btnShadow,
                     pressedZone_ == HitFwd10Btn, hoveredZone_ == HitFwd10Btn);
    drawBrutalButton(dc, nextBtnRect_, L"NEXT", fontSmallMono_, pal.accentDeep, pal.activeText, pal.border, border, btnShadow,
                     pressedZone_ == HitNextBtn, hoveredZone_ == HitNextBtn);

    if (abRepeatRect_.right > abRepeatRect_.left) {
        const wchar_t* abLbl = (abPointA_.has_value() && abPointB_.has_value()) ? L"A-B" : (abPointA_.has_value() ? L"A--" : L"A->B");
        const bool abActive = abPointA_.has_value();
        const COLORREF abFill = (abPointA_.has_value() && abPointB_.has_value()) ? pal.lime : (abPointA_.has_value() ? pal.accentDeep : pal.panel);
        drawBrutalButton(dc, abRepeatRect_, abLbl, fontSmallMono_, abFill, abActive ? pal.activeText : pal.text, pal.border, border, btnShadow,
                         pressedZone_ == HitAbRepeatBtn, hoveredZone_ == HitAbRepeatBtn);
    }
    if (shuffleRect_.right > shuffleRect_.left) {
        const bool shufOn = playlist_.shuffle();
        drawBrutalButton(dc, shuffleRect_, shufOn ? L"SHUF*" : L"SHUF", fontSmallMono_,
                         shufOn ? pal.accentDeep : pal.panel, shufOn ? pal.activeText : pal.text, pal.border, border, btnShadow,
                         pressedZone_ == HitShuffleBtn, hoveredZone_ == HitShuffleBtn);
    }
    if (repeatRect_.right > repeatRect_.left) {
        const RepeatMode rpt = playlist_.repeatMode();
        const wchar_t* rptLbl = (rpt == RepeatMode::All) ? L"R:ALL" : (rpt == RepeatMode::One ? L"R:ONE" : L"R:OFF");
        drawBrutalButton(dc, repeatRect_, rptLbl, fontSmallMono_,
                         (rpt != RepeatMode::Off) ? pal.accentDeep : pal.panel, (rpt != RepeatMode::Off) ? pal.activeText : pal.text, pal.border, border, btnShadow,
                         pressedZone_ == HitRepeatBtn, hoveredZone_ == HitRepeatBtn);
    }

    const std::wstring volLabel = muted_ ? L"MUTED" : (std::to_wstring(settings_.volume) + L"%");
    drawBrutalButton(dc, muteBtnRect_, volLabel.c_str(), fontSmallMono_,
                     muted_ ? pal.danger : (settings_.volume > 100 ? pal.accentDeep : pal.panel),
                     muted_ ? RGB(255, 255, 255) : (settings_.volume > 100 ? pal.activeText : pal.text), pal.border, border, btnShadow,
                     pressedZone_ == HitMuteBtn, hoveredZone_ == HitMuteBtn);

    if (volumeBlocksRect_.right > volumeBlocksRect_.left) {
        const int blocks = 10;
        const int totalW = volumeBlocksRect_.right - volumeBlocksRect_.left;
        const int gap = dpiScale(3);
        const int bw = (std::max)(3, (totalW - gap * (blocks - 1)) / blocks);
        const int maxVol = settings_.volumeBoost ? 200 : 100;
        const int vol = muted_ ? 0 : std::clamp(settings_.volume, 0, maxVol);
        const int activeBlocks = (vol * blocks + maxVol / 2) / maxVol;
        const int bh = volumeBlocksRect_.bottom - volumeBlocksRect_.top;
        for (int i = 0; i < blocks; ++i) {
            const int stepH = (bh * (i + 3)) / (blocks + 2);
            RECT br{
                volumeBlocksRect_.left + i * (bw + gap),
                volumeBlocksRect_.bottom - stepH,
                volumeBlocksRect_.left + i * (bw + gap) + bw,
                volumeBlocksRect_.bottom
            };
            if (br.right > volumeBlocksRect_.right) break;
            COLORREF bFill = pal.panel;
            if (i < activeBlocks) {
                if (settings_.volumeBoost && i >= 5) bFill = pal.danger;
                else bFill = (i >= 8) ? pal.lime : pal.accent;
            }
            drawBrutalBox(dc, br, bFill, pal.border, dpiScale(2), pal.shadow, 0);
        }
    }

    if (boostBtnRect_.right > boostBtnRect_.left) {
        drawBrutalButton(dc, boostBtnRect_, settings_.volumeBoost ? L"200%" : L"BOOST", fontSmallMono_,
                         settings_.volumeBoost ? pal.danger : pal.panel,
                         settings_.volumeBoost ? RGB(255, 255, 255) : pal.text, pal.border, border, btnShadow,
                         pressedZone_ == HitBoostBtn, hoveredZone_ == HitBoostBtn);
    }

    drawBrutalButton(dc, subsBtnRect_, subtitlesEnabled_ ? L"CC ON" : L"CC", fontSmallMono_,
                     subtitlesEnabled_ ? pal.accentDeep : pal.panel, subtitlesEnabled_ ? pal.activeText : pal.text, pal.border, border, btnShadow,
                     pressedZone_ == HitSubsBtn, hoveredZone_ == HitSubsBtn);
    wchar_t speedLbl[16]{};
    std::swprintf(speedLbl, std::size(speedLbl), L"%.2gX", playbackSpeed_);
    const bool spdMod = std::abs(playbackSpeed_ - 1.0) > 0.01;
    drawBrutalButton(dc, speedBtnRect_, speedLbl, fontSmallMono_,
                     spdMod ? pal.lime : pal.panel, spdMod ? pal.activeText : pal.text, pal.border, border, btnShadow,
                     pressedZone_ == HitSpeedBtn, hoveredZone_ == HitSpeedBtn);
    if (snapBtnRect_.right > snapBtnRect_.left) {
        drawBrutalButton(dc, snapBtnRect_, L"SNAP", fontSmallMono_, pal.panel, pal.text, pal.border, border, btnShadow,
                         pressedZone_ == HitSnapBtn, hoveredZone_ == HitSnapBtn);
    }
    drawBrutalButton(dc, pipBtnRect_, L"PIP", fontSmallMono_,
                     pipMode_ ? pal.accent : pal.panel, pipMode_ ? RGB(255, 255, 255) : pal.text, pal.border, border, btnShadow,
                     pressedZone_ == HitPipBtn, hoveredZone_ == HitPipBtn);
    drawBrutalButton(dc, fullBtnRect_, fullscreen_ ? L"EXIT" : L"FULL", fontSmallMono_,
                     fullscreen_ ? pal.accentDeep : pal.panel, fullscreen_ ? pal.activeText : pal.text, pal.border, border, btnShadow,
                     pressedZone_ == HitFullBtn, hoveredZone_ == HitFullBtn);
    if (!fullscreen_) {
        const bool drawerShownNow = (drawerRect_.right > drawerRect_.left);
        drawBrutalButton(dc, drawerBtnRect_, drawerShownNow ? L"HIDE" : L"LIST", fontSmallMono_,
                         drawerShownNow ? pal.accentDeep : pal.panel, drawerShownNow ? pal.activeText : pal.text, pal.border, border, btnShadow,
                         pressedZone_ == HitDrawerBtn, hoveredZone_ == HitDrawerBtn);
    }
}

void MainWindow::releaseAmbientAura() {
    if (ambientAuraBmp_) {
        DeleteObject(ambientAuraBmp_);
        ambientAuraBmp_ = nullptr;
    }
    ambientAuraSource_.clear();
}

void MainWindow::rebuildAmbientAura() {
    if (source_.empty()) {
        releaseAmbientAura();
        return;
    }
    if (ambientAuraBmp_ && ambientAuraSource_ == source_) return;

    VideoFrameBgra srcFrame;
    {
        std::lock_guard lock(previewMutex_);
        if (hasAlbumArt_ && albumArt_.width > 0 && !albumArt_.pixels.empty()) {
            srcFrame = albumArt_;
        } else {
            auto it = drawerThumbs_.find(source_);
            if (it != drawerThumbs_.end() && it->second.width > 0 && !it->second.pixels.empty()) {
                srcFrame = it->second;
            }
        }
    }
    if (srcFrame.width <= 0 || srcFrame.height <= 0 || srcFrame.pixels.empty()) return;

    // Downsample to 48x27 and apply fast 3-pass separable box blur for soft optical glass backdrop illumination
    constexpr int aw = 48;
    constexpr int ah = 27;
    std::vector<uint32_t> buf(aw * ah, 0);
    std::vector<uint32_t> tmp(aw * ah, 0);
    const auto* spx = reinterpret_cast<const uint32_t*>(srcFrame.pixels.data());
    for (int y = 0; y < ah; ++y) {
        const int sy = std::clamp((y * srcFrame.height) / ah, 0, srcFrame.height - 1);
        for (int x = 0; x < aw; ++x) {
            const int sx = std::clamp((x * srcFrame.width) / aw, 0, srcFrame.width - 1);
            buf[y * aw + x] = spx[sy * srcFrame.width + sx] & 0x00FFFFFFu;
        }
    }
    for (int pass = 0; pass < 3; ++pass) {
        for (int y = 0; y < ah; ++y) {
            for (int x = 0; x < aw; ++x) {
                uint32_t sr = 0, sg = 0, sb = 0, cnt = 0;
                for (int dx = -2; dx <= 2; ++dx) {
                    const int xx = std::clamp(x + dx, 0, aw - 1);
                    const uint32_t c = buf[y * aw + xx];
                    sr += (c >> 16) & 0xFF;
                    sg += (c >> 8) & 0xFF;
                    sb += c & 0xFF;
                    ++cnt;
                }
                tmp[y * aw + x] = ((sr / cnt) << 16) | ((sg / cnt) << 8) | (sb / cnt);
            }
        }
        for (int y = 0; y < ah; ++y) {
            for (int x = 0; x < aw; ++x) {
                uint32_t sr = 0, sg = 0, sb = 0, cnt = 0;
                for (int dy = -2; dy <= 2; ++dy) {
                    const int yy = std::clamp(y + dy, 0, ah - 1);
                    const uint32_t c = tmp[yy * aw + x];
                    sr += (c >> 16) & 0xFF;
                    sg += (c >> 8) & 0xFF;
                    sb += c & 0xFF;
                    ++cnt;
                }
                buf[y * aw + x] = ((sr / cnt) << 16) | ((sg / cnt) << 8) | (sb / cnt);
            }
        }
    }

    releaseAmbientAura();
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = aw;
    bi.bmiHeader.biHeight = -ah;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HDC screen = GetDC(window_);
    ambientAuraBmp_ = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(window_, screen);
    if (ambientAuraBmp_ && bits) {
        std::memcpy(bits, buf.data(), buf.size() * sizeof(uint32_t));
        ambientAuraSource_ = source_;
    }
}

void MainWindow::syncGlassWindowChrome() {
    const bool isGlass = (settings_.theme == ThemeMode::LiquidGlass);
    const bool isModern = (settings_.theme != ThemeMode::NeoBrutal);
    configureGlassDialogWindow(window_, isModern, settings_.darkMode);

    auto syncLayeredPopup = [&](HWND w, bool acrylic) {
        if (!w || !IsWindow(w)) return;
        LONG_PTR ex = GetWindowLongPtrW(w, GWL_EXSTYLE);
        const bool wantLayered = isGlass || (isModern && w == fullscreenOverlayWnd_);
        if (wantLayered) {
            if ((ex & WS_EX_LAYERED) == 0) {
                SetWindowLongPtrW(w, GWL_EXSTYLE, ex | WS_EX_LAYERED);
            }
            SetLayeredWindowAttributes(w, 0, 255, LWA_ALPHA);
        } else if ((ex & WS_EX_LAYERED) != 0) {
            SetWindowLongPtrW(w, GWL_EXSTYLE, ex & ~WS_EX_LAYERED);
        }
        configureGlassPopupWindow(w, isModern, settings_.darkMode, isGlass && acrylic);
    };

    syncLayeredPopup(fullscreenOverlayWnd_, true);
    syncLayeredPopup(pipOverlayWnd_, true);
    syncLayeredPopup(hoverPreviewWnd_, true);
}

void MainWindow::paintGlassTimelineAndDeck(HDC dc, RECT containerRect, bool drawOuterPanel) {
    (void)dc;
    const float sc = static_cast<float>(dpi_ > 0 ? dpi_ : 96) / 96.0f;
    const bool dark = settings_.darkMode;
    auto hoverAmt = [&](HitZone z) -> float {
        return (hoveredZone_ == z) ? static_cast<float>(hoverZoneBlend_) : 0.0f;
    };

    if (drawOuterPanel) {
        glass_.drawGlassPanel(containerRect, GlassTier::Primary, dark, 16.0f * sc, 0.0f, false, false, nullptr, true);
    }

    // 1. Refined hover-expanding translucent seekbar + luminous thumb
    const double displayPos = seekDragging_ ? cachedPositionSec_ : visualPositionSec_;
    const double prog01 = (cachedDurationSec_ > 0.0) ? std::clamp(displayPos / cachedDurationSec_, 0.0, 1.0) : 0.0;
    const double hovR = (cachedDurationSec_ > 0.0 && hoverSeconds_ >= 0.0) ? (hoverSeconds_ / cachedDurationSec_) : 0.0;
    const bool abOn = (cachedDurationSec_ > 0.0 && abPointA_.has_value());
    const double aR = abOn ? (*abPointA_ / cachedDurationSec_) : 0.0;
    const double bR = (abOn && abPointB_.has_value()) ? (*abPointB_ / cachedDurationSec_) : aR;
    glass_.drawSeekbar(timelineTrackRect_, prog01, timelineHoverAnim_, hovR,
                       (mouseInsideTimeline_ || seekDragging_) && cachedDurationSec_ > 0.0,
                       abOn, aR, bR, dark, sc);

    // Clickable glass timecode chip
    const bool hovTc = (hoveredZone_ == HitTimecodeBtn);
    glass_.drawGlassButton(timecodeRect_, timeText_.c_str(), GlassIcon::None, dark, 7.0f * sc,
                           hovTc ? hoverAmt(HitTimecodeBtn) : 0.0f, pressedZone_ == HitTimecodeBtn, false, sc, false, false, false);

    // 2. Monochrome Glass Transport Controls
    glass_.drawGlassButton(back10Rect_, nullptr, GlassIcon::Back10, dark, 8.0f * sc,
                           hoverAmt(HitBack10Btn), pressedZone_ == HitBack10Btn, false, sc);
    const bool isPlaying = playback_ && playback_->state() == PlaybackState::Playing;
    glass_.drawGlassButton(playPauseRect_, nullptr, isPlaying ? GlassIcon::Pause : GlassIcon::Play, dark, 12.0f * sc,
                           hoverAmt(HitPlayPauseBtn), pressedZone_ == HitPlayPauseBtn, true, sc, true);
    glass_.drawGlassButton(fwd10Rect_, nullptr, GlassIcon::Fwd10, dark, 8.0f * sc,
                           hoverAmt(HitFwd10Btn), pressedZone_ == HitFwd10Btn, false, sc);
    glass_.drawGlassButton(nextBtnRect_, nullptr, GlassIcon::Next, dark, 8.0f * sc,
                           hoverAmt(HitNextBtn), pressedZone_ == HitNextBtn, false, sc);

    if (abRepeatRect_.right > abRepeatRect_.left) {
        const wchar_t* abLbl = (abPointA_.has_value() && abPointB_.has_value()) ? L"A–B" : (abPointA_.has_value() ? L"A–" : L"A-B");
        glass_.drawGlassButton(abRepeatRect_, abLbl, GlassIcon::None, dark, 8.0f * sc,
                               hoverAmt(HitAbRepeatBtn), pressedZone_ == HitAbRepeatBtn, abPointA_.has_value(), sc);
    }
    if (shuffleRect_.right > shuffleRect_.left) {
        glass_.drawGlassButton(shuffleRect_, nullptr, GlassIcon::Shuffle, dark, 8.0f * sc,
                               hoverAmt(HitShuffleBtn), pressedZone_ == HitShuffleBtn, playlist_.shuffle(), sc);
    }
    if (repeatRect_.right > repeatRect_.left) {
        const RepeatMode rpt = playlist_.repeatMode();
        const wchar_t* rptLbl = (rpt == RepeatMode::One) ? L"1" : nullptr;
        glass_.drawGlassButton(repeatRect_, rptLbl, GlassIcon::Repeat, dark, 8.0f * sc,
                               hoverAmt(HitRepeatBtn), pressedZone_ == HitRepeatBtn, rpt != RepeatMode::Off, sc);
    }

    glass_.drawGlassButton(muteBtnRect_, nullptr, muted_ ? GlassIcon::VolumeMuted : GlassIcon::VolumeHigh,
                           dark, 8.0f * sc, hoverAmt(HitMuteBtn), pressedZone_ == HitMuteBtn,
                           muted_ || settings_.volume > 100, sc, false, muted_);

    if (volumeBlocksRect_.right > volumeBlocksRect_.left) {
        glass_.drawVolumeSlider(volumeBlocksRect_, settings_.volume, settings_.volumeBoost, muted_, dark, sc);
    }
    if (boostBtnRect_.right > boostBtnRect_.left) {
        glass_.drawGlassButton(boostBtnRect_, settings_.volumeBoost ? L"2x" : L"+", GlassIcon::BoostBolt, dark, 8.0f * sc,
                               hoverAmt(HitBoostBtn), pressedZone_ == HitBoostBtn, settings_.volumeBoost, sc, false, settings_.volumeBoost);
    }

    glass_.drawGlassButton(subsBtnRect_, nullptr, GlassIcon::Subtitles, dark, 8.0f * sc,
                           hoverAmt(HitSubsBtn), pressedZone_ == HitSubsBtn, subtitlesEnabled_, sc);
    wchar_t speedLbl[16]{};
    std::swprintf(speedLbl, std::size(speedLbl), L"%.3gx", playbackSpeed_);
    const bool spdMod = std::abs(playbackSpeed_ - 1.0) > 0.01;
    glass_.drawGlassButton(speedBtnRect_, speedLbl, GlassIcon::None, dark, 8.0f * sc,
                           hoverAmt(HitSpeedBtn), pressedZone_ == HitSpeedBtn, spdMod, sc);
    if (snapBtnRect_.right > snapBtnRect_.left) {
        glass_.drawGlassButton(snapBtnRect_, nullptr, GlassIcon::Snapshot, dark, 8.0f * sc,
                               hoverAmt(HitSnapBtn), pressedZone_ == HitSnapBtn, false, sc);
    }
    glass_.drawGlassButton(pipBtnRect_, nullptr, GlassIcon::Pip, dark, 8.0f * sc,
                           hoverAmt(HitPipBtn), pressedZone_ == HitPipBtn, pipMode_, sc);
    glass_.drawGlassButton(fullBtnRect_, nullptr, fullscreen_ ? GlassIcon::FullscreenExit : GlassIcon::Fullscreen, dark, 8.0f * sc,
                           hoverAmt(HitFullBtn), pressedZone_ == HitFullBtn, fullscreen_, sc);
    if (!fullscreen_) {
        const bool drawerShownNow = (drawerRect_.right > drawerRect_.left);
        glass_.drawGlassButton(drawerBtnRect_, nullptr, GlassIcon::Sidebar, dark, 8.0f * sc,
                               hoverAmt(HitDrawerBtn), pressedZone_ == HitDrawerBtn, drawerShownNow, sc);
    }
}

void MainWindow::paintGlassHoverPreview(HDC dc, RECT box) {
    const float sc = static_cast<float>(dpi_ > 0 ? dpi_ : 96) / 96.0f;
    const bool dark = settings_.darkMode;
    RECT imgR{box.left + dpiScale(7), box.top + dpiScale(7), box.right - dpiScale(7), box.bottom - dpiScale(30)};

    if (glass_.beginDraw(dc, box, sc)) {
        glass_.clearTransparent();
        glass_.drawGlassPanel(box, GlassTier::Primary, dark, 12.0f * sc, 0.0f, false, false, nullptr, false);
        glass_.drawGlassPanel(imgR, GlassTier::SubtleTrack, dark, 8.0f * sc, 0.0f, false, false, nullptr, false);
        glass_.endDraw();
    }

    bool drewPreview = false;
    {
        std::lock_guard lock(previewMutex_);
        if (previewFrame_.width > 0 && !previewFrame_.pixels.empty()) {
            RECT innerImg{imgR.left + 1, imgR.top + 1, imgR.right - 1, imgR.bottom - 1};
            drawBgraFrameToDc(dc, innerImg, previewFrame_);
            drewPreview = true;
        } else if (!currentHasVideo_ && hasAlbumArt_ && albumArt_.width > 0 && !albumArt_.pixels.empty()) {
            RECT innerImg{imgR.left + 1, imgR.top + 1, imgR.right - 1, imgR.bottom - 1};
            drawBgraFrameToDc(dc, innerImg, albumArt_);
            drewPreview = true;
        }
    }

    if (glass_.beginDraw(dc, box, sc)) {
        const D2D1_COLOR_F txtCol = dark ? D2D1::ColorF(0.95f, 0.97f, 1.0f, 0.94f)
                                         : D2D1::ColorF(0.08f, 0.10f, 0.15f, 0.94f);
        const D2D1_COLOR_F mutedCol = dark ? D2D1::ColorF(0.70f, 0.74f, 0.82f, 0.86f)
                                           : D2D1::ColorF(0.36f, 0.42f, 0.52f, 0.86f);
        if (!drewPreview) {
            glass_.drawText(imgR, currentHasVideo_ ? L"Loading preview..." : L"Audio stream", GlassTextRole::Caption, mutedCol, DWRITE_TEXT_ALIGNMENT_CENTER);
        }
        RECT lblR{box.left + dpiScale(8), imgR.bottom + dpiScale(2), box.right - dpiScale(8), box.bottom - dpiScale(4)};
        const double fps = (cachedFps_ > 0.5) ? cachedFps_ : 24.0;
        const long long estFrame = static_cast<long long>(std::llround(hoverSeconds_ * fps));
        const std::wstring lbl = formatDuration(hoverSeconds_) + L"  •  " + std::to_wstring(estFrame) + L"f";
        glass_.drawText(lblR, lbl.c_str(), GlassTextRole::SmallMono, txtCol, DWRITE_TEXT_ALIGNMENT_CENTER);
        glass_.endDraw();
    }
}

void MainWindow::paintGlassMainWindow(HDC targetDc, int width, int height) {
    const float sc = static_cast<float>(dpi_ > 0 ? dpi_ : 96) / 96.0f;
    const bool dark = settings_.darkMode;
    auto hoverAmt = [&](HitZone z) -> float {
        return (hoveredZone_ == z) ? static_cast<float>(hoverZoneBlend_) : 0.0f;
    };

    if (!ambientAuraBmp_ || ambientAuraSource_ != source_) {
        rebuildAmbientAura();
    }

    struct ThumbPaintSlot {
        RECT rect;
        std::wstring location;
    };
    std::vector<ThumbPaintSlot> thumbSlots;

    if (glass_.beginDraw(memDc_, {0, 0, width, height}, sc)) {
        if (fullscreen_) {
            glass_.clearTransparent();
            glass_.drawDepthBackdrop({0, 0, width, height}, true);
            glass_.endDraw();
            BitBlt(targetDc, 0, 0, width, height, memDc_, 0, 0, SRCCOPY);
            return;
        }

        // Restrained neutral depth backdrop + subtle video/art ambient aura when playing
        const float auraStrength = (playback_ && playback_->state() != PlaybackState::Idle) ? (dark ? 0.22f : 0.16f) : 0.0f;
        glass_.drawDepthBackdrop({0, 0, width, height}, dark, activeResizeDrag_ ? nullptr : ambientAuraBmp_, auraStrength);

        if (pipMode_) {
            glass_.drawGlassPanel(videoFrameRect_, GlassTier::Secondary, dark, 12.0f * sc, 0.0f, false, false, nullptr, false);
            glass_.endDraw();
            BitBlt(targetDc, 0, 0, width, height, memDc_, 0, 0, SRCCOPY);
            return;
        }

        const D2D1_COLOR_F txtMain = dark ? D2D1::ColorF(0.96f, 0.97f, 0.99f, 0.95f)
                                          : D2D1::ColorF(0.08f, 0.10f, 0.15f, 0.95f);
        const D2D1_COLOR_F txtMuted = dark ? D2D1::ColorF(0.64f, 0.69f, 0.78f, 0.84f)
                                           : D2D1::ColorF(0.36f, 0.42f, 0.52f, 0.86f);

        // 1. Floating Translucent Top Navigation Bar (Primary Glass, no heavy solid backdrop)
        glass_.drawGlassPanel(titleBarRect_, GlassTier::Primary, dark, 12.0f * sc, 0.0f, false, false, nullptr, true);

        glass_.drawGlassButton(brandBtnRect_, nullptr, GlassIcon::AuroraPrism, dark, 8.0f * sc,
                               hoverAmt(HitBrandBtn), pressedZone_ == HitBrandBtn, false, sc);
        glass_.drawGlassButton(tbFileRect_, L"File", GlassIcon::None, dark, 8.0f * sc,
                               hoverAmt(HitToolbarFile), pressedZone_ == HitToolbarFile, false, sc);
        glass_.drawGlassButton(tbPlayRect_, L"Play", GlassIcon::None, dark, 8.0f * sc,
                               hoverAmt(HitToolbarPlay), pressedZone_ == HitToolbarPlay, false, sc);
        glass_.drawGlassButton(tbAudioRect_, L"Audio", GlassIcon::None, dark, 8.0f * sc,
                               hoverAmt(HitToolbarAudio), pressedZone_ == HitToolbarAudio, false, sc);
        glass_.drawGlassButton(tbSubsRect_, L"Subs", GlassIcon::None, dark, 8.0f * sc,
                               hoverAmt(HitToolbarSubs), pressedZone_ == HitToolbarSubs, false, sc);
        glass_.drawGlassButton(tbVideoRect_, L"Video", GlassIcon::None, dark, 8.0f * sc,
                               hoverAmt(HitToolbarVideo), pressedZone_ == HitToolbarVideo, false, sc);
        glass_.drawGlassButton(tbToolsRect_, L"Tools", GlassIcon::None, dark, 8.0f * sc,
                               hoverAmt(HitToolbarTools), pressedZone_ == HitToolbarTools, false, sc);
        glass_.drawGlassButton(tbThemesRect_, L"Themes", GlassIcon::None, dark, 8.0f * sc,
                               hoverAmt(HitToolbarThemes), pressedZone_ == HitToolbarThemes, false, sc);

        glass_.drawGlassButton(tbDarkModeRect_, nullptr, dark ? GlassIcon::Sun : GlassIcon::Moon, dark, 8.0f * sc,
                               hoverAmt(HitToolbarDarkMode), pressedZone_ == HitToolbarDarkMode, dark, sc);
        const bool drawerActuallyShown = (drawerRect_.right > drawerRect_.left);
        glass_.drawGlassButton(tbSidebarRect_, nullptr, GlassIcon::Sidebar, dark, 8.0f * sc,
                               hoverAmt(HitToolbarSidebar), pressedZone_ == HitToolbarSidebar, drawerActuallyShown, sc);
        glass_.drawGlassButton(openBtnRect_, L"Open", GlassIcon::None, dark, 8.0f * sc,
                               hoverAmt(HitOpenBtn), pressedZone_ == HitOpenBtn, true, sc, true, false, true);

        // Filename & restrained translucent technical metadata chips
        if (titleTextRect_.right > titleTextRect_.left) {
            const int availFnW = static_cast<int>(titleTextRect_.right - titleTextRect_.left);
            const int maxFnW = (availFnW > dpiScale(210)) ? (availFnW - dpiScale(165)) : availFnW;
            RECT fnRect{titleTextRect_.left, titleTextRect_.top,
                        (std::min)(titleTextRect_.right, titleTextRect_.left + maxFnW), titleTextRect_.bottom};
            glass_.drawText(fnRect, displayFileName_.c_str(), GlassTextRole::Title, txtMain, DWRITE_TEXT_ALIGNMENT_LEADING);

            const int approxTextW = (std::min)(maxFnW, static_cast<int>(displayFileName_.size()) * dpiScale(8) + dpiScale(12));
            int bx = fnRect.left + approxTextW;
            const PlaybackState curSt = playback_ ? playback_->state() : PlaybackState::Idle;
            const bool isBusyLoad = (curSt == PlaybackState::Loading || curSt == PlaybackState::Buffering ||
                                     statusText_ == L"Resolving URL...");
            if (isBusyLoad && bx + dpiScale(100) <= titleTextRect_.right) {
                RECT trk{bx, (titleTextRect_.top + titleTextRect_.bottom) / 2 - dpiScale(3),
                         bx + dpiScale(96), (titleTextRect_.top + titleTextRect_.bottom) / 2 + dpiScale(3)};
                const double cyc = static_cast<double>(loadingSweepStep_) / 59.0;
                const double pingPong = (cyc <= 0.5) ? (cyc * 2.0) : ((1.0 - cyc) * 2.0);
                glass_.drawSeekbar(trk, pingPong, 0.2, 0.0, false, false, 0.0, 0.0, dark, sc);
            } else {
                for (size_t i = 0; i < metaBadges_.size() && i < 2; ++i) {
                    const int bw = static_cast<int>(metaBadges_[i].size()) * dpiScale(7) + dpiScale(14);
                    if (bx + bw > titleTextRect_.right) break;
                    RECT br{bx, titleTextRect_.top + dpiScale(5), bx + bw, titleTextRect_.bottom - dpiScale(5)};
                    glass_.drawGlassPanel(br, GlassTier::Interactive, dark, 6.0f * sc, 0.0f, false, false, nullptr, false);
                    glass_.drawText(br, metaBadges_[i].c_str(), GlassTextRole::SmallMono, txtMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
                    bx += bw + dpiScale(5);
                }
            }
        }

        glass_.drawGlassButton(minBtnRect_, nullptr, GlassIcon::Minimize, dark, 8.0f * sc,
                               hoverAmt(HitMinBtn), pressedZone_ == HitMinBtn, false, sc);
        glass_.drawGlassButton(theaterBtnRect_, nullptr, GlassIcon::Theater, dark, 8.0f * sc,
                               hoverAmt(HitTheaterBtn), pressedZone_ == HitTheaterBtn, theaterMode_, sc);
        glass_.drawGlassButton(closeBtnRect_, nullptr, GlassIcon::Close, dark, 8.0f * sc,
                               hoverAmt(HitCloseBtn), pressedZone_ == HitCloseBtn, false, sc, false, hoveredZone_ == HitCloseBtn);

        // 2. Dominant Video Viewport Frame (subtle glass rim, soft ambient depth, zero thick outline)
        glass_.drawGlassPanel(videoFrameRect_, GlassTier::SubtleTrack, dark, 12.0f * sc, 0.0f, false, false, nullptr, true);

        // 3. Floating Unified Primary Glass Playback Control Dock
        paintGlassTimelineAndDeck(memDc_, timelineCardRect_, true);

        // 4. Subtle Floating Glass Splitter Grip
        if (drawerSplitterRect_.right > drawerSplitterRect_.left) {
            const int gx = (drawerSplitterRect_.left + drawerSplitterRect_.right) / 2;
            const int gy = (drawerSplitterRect_.top + drawerSplitterRect_.bottom) / 2;
            RECT gripR{gx - dpiScale(2), gy - dpiScale(22), gx + dpiScale(2), gy + dpiScale(22)};
            glass_.drawGlassPanel(gripR, GlassTier::Interactive, dark, 2.0f * sc,
                                  (hoveredZone_ == HitDrawerSplitter || drawerResizing_) ? 1.0f : 0.0f,
                                  false, drawerResizing_, nullptr, false);
        }

        // 5. Floating Translucent Secondary Glass Sidebar
        if (drawerRect_.right > drawerRect_.left) {
            glass_.drawGlassPanel(drawerRect_, GlassTier::Secondary, dark, 16.0f * sc, 0.0f, false, false, nullptr, true);

            // Unified segmented glass housing for Queue | Chapters | Library
            RECT segTrack{tabQueueRect_.left - dpiScale(2), tabQueueRect_.top - dpiScale(2),
                          tabLibraryRect_.right + dpiScale(2), tabQueueRect_.bottom + dpiScale(2)};
            glass_.drawGlassPanel(segTrack, GlassTier::SubtleTrack, dark, 9.0f * sc, 0.0f, false, false, nullptr, false);
            glass_.drawGlassButton(tabQueueRect_, L"Queue", GlassIcon::None, dark, 7.0f * sc,
                                   hoverAmt(HitTabQueue), pressedZone_ == HitTabQueue, drawerTab_ == DrawerTab::Queue, sc);
            glass_.drawGlassButton(tabChaptersRect_, L"Chapters", GlassIcon::None, dark, 7.0f * sc,
                                   hoverAmt(HitTabChapters), pressedZone_ == HitTabChapters, drawerTab_ == DrawerTab::Chapters, sc);
            glass_.drawGlassButton(tabLibraryRect_, L"Library", GlassIcon::None, dark, 7.0f * sc,
                                   hoverAmt(HitTabLibrary), pressedZone_ == HitTabLibrary, drawerTab_ == DrawerTab::Library, sc);

            glass_.drawGlassButton(drawerOpenFileRect_, L"File", GlassIcon::PlusFile, dark, 7.0f * sc,
                                   hoverAmt(HitDrawerOpenFile), pressedZone_ == HitDrawerOpenFile, false, sc, true, false, true);
            glass_.drawGlassButton(drawerOpenUrlRect_, L"URL", GlassIcon::LinkUrl, dark, 7.0f * sc,
                                   hoverAmt(HitDrawerOpenUrl), pressedZone_ == HitDrawerOpenUrl, false, sc, false, false, true);
            glass_.drawGlassButton(drawerScanRect_, L"Scan", GlassIcon::ScanFolder, dark, 7.0f * sc,
                                   hoverAmt(HitDrawerScan), pressedZone_ == HitDrawerScan, false, sc, false, false, true);

            const int rowH = dpiScale(52);
            const int rowGap = dpiScale(6);
            const int maxRows = drawerMaxRows();
            const int totalRows = static_cast<int>(drawerRows_.size());
            const int maxScroll = (std::max)(0, totalRows - maxRows);
            drawerScrollOffset_ = std::clamp(drawerScrollOffset_, 0, maxScroll);
            const bool hasScrollbar = totalRows > maxRows;
            const int sbReserve = hasScrollbar ? dpiScale(10) : 0;

            int ry = drawerListRect_.top;
            for (int i = drawerScrollOffset_; i < totalRows && (i - drawerScrollOffset_) < maxRows; ++i) {
                const auto& item = drawerRows_[static_cast<size_t>(i)];
                RECT rowRect{drawerListRect_.left, ry, drawerListRect_.right - sbReserve, ry + rowH};
                const bool isHov = (hoveredZone_ >= HitDrawerRowBase && hoveredRowIndex_ == i);
                if (item.active || isHov) {
                    glass_.drawGlassPanel(rowRect, GlassTier::Interactive, dark, 10.0f * sc,
                                          isHov ? static_cast<float>(hoverZoneBlend_) : 0.0f,
                                          false, item.active, nullptr, item.active);
                }

                const int thumbH = rowH - dpiScale(10);
                const int thumbW = (thumbH * 16) / 9;
                RECT thumbRect{rowRect.left + dpiScale(5), rowRect.top + dpiScale(5),
                               rowRect.left + dpiScale(5) + thumbW, rowRect.bottom - dpiScale(5)};
                glass_.drawGlassPanel(thumbRect, GlassTier::SubtleTrack, dark, 6.0f * sc, 0.0f, false, false, nullptr, false);

                bool hasThumb = false;
                if (!item.location.empty()) {
                    std::lock_guard lock(previewMutex_);
                    if (drawerThumbs_.find(item.location) != drawerThumbs_.end()) {
                        thumbSlots.push_back({{thumbRect.left + 1, thumbRect.top + 1, thumbRect.right - 1, thumbRect.bottom - 1}, item.location});
                        hasThumb = true;
                    }
                }
                if (!hasThumb) {
                    wchar_t idxBuf[16]{};
                    std::swprintf(idxBuf, std::size(idxBuf), L"#%02d", i + 1);
                    glass_.drawText(thumbRect, idxBuf, GlassTextRole::SmallMono, txtMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
                }

                RECT textRect{thumbRect.right + dpiScale(8), rowRect.top + dpiScale(4), rowRect.right - dpiScale(8), rowRect.bottom - dpiScale(20)};
                glass_.drawText(textRect, item.title.c_str(), GlassTextRole::Button, txtMain, DWRITE_TEXT_ALIGNMENT_LEADING);
                if (!item.durationText.empty()) {
                    RECT durRect{thumbRect.right + dpiScale(8), rowRect.bottom - dpiScale(20), rowRect.right - dpiScale(8), rowRect.bottom - dpiScale(4)};
                    glass_.drawText(durRect, item.durationText.c_str(), GlassTextRole::SmallMono, txtMuted, DWRITE_TEXT_ALIGNMENT_LEADING);
                }
                ry += rowH + rowGap;
            }
            if (hasScrollbar) {
                RECT sbTrack{drawerListRect_.right - dpiScale(5), drawerListRect_.top, drawerListRect_.right, drawerListRect_.bottom};
                glass_.drawGlassPanel(sbTrack, GlassTier::SubtleTrack, dark, 2.5f * sc, 0.0f, false, false, nullptr, false);
                const int trackH = sbTrack.bottom - sbTrack.top;
                const int thumbH = (std::max)(dpiScale(20), (trackH * maxRows) / totalRows);
                const int thumbY = sbTrack.top + (maxScroll > 0 ? ((trackH - thumbH) * drawerScrollOffset_) / maxScroll : 0);
                RECT sbThumb{sbTrack.left, thumbY, sbTrack.right, thumbY + thumbH};
                glass_.drawGlassPanel(sbThumb, GlassTier::Interactive, dark, 2.5f * sc, 0.4f, false, true, nullptr, false);
            }
            if (drawerRows_.empty()) {
                glass_.drawText(drawerListRect_, L"Queue is empty — click File or Scan", GlassTextRole::Caption, txtMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
            }
        }

        glass_.endDraw();
    }

    // Paint decoded BGRA queue thumbnails cleanly inside their glass thumbnail frames
    if (!thumbSlots.empty()) {
        std::lock_guard lock(previewMutex_);
        for (const auto& slot : thumbSlots) {
            auto it = drawerThumbs_.find(slot.location);
            if (it != drawerThumbs_.end()) {
                drawBgraFrameToDc(memDc_, slot.rect, it->second);
            }
        }
    }

    BitBlt(targetDc, 0, 0, width, height, memDc_, 0, 0, SRCCOPY);
}

void MainWindow::paintStudioSkeuoTimelineAndDeck(HDC dc, RECT containerRect, bool drawOuterPanel) {
    (void)dc;
    const float sc = static_cast<float>(dpi_ > 0 ? dpi_ : 96) / 96.0f;
    const ThemeMode mode = settings_.theme;
    const bool dark = settings_.darkMode;
    const auto& tok = getStudioSkeuoTokens(mode, dark);
    auto hoverAmt = [&](HitZone z) -> float {
        return (hoveredZone_ == z) ? static_cast<float>(hoverZoneBlend_) : 0.0f;
    };

    if (drawOuterPanel) {
        drawStudioSkeuoPanel(glass_, containerRect, mode, dark, false);
    }

    // Recessed timing well in Skeuomorphic console
    if (tok.isSkeuomorphic) {
        RECT wellRect{timelineTrackRect_.left - dpiScale(4), timelineTrackRect_.top - dpiScale(4),
                      timelineTrackRect_.right + dpiScale(4), timelineTrackRect_.bottom + dpiScale(4)};
        drawStudioSkeuoPanel(glass_, wellRect, mode, dark, true, 5.0f * sc);
    }

    // 1. Seekbar (machined chamfered fader for Skeuomorphic; crisp thin line + cobalt fill for Studio)
    const double displayPos = seekDragging_ ? cachedPositionSec_ : visualPositionSec_;
    const double prog01 = (cachedDurationSec_ > 0.0) ? std::clamp(displayPos / cachedDurationSec_, 0.0, 1.0) : 0.0;
    const double hovR = (cachedDurationSec_ > 0.0 && hoverSeconds_ >= 0.0) ? (hoverSeconds_ / cachedDurationSec_) : 0.0;
    const bool abOn = (cachedDurationSec_ > 0.0 && abPointA_.has_value());
    const double aR = abOn ? (*abPointA_ / cachedDurationSec_) : 0.0;
    const double bR = (abOn && abPointB_.has_value()) ? (*abPointB_ / cachedDurationSec_) : aR;
    drawStudioSkeuoSeekbar(glass_, timelineTrackRect_, prog01, timelineHoverAnim_, hovR,
                           (mouseInsideTimeline_ || seekDragging_) && cachedDurationSec_ > 0.0,
                           abOn, aR, bR, mode, dark, sc);

    // Clickable timecode LCD/mono display
    if (tok.isSkeuomorphic) {
        drawStudioSkeuoPanel(glass_, timecodeRect_, mode, dark, true, 4.0f * sc);
        glass_.drawText(timecodeRect_, timeText_.c_str(), GlassTextRole::SmallMono,
                        hoveredZone_ == HitTimecodeBtn ? tok.accent : tok.textPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);
    } else {
        drawStudioSkeuoButton(glass_, timecodeRect_, timeText_.c_str(), GlassIcon::None, mode, dark,
                              hoverAmt(HitTimecodeBtn), pressedZone_ == HitTimecodeBtn, false, sc,
                              false, false, true);
    }

    // Hairline horizontal groove separating timeline well from transport deck
    if (timelineCardRect_.right > timelineCardRect_.left && controlDeckRect_.top > timelineCardRect_.bottom) {
        RECT divR{containerRect.left + dpiScale(10), controlDeckRect_.top - dpiScale(1),
                  containerRect.right - dpiScale(10), controlDeckRect_.top + dpiScale(1)};
        drawStudioSkeuoDivider(glass_, divR, mode, dark);
    }

    // 2. Transport & Output Controls (silentRest in Minimal Studio; tactile raised keys in Skeuomorphic)
    const bool silent = !tok.isSkeuomorphic;
    drawStudioSkeuoButton(glass_, back10Rect_, nullptr, GlassIcon::Back10, mode, dark,
                          hoverAmt(HitBack10Btn), pressedZone_ == HitBack10Btn, false, sc, false, false, silent);
    const bool isPlaying = playback_ && playback_->state() == PlaybackState::Playing;
    drawStudioSkeuoButton(glass_, playPauseRect_, nullptr, isPlaying ? GlassIcon::Pause : GlassIcon::Play, mode, dark,
                          hoverAmt(HitPlayPauseBtn), pressedZone_ == HitPlayPauseBtn, true, sc, true, false, false);
    drawStudioSkeuoButton(glass_, fwd10Rect_, nullptr, GlassIcon::Fwd10, mode, dark,
                          hoverAmt(HitFwd10Btn), pressedZone_ == HitFwd10Btn, false, sc, false, false, silent);
    drawStudioSkeuoButton(glass_, nextBtnRect_, nullptr, GlassIcon::Next, mode, dark,
                          hoverAmt(HitNextBtn), pressedZone_ == HitNextBtn, false, sc, false, false, silent);

    if (abRepeatRect_.right > abRepeatRect_.left) {
        const wchar_t* abLbl = (abPointA_.has_value() && abPointB_.has_value()) ? L"A–B" : (abPointA_.has_value() ? L"A–" : L"A-B");
        drawStudioSkeuoButton(glass_, abRepeatRect_, abLbl, GlassIcon::None, mode, dark,
                              hoverAmt(HitAbRepeatBtn), pressedZone_ == HitAbRepeatBtn, abPointA_.has_value(), sc, false, false, silent);
    }
    if (shuffleRect_.right > shuffleRect_.left) {
        drawStudioSkeuoButton(glass_, shuffleRect_, nullptr, GlassIcon::Shuffle, mode, dark,
                              hoverAmt(HitShuffleBtn), pressedZone_ == HitShuffleBtn, playlist_.shuffle(), sc, false, false, silent);
    }
    if (repeatRect_.right > repeatRect_.left) {
        const RepeatMode rpt = playlist_.repeatMode();
        const wchar_t* rptLbl = (rpt == RepeatMode::One) ? L"1" : nullptr;
        drawStudioSkeuoButton(glass_, repeatRect_, rptLbl, GlassIcon::Repeat, mode, dark,
                              hoverAmt(HitRepeatBtn), pressedZone_ == HitRepeatBtn, rpt != RepeatMode::Off, sc, false, false, silent);
    }

    drawStudioSkeuoButton(glass_, muteBtnRect_, nullptr, muted_ ? GlassIcon::VolumeMuted : GlassIcon::VolumeHigh,
                          mode, dark, hoverAmt(HitMuteBtn), pressedZone_ == HitMuteBtn,
                          muted_ || settings_.volume > 100, sc, false, muted_, silent);

    if (volumeBlocksRect_.right > volumeBlocksRect_.left) {
        drawStudioSkeuoVolume(glass_, volumeBlocksRect_, settings_.volume, settings_.volumeBoost, muted_, mode, dark, sc);
    }
    if (boostBtnRect_.right > boostBtnRect_.left) {
        drawStudioSkeuoButton(glass_, boostBtnRect_, settings_.volumeBoost ? L"2x" : L"+", GlassIcon::BoostBolt, mode, dark,
                              hoverAmt(HitBoostBtn), pressedZone_ == HitBoostBtn, settings_.volumeBoost, sc, false, settings_.volumeBoost, silent);
    }

    drawStudioSkeuoButton(glass_, subsBtnRect_, nullptr, GlassIcon::Subtitles, mode, dark,
                          hoverAmt(HitSubsBtn), pressedZone_ == HitSubsBtn, subtitlesEnabled_, sc, false, false, silent);
    wchar_t speedLbl[16]{};
    std::swprintf(speedLbl, std::size(speedLbl), L"%.3gx", playbackSpeed_);
    const bool spdMod = std::abs(playbackSpeed_ - 1.0) > 0.01;
    drawStudioSkeuoButton(glass_, speedBtnRect_, speedLbl, GlassIcon::None, mode, dark,
                          hoverAmt(HitSpeedBtn), pressedZone_ == HitSpeedBtn, spdMod, sc, false, false, silent);
    if (snapBtnRect_.right > snapBtnRect_.left) {
        drawStudioSkeuoButton(glass_, snapBtnRect_, nullptr, GlassIcon::Snapshot, mode, dark,
                              hoverAmt(HitSnapBtn), pressedZone_ == HitSnapBtn, false, sc, false, false, silent);
    }
    drawStudioSkeuoButton(glass_, pipBtnRect_, nullptr, GlassIcon::Pip, mode, dark,
                          hoverAmt(HitPipBtn), pressedZone_ == HitPipBtn, pipMode_, sc, false, false, silent);
    drawStudioSkeuoButton(glass_, fullBtnRect_, nullptr, fullscreen_ ? GlassIcon::FullscreenExit : GlassIcon::Fullscreen, mode, dark,
                          hoverAmt(HitFullBtn), pressedZone_ == HitFullBtn, fullscreen_, sc, false, false, silent);
    if (!fullscreen_) {
        const bool drawerShownNow = (drawerRect_.right > drawerRect_.left);
        drawStudioSkeuoButton(glass_, drawerBtnRect_, nullptr, GlassIcon::Sidebar, mode, dark,
                              hoverAmt(HitDrawerBtn), pressedZone_ == HitDrawerBtn, drawerShownNow, sc, false, false, silent);
    }
}

void MainWindow::paintStudioSkeuoHoverPreview(HDC dc, RECT box) {
    const float sc = static_cast<float>(dpi_ > 0 ? dpi_ : 96) / 96.0f;
    const ThemeMode mode = settings_.theme;
    const bool dark = settings_.darkMode;
    const auto& tok = getStudioSkeuoTokens(mode, dark);
    RECT imgR{box.left + dpiScale(7), box.top + dpiScale(7), box.right - dpiScale(7), box.bottom - dpiScale(28)};

    if (glass_.beginDraw(dc, box, sc)) {
        drawStudioSkeuoBackdrop(glass_, box, mode, dark);
        drawStudioSkeuoPanel(glass_, box, mode, dark, false);
        drawStudioSkeuoPanel(glass_, imgR, mode, dark, true, 4.0f * sc);
        glass_.endDraw();
    }

    bool drewPreview = false;
    {
        std::lock_guard lock(previewMutex_);
        if (previewFrame_.width > 0 && !previewFrame_.pixels.empty()) {
            RECT innerImg{imgR.left + 1, imgR.top + 1, imgR.right - 1, imgR.bottom - 1};
            drawBgraFrameToDc(dc, innerImg, previewFrame_);
            drewPreview = true;
        } else if (!currentHasVideo_ && hasAlbumArt_ && albumArt_.width > 0 && !albumArt_.pixels.empty()) {
            RECT innerImg{imgR.left + 1, imgR.top + 1, imgR.right - 1, imgR.bottom - 1};
            drawBgraFrameToDc(dc, innerImg, albumArt_);
            drewPreview = true;
        }
    }

    if (glass_.beginDraw(dc, box, sc)) {
        if (!drewPreview) {
            glass_.drawText(imgR, currentHasVideo_ ? L"Loading preview..." : L"Audio stream", GlassTextRole::Caption, tok.textSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);
        }
        RECT lblR{box.left + dpiScale(8), imgR.bottom + dpiScale(2), box.right - dpiScale(8), box.bottom - dpiScale(4)};
        const double fps = (cachedFps_ > 0.5) ? cachedFps_ : 24.0;
        const long long estFrame = static_cast<long long>(std::llround(hoverSeconds_ * fps));
        const std::wstring lbl = formatDuration(hoverSeconds_) + L"  •  " + std::to_wstring(estFrame) + L"f";
        glass_.drawText(lblR, lbl.c_str(), GlassTextRole::SmallMono, tok.textPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);
        glass_.endDraw();
    }
}

void MainWindow::paintStudioSkeuoMainWindow(HDC targetDc, int width, int height) {
    const float sc = static_cast<float>(dpi_ > 0 ? dpi_ : 96) / 96.0f;
    const ThemeMode mode = settings_.theme;
    const bool dark = settings_.darkMode;
    const auto& tok = getStudioSkeuoTokens(mode, dark);
    auto hoverAmt = [&](HitZone z) -> float {
        return (hoveredZone_ == z) ? static_cast<float>(hoverZoneBlend_) : 0.0f;
    };

    struct ThumbPaintSlot {
        RECT rect;
        std::wstring location;
    };
    std::vector<ThumbPaintSlot> thumbSlots;

    if (glass_.beginDraw(memDc_, {0, 0, width, height}, sc)) {
        if (fullscreen_) {
            drawStudioSkeuoBackdrop(glass_, {0, 0, width, height}, mode, dark);
            glass_.endDraw();
            BitBlt(targetDc, 0, 0, width, height, memDc_, 0, 0, SRCCOPY);
            return;
        }

        drawStudioSkeuoBackdrop(glass_, {0, 0, width, height}, mode, dark);

        if (pipMode_) {
            drawStudioSkeuoPanel(glass_, videoFrameRect_, mode, dark, tok.isSkeuomorphic);
            glass_.endDraw();
            BitBlt(targetDc, 0, 0, width, height, memDc_, 0, 0, SRCCOPY);
            return;
        }

        // 1. Flush Top Navigation Bar (machined studio console bar or quiet flat NLE bar)
        drawStudioSkeuoPanel(glass_, titleBarRect_, mode, dark, false, 0.0f);
        drawStudioSkeuoDivider(glass_, {0, titleBarRect_.bottom - 1, width, titleBarRect_.bottom}, mode, dark);

        const bool silentNav = true;
        drawStudioSkeuoButton(glass_, brandBtnRect_, nullptr, GlassIcon::AuroraPrism, mode, dark,
                              hoverAmt(HitBrandBtn), pressedZone_ == HitBrandBtn, false, sc, false, false, silentNav);
        drawStudioSkeuoButton(glass_, tbFileRect_, L"File", GlassIcon::None, mode, dark,
                              hoverAmt(HitToolbarFile), pressedZone_ == HitToolbarFile, false, sc, false, false, silentNav);
        drawStudioSkeuoButton(glass_, tbPlayRect_, L"Play", GlassIcon::None, mode, dark,
                              hoverAmt(HitToolbarPlay), pressedZone_ == HitToolbarPlay, false, sc, false, false, silentNav);
        drawStudioSkeuoButton(glass_, tbAudioRect_, L"Audio", GlassIcon::None, mode, dark,
                              hoverAmt(HitToolbarAudio), pressedZone_ == HitToolbarAudio, false, sc, false, false, silentNav);
        drawStudioSkeuoButton(glass_, tbSubsRect_, L"Subs", GlassIcon::None, mode, dark,
                              hoverAmt(HitToolbarSubs), pressedZone_ == HitToolbarSubs, false, sc, false, false, silentNav);
        drawStudioSkeuoButton(glass_, tbVideoRect_, L"Video", GlassIcon::None, mode, dark,
                              hoverAmt(HitToolbarVideo), pressedZone_ == HitToolbarVideo, false, sc, false, false, silentNav);
        drawStudioSkeuoButton(glass_, tbToolsRect_, L"Tools", GlassIcon::None, mode, dark,
                              hoverAmt(HitToolbarTools), pressedZone_ == HitToolbarTools, false, sc, false, false, silentNav);
        drawStudioSkeuoButton(glass_, tbThemesRect_, L"Themes", GlassIcon::None, mode, dark,
                              hoverAmt(HitToolbarThemes), pressedZone_ == HitToolbarThemes, false, sc, false, false, silentNav);

        drawStudioSkeuoButton(glass_, tbDarkModeRect_, nullptr, dark ? GlassIcon::Sun : GlassIcon::Moon, mode, dark,
                              hoverAmt(HitToolbarDarkMode), pressedZone_ == HitToolbarDarkMode, dark, sc, false, false, !tok.isSkeuomorphic);
        const bool drawerActuallyShown = (drawerRect_.right > drawerRect_.left);
        drawStudioSkeuoButton(glass_, tbSidebarRect_, nullptr, GlassIcon::Sidebar, mode, dark,
                              hoverAmt(HitToolbarSidebar), pressedZone_ == HitToolbarSidebar, drawerActuallyShown, sc, false, false, !tok.isSkeuomorphic);
        drawStudioSkeuoButton(glass_, openBtnRect_, L"Open", GlassIcon::None, mode, dark,
                              hoverAmt(HitOpenBtn), pressedZone_ == HitOpenBtn, false, sc, tok.isSkeuomorphic, false, false);

        // Filename + restrained studio metadata badges
        if (titleTextRect_.right > titleTextRect_.left) {
            const int availFnW = static_cast<int>(titleTextRect_.right - titleTextRect_.left);
            const int maxFnW = (availFnW > dpiScale(210)) ? (availFnW - dpiScale(165)) : availFnW;
            RECT fnRect{titleTextRect_.left, titleTextRect_.top,
                        (std::min)(titleTextRect_.right, titleTextRect_.left + maxFnW), titleTextRect_.bottom};
            glass_.drawText(fnRect, displayFileName_.c_str(), GlassTextRole::Title, tok.textPrimary, DWRITE_TEXT_ALIGNMENT_LEADING);

            const int approxTextW = (std::min)(maxFnW, static_cast<int>(displayFileName_.size()) * dpiScale(8) + dpiScale(12));
            int bx = fnRect.left + approxTextW;
            const PlaybackState curSt = playback_ ? playback_->state() : PlaybackState::Idle;
            const bool isBusyLoad = (curSt == PlaybackState::Loading || curSt == PlaybackState::Buffering ||
                                     statusText_ == L"Resolving URL...");
            if (isBusyLoad && bx + dpiScale(100) <= titleTextRect_.right) {
                RECT trk{bx, (titleTextRect_.top + titleTextRect_.bottom) / 2 - dpiScale(3),
                         bx + dpiScale(96), (titleTextRect_.top + titleTextRect_.bottom) / 2 + dpiScale(3)};
                const double cyc = static_cast<double>(loadingSweepStep_) / 59.0;
                const double pingPong = (cyc <= 0.5) ? (cyc * 2.0) : ((1.0 - cyc) * 2.0);
                drawStudioSkeuoSeekbar(glass_, trk, pingPong, 0.2, 0.0, false, false, 0.0, 0.0, mode, dark, sc);
            } else {
                for (size_t i = 0; i < metaBadges_.size() && i < 2; ++i) {
                    const int bw = static_cast<int>(metaBadges_[i].size()) * dpiScale(7) + dpiScale(14);
                    if (bx + bw > titleTextRect_.right) break;
                    RECT br{bx, titleTextRect_.top + dpiScale(5), bx + bw, titleTextRect_.bottom - dpiScale(5)};
                    drawStudioSkeuoPanel(glass_, br, mode, dark, tok.isSkeuomorphic, 4.0f * sc);
                    glass_.drawText(br, metaBadges_[i].c_str(), GlassTextRole::SmallMono, tok.textSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);
                    bx += bw + dpiScale(5);
                }
            }
        }

        drawStudioSkeuoButton(glass_, minBtnRect_, nullptr, GlassIcon::Minimize, mode, dark,
                              hoverAmt(HitMinBtn), pressedZone_ == HitMinBtn, false, sc, false, false, !tok.isSkeuomorphic);
        drawStudioSkeuoButton(glass_, theaterBtnRect_, nullptr, GlassIcon::Theater, mode, dark,
                              hoverAmt(HitTheaterBtn), pressedZone_ == HitTheaterBtn, theaterMode_, sc, false, false, !tok.isSkeuomorphic);
        drawStudioSkeuoButton(glass_, closeBtnRect_, nullptr, GlassIcon::Close, mode, dark,
                              hoverAmt(HitCloseBtn), pressedZone_ == HitCloseBtn, false, sc, false, hoveredZone_ == HitCloseBtn, !tok.isSkeuomorphic);

        // 2. Dominant Video Frame (clean 1px hairline surround or recessed hardware bezel, zero thick walls)
        drawStudioSkeuoPanel(glass_, videoFrameRect_, mode, dark, tok.isSkeuomorphic, 4.0f * sc);

        // 3. Playback Control Bay
        RECT dockRect{timelineCardRect_.left, timelineCardRect_.top, controlDeckRect_.right, controlDeckRect_.bottom};
        paintStudioSkeuoTimelineAndDeck(memDc_, dockRect, true);

        // 4. Splitter handle
        if (drawerSplitterRect_.right > drawerSplitterRect_.left) {
            const int gx = (drawerSplitterRect_.left + drawerSplitterRect_.right) / 2;
            const int gy = (drawerSplitterRect_.top + drawerSplitterRect_.bottom) / 2;
            RECT gripR{gx - dpiScale(1), gy - dpiScale(24), gx + dpiScale(2), gy + dpiScale(24)};
            drawStudioSkeuoPanel(glass_, gripR, mode, dark, !drawerResizing_ && hoveredZone_ != HitDrawerSplitter, 2.0f * sc);
        }

        // 5. Right-Hand Drawer (Machined Secondary Tray or Clean Studio Panel)
        if (drawerRect_.right > drawerRect_.left) {
            drawStudioSkeuoPanel(glass_, drawerRect_, mode, dark, false);

            // Segmented tab tray
            RECT segTrack{tabQueueRect_.left - dpiScale(2), tabQueueRect_.top - dpiScale(2),
                          tabLibraryRect_.right + dpiScale(2), tabQueueRect_.bottom + dpiScale(2)};
            drawStudioSkeuoPanel(glass_, segTrack, mode, dark, true, tok.cornerRadiusButton * sc);
            drawStudioSkeuoButton(glass_, tabQueueRect_, L"Queue", GlassIcon::None, mode, dark,
                                  hoverAmt(HitTabQueue), pressedZone_ == HitTabQueue, drawerTab_ == DrawerTab::Queue, sc,
                                  false, false, drawerTab_ != DrawerTab::Queue);
            drawStudioSkeuoButton(glass_, tabChaptersRect_, L"Chapters", GlassIcon::None, mode, dark,
                                  hoverAmt(HitTabChapters), pressedZone_ == HitTabChapters, drawerTab_ == DrawerTab::Chapters, sc,
                                  false, false, drawerTab_ != DrawerTab::Chapters);
            drawStudioSkeuoButton(glass_, tabLibraryRect_, L"Library", GlassIcon::None, mode, dark,
                                  hoverAmt(HitTabLibrary), pressedZone_ == HitTabLibrary, drawerTab_ == DrawerTab::Library, sc,
                                  false, false, drawerTab_ != DrawerTab::Library);

            drawStudioSkeuoButton(glass_, drawerOpenFileRect_, L"File", GlassIcon::PlusFile, mode, dark,
                                  hoverAmt(HitDrawerOpenFile), pressedZone_ == HitDrawerOpenFile, false, sc, false, false, !tok.isSkeuomorphic);
            drawStudioSkeuoButton(glass_, drawerOpenUrlRect_, L"URL", GlassIcon::LinkUrl, mode, dark,
                                  hoverAmt(HitDrawerOpenUrl), pressedZone_ == HitDrawerOpenUrl, false, sc, false, false, !tok.isSkeuomorphic);
            drawStudioSkeuoButton(glass_, drawerScanRect_, L"Scan", GlassIcon::ScanFolder, mode, dark,
                                  hoverAmt(HitDrawerScan), pressedZone_ == HitDrawerScan, false, sc, false, false, !tok.isSkeuomorphic);

            const int rowH = dpiScale(50);
            const int rowGap = dpiScale(tok.isSkeuomorphic ? 6 : 4);
            const int maxRows = drawerMaxRows();
            const int totalRows = static_cast<int>(drawerRows_.size());
            const int maxScroll = (std::max)(0, totalRows - maxRows);
            drawerScrollOffset_ = std::clamp(drawerScrollOffset_, 0, maxScroll);
            const bool hasScrollbar = totalRows > maxRows;
            const int sbReserve = hasScrollbar ? dpiScale(10) : 0;

            int ry = drawerListRect_.top;
            for (int i = drawerScrollOffset_; i < totalRows && (i - drawerScrollOffset_) < maxRows; ++i) {
                const auto& item = drawerRows_[static_cast<size_t>(i)];
                RECT rowRect{drawerListRect_.left, ry, drawerListRect_.right - sbReserve, ry + rowH};
                const bool isHov = (hoveredZone_ >= HitDrawerRowBase && hoveredRowIndex_ == i);
                if (item.active || isHov) {
                    drawStudioSkeuoButton(glass_, rowRect, nullptr, GlassIcon::None, mode, dark,
                                          isHov ? static_cast<float>(hoverZoneBlend_) : 0.0f,
                                          false, item.active, sc, false, false, false);
                    // Minimal Studio crisp left selection bar on active item
                    if (item.active && !tok.isSkeuomorphic) {
                        if (auto* rt = glass_.rt()) {
                            ID2D1SolidColorBrush* ab = nullptr;
                            if (SUCCEEDED(rt->CreateSolidColorBrush(tok.accent, &ab))) {
                                rt->FillRoundedRectangle(D2D1::RoundedRect(
                                    {static_cast<float>(rowRect.left + 2), static_cast<float>(rowRect.top + dpiScale(8)),
                                     static_cast<float>(rowRect.left + 2 + dpiScale(3)), static_cast<float>(rowRect.bottom - dpiScale(8))},
                                    1.5f, 1.5f), ab);
                                ab->Release();
                            }
                        }
                    }
                } else if (!tok.isSkeuomorphic) {
                    drawStudioSkeuoDivider(glass_, {rowRect.left + dpiScale(4), rowRect.bottom + rowGap / 2,
                                                    rowRect.right - dpiScale(4), rowRect.bottom + rowGap / 2 + 1}, mode, dark);
                }

                const int thumbH = rowH - dpiScale(10);
                const int thumbW = (thumbH * 16) / 9;
                RECT thumbRect{rowRect.left + dpiScale(6), rowRect.top + dpiScale(5),
                               rowRect.left + dpiScale(6) + thumbW, rowRect.bottom - dpiScale(5)};
                drawStudioSkeuoPanel(glass_, thumbRect, mode, dark, true, 3.0f * sc);

                bool hasThumb = false;
                if (!item.location.empty()) {
                    std::lock_guard lock(previewMutex_);
                    if (drawerThumbs_.find(item.location) != drawerThumbs_.end()) {
                        thumbSlots.push_back({{thumbRect.left + 1, thumbRect.top + 1, thumbRect.right - 1, thumbRect.bottom - 1}, item.location});
                        hasThumb = true;
                    }
                }
                if (!hasThumb) {
                    wchar_t idxBuf[16]{};
                    std::swprintf(idxBuf, std::size(idxBuf), L"#%02d", i + 1);
                    glass_.drawText(thumbRect, idxBuf, GlassTextRole::SmallMono, tok.textTertiary, DWRITE_TEXT_ALIGNMENT_CENTER);
                }

                RECT textRect{thumbRect.right + dpiScale(8), rowRect.top + dpiScale(4), rowRect.right - dpiScale(8), rowRect.bottom - dpiScale(18)};
                glass_.drawText(textRect, item.title.c_str(), GlassTextRole::Button, tok.textPrimary, DWRITE_TEXT_ALIGNMENT_LEADING);
                if (!item.durationText.empty()) {
                    RECT durRect{thumbRect.right + dpiScale(8), rowRect.bottom - dpiScale(18), rowRect.right - dpiScale(8), rowRect.bottom - dpiScale(4)};
                    glass_.drawText(durRect, item.durationText.c_str(), GlassTextRole::SmallMono, tok.textSecondary, DWRITE_TEXT_ALIGNMENT_LEADING);
                }
                ry += rowH + rowGap;
            }

            if (hasScrollbar) {
                RECT sbTrack{drawerListRect_.right - dpiScale(5), drawerListRect_.top, drawerListRect_.right, drawerListRect_.bottom};
                drawStudioSkeuoPanel(glass_, sbTrack, mode, dark, true, 2.5f * sc);
                const int trackH = sbTrack.bottom - sbTrack.top;
                const int thumbH = (std::max)(dpiScale(20), (trackH * maxRows) / totalRows);
                const int thumbY = sbTrack.top + (maxScroll > 0 ? ((trackH - thumbH) * drawerScrollOffset_) / maxScroll : 0);
                RECT sbThumb{sbTrack.left, thumbY, sbTrack.right, thumbY + thumbH};
                drawStudioSkeuoButton(glass_, sbThumb, nullptr, GlassIcon::None, mode, dark, 0.0f, false, true, sc);
            }
            if (drawerRows_.empty()) {
                glass_.drawText(drawerListRect_, L"Queue is empty — click File or Scan", GlassTextRole::Caption, tok.textSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);
            }
        }

        glass_.endDraw();
    }

    if (!thumbSlots.empty()) {
        std::lock_guard lock(previewMutex_);
        for (const auto& slot : thumbSlots) {
            auto it = drawerThumbs_.find(slot.location);
            if (it != drawerThumbs_.end()) {
                drawBgraFrameToDc(memDc_, slot.rect, it->second);
            }
        }
    }

    BitBlt(targetDc, 0, 0, width, height, memDc_, 0, 0, SRCCOPY);
}

void MainWindow::paintHoverPreviewBox(HDC dc, RECT box) {
    ScopedRenderTheme themeGuard(settings_.theme, settings_.darkMode);
    const ThemePalette& pal = getThemePalette(settings_.theme, settings_.darkMode);
    const int border = dpiScale(pal.borderWidth);
    const int shadow = dpiScale(pal.shadowSize);
    drawBrutalBox(dc, box, pal.accentDeep, pal.border, border, pal.shadow, shadow);

    RECT imgR{box.left + dpiScale(6), box.top + dpiScale(6), box.right - dpiScale(6), box.bottom - dpiScale(34)};
    drawBrutalBox(dc, imgR, RGB(0, 0, 0), pal.border, dpiScale(2), pal.shadow, 0);
    bool drewPreview = false;
    {
        std::lock_guard lock(previewMutex_);
        if (previewFrame_.width > 0 && !previewFrame_.pixels.empty()) {
            RECT innerImg{imgR.left + 2, imgR.top + 2, imgR.right - 2, imgR.bottom - 2};
            drawBgraFrameToDc(dc, innerImg, previewFrame_);
            drewPreview = true;
        } else if (!currentHasVideo_ && hasAlbumArt_ && albumArt_.width > 0 && !albumArt_.pixels.empty()) {
            RECT innerImg{imgR.left + 2, imgR.top + 2, imgR.right - 2, imgR.bottom - 2};
            drawBgraFrameToDc(dc, innerImg, albumArt_);
            drewPreview = true;
        }
    }
    if (!drewPreview) {
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, pal.accentDeep);
        HGDIOBJ oldF = SelectObject(dc, fontSmallMono_);
        DrawTextW(dc, currentHasVideo_ ? L"PREVIEW..." : L"AUDIO STREAM", -1, &imgR, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        SelectObject(dc, oldF);
    }

    RECT lblR{box.left + dpiScale(4), imgR.bottom + dpiScale(2), box.right - dpiScale(4), box.bottom - dpiScale(4)};
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, pal.activeText);
    HGDIOBJ oldF = SelectObject(dc, fontSmallMono_);
    const double fps = (cachedFps_ > 0.5) ? cachedFps_ : 24.0;
    const long long estFrame = static_cast<long long>(std::llround(hoverSeconds_ * fps));
    const std::wstring lbl = formatDuration(hoverSeconds_) + L" | F#" + std::to_wstring(estFrame);
    DrawTextW(dc, lbl.c_str(), -1, &lblR, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(dc, oldF);
}

void MainWindow::paintVinylDeck(HDC targetDc, int width, int height) {
    if (width <= 0 || height <= 0) return;
    ensureVinylBackBuffer(width, height);
    if (!vinylMemDc_ || !vinylBits_) return;

    ScopedRenderTheme themeGuard(settings_.theme, settings_.darkMode);
    const ThemePalette& pal = getThemePalette(settings_.theme, settings_.darkMode);
    const int border = dpiScale(pal.borderWidth);

    const bool wideLayout = width >= dpiScale(520) && height >= dpiScale(240);
    const int diskAreaW = wideLayout ? (width * 52) / 100 : width;
    const int cx = diskAreaW / 2;
    const int cy = height / 2;
    const int maxR = std::max<int>(dpiScale(42), ((std::min)(diskAreaW, height) * 38) / 100);
    const int sleevePad = dpiScale(12);
    RECT platterBox{cx - maxR - sleevePad, cy - maxR - sleevePad, cx + maxR + sleevePad, cy + maxR + sleevePad};

    // 1. Copy pre-rendered static halftone grid, platter frame & concentric dark grooves in one fast blit
    ensureVinylBgCache(width, height, maxR, wideLayout);
    if (vinylBgDc_) {
        BitBlt(vinylMemDc_, 0, 0, width, height, vinylBgDc_, 0, 0, SRCCOPY);
    }
    GdiFlush();

    // 2. Direct-pixel rotated inner label/album-art + fast specular groove sheen (zero trig on dark outer disc)
    uint32_t* dst = static_cast<uint32_t*>(vinylBits_);
    const float cosA = static_cast<float>(std::cos(-vinylAngleRad_));
    const float sinA = static_cast<float>(std::sin(-vinylAngleRad_));
    const float outerR = static_cast<float>(maxR);
    const float labelR = outerR * (hasAlbumArt_ ? 0.56f : 0.44f);
    const float labelR2 = labelR * labelR;
    const float holeR = (std::max)(4.0f, outerR * 0.065f);
    const float holeR2 = holeR * holeR;
    const float rimIn2 = (outerR - 3.0f) * (outerR - 3.0f);

    const int artW = hasAlbumArt_ ? albumArt_.width : 0;
    const int artH = hasAlbumArt_ ? albumArt_.height : 0;
    const uint32_t* artPx = (hasAlbumArt_ && !albumArt_.pixels.empty())
        ? reinterpret_cast<const uint32_t*>(albumArt_.pixels.data())
        : nullptr;

    // Subtle rotated gloss sheen lines on outer grooves using fast DC_PEN without per-pixel atan2/sqrt
    const float sheenCos = static_cast<float>(std::cos(vinylAngleRad_ + 0.6));
    const float sheenSin = static_cast<float>(std::sin(vinylAngleRad_ + 0.6));
    HGDIOBJ oldPen = SelectObject(vinylMemDc_, GetStockObject(DC_PEN));
    SetDCPenColor(vinylMemDc_, RGB(48, 48, 54));
    for (int k = -1; k <= 1; k += 2) {
        const float ux = sheenCos * k;
        const float uy = sheenSin * k;
        MoveToEx(vinylMemDc_, cx + static_cast<int>(ux * (labelR + 4.0f)), cy + static_cast<int>(uy * (labelR + 4.0f)), nullptr);
        LineTo(vinylMemDc_, cx + static_cast<int>(ux * (outerR - 5.0f)), cy + static_cast<int>(uy * (outerR - 5.0f)));
    }
    SelectObject(vinylMemDc_, oldPen);
    GdiFlush();

    const int y0 = std::max<int>(0, cy - static_cast<int>(labelR) - 2);
    const int y1 = std::min<int>(height - 1, cy + static_cast<int>(labelR) + 2);
    const int x0 = std::max<int>(0, cx - static_cast<int>(labelR) - 2);
    const int x1 = std::min<int>(width - 1, cx + static_cast<int>(labelR) + 2);
    (void)rimIn2;

    for (int py = y0; py <= y1; ++py) {
        const float dy = static_cast<float>(py - cy);
        const float dy2 = dy * dy;
        uint32_t* row = dst + py * width;
        for (int px = x0; px <= x1; ++px) {
            const float dx = static_cast<float>(px - cx);
            const float r2 = dx * dx + dy2;
            if (r2 > labelR2) continue;

            if (r2 <= holeR2) {
                row[px] = 0x00FFD23F;  // Yellow spindle
                continue;
            }

            const float rx = dx * cosA - dy * sinA;
            const float ry = dx * sinA + dy * cosA;
            if (artPx && artW > 0 && artH > 0) {
                const float u = (rx / labelR) * 0.5f + 0.5f;
                const float v = (ry / labelR) * 0.5f + 0.5f;
                const int sx = std::clamp<int>(static_cast<int>(u * (artW - 1)), 0, artW - 1);
                const int sy = std::clamp<int>(static_cast<int>(v * (artH - 1)), 0, artH - 1);
                if (r2 > (labelR - 3.0f) * (labelR - 3.0f)) {
                    row[px] = 0x00000000;
                } else {
                    row[px] = artPx[sy * artW + sx] & 0x00FFFFFF;
                }
            } else {
                const float ang = std::atan2(ry, rx);
                const float dist = std::sqrt(r2);
                if (dist > labelR - 3.0f || dist < holeR + 4.0f) {
                    row[px] = 0x00000000;
                } else if (ang >= -0.35f && ang <= 0.35f) {
                    row[px] = 0x00C6F91F;  // Acid lime sector
                } else if (ang >= 1.95f && ang <= 2.65f) {
                    row[px] = 0x00FF4D4D;  // Vermilion sector
                } else if (ang <= -1.95f && ang >= -2.65f) {
                    row[px] = 0x003B5BFF;  // Electric blue sector
                } else if (static_cast<int>(dist / dpiScale(8)) % 2 == 0) {
                    row[px] = 0x00FFD23F;  // Safety yellow rings
                } else {
                    row[px] = 0x00141414;
                }
            }
        }
    }

    // 3. Smoothly animated Neo-Brutalist Pivoting Tonearm
    {
        const double armRatioX = 0.94 - 0.32 * tonearmBlend_;
        const double armRatioY = 0.42 - 0.26 * tonearmBlend_;
        const int pivotX = platterBox.right - dpiScale(18);
        const int pivotY = platterBox.top + dpiScale(18);
        const int armTipX = cx + static_cast<int>(outerR * armRatioX);
        const int armTipY = cy + static_cast<int>(outerR * armRatioY);
        HPEN armPen = CreatePen(PS_SOLID, std::max<int>(4, dpiScale(5)), RGB(255, 210, 63));
        HPEN oldArmPen = static_cast<HPEN>(SelectObject(vinylMemDc_, armPen));
        MoveToEx(vinylMemDc_, pivotX, pivotY, nullptr);
        LineTo(vinylMemDc_, armTipX, armTipY);
        SelectObject(vinylMemDc_, oldArmPen);
        DeleteObject(armPen);
        drawBrutalBox(vinylMemDc_, {pivotX - dpiScale(8), pivotY - dpiScale(8), pivotX + dpiScale(8), pivotY + dpiScale(8)},
                      pal.danger, pal.border, dpiScale(2), pal.shadow, 0);
        drawBrutalBox(vinylMemDc_, {armTipX - dpiScale(6), armTipY - dpiScale(4), armTipX + dpiScale(6), armTipY + dpiScale(6)},
                      pal.lime, pal.border, dpiScale(2), pal.shadow, 0);
    }

    // 4. Audio Deck Metadata Card on right (when wide enough) + crisp reactive meter bars
    if (wideLayout) {
        const int cardX = diskAreaW + dpiScale(10);
        const int cardR = width - dpiScale(24);
        const int cardH = std::min<int>(height - dpiScale(32), dpiScale(220));
        const int cardY = (height - cardH) / 2;
        RECT card{cardX, cardY, cardR, cardY + cardH};
        if (card.right > card.left + dpiScale(120)) {
            drawBrutalBox(vinylMemDc_, card, pal.panel, pal.border, border, pal.accentDeep, dpiScale(5));
            const int inL = card.left + dpiScale(12);
            const int inR = card.right - dpiScale(12);
            SetBkMode(vinylMemDc_, TRANSPARENT);

            RECT tagR{inL, card.top + dpiScale(10), inL + dpiScale(132), card.top + dpiScale(30)};
            const bool isPlaying = playback_ && playback_->state() == PlaybackState::Playing;
            drawBrutalBox(vinylMemDc_, tagR, isPlaying ? pal.lime : pal.accentDeep, pal.border, dpiScale(2), pal.shadow, 0);
            HGDIOBJ oldF = SelectObject(vinylMemDc_, fontSmallMono_);
            SetTextColor(vinylMemDc_, pal.activeText);
            DrawTextW(vinylMemDc_, isPlaying ? L"AUDIO // PLAYING" : L"AUDIO // PAUSED", -1, &tagR, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

            // Subtle 4-bar equalizer indicator at top-right of metadata card
            if (inR - tagR.right > dpiScale(46)) {
                const int barW = dpiScale(6);
                const int barGap = dpiScale(3);
                const int baseBottom = tagR.bottom;
                const int maxBarH = dpiScale(18);
                int bx = inR - (4 * barW + 3 * barGap);
                for (int b = 0; b < 4; ++b) {
                    const double wave = isPlaying
                        ? (0.35 + 0.65 * std::abs(std::sin(vinylAngleRad_ * (3.0 + b * 1.15) + b * 0.9)))
                        : 0.22;
                    const int bh = std::max<int>(dpiScale(4), static_cast<int>(std::lround(maxBarH * wave)));
                    const COLORREF bCol = (b == 3) ? pal.danger : ((b == 2) ? pal.lime : pal.accent);
                    drawBrutalBox(vinylMemDc_, {bx, baseBottom - bh, bx + barW, baseBottom}, bCol, pal.border, dpiScale(1), pal.shadow, 0);
                    bx += barW + barGap;
                }
            }

            RECT ttlR{inL, card.top + dpiScale(42), inR, card.top + dpiScale(94)};
            SelectObject(vinylMemDc_, fontTitle_);
            SetTextColor(vinylMemDc_, pal.text);
            const std::wstring trackTitle = !probedAudioInfo_.title.empty() ? toUpper(probedAudioInfo_.title) : displayFileName_;
            DrawTextW(vinylMemDc_, trackTitle.c_str(), -1, &ttlR, DT_LEFT | DT_WORDBREAK | DT_END_ELLIPSIS | DT_NOPREFIX);

            RECT subR{inL, card.top + dpiScale(98), inR, card.top + dpiScale(130)};
            SelectObject(vinylMemDc_, fontButton_);
            SetTextColor(vinylMemDc_, pal.muted);
            std::wstring subLine;
            if (!probedAudioInfo_.artist.empty()) subLine += toUpper(probedAudioInfo_.artist);
            if (!probedAudioInfo_.album.empty()) {
                if (!subLine.empty()) subLine += L" // ";
                subLine += toUpper(probedAudioInfo_.album);
            }
            if (subLine.empty()) subLine = hasAlbumArt_ ? L"COVER ART EMBEDDED" : L"AURORA AUDIO STAGE";
            DrawTextW(vinylMemDc_, subLine.c_str(), -1, &subR, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);

            RECT specR{inL, card.top + dpiScale(138), inR, card.top + dpiScale(170)};
            SelectObject(vinylMemDc_, fontSmallMono_);
            SetTextColor(vinylMemDc_, pal.text);
            wchar_t specs[128]{};
            std::swprintf(specs, std::size(specs), L"%s  |  %d HZ  |  %dCH  |  %s",
                          toUpper(probedAudioInfo_.audioCodec.empty() ? L"AUDIO" : probedAudioInfo_.audioCodec).c_str(),
                          probedAudioInfo_.audioSampleRate, probedAudioInfo_.audioChannels,
                          timeText_.c_str());
            DrawTextW(vinylMemDc_, specs, -1, &specR, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
            SelectObject(vinylMemDc_, oldF);
        }
    }

    BitBlt(targetDc, 0, 0, width, height, vinylMemDc_, 0, 0, SRCCOPY);
}

MainWindow::HitZone MainWindow::hitTestZone(POINT pt, int* outRowOrStep) const {
    auto inRect = [&](const RECT& rc) { return rc.right > rc.left && rc.bottom > rc.top && PtInRect(&rc, pt) != FALSE; };
    if (inRect(brandBtnRect_)) return HitBrandBtn;
    if (inRect(tbFileRect_)) return HitToolbarFile;
    if (inRect(tbPlayRect_)) return HitToolbarPlay;
    if (inRect(tbAudioRect_)) return HitToolbarAudio;
    if (inRect(tbSubsRect_)) return HitToolbarSubs;
    if (inRect(tbVideoRect_)) return HitToolbarVideo;
    if (inRect(tbToolsRect_)) return HitToolbarTools;
    if (inRect(tbThemesRect_)) return HitToolbarThemes;
    if (inRect(tbDarkModeRect_)) return HitToolbarDarkMode;
    if (inRect(tbSidebarRect_)) return HitToolbarSidebar;
    if (inRect(openBtnRect_)) return HitOpenBtn;
    if (inRect(minBtnRect_)) return HitMinBtn;
    if (inRect(theaterBtnRect_)) return HitTheaterBtn;
    if (inRect(closeBtnRect_)) return HitCloseBtn;
    if (inRect(timelineTrackRect_)) return HitTimeline;
    if (inRect(timecodeRect_)) return HitTimecodeBtn;
    if (inRect(back10Rect_)) return HitBack10Btn;
    if (inRect(playPauseRect_)) return HitPlayPauseBtn;
    if (inRect(fwd10Rect_)) return HitFwd10Btn;
    if (inRect(nextBtnRect_)) return HitNextBtn;
    if (inRect(abRepeatRect_)) return HitAbRepeatBtn;
    if (inRect(shuffleRect_)) return HitShuffleBtn;
    if (inRect(repeatRect_)) return HitRepeatBtn;
    if (inRect(muteBtnRect_)) return HitMuteBtn;
    if (inRect(volumeBlocksRect_)) {
        if (outRowOrStep) {
            const int w = (std::max)(1L, volumeBlocksRect_.right - volumeBlocksRect_.left);
            const int maxVol = settings_.volumeBoost ? 200 : 100;
            const int pct = std::clamp<int>((static_cast<int>(pt.x - volumeBlocksRect_.left) * maxVol) / w, 0, maxVol);
            *outRowOrStep = pct;
        }
        return HitVolumeBlocks;
    }
    if (inRect(boostBtnRect_)) return HitBoostBtn;
    if (inRect(subsBtnRect_)) return HitSubsBtn;
    if (inRect(speedBtnRect_)) return HitSpeedBtn;
    if (inRect(snapBtnRect_)) return HitSnapBtn;
    if (inRect(pipBtnRect_)) return HitPipBtn;
    if (inRect(fullBtnRect_)) return HitFullBtn;
    if (inRect(drawerBtnRect_)) return HitDrawerBtn;
    if (inRect(drawerSplitterRect_)) return HitDrawerSplitter;
    if (inRect(tabQueueRect_)) return HitTabQueue;
    if (inRect(tabChaptersRect_)) return HitTabChapters;
    if (inRect(tabLibraryRect_)) return HitTabLibrary;
    if (inRect(drawerOpenFileRect_)) return HitDrawerOpenFile;
    if (inRect(drawerOpenUrlRect_)) return HitDrawerOpenUrl;
    if (inRect(drawerScanRect_)) return HitDrawerScan;

    if (drawerRect_.right > drawerRect_.left && inRect(drawerListRect_)) {
        const int rowH = dpiScale(52);
        const int rowGap = dpiScale(6);
        const int idx = drawerScrollOffset_ + (pt.y - drawerListRect_.top) / (rowH + rowGap);
        if (idx >= 0 && idx < static_cast<int>(drawerRows_.size())) {
            if (outRowOrStep) *outRowOrStep = idx;
            return HitDrawerRowBase;
        }
    }
    return HitNone;
}

void MainWindow::handleZoneClick(HitZone zone, int param, POINT pt) {
    switch (zone) {
    case HitBrandBtn: {
        POINT scr{brandBtnRect_.left, brandBtnRect_.bottom + dpiScale(2)};
        ClientToScreen(window_, &scr);
        showMainPopupMenu(scr);
        break;
    }
    case HitToolbarFile:
    case HitToolbarPlay:
    case HitToolbarAudio:
    case HitToolbarSubs:
    case HitToolbarVideo:
    case HitToolbarTools:
    case HitToolbarThemes:
        showToolbarMenu(zone);
        break;
    case HitToolbarDarkMode:
        setDarkMode(!settings_.darkMode);
        break;
    case HitToolbarSidebar:
    case HitDrawerBtn:
        toggleDrawer();
        break;
    case HitOpenBtn:
    case HitDrawerOpenFile:
        chooseFile();
        break;
    case HitMinBtn:
        ShowWindow(window_, SW_MINIMIZE);
        break;
    case HitTheaterBtn:
        toggleTheaterMode();
        break;
    case HitCloseBtn:
        DestroyWindow(window_);
        break;
    case HitBack10Btn:
        seekRelative(-10.0);
        break;
    case HitPlayPauseBtn:
        togglePlayback();
        break;
    case HitFwd10Btn:
        seekRelative(10.0);
        break;
    case HitNextBtn:
        playNextItem(true);
        break;
    case HitAbRepeatBtn:
        cycleAbRepeat();
        break;
    case HitShuffleBtn:
        toggleShuffle();
        break;
    case HitRepeatBtn:
        cycleRepeat();
        break;
    case HitMuteBtn:
        toggleMute();
        break;
    case HitVolumeBlocks:
        setVolumePercent(param);
        break;
    case HitTimecodeBtn:
        toggleRemainingTime();
        break;
    case HitBoostBtn:
        toggleVolumeBoost();
        break;
    case HitSubsBtn: {
        POINT anchor{-1, -1};
        HWND host = (fullscreen_ && fullscreenOverlayWnd_) ? fullscreenOverlayWnd_ : window_;
        if (subsBtnRect_.right > subsBtnRect_.left) {
            anchor = {subsBtnRect_.left, subsBtnRect_.top};
            ClientToScreen(host, &anchor);
        }
        openSubtitlePopup(anchor);
        break;
    }
    case HitSpeedBtn:
        openSpeedDialog();
        break;
    case HitSnapBtn:
        captureScreenshot();
        break;
    case HitPipBtn:
        togglePipMode();
        break;
    case HitFullBtn:
        toggleFullscreen();
        break;
    case HitTabQueue:
        drawerTab_ = DrawerTab::Queue;
        drawerScrollOffset_ = 0;
        rebuildDrawerRows();
        break;
    case HitTabChapters:
        drawerTab_ = DrawerTab::Chapters;
        drawerScrollOffset_ = 0;
        rebuildDrawerRows();
        break;
    case HitTabLibrary:
        drawerTab_ = DrawerTab::Library;
        drawerScrollOffset_ = 0;
        rebuildDrawerRows();
        break;
    case HitDrawerOpenUrl:
        openNetworkUrl();
        break;
    case HitDrawerScan:
        scanLibraryFolder();
        break;
    case HitDrawerRowBase:
        if (param >= 0 && param < static_cast<int>(drawerRows_.size())) {
            const auto& row = drawerRows_[static_cast<size_t>(param)];
            if (row.chapterIndex >= 0 && playback_) {
                playback_->jumpToChapter(row.chapterIndex);
            } else if (row.playlistIndex >= 0) {
                playlist_.setCurrentIndex(row.playlistIndex);
                if (const auto* item = playlist_.currentItem()) openPlaylistItem(*item);
            } else if (!row.location.empty()) {
                setSource(row.location);
            }
        }
        break;
    default:
        (void)pt;
        break;
    }
}

void MainWindow::openSources(const std::vector<std::wstring>& sources) {
    if (sources.empty()) return;
    if (sources.size() == 1) {
        setSource(sources[0]);
        return;
    }
    playlist_.clear();
    for (const auto& s : sources) {
        const auto parsed = MediaSource::parse(s);
        if (parsed.succeeded() && parsed.value.kind != MediaSourceKind::Folder) {
            playlist_.addItem({parsed.value, parsed.value.title, 0.0});
        }
    }
    if (!playlist_.empty()) {
        playlist_.setCurrentIndex(0);
        openPlaylistItem(*playlist_.currentItem());
    }
}

void MainWindow::openPlaylistItem(const PlaylistItem& item) {
    if (item.source.isNetwork() && !item.source.resolvedFromWeb && item.source.kind == MediaSourceKind::WebsiteUrl) {
        openNetworkSource(item.source, true, false);
    } else {
        playSource(item.source, false);
    }
}

void MainWindow::setSource(const std::wstring& source) {
    const auto parsed = MediaSource::parse(source);
    if (!parsed.succeeded()) {
        lastError_ = parsed.error;
        setStatusText(parsed.error.userMessage);
        Logger::warn(L"Source rejected: " + parsed.error.formatFull());
        return;
    }

    const MediaSource& mediaSrc = parsed.value;
    if (mediaSrc.kind == MediaSourceKind::Folder) {
        playlist_.clear();
        std::error_code ec;
        for (const auto& entry : std::filesystem::directory_iterator(mediaSrc.location, ec)) {
            if (!entry.is_regular_file(ec)) continue;
            const std::wstring ext = toLower(entry.path().extension().wstring());
            if (MediaSource::isSupportedMediaExtension(ext)) {
                MediaSource itemSrc{entry.path().wstring(), entry.path().filename().wstring(), MediaSourceKind::LocalFile};
                playlist_.addItem({itemSrc, itemSrc.title, 0.0});
            }
        }
        if (!playlist_.empty()) {
            playlist_.setCurrentIndex(0);
            openPlaylistItem(*playlist_.currentItem());
        } else {
            setStatusText(L"Folder has no supported media files");
        }
        return;
    }

    if (mediaSrc.kind == MediaSourceKind::PlaylistFile) {
        const auto loaded = PlaylistManager::loadFromFile(mediaSrc.location);
        if (!loaded.succeeded() || loaded.value.empty()) {
            setStatusText(L"Playlist is empty or could not be loaded");
            return;
        }
        playlist_.clear();
        for (const auto& item : loaded.value) playlist_.addItem(item);
        playlist_.setCurrentIndex(0);
        openPlaylistItem(*playlist_.currentItem());
        return;
    }

    if (mediaSrc.isNetwork()) {
        openNetworkSource(mediaSrc, true, true);
        return;
    }

    playSource(mediaSrc, true);
}

void MainWindow::playSource(const MediaSource& mediaSrc, bool addToPlaylist) {
    if (urlResolveCancel_ && !mediaSrc.resolvedFromWeb) {
        urlResolveCancel_->store(true);
        ++pendingUrlGeneration_;
    }
    saveResumePosition();
    releasePlayer();
    abPointA_.reset();
    abPointB_.reset();
    hasAlbumArt_ = false;
    albumArt_ = {};
    probedAudioInfo_ = {};
    vinylAngleRad_ = 0.0;
    cachedFps_ = 24.0;
    source_ = mediaSrc.location;
    currentMediaSource_ = mediaSrc;
    networkRetryCount_ = 0;
    {
        std::lock_guard lock(previewMutex_);
        previewFrame_ = {};
        cachedNetworkThumb_ = {};
        storyboardCache_.clear();
        previewFrameTimeSec_ = -1.0;
        lastRequestedPreviewSec_ = -1.0;
        pendingPreviewSec_ = -1.0;
        previewPending_ = false;
    }

    displayFileName_ = mediaSrc.title.empty()
        ? toUpper(std::filesystem::path(mediaSrc.location).filename().wstring())
        : toUpper(mediaSrc.title);
    if (displayFileName_.empty()) displayFileName_ = L"NETWORK STREAM";
    metaBadges_.clear();

    if (addToPlaylist) {
        playlist_.clear();
        playlist_.addItem({mediaSrc, mediaSrc.title, 0.0});
        playlist_.setCurrentIndex(0);
    }

    const PlaybackResult result = playback_->openMedia(mediaSrc);
    if (!result.succeeded()) {
        lastError_ = result.error;
        setStatusText(result.error.userMessage);
        Logger::error(result.error.formatFull());
        MessageBoxW(window_, result.error.formatFull().c_str(), L"Playback failed", MB_OK | MB_ICONWARNING);
        return;
    }

    playback_->setVolume(muted_ ? 0.0 : static_cast<double>(settings_.volume) / 100.0);
    playback_->setPlaybackRate(playbackSpeed_);
    const bool audioMode = isKnownAudioExtension(mediaSrc.location) || mediaSrc.isAudioOnly;
    if (audioMode) {
        currentHasVideo_ = false;
        probedAudioInfo_ = {};
        requestAlbumArtAsync(mediaSrc.location, mediaSrc.thumbnailUrl);
    }
    updateStageVisibility();
    setStatusText(L"Loading media...");
    ensureUiAnimTimer();
    rebuildDrawerRows();
    refreshThumbnailsAsync();
    Logger::info(mediaSrc.isNetwork() ? (L"Network source opened: " + sanitizeUrlForLog(mediaSrc.location))
                                      : (L"Local source opened: " + mediaSrc.location));
}

void MainWindow::requestAlbumArtAsync(const std::wstring& mediaPath, const std::wstring& thumbnailUrl) {
    if (mediaPath.empty() || !window_) return;
    HWND targetHwnd = window_;
    std::thread([targetHwnd, mediaPath, thumbnailUrl]() {
        auto payload = std::make_unique<AlbumArtPayload>();
        payload->sourcePath = mediaPath;
        if (!thumbnailUrl.empty() && (thumbnailUrl.rfind(L"http://", 0) == 0 || thumbnailUrl.rfind(L"https://", 0) == 0)) {
            const auto thumb = MediaProber::decodeImageFromUrl(thumbnailUrl, 320);
            if (thumb.succeeded()) payload->art = thumb.value;
        } else if (!thumbnailUrl.empty() && thumbnailUrl.find(L"://") != std::wstring::npos) {
            const auto thumb = MediaProber::extractFrame(thumbnailUrl, 0.0, false, 320);
            if (thumb.succeeded()) payload->art = thumb.value;
        } else if (mediaPath.find(L"://") == std::wstring::npos) {
            const auto probed = MediaProber::probe(mediaPath);
            if (probed.succeeded()) payload->probedInfo = probed.value;
            const auto art = MediaProber::extractAlbumArt(mediaPath, 320);
            if (art.succeeded()) payload->art = art.value;
        }
        PostMessageW(targetHwnd, WM_APP + 7, 0, reinterpret_cast<LPARAM>(payload.release()));
    }).detach();
}

void MainWindow::rebuildDrawerRows() {
    drawerRows_.clear();
    if (drawerTab_ == DrawerTab::Queue) {
        const auto& items = playlist_.items();
        for (size_t i = 0; i < items.size(); ++i) {
            DrawerRowItem r;
            r.title = toUpper(items[i].displayTitle);
            r.durationText = items[i].durationSeconds > 0.0 ? formatDuration(items[i].durationSeconds) : L"MEDIA";
            r.location = items[i].source.location;
            r.active = (static_cast<int>(i) == playlist_.currentIndex());
            r.playlistIndex = static_cast<int>(i);
            drawerRows_.push_back(std::move(r));
        }
    } else if (drawerTab_ == DrawerTab::Chapters) {
        const double cur = cachedPositionSec_;
        int activeCh = -1;
        for (int i = 0; i < static_cast<int>(cachedChapters_.size()); ++i) {
            if (cachedChapters_[static_cast<size_t>(i)].startSeconds <= cur + 0.5) activeCh = i;
        }
        for (int i = 0; i < static_cast<int>(cachedChapters_.size()); ++i) {
            DrawerRowItem r;
            r.title = toUpper(cachedChapters_[static_cast<size_t>(i)].title);
            r.durationText = formatDuration(cachedChapters_[static_cast<size_t>(i)].startSeconds);
            r.startSeconds = cachedChapters_[static_cast<size_t>(i)].startSeconds;
            r.chapterIndex = i;
            r.active = (i == activeCh);
            drawerRows_.push_back(std::move(r));
        }
    } else if (drawerTab_ == DrawerTab::Library && database_.isOpen()) {
        for (const auto& it : database_.queryLibrary(L"", L"", L"recent")) {
            DrawerRowItem r;
            r.title = toUpper(it.title);
            r.durationText = it.durationSeconds > 0.0 ? formatDuration(it.durationSeconds) : toUpper(it.mediaType);
            r.location = it.path;
            r.active = (it.path == source_);
            drawerRows_.push_back(std::move(r));
        }
    }
    requestUiRepaint();
}

void MainWindow::refreshThumbnailsAsync() {
    struct ThumbTask {
        std::wstring location;
        std::wstring thumbUrl;
    };
    std::vector<ThumbTask> tasks;
    const auto& plItems = playlist_.items();
    {
        std::lock_guard lock(previewMutex_);
        for (const auto& row : drawerRows_) {
            if (row.location.empty() || drawerThumbs_.find(row.location) != drawerThumbs_.end()) continue;
            std::wstring thumbUrl;
            if (row.location == currentMediaSource_.location && !currentMediaSource_.thumbnailUrl.empty()) {
                thumbUrl = currentMediaSource_.thumbnailUrl;
            } else {
                for (const auto& pi : plItems) {
                    if (pi.source.location == row.location && !pi.source.thumbnailUrl.empty()) {
                        thumbUrl = pi.source.thumbnailUrl;
                        break;
                    }
                }
            }
            const bool isNet = (row.location.find(L"://") != std::wstring::npos);
            if (!isNet || !thumbUrl.empty()) {
                tasks.push_back({row.location, thumbUrl});
                if (tasks.size() >= 12) break;
            }
        }
    }
    if (tasks.empty()) return;

    const HWND targetHwnd = window_;
    std::thread([this, targetHwnd, tasks = std::move(tasks)]() {
        for (const auto& t : tasks) {
            Result<VideoFrameBgra> frame = (!t.thumbUrl.empty())
                ? MediaProber::decodeImageFromUrl(t.thumbUrl, 160)
                : MediaProber::extractFrame(t.location, 0.2, true, 160);
            if (frame.succeeded()) {
                std::lock_guard lock(previewMutex_);
                drawerThumbs_[t.location] = std::move(frame.value);
            }
        }
        PostMessageW(targetHwnd, WM_APP + 6, 0, 0);
    }).detach();
}

void MainWindow::requestHoverPreviewAsync(double seconds) {
    if (source_.empty()) return;
    {
        std::lock_guard lock(previewMutex_);
        const bool hasFrame = (previewFrame_.width > 0 && !previewFrame_.pixels.empty());
        if (previewInFlight_.load()) {
            pendingPreviewSec_ = seconds;
            previewPending_ = true;
            return;
        }
        if (hasFrame && std::abs(seconds - lastRequestedPreviewSec_) < 0.6) {
            return;
        }
        lastRequestedPreviewSec_ = seconds;
        previewPending_ = false;
    }

    previewInFlight_.store(true);
    const HWND targetHwnd = window_;
    const MediaSource srcSnapshot = currentMediaSource_;
    const double totalDurationSec = cachedDurationSec_;
    std::thread([this, targetHwnd, srcSnapshot, totalDurationSec, seconds]() {
        double targetSec = seconds;
        for (;;) {
            if (srcSnapshot.location.empty()) break;

            VideoFrameBgra decoded;
            const bool isNet = (srcSnapshot.location.find(L"://") != std::wstring::npos);

            // Tier 1: Fast sprite-sheet tile lookup for resolved web streams (YouTube storyboards, etc.)
            if (srcSnapshot.storyboard.valid()) {
                const auto& sb = srcSnapshot.storyboard;
                const int perSheet = sb.rows * sb.columns;
                const double baseSheetDur = sb.fragments.front().durationSeconds > 0.0
                    ? sb.fragments.front().durationSeconds
                    : ((totalDurationSec > 0.0) ? (totalDurationSec / static_cast<double>(sb.fragments.size())) : 60.0);
                const double tileSec = (std::max)(0.25, baseSheetDur / static_cast<double>(perSheet));

                double fragStart = 0.0;
                int fragIdx = static_cast<int>(sb.fragments.size()) - 1;
                for (int fi = 0; fi < static_cast<int>(sb.fragments.size()); ++fi) {
                    const double d = sb.fragments[static_cast<size_t>(fi)].durationSeconds > 0.0
                        ? sb.fragments[static_cast<size_t>(fi)].durationSeconds
                        : baseSheetDur;
                    if (targetSec < fragStart + d || fi == static_cast<int>(sb.fragments.size()) - 1) {
                        fragIdx = fi;
                        break;
                    }
                    fragStart += d;
                }

                VideoFrameBgra sheet;
                {
                    std::lock_guard lock(previewMutex_);
                    auto it = storyboardCache_.find(fragIdx);
                    if (it != storyboardCache_.end()) sheet = it->second;
                }
                if (sheet.width <= 0 || sheet.pixels.empty()) {
                    const auto sheetRes = MediaProber::decodeImageFromUrl(sb.fragments[static_cast<size_t>(fragIdx)].url, 0, 5000);
                    if (sheetRes.succeeded()) {
                        sheet = sheetRes.value;
                        std::lock_guard lock(previewMutex_);
                        if (source_ == srcSnapshot.location) {
                            storyboardCache_[fragIdx] = sheet;
                        }
                    }
                }
                if (sheet.width > 0 && !sheet.pixels.empty()) {
                    const int tileIdx = std::clamp(static_cast<int>((targetSec - fragStart) / tileSec), 0, perSheet - 1);
                    const int col = tileIdx % sb.columns;
                    const int row = tileIdx / sb.columns;
                    const int sx = col * sb.tileWidth;
                    const int sy = row * sb.tileHeight;
                    if (sx < sheet.width && sy < sheet.height) {
                        decoded = MediaProber::cropAndScaleBgra(sheet, sx, sy, sb.tileWidth, sb.tileHeight, 220);
                    }
                }
            }

            // Tier 2: Direct FFmpeg frame seek (local video OR non-storyboard direct HTTPS video)
            if ((decoded.width <= 0 || decoded.pixels.empty()) &&
                (!isNet || (toLower(srcSnapshot.location).find(L".m3u8") == std::wstring::npos && !srcSnapshot.isAudioOnly))) {
                auto frameRes = MediaProber::extractFrame(srcSnapshot.location, targetSec, false, 220);
                if (frameRes.succeeded()) {
                    decoded = std::move(frameRes.value);
                }
            }

            // Tier 3: Network thumbnail fallback (so stream hovers never stall at "PREVIEW...")
            if ((decoded.width <= 0 || decoded.pixels.empty()) && !srcSnapshot.thumbnailUrl.empty()) {
                VideoFrameBgra thumbCopy;
                {
                    std::lock_guard lock(previewMutex_);
                    if (source_ == srcSnapshot.location && cachedNetworkThumb_.width > 0 && !cachedNetworkThumb_.pixels.empty()) {
                        thumbCopy = cachedNetworkThumb_;
                    }
                }
                if (thumbCopy.width <= 0) {
                    const auto thumbRes = MediaProber::decodeImageFromUrl(srcSnapshot.thumbnailUrl, 220, 5000);
                    if (thumbRes.succeeded()) {
                        thumbCopy = thumbRes.value;
                        std::lock_guard lock(previewMutex_);
                        if (source_ == srcSnapshot.location) cachedNetworkThumb_ = thumbCopy;
                    }
                }
                decoded = std::move(thumbCopy);
            }

            bool continuePending = false;
            {
                std::lock_guard lock(previewMutex_);
                if (source_ != srcSnapshot.location) {
                    previewPending_ = false;
                    break;
                }
                if (decoded.width > 0 && !decoded.pixels.empty()) {
                    previewFrame_ = std::move(decoded);
                    previewFrameTimeSec_ = targetSec;
                }
                if (previewPending_ && std::abs(pendingPreviewSec_ - targetSec) >= 0.6) {
                    targetSec = pendingPreviewSec_;
                    lastRequestedPreviewSec_ = targetSec;
                    previewPending_ = false;
                    continuePending = true;
                } else {
                    previewPending_ = false;
                }
            }
            PostMessageW(targetHwnd, WM_APP + 6, 0, 0);
            if (!continuePending) break;
        }
        previewInFlight_.store(false);
    }).detach();
}

LRESULT CALLBACK MainWindow::videoWindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR data) {
    auto* self = reinterpret_cast<MainWindow*>(data);
    if (message == WM_PAINT) {
        if (self && self->playback_ && self->playback_->state() != PlaybackState::Idle) {
            if (!self->currentHasVideo_) {
                PAINTSTRUCT paint{};
                HDC dc = BeginPaint(hwnd, &paint);
                RECT rc{};
                GetClientRect(hwnd, &rc);
                self->paintVinylDeck(dc, rc.right, rc.bottom);
                EndPaint(hwnd, &paint);
                return 0;
            }
            PAINTSTRUCT paint{};
            BeginPaint(hwnd, &paint);
            EndPaint(hwnd, &paint);
            self->playback_->updateVideo(true);
            return 0;
        }
        // Paint themed idle stage
        PAINTSTRUCT paint{};
        HDC dc = BeginPaint(hwnd, &paint);
        RECT rc{};
        GetClientRect(hwnd, &rc);
        if (self && (self->settings_.theme == ThemeMode::Skeuomorphic || self->settings_.theme == ThemeMode::Studio)) {
            const float sc = static_cast<float>(self->dpi_ > 0 ? self->dpi_ : 96) / 96.0f;
            const auto& tok = getStudioSkeuoTokens(self->settings_.theme, self->settings_.darkMode);
            const COLORREF bg = RGB(
                static_cast<int>(tok.panelBot.r * 255.0f),
                static_cast<int>(tok.panelBot.g * 255.0f),
                static_cast<int>(tok.panelBot.b * 255.0f));
            const COLORREF fg = RGB(
                static_cast<int>(tok.textSecondary.r * 255.0f),
                static_cast<int>(tok.textSecondary.g * 255.0f),
                static_cast<int>(tok.textSecondary.b * 255.0f));
            fillSolidRect(dc, rc, bg);
            if (self->fontTitle_) {
                SetBkMode(dc, TRANSPARENT);
                SetTextColor(dc, fg);
                HGDIOBJ oldF = SelectObject(dc, self->fontTitle_);
                const wchar_t* idleMsg = (self->settings_.theme == ThemeMode::Skeuomorphic)
                    ? L"Aurora  ·  Drop media or select Open"
                    : L"Drop media or click Open";
                DrawTextW(dc, idleMsg, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                SelectObject(dc, oldF);
            }
            (void)sc;
            EndPaint(hwnd, &paint);
            return 0;
        }
        const ThemePalette& idlePal = self ? getThemePalette(self->settings_.theme, self->settings_.darkMode)
                                           : getThemePalette(ThemeMode::NeoBrutal, false);
        fillSolidRect(dc, rc, idlePal.surface);
        if (self && self->fontTitle_) {
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, idlePal.accentDeep);
            HGDIOBJ oldF = SelectObject(dc, self->fontTitle_);
            DrawTextW(dc, L"AURORA // DROP MEDIA OR CLICK [OPEN]", -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            SelectObject(dc, oldF);
        }
        EndPaint(hwnd, &paint);
        return 0;
    }
    if (self) {
        if (message == WM_NCHITTEST && self->pipMode_) {
            POINT spt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            RECT wr{};
            GetWindowRect(self->window_, &wr);
            const int edge = self->dpiScale(8);
            if (spt.x < wr.left + edge || spt.x >= wr.right - edge ||
                spt.y < wr.top + edge || spt.y >= wr.bottom - edge) {
                return HTTRANSPARENT;
            }
        }
        if (message == WM_SETCURSOR && LOWORD(lParam) == HTCLIENT) {
        if (self->fullscreen_ && !self->fullscreenControlsVisible_ &&
            self->playback_ && self->playback_->state() == PlaybackState::Playing) {
            SetCursor(nullptr);
            return TRUE;
        }
        SetCursor(getThemeCursor(self->settings_.theme, self->settings_.darkMode, self->dpi_,
                                 self->pipMode_ ? ThemeCursorKind::Hand : ThemeCursorKind::Arrow));
        return TRUE;
    }
    if (message == WM_MOUSEMOVE) {
            POINT spt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            ClientToScreen(hwnd, &spt);
            self->onCursorActivity(spt, true);
        }
        if (message == WM_LBUTTONDOWN && self->pipMode_) {
            POINT spt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            ClientToScreen(hwnd, &spt);
            self->onCursorActivity(spt, true);
            if (DragDetect(hwnd, spt)) {
                ReleaseCapture();
                SendMessageW(self->window_, WM_NCLBUTTONDOWN, HTCAPTION, 0);
                return 0;
            }
        }
        if (message == WM_LBUTTONDBLCLK) {
            if (self->pipMode_) {
                self->togglePipMode();
                if (!IsZoomed(self->window_)) ShowWindow(self->window_, SW_MAXIMIZE);
            } else {
                self->toggleFullscreen();
            }
            return 0;
        }
        if (message == WM_MBUTTONDOWN) {
            self->togglePlayback();
            return 0;
        }
        if (message == WM_RBUTTONUP) {
            POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            ClientToScreen(hwnd, &pt);
            self->showVideoContextMenu(pt);
            return 0;
        }
        if (message == WM_MOUSEWHEEL) {
            SendMessageW(self->window_, WM_MOUSEWHEEL, wParam, lParam);
            return 0;
        }
    }
    const LRESULT result = DefSubclassProc(hwnd, message, wParam, lParam);
    if (message == WM_SIZE && self && self->playback_ && self->playback_->state() != PlaybackState::Idle) {
        if (self->activeResizeDrag_) {
            const ULONGLONG now = GetTickCount64();
            if (now - self->lastSwapResizeTick_ >= 33) {
                if (!self->resizeRedrawQueued_.exchange(true)) {
                    PostMessageW(self->window_, WM_APP + 2, 1, 0);
                }
            } else {
                SetTimer(self->window_, TimerResizeFlush, 40, nullptr);
            }
        } else if (!self->resizeRedrawQueued_.exchange(true)) {
            PostMessageW(self->window_, WM_APP + 2, 1, 0);
        }
    }
    return result;
}

void MainWindow::togglePlayback() {
    if (!playback_ || playback_->state() == PlaybackState::Idle) {
        chooseFile();
        return;
    }
    if (playback_->state() == PlaybackState::Paused ||
        playback_->state() == PlaybackState::Stopped ||
        playback_->state() == PlaybackState::Ended) {
        playback_->play();
        playback_->showOsdMessage(L"PLAY");
    } else {
        playback_->pause();
        playback_->showOsdMessage(L"PAUSED");
    }
    requestUiRepaint();
}

void MainWindow::stopPlayback() {
    saveResumePosition();
    if (playback_) playback_->stop();
    requestUiRepaint();
}

void MainWindow::seekRelative(double seconds) {
    if (!playback_) return;
    const MediaInfo info = playback_->mediaInfo();
    const double current = static_cast<double>(info.position100ns) / 10000000.0;
    const double duration = static_cast<double>(info.duration100ns) / 10000000.0;
    const double target = (std::clamp)(current + seconds, 0.0, duration > 0.0 ? duration : current + seconds);
    playback_->seek(target);
    cachedPositionSec_ = target;
    playback_->showOsdMessage(L"SEEK " + formatDuration(target));
    requestUiRepaint();
}

void MainWindow::setVolumePercent(int pct) {
    const int maxVol = settings_.volumeBoost ? 200 : 100;
    const int value = std::clamp(pct, 0, maxVol);
    muted_ = (value == 0);
    if (value > 0) volumeBeforeMute_ = value;
    settings_.volume = value;
    settings_.muted = muted_;
    if (playback_) {
        playback_->setVolume(static_cast<double>(value) / 100.0);
        playback_->showOsdMessage(L"VOL " + std::to_wstring(value) + L"%");
    }
    requestUiRepaint();
}

void MainWindow::toggleVolumeBoost() {
    settings_.volumeBoost = !settings_.volumeBoost;
    if (!settings_.volumeBoost && settings_.volume > 100) {
        settings_.volume = 100;
        volumeBeforeMute_ = 100;
        if (!muted_ && playback_) playback_->setVolume(1.0);
    }
    if (playback_) {
        playback_->showOsdMessage(settings_.volumeBoost ? L"VOLUME BOOST: 200% ON" : L"VOLUME BOOST: OFF");
    }
    settingsStore_.save(settings_);
    requestUiRepaint();
}

void MainWindow::changeVolume(int delta) {
    setVolumePercent((muted_ ? 0 : settings_.volume) + delta);
}

void MainWindow::toggleMute() {
    if (!playback_) return;
    if (!muted_) {
        volumeBeforeMute_ = (std::max)(1, settings_.volume);
        playback_->setVolume(0.0);
        muted_ = true;
        playback_->showOsdMessage(L"MUTED");
    } else {
        const int maxVol = settings_.volumeBoost ? 200 : 100;
        volumeBeforeMute_ = std::clamp(volumeBeforeMute_, 1, maxVol);
        settings_.volume = volumeBeforeMute_;
        playback_->setVolume(static_cast<double>(volumeBeforeMute_) / 100.0);
        muted_ = false;
        playback_->showOsdMessage(L"VOL " + std::to_wstring(volumeBeforeMute_) + L"%");
    }
    settings_.muted = muted_;
    requestUiRepaint();
}

void MainWindow::setSpeed(double rate) {
    playbackSpeed_ = std::clamp(rate, 0.25, 4.0);
    if (playback_) {
        playback_->setPlaybackRate(playbackSpeed_);
        wchar_t buf[64]{};
        StringCchPrintfW(buf, std::size(buf), L"Speed: %.2gx", playbackSpeed_);
        playback_->showOsdMessage(buf);
        setStatusText(buf);
    }
    requestUiRepaint();
}

void MainWindow::cycleSpeedPreset() {
    static constexpr double cycle[] = {1.0, 1.25, 1.5, 2.0, 0.5, 0.75};
    int idx = 0;
    for (int i = 0; i < static_cast<int>(std::size(cycle)); ++i) {
        if (std::abs(cycle[i] - playbackSpeed_) < 0.02) {
            idx = (i + 1) % static_cast<int>(std::size(cycle));
            break;
        }
    }
    setSpeed(cycle[idx]);
}

void MainWindow::openSpeedDialog() {
    ReleaseCapture();
    POINT anchor{};
    HWND host = (fullscreen_ && fullscreenOverlayWnd_) ? fullscreenOverlayWnd_ : window_;
    if (speedBtnRect_.right > speedBtnRect_.left) {
        anchor = {speedBtnRect_.left, speedBtnRect_.top};
        ClientToScreen(host, &anchor);
    } else {
        RECT wr{};
        GetWindowRect(window_, &wr);
        anchor = {(wr.left + wr.right) / 2, wr.bottom - dpiScale(60)};
    }
    showSpeedControlDialog(window_, anchor, settings_.theme, settings_.darkMode, playbackSpeed_, [this](double r) { setSpeed(r); });
}

void MainWindow::openSubtitlePopup(POINT anchorScreenPt) {
    if (!playback_) return;
    ReleaseCapture();
    if (anchorScreenPt.x < 0) {
        HWND host = (fullscreen_ && fullscreenOverlayWnd_) ? fullscreenOverlayWnd_ : window_;
        if (subsBtnRect_.right > subsBtnRect_.left) {
            anchorScreenPt = {subsBtnRect_.left, subsBtnRect_.top};
            ClientToScreen(host, &anchorScreenPt);
        }
    }
    if (showSubtitleSettingsDialog(window_, *playback_, settings_, anchorScreenPt, [this]() {
        autoLoadLocalSubtitles(source_);
    })) {
        settingsStore_.save(settings_);
    }
    // Sync CC active badge from actual selected subtitle state
    bool anySub = false;
    for (const auto& t : playback_->tracks()) {
        if (t.type == TrackType::Subtitle && t.selected) { anySub = true; break; }
    }
    subtitlesEnabled_ = anySub;
    requestUiRepaint();
}

void MainWindow::setAspectRatio(const std::wstring& aspect) {
    settings_.video.aspectOverride = aspect;
    if (playback_) {
        playback_->applyVideoAdjustments(settings_.video);
        const std::wstring msg = L"ASPECT: " + ((aspect.empty() || aspect == L"-1") ? std::wstring(L"AUTO") : aspect);
        playback_->showOsdMessage(msg);
        setStatusText(msg);
    }
    settingsStore_.save(settings_);
    requestUiRepaint();
}

void MainWindow::cycleAspectRatio() {
    const std::wstring cur = (settings_.video.aspectOverride == L"-1") ? L"" : settings_.video.aspectOverride;
    int nextIdx = 1;
    for (size_t i = 0; i < AspectPresets.size(); ++i) {
        if (cur == AspectPresets[i]) {
            nextIdx = static_cast<int>((i + 1) % AspectPresets.size());
            break;
        }
    }
    setAspectRatio(AspectPresets[static_cast<size_t>(nextIdx)]);
}

void MainWindow::toggleRemainingTime() {
    showRemainingTime_ = !showRemainingTime_;
    setTimeText(formattedTimePair(cachedPositionSec_, cachedDurationSec_));
    requestUiRepaint();
}

std::wstring MainWindow::formattedTimePair(double posSec, double durSec) const {
    if (showRemainingTime_ && durSec > 0.0) {
        const double rem = (std::max)(0.0, durSec - posSec);
        return L"-" + formatDuration(rem) + L" / " + formatDuration(durSec);
    }
    return formatDuration(posSec) + L" / " + formatDuration(durSec);
}

std::wstring MainWindow::shortcutText(const wchar_t* commandName) const {
    auto lookupSingle = [&](const wchar_t* name) -> std::wstring {
        for (const auto& b : settings_.customShortcuts) {
            if (b.commandId == name && !b.keyText.empty()) return b.keyText;
        }
        for (const auto& b : WindowsIntegration::defaultShortcutBindings()) {
            if (b.commandId == name) return b.keyText;
        }
        return {};
    };
    if (std::wcscmp(commandName, L"CommandFullscreen") == 0) {
        const std::wstring fAlt = lookupSingle(L"CommandFullscreenAlt");
        const std::wstring fMain = lookupSingle(L"CommandFullscreen");
        if (!fAlt.empty() && !fMain.empty() && fAlt != fMain) return fAlt + L" / " + fMain;
        return !fAlt.empty() ? fAlt : fMain;
    }
    return lookupSingle(commandName);
}

void MainWindow::toggleSubtitles() {
    if (!playback_) return;
    if (subtitlesEnabled_) {
        playback_->disableSubtitles();
        subtitlesEnabled_ = false;
        playback_->showOsdMessage(L"CC: OFF");
    } else {
        const auto trks = playback_->tracks();
        bool restored = false;
        for (const auto& t : trks) {
            if (t.type == TrackType::Subtitle) {
                playback_->setSubtitleTrack(t.id);
                restored = true;
                break;
            }
        }
        if (restored) {
            subtitlesEnabled_ = true;
            playback_->showOsdMessage(L"CC: ON");
        } else {
            openSubtitlePopup();
        }
    }
    requestUiRepaint();
}

void MainWindow::stepFrame(bool forward) {
    if (!playback_ || playback_->state() == PlaybackState::Idle) return;
    if (forward) playback_->frameStepForward();
    else playback_->frameStepBackward();
    playback_->showOsdMessage(forward ? L"FRAME +1" : L"FRAME -1");
}

void MainWindow::playNextItem(bool manual) {
    if (const PlaylistItem* item = playlist_.next(manual)) {
        openPlaylistItem(*item);
    }
}

void MainWindow::playPrevItem() {
    if (const PlaylistItem* item = playlist_.previous()) {
        openPlaylistItem(*item);
    }
}

void MainWindow::cycleRepeat() {
    const RepeatMode m = playlist_.cycleRepeatMode();
    const wchar_t* label = m == RepeatMode::All ? L"REPEAT: ALL" : (m == RepeatMode::One ? L"REPEAT: ONE" : L"REPEAT: OFF");
    if (playback_) playback_->showOsdMessage(label);
    requestUiRepaint();
}

void MainWindow::toggleShuffle() {
    playlist_.setShuffle(!playlist_.shuffle());
    if (playback_) playback_->showOsdMessage(playlist_.shuffle() ? L"SHUFFLE: ON" : L"SHUFFLE: OFF");
    requestUiRepaint();
}

void MainWindow::cycleAbRepeat() {
    if (!playback_ || playback_->state() == PlaybackState::Idle) return;
    const double pos = cachedPositionSec_;
    if (!abPointA_.has_value()) {
        abPointA_ = pos;
        playback_->showOsdMessage(L"A-B: A=" + formatDuration(pos));
    } else if (!abPointB_.has_value()) {
        if (pos > *abPointA_ + 0.1) {
            abPointB_ = pos;
            playback_->showOsdMessage(L"A-B: " + formatDuration(*abPointA_) + L" -> " + formatDuration(*abPointB_));
        } else {
            abPointA_.reset();
        }
    } else {
        abPointA_.reset();
        abPointB_.reset();
        playback_->showOsdMessage(L"A-B: OFF");
    }
}

void MainWindow::jumpChapter(int delta) {
    if (!playback_) return;
    const auto list = playback_->chapters();
    if (list.empty()) return;
    int currentIdx = 0;
    for (int i = 0; i < static_cast<int>(list.size()); ++i) {
        if (list[static_cast<size_t>(i)].startSeconds <= cachedPositionSec_ + 0.5) currentIdx = i;
    }
    const int target = std::clamp(currentIdx + delta, 0, static_cast<int>(list.size()) - 1);
    playback_->jumpToChapter(target);
    playback_->showOsdMessage(L"CHAPTER: " + list[static_cast<size_t>(target)].title);
    rebuildDrawerRows();
}

void MainWindow::captureScreenshot() {
    if (!playback_ || playback_->state() == PlaybackState::Idle) return;
    std::filesystem::path dir = settings_.screenshotDir;
    if (dir.empty()) {
        PWSTR pics = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Pictures, 0, nullptr, &pics)) && pics) {
            dir = std::filesystem::path(pics) / L"AuroraPlayer" / L"Screenshots";
            CoTaskMemFree(pics);
        } else {
            dir = std::filesystem::current_path() / L"Screenshots";
        }
    }
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t name[64]{};
    std::swprintf(name, std::size(name), L"aurora-%04u%02u%02u-%02u%02u%02u.png",
                  st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    const auto outPath = dir / name;
    const auto res = playback_->takeScreenshot(outPath.wstring());
    if (res.succeeded()) {
        const std::wstring msg = L"Screenshot saved: " + outPath.filename().wstring();
        setStatusText(msg);
        playback_->showOsdMessage(msg);
        Logger::info(L"Screenshot saved to " + outPath.wstring());
    } else {
        setStatusText(res.error.userMessage);
    }
}

void MainWindow::toggleStatsOsd() {
    statsOsdEnabled_ = !statsOsdEnabled_;
    if (playback_ && !statsOsdEnabled_) playback_->showOsdMessage(L"Stats OSD: Off", 800);
}

void MainWindow::showStatsDialog() {
    if (playback_) showPlaybackStatsDialog(window_, *playback_, settings_.theme, settings_.darkMode);
}

void MainWindow::togglePipMode() {
    if (fullscreen_) toggleFullscreen();
    pipMode_ = !pipMode_;
    if (pipMode_) {
        pipSavedPlacement_.length = sizeof(pipSavedPlacement_);
        GetWindowPlacement(window_, &pipSavedPlacement_);
        MONITORINFO mi{sizeof(mi)};
        GetMonitorInfoW(MonitorFromWindow(window_, MONITOR_DEFAULTTONEAREST), &mi);
        const int pw = dpiScale(440);
        const int ph = dpiScale(254);
        SetWindowPos(window_, HWND_TOPMOST, mi.rcWork.right - pw - dpiScale(20), mi.rcWork.bottom - ph - dpiScale(20),
                     pw, ph, SWP_FRAMECHANGED);
        pipControlsVisible_ = true;
        lastPipHoverTick_ = GetTickCount64();
    } else {
        pipControlsVisible_ = false;
        SetWindowPos(window_, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_FRAMECHANGED);
        SetWindowPlacement(window_, &pipSavedPlacement_);
    }
    syncGlassWindowChrome();
    recomputeLayout();
    requestUiRepaint();
}

void MainWindow::toggleTheaterMode() {
    if (fullscreen_) toggleFullscreen();
    if (pipMode_) togglePipMode();
    theaterMode_ = !theaterMode_;
    recomputeLayout();
    RedrawWindow(window_, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_NOERASE);
    if (playback_ && currentHasVideo_ && playback_->state() != PlaybackState::Idle) {
        playback_->updateVideo(true);
    } else if (vinylSurface_ && !currentHasVideo_) {
        RedrawWindow(vinylSurface_, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_NOERASE);
    }
}

void MainWindow::applyThemeVisuals() {
    settingsStore_.save(settings_);
    releaseVinylBgCache();
    releaseAmbientAura();
    syncGlassWindowChrome();
    recomputeLayout();
    RedrawWindow(window_, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_NOERASE);
    syncHoverPreviewWindow();
    syncPipOverlayWindow();
    syncFullscreenOverlayWindow();
    if (playback_ && currentHasVideo_ && playback_->state() != PlaybackState::Idle) {
        playback_->updateVideo(true);
    } else if (vinylSurface_ && !currentHasVideo_ && IsWindowVisible(vinylSurface_)) {
        RedrawWindow(vinylSurface_, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_NOERASE);
    } else if (surface_ && IsWindowVisible(surface_)) {
        RedrawWindow(surface_, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_NOERASE);
    }
}

void MainWindow::setTheme(ThemeMode mode) {
    if (settings_.theme == mode) return;
    settings_.theme = mode;
    applyThemeVisuals();
}

void MainWindow::setDarkMode(bool dark) {
    if (settings_.darkMode == dark) return;
    settings_.darkMode = dark;
    applyThemeVisuals();
}

void MainWindow::toggleDrawer() {
    if (theaterMode_ && !drawerVisible_) {
        theaterMode_ = false;
        drawerVisible_ = true;
    } else if (theaterMode_ && drawerVisible_) {
        theaterMode_ = false;
    } else {
        drawerVisible_ = !drawerVisible_;
    }
    settings_.sidebarVisible = drawerVisible_;
    settingsStore_.save(settings_);
    recomputeLayout();
    RedrawWindow(window_, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_NOERASE);
    if (playback_ && currentHasVideo_ && playback_->state() != PlaybackState::Idle) {
        playback_->updateVideo(true);
    }
}

void MainWindow::toggleFullscreen() {
    if (!window_) return;
    if (pipMode_) togglePipMode();
    if (!fullscreen_) {
        windowedStyle_ = GetWindowLongPtrW(window_, GWL_STYLE);
        windowedPlacement_.length = sizeof(windowedPlacement_);
        GetWindowPlacement(window_, &windowedPlacement_);
        MONITORINFO monitor{sizeof(monitor)};
        GetMonitorInfoW(MonitorFromWindow(window_, MONITOR_DEFAULTTONEAREST), &monitor);
        fullscreen_ = true;
        fullscreenControlsVisible_ = true;
        lastMouseActivityTick_ = GetTickCount64();
        GetCursorPos(&lastMouseScreenPt_);
        SetWindowLongPtrW(window_, GWL_STYLE, WS_POPUP | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS);
        SetWindowPos(window_, HWND_TOP, monitor.rcMonitor.left, monitor.rcMonitor.top,
                     monitor.rcMonitor.right - monitor.rcMonitor.left, monitor.rcMonitor.bottom - monitor.rcMonitor.top,
                     SWP_FRAMECHANGED | SWP_NOOWNERZORDER);
    } else {
        fullscreen_ = false;
        fullscreenControlsVisible_ = true;
        SetWindowLongPtrW(window_, GWL_STYLE, windowedStyle_);
        SetWindowPlacement(window_, &windowedPlacement_);
        SetWindowPos(window_, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    }
    recomputeLayout();
    requestUiRepaint();
}

void MainWindow::showToolbarMenu(HitZone zone) {
    RECT anchor = brandBtnRect_;
    std::vector<BrutalMenuAction> items;

    if (zone == HitToolbarFile) {
        anchor = tbFileRect_;
        items.push_back({L"Open File...", shortcutText(L"CommandOpen"), MenuOpenFile});
        items.push_back({L"Open Folder...", L"", MenuOpenFolder});
        items.push_back({L"Open Network URL / Stream...", shortcutText(L"CommandOpenUrl"), CommandOpenUrl});
        items.push_back({L"", L"", 0, false, true});
        items.push_back({L"Bookmarks...", shortcutText(L"CommandBookmarks"), CommandBookmarks});
        items.push_back({L"Toggle Side Drawer", shortcutText(L"CommandToggleDrawer"), CommandToggleDrawer, drawerVisible_});
        items.push_back({L"", L"", 0, false, true});
        items.push_back({L"Exit Aurora", L"Alt+F4", MenuExit});
    } else if (zone == HitToolbarPlay) {
        anchor = tbPlayRect_;
        items.push_back({L"Play / Pause", shortcutText(L"CommandTogglePlayback"), CommandTogglePlayback, playback_ && playback_->state() == PlaybackState::Playing});
        items.push_back({L"Stop", shortcutText(L"CommandStop"), CommandStop});
        items.push_back({L"Step Frame Forward", shortcutText(L"CommandFrameStepForward"), CommandFrameStepForward});
        items.push_back({L"Step Frame Backward", shortcutText(L"CommandFrameStepBackward"), CommandFrameStepBackward});
        items.push_back({L"Speed Slider & Presets...", L"", CommandSpeedDialog});
        {
            BrutalMenuAction sp;
            sp.label = L"Quick Speed";
            sp.dynamicValue = [this]() {
                wchar_t b[32]{};
                std::swprintf(b, std::size(b), L"%.2gx", playbackSpeed_);
                return std::wstring(b);
            };
            sp.inlineChips.push_back({L"0.5x", [this]() { setSpeed(0.5); }});
            sp.inlineChips.push_back({L"1.0x", [this]() { setSpeed(1.0); }, true});
            sp.inlineChips.push_back({L"1.5x", [this]() { setSpeed(1.5); }});
            sp.inlineChips.push_back({L"2.0x", [this]() { setSpeed(2.0); }});
            items.push_back(std::move(sp));
        }
        {
            BrutalMenuAction ab;
            ab.label = L"A -> B Repeat";
            ab.dynamicValue = [this]() -> std::wstring {
                if (abPointA_ && abPointB_) return formatDuration(*abPointA_) + L"-" + formatDuration(*abPointB_);
                if (abPointA_) return L"A=" + formatDuration(*abPointA_);
                return L"OFF";
            };
            ab.inlineChips.push_back({L"SET A/B", [this]() { cycleAbRepeat(); }, true});
            ab.inlineChips.push_back({L"CLEAR", [this]() { abPointA_.reset(); abPointB_.reset(); requestUiRepaint(); }});
            items.push_back(std::move(ab));
        }
        items.push_back({L"Shuffle Queue", shortcutText(L"CommandToggleShuffle"), CommandToggleShuffle, playlist_.shuffle()});
        items.push_back({L"Cycle Repeat (Off/All/One)", shortcutText(L"CommandCycleRepeat"), CommandCycleRepeat, playlist_.repeatMode() != RepeatMode::Off});
        items.push_back({L"", L"", 0, false, true});
        items.push_back({L"Save Snapshot Frame", shortcutText(L"CommandScreenshot"), CommandScreenshot});
        items.push_back({L"Media Information...", shortcutText(L"CommandMediaInfo"), CommandMediaInfo});
        items.push_back({L"Playback Statistics...", shortcutText(L"CommandStatsDialog"), CommandStatsDialog});
    } else if (zone == HitToolbarAudio) {
        anchor = tbAudioRect_;
        items.push_back({L"Audio Tracks & Output Device...", L"", CommandAudioDialog});
        items.push_back({L"10-Band Parametric Equalizer...", L"", CommandAudioEqualizer});
        items.push_back({L"Mute Audio", shortcutText(L"CommandMute"), CommandMute, muted_});
        {
            BrutalMenuAction vol;
            vol.label = L"Volume & Boost";
            vol.dynamicValue = [this]() { return std::to_wstring(settings_.volume) + L"%"; };
            vol.inlineChips.push_back({L"-10%", [this]() { changeVolume(-10); }});
            vol.inlineChips.push_back({L"+10%", [this]() { changeVolume(10); }});
            vol.inlineChips.push_back({L"BOOST 200%", [this]() { toggleVolumeBoost(); }, true});
            items.push_back(std::move(vol));
        }
        {
            BrutalMenuAction ad;
            ad.label = L"Audio Delay";
            ad.dynamicValue = [this]() {
                const int ms = static_cast<int>(std::lround(settings_.audioDelaySeconds * 1000.0));
                return (ms > 0 ? L"+" : L"") + std::to_wstring(ms) + L" ms";
            };
            auto setDelay = [this](double d) {
                settings_.audioDelaySeconds = std::clamp(d, -30.0, 30.0);
                if (playback_) playback_->setAudioDelay(settings_.audioDelaySeconds);
                settingsStore_.save(settings_);
            };
            ad.inlineChips.push_back({L"-100", [this, setDelay]() { setDelay(settings_.audioDelaySeconds - 0.1); }});
            ad.inlineChips.push_back({L"-50", [this, setDelay]() { setDelay(settings_.audioDelaySeconds - 0.05); }});
            ad.inlineChips.push_back({L"0", [setDelay]() { setDelay(0.0); }, true});
            ad.inlineChips.push_back({L"+50", [this, setDelay]() { setDelay(settings_.audioDelaySeconds + 0.05); }});
            ad.inlineChips.push_back({L"+100", [this, setDelay]() { setDelay(settings_.audioDelaySeconds + 0.1); }});
            items.push_back(std::move(ad));
        }
    } else if (zone == HitToolbarSubs) {
        anchor = tbSubsRect_;
        items.push_back({L"Subtitles & Styling Popup...", L"", CommandSubtitleDialog});
        items.push_back({L"Add External Subtitle File...", L"", CommandLoadExternalSub});
        items.push_back({L"Auto-Scan Folder Subtitles", L"", MenuAutoScanSubs});
        items.push_back({L"Toggle Subtitles (CC)", shortcutText(L"CommandToggleSubtitles"), CommandToggleSubtitles, subtitlesEnabled_});
        {
            BrutalMenuAction sd;
            sd.label = L"Subtitle Delay";
            sd.dynamicValue = [this]() {
                const int ms = static_cast<int>(std::lround(settings_.subtitleDelaySeconds * 1000.0));
                return (ms > 0 ? L"+" : L"") + std::to_wstring(ms) + L" ms";
            };
            auto setSubDelay = [this](double d) {
                settings_.subtitleDelaySeconds = std::clamp(d, -60.0, 60.0);
                if (playback_) playback_->setSubtitleDelay(settings_.subtitleDelaySeconds);
                settingsStore_.save(settings_);
            };
            sd.inlineChips.push_back({L"-500", [this, setSubDelay]() { setSubDelay(settings_.subtitleDelaySeconds - 0.5); }});
            sd.inlineChips.push_back({L"-100", [this, setSubDelay]() { setSubDelay(settings_.subtitleDelaySeconds - 0.1); }});
            sd.inlineChips.push_back({L"0", [setSubDelay]() { setSubDelay(0.0); }, true});
            sd.inlineChips.push_back({L"+100", [this, setSubDelay]() { setSubDelay(settings_.subtitleDelaySeconds + 0.1); }});
            sd.inlineChips.push_back({L"+500", [this, setSubDelay]() { setSubDelay(settings_.subtitleDelaySeconds + 0.5); }});
            items.push_back(std::move(sd));
        }
    } else if (zone == HitToolbarVideo) {
        anchor = tbVideoRect_;
        items.push_back({L"Video Adjustments, HDR & Shaders...", L"", CommandVideoDialog});
        {
            BrutalMenuAction asp;
            asp.label = L"Aspect Ratio";
            asp.dynamicValue = [this]() -> std::wstring {
                return (settings_.video.aspectOverride.empty() || settings_.video.aspectOverride == L"-1") ? L"AUTO" : settings_.video.aspectOverride;
            };
            const bool isAuto = settings_.video.aspectOverride.empty() || settings_.video.aspectOverride == L"-1";
            asp.inlineChips.push_back({L"AUTO", [this]() { setAspectRatio(L""); }, isAuto});
            asp.inlineChips.push_back({L"16:9", [this]() { setAspectRatio(L"16:9"); }, settings_.video.aspectOverride == L"16:9"});
            asp.inlineChips.push_back({L"4:3", [this]() { setAspectRatio(L"4:3"); }, settings_.video.aspectOverride == L"4:3"});
            asp.inlineChips.push_back({L"21:9", [this]() { setAspectRatio(L"21:9"); }, settings_.video.aspectOverride == L"21:9"});
            asp.inlineChips.push_back({L"1:1", [this]() { setAspectRatio(L"1:1"); }, settings_.video.aspectOverride == L"1:1"});
            items.push_back(std::move(asp));
        }
        items.push_back({L"Cycle Aspect Ratio", shortcutText(L"CommandCycleAspectRatio"), CommandCycleAspectRatio});
        items.push_back({L"Hardware Decoding", L"", CommandToggleHwdec, settings_.video.hwdecMode != L"no"});
        items.push_back({L"Deinterlace", L"", CommandToggleDeinterlace, settings_.video.deinterlace});
        {
            BrutalMenuAction rot;
            rot.label = L"Orientation";
            rot.dynamicValue = [this]() { return std::to_wstring(settings_.video.rotateDegrees) + L" deg"; };
            rot.inlineChips.push_back({L"+90", [this]() {
                settings_.video.rotateDegrees = (settings_.video.rotateDegrees + 90) % 360;
                if (playback_) playback_->applyVideoAdjustments(settings_.video);
                settingsStore_.save(settings_);
            }, true});
            rot.inlineChips.push_back({L"RESET", [this]() {
                settings_.video.rotateDegrees = 0;
                if (playback_) playback_->applyVideoAdjustments(settings_.video);
                settingsStore_.save(settings_);
            }});
            items.push_back(std::move(rot));
        }
        items.push_back({L"", L"", 0, false, true});
        items.push_back({L"Theater Mode", shortcutText(L"CommandToggleTheater"), CommandToggleTheater, theaterMode_});
        items.push_back({L"Picture-in-Picture", shortcutText(L"CommandTogglePip"), CommandTogglePip, pipMode_});
        items.push_back({L"Fullscreen", shortcutText(L"CommandFullscreen"), CommandFullscreen, fullscreen_});
    } else if (zone == HitToolbarTools) {
        anchor = tbToolsRect_;
        items.push_back({L"Convert, Record & Contact Sheet...", L"", CommandUtilities});
        items.push_back({L"Command Palette...", shortcutText(L"CommandPalette"), CommandPalette});
        items.push_back({L"Profiles, Config & Plugins...", L"", CommandProfilesPlugins});
        items.push_back({L"Engine Safe Property Inspector...", L"", CommandPropertyInspector});
        items.push_back({L"Diagnostics & Logs...", L"", CommandDiagnosticsLogs});
        items.push_back({L"", L"", 0, false, true});
        items.push_back({L"Preferences & Keybinds...", L"", CommandPreferences});
        items.push_back({L"Dark Mode (All Themes)", L"", CommandToggleTheme, settings_.darkMode});
        items.push_back({L"Check for Updates...", L"", CommandCheckUpdates});
        items.push_back({L"About Aurora", L"", MenuAbout});
    } else if (zone == HitToolbarThemes) {
        anchor = tbThemesRect_;
        items.push_back({L"Neo-Brutalist (Default)", L"", CommandThemeNeoBrutal, settings_.theme == ThemeMode::NeoBrutal});
        items.push_back({L"Restrained Skeuomorphic", L"", CommandThemeSkeuomorphic, settings_.theme == ThemeMode::Skeuomorphic});
        items.push_back({L"Liquid Glass", L"", CommandThemeLiquidGlass, settings_.theme == ThemeMode::LiquidGlass});
        items.push_back({L"Minimal Studio", L"", CommandThemeStudio, settings_.theme == ThemeMode::Studio});
        items.push_back({L"", L"", 0, false, true});
        items.push_back({L"Dark Mode", L"", CommandToggleTheme, settings_.darkMode});
    }

    if (items.empty()) return;
    ReleaseCapture();
    POINT scr{anchor.left, anchor.bottom + dpiScale(2)};
    ClientToScreen(window_, &scr);
    const int cmd = showBrutalPopupMenu(window_, scr, items, settings_.theme, settings_.darkMode);
    if (cmd > 0) PostMessageW(window_, WM_COMMAND, static_cast<WPARAM>(cmd), 0);
}

void MainWindow::showMainPopupMenu(POINT screenPt) {
    ReleaseCapture();
    std::vector<BrutalMenuAction> items = {
        {L"Open File...", shortcutText(L"CommandOpen"), MenuOpenFile},
        {L"Open Folder...", L"", MenuOpenFolder},
        {L"Open Network URL...", shortcutText(L"CommandOpenUrl"), CommandOpenUrl},
        {L"", L"", 0, false, true},
        {L"Play / Pause", shortcutText(L"CommandTogglePlayback"), CommandTogglePlayback},
        {L"Speed Slider & Custom...", L"", CommandSpeedDialog},
        {L"Cycle Aspect Ratio", shortcutText(L"CommandCycleAspectRatio"), CommandCycleAspectRatio},
        {L"Subtitles & Styling...", L"", CommandSubtitleDialog},
        {L"Toggle Side Drawer", shortcutText(L"CommandToggleDrawer"), CommandToggleDrawer, drawerVisible_},
        {L"", L"", 0, false, true},
        {L"Preferences & Keybinds...", L"", CommandPreferences},
        {L"About Aurora", L"", MenuAbout},
        {L"Exit Aurora", L"Alt+F4", MenuExit}
    };
    const int cmd = showBrutalPopupMenu(window_, screenPt, items, settings_.theme, settings_.darkMode);
    if (cmd > 0) PostMessageW(window_, WM_COMMAND, static_cast<WPARAM>(cmd), 0);
}

void MainWindow::showVideoContextMenu(POINT screenPt) {
    ReleaseCapture();
    std::vector<BrutalMenuAction> items = {
        {L"Play / Pause", shortcutText(L"CommandTogglePlayback"), CommandTogglePlayback},
        {L"Stop", shortcutText(L"CommandStop"), CommandStop},
        {L"", L"", 0, false, true},
        {L"Speed Slider & Presets...", L"", CommandSpeedDialog},
        {L"Cycle Aspect Ratio", shortcutText(L"CommandCycleAspectRatio"), CommandCycleAspectRatio},
        {L"Subtitles & Styling...", L"", CommandSubtitleDialog},
        {L"Audio Tracks & EQ...", L"", CommandAudioDialog},
        {L"Video & Shaders...", L"", CommandVideoDialog},
        {L"", L"", 0, false, true},
        {L"Save Snapshot Frame", shortcutText(L"CommandScreenshot"), CommandScreenshot},
        {L"Picture-in-Picture", shortcutText(L"CommandTogglePip"), CommandTogglePip, pipMode_},
        {fullscreen_ ? L"Exit Fullscreen" : L"Fullscreen", shortcutText(L"CommandFullscreen"), CommandFullscreen, fullscreen_}
    };
    const int cmd = showBrutalPopupMenu(window_, screenPt, items, settings_.theme, settings_.darkMode);
    if (cmd > 0) PostMessageW(window_, WM_COMMAND, static_cast<WPARAM>(cmd), 0);
}

void MainWindow::showMediaInfo() {
    if (!playback_ || playback_->state() == PlaybackState::Idle) {
        MessageBoxW(window_, L"Open a media file to view its stream information.", L"Media information", MB_OK | MB_ICONINFORMATION);
        return;
    }
    MediaInfo info = playback_->mediaInfo();
    if (!probedAudioInfo_.audioCodec.empty() || !probedAudioInfo_.videoCodec.empty() || !probedAudioInfo_.artist.empty()) {
        if (info.artist.empty()) info.artist = probedAudioInfo_.artist;
        if (info.album.empty()) info.album = probedAudioInfo_.album;
        if (info.container.empty()) info.container = probedAudioInfo_.container;
        if (info.videoCodec.empty()) info.videoCodec = probedAudioInfo_.videoCodec;
        if (info.audioCodec.empty()) info.audioCodec = probedAudioInfo_.audioCodec;
    }
    showMediaInfoDialog(window_, info, source_, settings_.theme, settings_.darkMode);
}

void MainWindow::updatePlaybackPosition() {
    if (!playback_) return;
    const PlaybackState curState = playback_->state();
    if (curState == PlaybackState::Idle) return;

    const MediaInfo info = playback_->mediaInfo();
    if (info.duration100ns > 0) {
        cachedDurationSec_ = static_cast<double>(info.duration100ns) / 10000000.0;
        if (!seekDragging_) {
            cachedPositionSec_ = static_cast<double>(info.position100ns) / 10000000.0;
            if (std::abs(cachedPositionSec_ - visualPositionSec_) <= 2.5) {
                visualPositionSec_ = cachedPositionSec_;
            } else {
                ensureUiAnimTimer();
            }
        }
        if (abPointA_.has_value() && abPointB_.has_value() && cachedPositionSec_ >= *abPointB_) {
            playback_->seek(*abPointA_);
        }
        const std::wstring text = formattedTimePair(cachedPositionSec_, cachedDurationSec_);
        const int innerW = std::max<int>(1, static_cast<int>(timelineTrackRect_.right - timelineTrackRect_.left) - dpiScale(4));
        const int headW = dpiScale(14);
        const int fillW = static_cast<int>(std::lround(innerW * std::clamp(visualPositionSec_ / cachedDurationSec_, 0.0, 1.0)));
        const int nextHeadX = std::clamp<int>(timelineTrackRect_.left + dpiScale(2) + fillW - headW / 2,
                                              static_cast<int>(timelineTrackRect_.left),
                                              static_cast<int>(timelineTrackRect_.right) - headW);
        if (text != timeText_ || nextHeadX != lastPlayheadPx_) {
            if (text != timeText_) setTimeText(text);
            requestUiRepaint();
        }
        const int pct = static_cast<int>(std::clamp((cachedPositionSec_ * 100.0) / cachedDurationSec_, 0.0, 100.0));
        if (pct != lastTaskbarPercent_) {
            lastTaskbarPercent_ = pct;
            WindowsIntegration::setTaskbarProgress(window_, info.position100ns, info.duration100ns,
                                                   curState == PlaybackState::Paused, curState == PlaybackState::Error);
        }
    } else if (lastTaskbarPercent_ != -1) {
        lastTaskbarPercent_ = -1;
        cachedPositionSec_ = 0.0;
        visualPositionSec_ = 0.0;
        cachedDurationSec_ = 0.0;
        setTimeText(formattedTimePair(0.0, 0.0));
        WindowsIntegration::clearTaskbarProgress(window_);
        requestUiRepaint();
    }

    if (statsOsdEnabled_ && curState == PlaybackState::Playing) {
        const PlaybackStats st = playback_->playbackStats();
        wchar_t osd[256]{};
        std::swprintf(osd, std::size(osd),
                      L"%s (%dx%d @ %.1f FPS) | %s | DROP:%lld | AV:%.3fs",
                      toUpper(st.videoCodec).c_str(), st.width, st.height, st.videoFps,
                      toUpper(st.hwdecCurrent).c_str(), static_cast<long long>(st.droppedFrames), st.avSyncSeconds);
        playback_->showOsdMessage(osd, 300);
    }

    if (!currentHasVideo_ && curState == PlaybackState::Playing) {
        ensureUiAnimTimer();
    }

    // Fullscreen overlay auto-hide after >= 2.5s cursor idle outside overlay bar (no layout/video resize!)
    if (fullscreen_ && fullscreenControlsVisible_ && curState == PlaybackState::Playing && !seekDragging_ && !volumeDragging_) {
        POINT cur{};
        GetCursorPos(&cur);
        if (std::abs(cur.x - lastMouseScreenPt_.x) > 3 || std::abs(cur.y - lastMouseScreenPt_.y) > 3) {
            lastMouseScreenPt_ = cur;
            lastMouseActivityTick_ = GetTickCount64();
        } else {
            bool overOverlay = false;
            if (fullscreenOverlayWnd_) {
                RECT ovR{};
                GetWindowRect(fullscreenOverlayWnd_, &ovR);
                if (PtInRect(&ovR, cur)) overOverlay = true;
            }
            if (!overOverlay && (GetTickCount64() - lastMouseActivityTick_ >= 2500)) {
                fullscreenControlsVisible_ = false;
                if (settings_.theme != ThemeMode::NeoBrutal) {
                    fsHidingFade_ = true;
                    ensureUiAnimTimer();
                } else {
                    syncFullscreenOverlayWindow();
                }
            }
        }
    }

    // PiP floating overlay auto-hide after 2s idle outside overlay bar
    if (pipMode_ && pipControlsVisible_ && pipOverlayWnd_) {
        POINT cur{};
        GetCursorPos(&cur);
        RECT ovR{};
        GetWindowRect(pipOverlayWnd_, &ovR);
        if (PtInRect(&ovR, cur)) {
            lastPipHoverTick_ = GetTickCount64();
        } else if (GetTickCount64() - lastPipHoverTick_ >= 2000) {
            pipControlsVisible_ = false;
            syncPipOverlayWindow();
        }
    }
}

void MainWindow::releasePlayer() {
    KillTimer(window_, TimerVinyl);
    if (playback_) playback_->closeMedia();
    currentHasVideo_ = false;
    hasAlbumArt_ = false;
    albumArt_ = {};
    probedAudioInfo_ = {};
    cachedPositionSec_ = 0.0;
    cachedDurationSec_ = 0.0;
    lastTaskbarPercent_ = -1;
    cachedChapters_.clear();
    setTimeText(L"00:00 / 00:00");
    updateStageVisibility();
}

void MainWindow::applySavedAudioSubtitlePrefs() {
    if (!playback_) return;
    if (!settings_.audioDevice.empty() && settings_.audioDevice != L"auto") playback_->setAudioDevice(settings_.audioDevice);
    playback_->setAudioChannelLayout(settings_.audioChannelLayout);
    if (!settings_.audioPassthrough.empty()) playback_->setAudioPassthrough(settings_.audioPassthrough);
    playback_->setReplayGain(settings_.replayGain);
    playback_->setAudioDelay(settings_.audioDelaySeconds);
    playback_->setAudioBalance(settings_.audioBalance);
    playback_->setEqualizer(settings_.equalizerBands, settings_.equalizerEnabled);
    playback_->setSubtitleDelay(settings_.subtitleDelaySeconds);
    playback_->setSubtitleStyle(settings_.subtitleStyle);
    playback_->applyVideoAdjustments(settings_.video);
    if (!settings_.activeShaders.empty()) {
        const auto sr = playback_->setShaders(settings_.activeShaders);
        if (!sr.succeeded()) settings_.activeShaders.clear();
    }
}

void MainWindow::autoLoadLocalSubtitles(const std::wstring& mediaPath) {
    if (!settings_.autoDiscoverSubtitles || !playback_ || mediaPath.empty() || mediaPath.find(L"://") != std::wstring::npos) return;
    for (const auto& sub : discoverLocalSubtitles(mediaPath)) {
        bool alreadyLoaded = false;
        const std::wstring targetLower = toLower(sub.wstring());
        for (const auto& t : playback_->tracks()) {
            if (t.type == TrackType::Subtitle && toLower(t.externalFilename) == targetLower) {
                alreadyLoaded = true;
                break;
            }
        }
        if (!alreadyLoaded) playback_->addExternalSubtitle(sub.wstring());
    }
}

void MainWindow::saveResumePosition() {
    if (!settings_.resumeLastPlayback || source_.empty() || !playback_) return;
    if (source_.find(L"://") != std::wstring::npos) return;
    if (database_.isOpen()) {
        if (cachedDurationSec_ > 10.0 && cachedPositionSec_ > 3.0 && cachedPositionSec_ < cachedDurationSec_ - 5.0) {
            database_.saveResumePosition(source_, cachedPositionSec_, cachedDurationSec_);
        } else if (playback_->state() == PlaybackState::Ended) {
            database_.clearResumePosition(source_);
        }
    }
}

void MainWindow::restoreResumePositionIfEnabled(const std::wstring& path) {
    if (!settings_.resumeLastPlayback || path.empty() || path.find(L"://") != std::wstring::npos) return;
    if (!database_.isOpen()) return;
    const double pos = database_.loadResumePosition(path);
    if (pos > 3.0 && playback_) {
        playback_->seek(pos);
        playback_->showOsdMessage(L"RESUMED AT " + formatDuration(pos));
    }
}

void MainWindow::chooseFile() {
    wchar_t path[32768]{};
    OPENFILENAMEW ofn{sizeof(ofn)};
    ofn.hwndOwner = window_;
    ofn.lpstrFile = path;
    ofn.nMaxFile = static_cast<DWORD>(std::size(path));
    ofn.lpstrFilter = L"Media files\0*.mp4;*.mkv;*.webm;*.avi;*.mov;*.wmv;*.flv;*.ts;*.mp3;*.flac;*.aac;*.ogg;*.opus;*.wav;*.m4a;*.m3u;*.m3u8;*.pls\0All files\0*.*\0";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&ofn)) setSource(path);
}

void MainWindow::chooseFolder() {
    const std::wstring path = pickFolderModern(window_, L"Choose a media folder");
    if (!path.empty()) setSource(path);
}

void MainWindow::openNetworkUrl() {
    OpenUrlDialogResult res = showOpenUrlDialog(window_, settings_);
    if (!res.accepted) return;
    settingsStore_.save(settings_);
    openNetworkSource(res.source, res.useYtdlpResolver, true);
}

void MainWindow::openNetworkSource(const MediaSource& source, bool allowResolve, bool addToPlaylist) {
    if (urlResolveCancel_) urlResolveCancel_->store(true);
    const uint64_t generation = ++pendingUrlGeneration_;

    const bool canDirectPlayImmediate = !allowResolve ||
        source.kind == MediaSourceKind::StreamProtocol ||
        (source.kind == MediaSourceKind::DirectUrl && !source.directFallbackAttempted);
    if (canDirectPlayImmediate) {
        playSource(source, addToPlaylist);
        return;
    }

    urlResolveCancel_ = std::make_shared<std::atomic_bool>(false);
    auto cancelPtr = urlResolveCancel_;
    setStatusText(L"Resolving URL...");
    displayFileName_ = L"RESOLVING STREAM...";
    ensureUiAnimTimer();
    requestUiRepaint();

    const HWND targetHwnd = window_;
    YtdlpResolveOptions resolveOpts;
    resolveOpts.configuredExePath = settings_.ytdlpPath;
    resolveOpts.timeoutSeconds = (std::max)(settings_.networkTimeoutSec, 30);
    resolveOpts.cancelFlag = cancelPtr.get();
    resolveOpts.allowAutoDownload = true;
    resolveOpts.cookiesBrowser = settings_.ytdlpCookiesBrowser;
    resolveOpts.cookiesFile = settings_.ytdlpCookiesFile;
    resolveOpts.proxyUrl = !source.proxy.empty() ? source.proxy : settings_.proxyUrl;
    resolveOpts.userAgent = !source.userAgent.empty() ? source.userAgent : settings_.userAgent;
    const MediaSource baseSrc = source;
    std::thread([targetHwnd, generation, addToPlaylist, resolveOpts, baseSrc, cancelPtr]() mutable {
        auto payload = std::make_unique<UrlResolutionPayload>();
        payload->generation = generation;
        payload->addToPlaylist = addToPlaylist;
        payload->originalUrl = baseSrc.location;

        std::string probedContentType;
        if (!baseSrc.directFallbackAttempted && (baseSrc.scheme == L"http" || baseSrc.scheme == L"https")) {
            probedContentType = YtdlpResolver::probeHttpContentType(baseSrc.location, 3);
            if (YtdlpResolver::isDirectMediaContentType(probedContentType)) {
                payload->directFallback = true;
                payload->fallbackSource = baseSrc;
                payload->fallbackSource.kind = MediaSourceKind::DirectUrl;
                auto* raw = payload.get();
                if (PostMessageW(targetHwnd, WM_APP + 3, 0, reinterpret_cast<LPARAM>(raw))) {
                    (void)payload.release();
                }
                return;
            }
        }

        resolveOpts.cancelFlag = cancelPtr.get();
        payload->resolved = YtdlpResolver::resolve(baseSrc.location, resolveOpts);
        if (payload->resolved.succeeded()) {
            MediaSource& dst = payload->resolved.value.source;
            dst.networkCacheMs = baseSrc.networkCacheMs;
            if (!baseSrc.proxy.empty()) dst.proxy = baseSrc.proxy;
            if (!baseSrc.userAgent.empty()) dst.userAgent = baseSrc.userAgent;
            if (!baseSrc.referrer.empty()) dst.referrer = baseSrc.referrer;
            dst.directFallbackAttempted = baseSrc.directFallbackAttempted;
        } else if (payload->resolved.error.code != MediaErrorCode::Cancelled &&
                   !baseSrc.directFallbackAttempted &&
                   (baseSrc.scheme == L"http" || baseSrc.scheme == L"https")) {
            const std::wstring details = toLower(payload->resolved.error.technicalDetails);
            const bool isHtmlPage = probedContentType.find("text/html") != std::string::npos ||
                                    probedContentType.find("application/xhtml") != std::string::npos;
            if (!isHtmlPage && details.find(L"unsupported url") != std::wstring::npos) {
                payload->directFallback = true;
                payload->fallbackSource = baseSrc;
                payload->fallbackSource.kind = MediaSourceKind::DirectUrl;
                payload->fallbackSource.directFallbackAttempted = true;
            }
        }

        auto* raw = payload.get();
        if (PostMessageW(targetHwnd, WM_APP + 3, 0, reinterpret_cast<LPARAM>(raw))) {
            (void)payload.release();
        }
    }).detach();
}

void MainWindow::scanLibraryFolder() {
    if (!database_.isOpen()) return;
    const std::wstring path = pickFolderModern(window_, L"Select folder to scan into Aurora Library");
    if (path.empty()) return;

    const HWND targetHwnd = window_;
    setStatusText(L"Scanning folder...");
    scanner_.startScan(path, &database_, thumbsDir(), [targetHwnd](const ScanProgress& p) {
        auto* copy = new ScanProgress(p);
        if (!PostMessageW(targetHwnd, WM_APP + 4, 0, reinterpret_cast<LPARAM>(copy))) delete copy;
    });
}

void MainWindow::openBookmarks() {
    if (!database_.isOpen()) return;
    const std::wstring title = playback_ ? playback_->mediaInfo().title : L"";
    showBookmarksDialog(window_, database_, source_, cachedPositionSec_, title, [this](const std::wstring& loc, double jumpPos) {
        if (loc != source_) setSource(loc);
        if (playback_ && jumpPos > 0.0) playback_->seek(jumpPos);
    }, settings_.theme, settings_.darkMode);
}

void MainWindow::updateTrayIcon() {
    if (!window_) return;
    if (!settings_.showTrayIcon) { removeTrayIcon(); return; }
    NOTIFYICONDATAW nid{sizeof(nid)};
    nid.hWnd = window_;
    nid.uID = TrayIconId;
    nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    nid.uCallbackMessage = TrayCallbackMessage;
    nid.hIcon = LoadIconW(instance_, MAKEINTRESOURCEW(101));
    if (!nid.hIcon) nid.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    StringCchCopyW(nid.szTip, std::size(nid.szTip), L"Aurora Player");
    Shell_NotifyIconW(trayAdded_ ? NIM_MODIFY : NIM_ADD, &nid);
    trayAdded_ = true;
}

void MainWindow::removeTrayIcon() {
    if (!trayAdded_ || !window_) return;
    NOTIFYICONDATAW nid{sizeof(nid)};
    nid.hWnd = window_;
    nid.uID = TrayIconId;
    Shell_NotifyIconW(NIM_DELETE, &nid);
    trayAdded_ = false;
}

void MainWindow::showTrayMenu() {
    POINT pt{};
    GetCursorPos(&pt);
    HMENU popup = CreatePopupMenu();
    AppendMenuW(popup, MF_STRING, 5901, L"Show Window");
    AppendMenuW(popup, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(popup, MF_STRING, CommandTogglePlayback, L"Play / Pause");
    AppendMenuW(popup, MF_STRING, CommandStop, L"Stop");
    AppendMenuW(popup, MF_STRING, CommandNextItem, L"Next Item");
    AppendMenuW(popup, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(popup, MF_STRING, MenuExit, L"Exit");
    SetForegroundWindow(window_);
    TrackPopupMenu(popup, TPM_RIGHTBUTTON, pt.x, pt.y, 0, window_, nullptr);
    DestroyMenu(popup);
}

LRESULT CALLBACK MainWindow::windowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    MainWindow* self = reinterpret_cast<MainWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<MainWindow*>(create->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->window_ = hwnd;
    }
    return self ? self->handleMessage(message, wParam, lParam) : DefWindowProcW(hwnd, message, wParam, lParam);
}

LRESULT MainWindow::handleMessage(UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_NCCALCSIZE:
        if (wParam == TRUE && !IsIconic(window_)) {
            if (IsZoomed(window_) && !fullscreen_) {
                auto* params = reinterpret_cast<NCCALCSIZE_PARAMS*>(lParam);
                MONITORINFO mi{sizeof(mi)};
                if (GetMonitorInfoW(MonitorFromWindow(window_, MONITOR_DEFAULTTONEAREST), &mi)) {
                    params->rgrc[0] = mi.rcWork;
                }
            }
            return 0;
        }
        break;
    case WM_NCHITTEST: {
        if (fullscreen_) return HTCLIENT;
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        RECT wr{};
        GetWindowRect(window_, &wr);
        const int edge = dpiScale(pipMode_ ? 8 : 6);
        const bool left = pt.x >= wr.left && pt.x < wr.left + edge;
        const bool right = pt.x < wr.right && pt.x >= wr.right - edge;
        const bool top = pt.y >= wr.top && pt.y < wr.top + edge;
        const bool bottom = pt.y < wr.bottom && pt.y >= wr.bottom - edge;
        if (!IsZoomed(window_)) {
            if (top && left) return HTTOPLEFT;
            if (top && right) return HTTOPRIGHT;
            if (bottom && left) return HTBOTTOMLEFT;
            if (bottom && right) return HTBOTTOMRIGHT;
            if (left) return HTLEFT;
            if (right) return HTRIGHT;
            if (top) return HTTOP;
            if (bottom) return HTBOTTOM;
        }
        POINT clientPt = pt;
        ScreenToClient(window_, &clientPt);
        if (PtInRect(&titleBarRect_, clientPt) && hitTestZone(clientPt) == HitNone) {
            return HTCAPTION;
        }
        if (pipMode_ && hitTestZone(clientPt) == HitNone) {
            return HTCAPTION;
        }
        return HTCLIENT;
    }
    case WM_DPICHANGED: {
        dpi_ = HIWORD(wParam);
        updateFonts();
        const RECT* suggested = reinterpret_cast<const RECT*>(lParam);
        if (suggested) {
            SetWindowPos(window_, nullptr, suggested->left, suggested->top,
                         suggested->right - suggested->left, suggested->bottom - suggested->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
        }
        recomputeLayout();
        requestUiRepaint();
        return 0;
    }
    case WM_SETCURSOR:
        if (LOWORD(lParam) == HTCLIENT) {
            if (fullscreen_ && !fullscreenControlsVisible_ &&
                playback_ && playback_->state() == PlaybackState::Playing) {
                SetCursor(nullptr);
                return TRUE;
            }
            POINT pt{};
            GetCursorPos(&pt);
            ScreenToClient(window_, &pt);
            if (drawerResizing_ || (drawerSplitterRect_.right > drawerSplitterRect_.left && PtInRect(&drawerSplitterRect_, pt))) {
                SetCursor(getThemeCursor(settings_.theme, settings_.darkMode, dpi_, ThemeCursorKind::SizeWE));
                return TRUE;
            }
            const HitZone z = hitTestZone(pt);
            SetCursor(getThemeCursor(settings_.theme, settings_.darkMode, dpi_,
                                     (z != HitNone) ? ThemeCursorKind::Hand : ThemeCursorKind::Arrow));
            return TRUE;
        }
        break;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(window_, &ps);
        RECT r{};
        GetClientRect(window_, &r);
        paintAll(dc, r.right, r.bottom);
        EndPaint(window_, &ps);
        return 0;
    }
    case WM_ENTERSIZEMOVE:
        activeResizeDrag_ = true;
        return 0;
    case WM_EXITSIZEMOVE:
        activeResizeDrag_ = false;
        KillTimer(window_, TimerResizeFlush);
        recomputeLayout();
        RedrawWindow(window_, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_NOERASE);
        if (playback_ && currentHasVideo_ && playback_->state() != PlaybackState::Idle) {
            playback_->updateVideo(true);
        }
        return 0;
    case WM_MOVE:
        if (pipMode_) syncPipOverlayWindow();
        if (fullscreen_) syncFullscreenOverlayWindow();
        syncHoverPreviewWindow();
        return 0;
    case WM_SIZE:
        if (wParam == SIZE_MINIMIZED && settings_.showTrayIcon && settings_.minimizeToTray) {
            ShowWindow(window_, SW_HIDE);
            if (pipMode_) syncPipOverlayWindow();
            if (fullscreen_) syncFullscreenOverlayWindow();
            return 0;
        }
        recomputeLayout();
        if (activeResizeDrag_) {
            RedrawWindow(window_, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_NOERASE);
        } else {
            requestUiRepaint();
        }
        return 0;
    case WM_MOUSEMOVE: {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        POINT scrPt = pt;
        ClientToScreen(window_, &scrPt);
        onCursorActivity(scrPt, false);
        hoverPt_ = pt;

        if (drawerResizing_) {
            RECT cr{};
            GetClientRect(window_, &cr);
            const int targetLeft = pt.x + splitterGrabOffsetPx_;
            const int rawScaledW = cr.right - dpiScale(12) - dpiScale(6) - targetLeft;
            const int maxScaledW = std::max<int>(dpiScale(210), cr.right - dpiScale(12) * 2 - dpiScale(440));
            const int maxUnscaled = (dpi_ > 0) ? MulDiv(maxScaledW, 96, static_cast<int>(dpi_)) : maxScaledW;
            const int unscaled = (dpi_ > 0) ? MulDiv(rawScaledW, 96, static_cast<int>(dpi_)) : rawScaledW;
            drawerWidthPx_ = std::clamp(unscaled, 210, (std::min)(560, maxUnscaled));
            recomputeLayout();
            RedrawWindow(window_, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_NOERASE);
            if (vinylSurface_ && !currentHasVideo_ && IsWindowVisible(vinylSurface_)) {
                RedrawWindow(vinylSurface_, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_NOERASE);
            }
            return 0;
        }

        int param = -1;
        const HitZone z = hitTestZone(pt, &param);
        const bool inTimeline = (z == HitTimeline) || seekDragging_;

        if (seekDragging_ && cachedDurationSec_ > 0.0) {
            const int span = (std::max)(1L, timelineTrackRect_.right - timelineTrackRect_.left);
            const double ratio = std::clamp(static_cast<double>(pt.x - timelineTrackRect_.left) / static_cast<double>(span), 0.0, 1.0);
            hoverSeconds_ = cachedDurationSec_ * ratio;
            cachedPositionSec_ = hoverSeconds_;
            visualPositionSec_ = hoverSeconds_;
            requestHoverPreviewAsync(hoverSeconds_);
            syncHoverPreviewWindow();
            requestUiRepaint();
        } else if (volumeDragging_) {
            const int w = (std::max)(1L, volumeBlocksRect_.right - volumeBlocksRect_.left);
            const int maxVol = settings_.volumeBoost ? 200 : 100;
            const int pct = std::clamp<int>((static_cast<int>(pt.x - volumeBlocksRect_.left) * maxVol) / w, 0, maxVol);
            setVolumePercent(pct);
        } else if (inTimeline && cachedDurationSec_ > 0.0) {
            const int span = (std::max)(1L, timelineTrackRect_.right - timelineTrackRect_.left);
            const double ratio = std::clamp(static_cast<double>(pt.x - timelineTrackRect_.left) / static_cast<double>(span), 0.0, 1.0);
            hoverSeconds_ = cachedDurationSec_ * ratio;
            if (!mouseInsideTimeline_) {
                mouseInsideTimeline_ = true;
                ensureUiAnimTimer();
            }
            requestHoverPreviewAsync(hoverSeconds_);
            syncHoverPreviewWindow();
            requestUiRepaint();
        } else if (mouseInsideTimeline_ || z != hoveredZone_ || (z == HitDrawerRowBase && param != hoveredRowIndex_)) {
            mouseInsideTimeline_ = false;
            hoveredZone_ = z;
            hoveredRowIndex_ = (z == HitDrawerRowBase) ? param : -1;
            ensureUiAnimTimer();
            syncHoverPreviewWindow();
            requestUiRepaint();
        }

        TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, window_, 0};
        TrackMouseEvent(&tme);
        return 0;
    }
    case WM_MOUSELEAVE:
        mouseInsideTimeline_ = false;
        hoveredZone_ = HitNone;
        hoveredRowIndex_ = -1;
        ensureUiAnimTimer();
        syncHoverPreviewWindow();
        requestUiRepaint();
        return 0;
    case WM_LBUTTONDOWN: {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        int param = -1;
        const HitZone z = hitTestZone(pt, &param);
        pressedZone_ = z;
        pressedRowIndex_ = (z == HitDrawerRowBase) ? param : -1;
        if (z == HitTimeline && cachedDurationSec_ > 0.0) {
            seekDragging_ = true;
            SetCapture(window_);
            const int span = (std::max)(1L, timelineTrackRect_.right - timelineTrackRect_.left);
            const double ratio = std::clamp(static_cast<double>(pt.x - timelineTrackRect_.left) / static_cast<double>(span), 0.0, 1.0);
            cachedPositionSec_ = cachedDurationSec_ * ratio;
            hoverSeconds_ = cachedPositionSec_;
            hoverPt_ = pt;
        } else if (z == HitVolumeBlocks) {
            volumeDragging_ = true;
            SetCapture(window_);
            setVolumePercent(param);
        } else if (z == HitDrawerSplitter) {
            drawerResizing_ = true;
            activeResizeDrag_ = true;
            splitterGrabOffsetPx_ = drawerRect_.left - pt.x;
            SetCapture(window_);
        }
        requestUiRepaint();
        return 0;
    }
    case WM_LBUTTONUP: {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        if (drawerResizing_) {
            ReleaseCapture();
            drawerResizing_ = false;
            activeResizeDrag_ = false;
            KillTimer(window_, TimerResizeFlush);
            pressedZone_ = HitNone;
            settings_.sidebarWidth = drawerWidthPx_;
            settingsStore_.save(settings_);
            RedrawWindow(window_, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_NOERASE);
            if (playback_ && currentHasVideo_ && playback_->state() != PlaybackState::Idle) {
                playback_->updateVideo(true);
            }
            return 0;
        }
        if (seekDragging_) {
            ReleaseCapture();
            seekDragging_ = false;
            if (playback_ && cachedDurationSec_ > 0.0) {
                const int span = (std::max)(1L, timelineTrackRect_.right - timelineTrackRect_.left);
                const double ratio = std::clamp(static_cast<double>(pt.x - timelineTrackRect_.left) / static_cast<double>(span), 0.0, 1.0);
                const double sec = cachedDurationSec_ * ratio;
                cachedPositionSec_ = sec;
                playback_->seek(sec);
                playback_->showOsdMessage(L"SEEK " + formatDuration(sec));
            }
            pressedZone_ = HitNone;
            requestUiRepaint();
            return 0;
        }
        if (volumeDragging_) {
            ReleaseCapture();
            volumeDragging_ = false;
            pressedZone_ = HitNone;
            requestUiRepaint();
            return 0;
        }
        int param = -1;
        const HitZone z = hitTestZone(pt, &param);
        const HitZone downZone = pressedZone_;
        const int downRow = pressedRowIndex_;
        pressedZone_ = HitNone;
        pressedRowIndex_ = -1;
        if (z != HitNone && z == downZone && (z != HitDrawerRowBase || param == downRow)) {
            handleZoneClick(z, param, pt);
        }
        requestUiRepaint();
        return 0;
    }
    case WM_MOUSEWHEEL: {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        ScreenToClient(window_, &pt);
        const int delta = GET_WHEEL_DELTA_WPARAM(wParam);
        if (PtInRect(&drawerListRect_, pt)) {
            const int maxScroll = (std::max)(0, static_cast<int>(drawerRows_.size()) - drawerMaxRows());
            drawerScrollOffset_ = std::clamp(drawerScrollOffset_ + (delta > 0 ? -2 : 2), 0, maxScroll);
            requestUiRepaint();
        } else {
            changeVolume(delta > 0 ? 5 : -5);
        }
        return 0;
    }
    case WM_TIMER:
        if (wParam == TimerPlayback) updatePlaybackPosition();
        else if (wParam == TimerResizeFlush) {
            KillTimer(window_, TimerResizeFlush);
            if (playback_ && currentHasVideo_ && playback_->state() != PlaybackState::Idle) {
                lastSwapResizeTick_ = GetTickCount64();
                playback_->updateVideo(true);
            }
        }
        else if (wParam == TimerUiAnim || wParam == TimerVinyl) {
            stepUiAnimations();
        }
        return 0;
    case WM_COMMAND: {
        const int id = LOWORD(wParam);
        if (id >= MenuSpeedBase && id < MenuSpeedBase + static_cast<int>(std::size(SpeedPresets))) {
            setSpeed(SpeedPresets[id - MenuSpeedBase]);
            return 0;
        }
        if (id >= MenuChapterBase && id < MenuChapterBase + 100) {
            if (playback_) playback_->jumpToChapter(id - MenuChapterBase);
            return 0;
        }
        if (id >= MenuAudioTrackBase && id < MenuAudioTrackBase + 100) {
            if (playback_) playback_->setAudioTrack(id - MenuAudioTrackBase);
            return 0;
        }
        if (id >= MenuSubTrackBase && id < MenuSubTrackBase + 100) {
            if (playback_) playback_->setSubtitleTrack(id - MenuSubTrackBase);
            return 0;
        }
        switch (id) {
        case CommandTogglePlayback: togglePlayback(); return 0;
        case CommandStop: stopPlayback(); return 0;
        case CommandSeekBack: seekRelative(-5.0); return 0;
        case CommandSeekForward: seekRelative(5.0); return 0;
        case CommandSeekBackLong: seekRelative(-30.0); return 0;
        case CommandSeekForwardLong: seekRelative(30.0); return 0;
        case CommandVolumeUp: changeVolume(5); return 0;
        case CommandVolumeDown: changeVolume(-5); return 0;
        case CommandMute: toggleMute(); return 0;
        case CommandFullscreen: toggleFullscreen(); return 0;
        case CommandExitFullscreen: if (fullscreen_) toggleFullscreen(); else if (pipMode_) togglePipMode(); return 0;
        case CommandOpen:
        case MenuOpenFile: chooseFile(); return 0;
        case MenuOpenFolder: chooseFolder(); return 0;
        case CommandOpenUrl: openNetworkUrl(); return 0;
        case CommandMediaInfo: showMediaInfo(); return 0;
        case CommandSpeedDown:
        case CommandSpeedUp: {
            int index = 3;
            for (int i = 0; i < static_cast<int>(std::size(SpeedPresets)); ++i) {
                if (std::abs(SpeedPresets[i] - playbackSpeed_) < 0.001) index = i;
            }
            index = (std::clamp)(index + (id == CommandSpeedUp ? 1 : -1), 0, static_cast<int>(std::size(SpeedPresets)) - 1);
            setSpeed(SpeedPresets[index]);
            return 0;
        }
        case CommandFrameStepForward: stepFrame(true); return 0;
        case CommandFrameStepBackward: stepFrame(false); return 0;
        case CommandNextItem: playNextItem(true); return 0;
        case CommandPrevItem: playPrevItem(); return 0;
        case CommandCycleRepeat: cycleRepeat(); return 0;
        case CommandToggleShuffle: toggleShuffle(); return 0;
        case CommandAbRepeat: cycleAbRepeat(); return 0;
        case CommandNextChapter: jumpChapter(1); return 0;
        case CommandPrevChapter: jumpChapter(-1); return 0;
        case CommandScreenshot: captureScreenshot(); return 0;
        case CommandBookmarks: openBookmarks(); return 0;
        case CommandTogglePip: togglePipMode(); return 0;
        case CommandToggleTheater: toggleTheaterMode(); return 0;
        case CommandToggleDrawer: toggleDrawer(); return 0;
        case CommandToggleSubtitles: toggleSubtitles(); return 0;
        case CommandSpeedDialog: openSpeedDialog(); return 0;
        case CommandCycleAspectRatio: cycleAspectRatio(); return 0;
        case MenuAutoScanSubs:
            autoLoadLocalSubtitles(source_);
            subtitlesEnabled_ = true;
            if (playback_) playback_->showOsdMessage(L"SCANNED LOCAL SUBTITLES");
            requestUiRepaint();
            return 0;
        case CommandUtilities:
            showUtilitiesDialog(window_, source_, cachedDurationSec_, settings_.theme, settings_.darkMode);
            return 0;
        case CommandPalette: {
            const std::vector<PaletteAction> actions = {
                {CommandOpen, L"File: Open File (" + shortcutText(L"CommandOpen") + L")"},
                {MenuOpenFolder, L"File: Open Folder"},
                {CommandOpenUrl, L"File: Open Network URL / Stream (" + shortcutText(L"CommandOpenUrl") + L")"},
                {CommandTogglePlayback, L"Playback: Play / Pause (" + shortcutText(L"CommandTogglePlayback") + L")"},
                {CommandStop, L"Playback: Stop (" + shortcutText(L"CommandStop") + L")"},
                {CommandFrameStepForward, L"Playback: Frame Step Forward (" + shortcutText(L"CommandFrameStepForward") + L")"},
                {CommandFrameStepBackward, L"Playback: Frame Step Backward (" + shortcutText(L"CommandFrameStepBackward") + L")"},
                {CommandSpeedUp, L"Playback: Speed Up (" + shortcutText(L"CommandSpeedUp") + L")"},
                {CommandSpeedDown, L"Playback: Speed Down (" + shortcutText(L"CommandSpeedDown") + L")"},
                {CommandSpeedDialog, L"Playback: Speed Slider & Custom..."},
                {CommandAbRepeat, L"Playback: A-B Repeat (" + shortcutText(L"CommandAbRepeat") + L")"},
                {CommandCycleRepeat, L"Playback: Cycle Repeat (" + shortcutText(L"CommandCycleRepeat") + L")"},
                {CommandToggleShuffle, L"Playback: Toggle Shuffle (" + shortcutText(L"CommandToggleShuffle") + L")"},
                {CommandBookmarks, L"Playback: Bookmarks (" + shortcutText(L"CommandBookmarks") + L")"},
                {CommandScreenshot, L"Playback: Take Screenshot (" + shortcutText(L"CommandScreenshot") + L")"},
                {CommandStatsOverlay, L"Playback: Toggle Stats OSD (" + shortcutText(L"CommandStatsOverlay") + L")"},
                {CommandStatsDialog, L"Playback: Playback Statistics (" + shortcutText(L"CommandStatsDialog") + L")"},
                {CommandMediaInfo, L"Playback: Media Information (" + shortcutText(L"CommandMediaInfo") + L")"},
                {CommandAudioDialog, L"Audio: Tracks & Output Devices"},
                {CommandAudioEqualizer, L"Audio: 10-Band Equalizer"},
                {CommandMute, L"Audio: Mute / Unmute (" + shortcutText(L"CommandMute") + L")"},
                {CommandSubtitleDialog, L"Subtitles: Tracks & Styling Popup"},
                {CommandToggleSubtitles, L"Subtitles: Toggle CC (" + shortcutText(L"CommandToggleSubtitles") + L")"},
                {CommandVideoDialog, L"Video: Adjustments, HDR & Shaders"},
                {CommandCycleAspectRatio, L"Video: Cycle Aspect Ratio (" + shortcutText(L"CommandCycleAspectRatio") + L")"},
                {CommandTogglePip, L"View: Toggle Picture-in-Picture (" + shortcutText(L"CommandTogglePip") + L")"},
                {CommandToggleTheater, L"View: Toggle Theater Mode (" + shortcutText(L"CommandToggleTheater") + L")"},
                {CommandToggleDrawer, L"View: Toggle Side Drawer (" + shortcutText(L"CommandToggleDrawer") + L")"},
                {CommandToggleTheme, L"View: Toggle Dark Mode (All Themes)"},
                {CommandThemeNeoBrutal, L"Theme: Neo-Brutalist (Default)"},
                {CommandThemeSkeuomorphic, L"Theme: Restrained Skeuomorphic"},
                {CommandThemeLiquidGlass, L"Theme: Liquid Glass"},
                {CommandThemeStudio, L"Theme: Minimal Studio"},
                {CommandFullscreen, L"View: Toggle Fullscreen (" + shortcutText(L"CommandFullscreen") + L")"},
                {CommandUtilities, L"Tools: Convert, Record, Capture & Contact Sheet"},
                {CommandProfilesPlugins, L"Tools: Profiles, Config & Plugins"},
                {CommandPropertyInspector, L"Tools: Engine Safe Property Inspector"},
                {CommandDiagnosticsLogs, L"Tools: Diagnostics & Logs"},
                {CommandPreferences, L"Tools: Preferences & Shortcuts"}
            };
            const int chosen = showCommandPaletteDialog(window_, actions, settings_.theme, settings_.darkMode);
            if (chosen > 0) PostMessageW(window_, WM_COMMAND, static_cast<WPARAM>(chosen), 0);
            return 0;
        }
        case CommandProfilesPlugins:
            if (playback_ && showProfilesAndPluginsDialog(window_, *playback_, settings_)) settingsStore_.save(settings_);
            return 0;
        case CommandPropertyInspector:
            if (playback_) showPropertyInspectorDialog(window_, *playback_, settings_.theme, settings_.darkMode);
            return 0;
        case CommandDiagnosticsLogs:
            showDiagnosticsLogDialog(window_, lastError_, settings_.theme, settings_.darkMode);
            return 0;
        case CommandPreferences:
            if (showPreferencesDialog(window_, settings_)) {
                updateTrayIcon();
                PostMessageW(window_, WM_APP + 5, 0, 0);
                applyThemeVisuals();
            }
            return 0;
        case CommandCheckUpdates:
            MessageBoxW(window_,
                        settings_.optInUpdateCheck
                            ? L"Aurora Player 0.2.0 is up to date (offline/local build)."
                            : L"Automatic update checks are disabled. Enable manual checks in Tools -> Preferences.",
                        L"Updates", MB_OK | MB_ICONINFORMATION);
            return 0;
        case CommandStatsOverlay: toggleStatsOsd(); return 0;
        case CommandStatsDialog: showStatsDialog(); return 0;
        case CommandToggleTheme:
            setDarkMode(!settings_.darkMode);
            return 0;
        case CommandThemeNeoBrutal:
            setTheme(ThemeMode::NeoBrutal);
            return 0;
        case CommandThemeSkeuomorphic:
            setTheme(ThemeMode::Skeuomorphic);
            return 0;
        case CommandThemeLiquidGlass:
            setTheme(ThemeMode::LiquidGlass);
            return 0;
        case CommandThemeStudio:
            setTheme(ThemeMode::Studio);
            return 0;
        case CommandAudioDialog:
            if (playback_ && showAudioSettingsDialog(window_, *playback_, settings_)) settingsStore_.save(settings_);
            return 0;
        case CommandAudioEqualizer:
            if (playback_ && showAudioEqualizerDialog(window_, *playback_, settings_)) settingsStore_.save(settings_);
            return 0;
        case CommandAudioDelayPlus:
        case CommandAudioDelayMinus:
            settings_.audioDelaySeconds = std::clamp(settings_.audioDelaySeconds + (id == CommandAudioDelayPlus ? 0.05 : -0.05), -30.0, 30.0);
            if (playback_) playback_->setAudioDelay(settings_.audioDelaySeconds);
            return 0;
        case CommandSubtitleDialog:
            openSubtitlePopup();
            return 0;
        case CommandLoadExternalSub: {
            if (!playback_) return 0;
            wchar_t path[MAX_PATH]{};
            OPENFILENAMEW ofn{sizeof(ofn)};
            ofn.hwndOwner = window_;
            ofn.lpstrFile = path;
            ofn.nMaxFile = MAX_PATH;
            ofn.lpstrFilter = L"Subtitle files\0*.srt;*.ass;*.ssa;*.vtt;*.sub;*.idx\0All files\0*.*\0";
            ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
            if (GetOpenFileNameW(&ofn)) {
                const auto res = playback_->addExternalSubtitle(path);
                if (res.succeeded()) { subtitlesEnabled_ = true; playback_->showOsdMessage(L"SUBTITLE LOADED"); requestUiRepaint(); }
            }
            return 0;
        }
        case CommandDisableSubtitles:
            if (playback_) { playback_->disableSubtitles(); subtitlesEnabled_ = false; requestUiRepaint(); }
            return 0;
        case CommandSubDelayPlus:
        case CommandSubDelayMinus:
            settings_.subtitleDelaySeconds = std::clamp(settings_.subtitleDelaySeconds + (id == CommandSubDelayPlus ? 0.1 : -0.1), -60.0, 60.0);
            if (playback_) playback_->setSubtitleDelay(settings_.subtitleDelaySeconds);
            return 0;
        case CommandVideoDialog:
            if (playback_ && showVideoAdjustmentsDialog(window_, *playback_, settings_)) settingsStore_.save(settings_);
            return 0;
        case CommandToggleHwdec:
            settings_.video.hwdecMode = (settings_.video.hwdecMode == L"no") ? L"auto-safe" : L"no";
            if (playback_) playback_->applyVideoAdjustments(settings_.video);
            return 0;
        case CommandToggleDeinterlace:
            settings_.video.deinterlace = !settings_.video.deinterlace;
            if (playback_) playback_->applyVideoAdjustments(settings_.video);
            return 0;
        case CommandRotate90:
            settings_.video.rotateDegrees = (settings_.video.rotateDegrees + 90) % 360;
            if (playback_) playback_->applyVideoAdjustments(settings_.video);
            return 0;
        case MenuExit: DestroyWindow(window_); return 0;
        case MenuToggleSidebar: toggleDrawer(); return 0;
        case MenuAbout:
            MessageBoxW(window_, L"Aurora 0.2.0\nNative Windows Neo-Brutalist Media Player (libmpv + Direct3D 11 + FFmpeg).",
                        L"About Aurora", MB_OK | MB_ICONINFORMATION);
            return 0;
        case 5901:
            ShowWindow(window_, SW_RESTORE);
            SetForegroundWindow(window_);
            return 0;
        }
        break;
    }
    case WM_APP + 1: {
        if (!playback_) return 0;
        const PlaybackState prevState = playback_->state();
        playback_->handleEvent(static_cast<PlaybackEvent>(wParam), static_cast<HRESULT>(lParam));
        const PlaybackState newState = playback_->state();
        const MediaInfo mi = playback_->mediaInfo();
        currentHasVideo_ = mi.hasVideo && !isKnownAudioExtension(source_) && !currentMediaSource_.isAudioOnly;
        if (mi.frameRate > 0.5) cachedFps_ = mi.frameRate;

        if (prevState == PlaybackState::Loading && newState == PlaybackState::Playing) {
            autoLoadLocalSubtitles(source_);
            restoreResumePositionIfEnabled(source_);
            cachedChapters_ = playback_->chapters();
            if (!currentHasVideo_) {
                probedAudioInfo_ = mi;
                if (!hasAlbumArt_) requestAlbumArtAsync(source_, currentMediaSource_.thumbnailUrl);
                ensureUiAnimTimer();
            } else {
                ensureUiAnimTimer();
            }
            updateStageVisibility();

            // Populate crisp technical metadata tags
            metaBadges_.clear();
            if (currentHasVideo_) {
                if (mi.videoHeight > 0) metaBadges_.push_back(std::to_wstring(mi.videoHeight) + L"P");
                if (!mi.videoCodec.empty()) metaBadges_.push_back(toUpper(mi.videoCodec));
                if (mi.frameRate > 0.5) metaBadges_.push_back(std::to_wstring(static_cast<int>(std::lround(mi.frameRate))) + L" FPS");
            } else if (!mi.audioCodec.empty()) {
                metaBadges_.push_back(toUpper(mi.audioCodec));
            }
            if (mi.audioChannels == 2) metaBadges_.push_back(L"STEREO");
            else if (mi.audioChannels == 1) metaBadges_.push_back(L"MONO");
            else if (mi.audioChannels > 2) metaBadges_.push_back(std::to_wstring(mi.audioChannels) + L"CH");

            if (database_.isOpen() && !source_.empty()) {
                const double durSec = static_cast<double>(mi.duration100ns) / 10000000.0;
                database_.recordPlayback(source_, mi.title, 0.0, durSec);
                if (currentMediaSource_.isNetwork()) database_.recordStreamHistory(source_, mi.title);
            }
            rebuildDrawerRows();
            requestUiRepaint();
        }

        if (newState == PlaybackState::Error) {
            KillTimer(window_, TimerVinyl);
            updateStageVisibility();
            lastError_ = playback_->lastError();
            if (currentMediaSource_.isNetwork() &&
                !currentMediaSource_.resolvedFromWeb &&
                !currentMediaSource_.directFallbackAttempted &&
                (currentMediaSource_.scheme == L"http" || currentMediaSource_.scheme == L"https")) {
                MediaSource retryWeb = currentMediaSource_;
                retryWeb.directFallbackAttempted = true;
                retryWeb.kind = MediaSourceKind::WebsiteUrl;
                openNetworkSource(retryWeb, true, false);
                return 0;
            }
            if (currentMediaSource_.isNetwork() && networkRetryCount_ < 2) {
                ++networkRetryCount_;
                setStatusText(L"Reconnecting (" + std::to_wstring(networkRetryCount_) + L"/2)...");
                playback_->openMedia(currentMediaSource_);
                return 0;
            }
            setStatusText(lastError_.userMessage);
            showErrorDetailsDialog(window_, lastError_, settings_.theme, settings_.darkMode);
        } else if (newState == PlaybackState::Playing) {
            setStatusText(currentHasVideo_ ? L"Playing video" : L"Playing audio");
            ensureUiAnimTimer();
            updateStageVisibility();
        } else if (newState == PlaybackState::Buffering) {
            setStatusText(L"Buffering...");
            ensureUiAnimTimer();
        } else if (newState == PlaybackState::Paused) {
            ensureUiAnimTimer();
            setStatusText(L"Paused");
            updateStageVisibility();
        } else if (newState == PlaybackState::Stopped) {
            ensureUiAnimTimer();
            setStatusText(L"Stopped");
            updateStageVisibility();
        } else if (newState == PlaybackState::Ended) {
            ensureUiAnimTimer();
            saveResumePosition();
            if (playlist_.hasNext()) {
                playNextItem(false);
                return 0;
            }
            setStatusText(L"Playback ended");
            requestUiRepaint();
            updateStageVisibility();
        }
        return 0;
    }
    case WM_APP + 2:
        resizeRedrawQueued_.store(false);
        lastSwapResizeTick_ = GetTickCount64();
        if (playback_) playback_->updateVideo(wParam != 0);
        return 0;
    case WM_APP + 3: {
        std::unique_ptr<UrlResolutionPayload> payload(reinterpret_cast<UrlResolutionPayload*>(lParam));
        if (!payload || payload->generation != pendingUrlGeneration_) return 0;
        if (payload->directFallback) {
            playSource(payload->fallbackSource, payload->addToPlaylist);
            return 0;
        }
        if (!payload->resolved.succeeded()) {
            lastError_ = payload->resolved.error;
            setStatusText(lastError_.userMessage);
            if (lastError_.code == MediaErrorCode::AuthenticationFailed && !payload->originalUrl.empty()) {
                const std::wstring prompt = lastError_.userMessage +
                    L"\n\nSelect a signed-in browser (Firefox works directly while open; Chrome/Edge usually need an exported Netscape cookies.txt file) and retry now?";
                if (MessageBoxW(window_, prompt.c_str(), L"Session Cookies Required", MB_YESNO | MB_ICONQUESTION) == IDYES) {
                    OpenUrlDialogResult retryRes = showOpenUrlDialog(window_, settings_, payload->originalUrl);
                    if (retryRes.accepted) {
                        settingsStore_.save(settings_);
                        openNetworkSource(retryRes.source, retryRes.useYtdlpResolver, payload->addToPlaylist);
                    }
                    return 0;
                }
            }
            showErrorDetailsDialog(window_, lastError_, settings_.theme, settings_.darkMode);
            return 0;
        }
        const auto& val = payload->resolved.value;
        if (!val.playlistEntries.empty() && payload->addToPlaylist) {
            playlist_.clear();
            for (const auto& entry : val.playlistEntries) {
                auto entryParsed = MediaSource::parse(entry.url);
                MediaSource itemSrc = entryParsed.succeeded()
                    ? entryParsed.value
                    : MediaSource{entry.url, entry.title, MediaSourceKind::WebsiteUrl};
                itemSrc.title = entry.title;
                playlist_.addItem({itemSrc, entry.title, entry.durationSeconds});
            }
            if (!playlist_.empty()) {
                playlist_.setCurrentIndex(0);
                if (val.source.kind == MediaSourceKind::WebsiteUrl && !val.source.resolvedFromWeb) {
                    openNetworkSource(val.source, true, false);
                } else if (val.source.kind == MediaSourceKind::WebsiteUrl) {
                    MediaSource first = val.source;
                    first.resolvedFromWeb = false;
                    openNetworkSource(first, true, false);
                } else {
                    playSource(val.source, false);
                }
                return 0;
            }
        }
        playSource(val.source, payload->addToPlaylist);
        return 0;
    }
    case WM_APP + 4: {
        std::unique_ptr<ScanProgress> prog(reinterpret_cast<ScanProgress*>(lParam));
        if (!prog) return 0;
        if (prog->finished) {
            setStatusText(L"Library scan complete");
            drawerTab_ = DrawerTab::Library;
            rebuildDrawerRows();
            refreshThumbnailsAsync();
        }
        return 0;
    }
    case WM_APP + 6:
        if (settings_.theme == ThemeMode::LiquidGlass) rebuildAmbientAura();
        requestUiRepaint();
        syncHoverPreviewWindow();
        return 0;
    case WM_APP + 7: {
        std::unique_ptr<AlbumArtPayload> payload(reinterpret_cast<AlbumArtPayload*>(lParam));
        if (!payload || payload->sourcePath != source_) return 0;
        if (!payload->probedInfo.audioCodec.empty() || !payload->probedInfo.title.empty() || !payload->probedInfo.artist.empty()) {
            probedAudioInfo_ = std::move(payload->probedInfo);
        }
        if (payload->art.width > 0 && !payload->art.pixels.empty()) {
            albumArt_ = std::move(payload->art);
            hasAlbumArt_ = true;
            if (settings_.theme == ThemeMode::LiquidGlass) {
                rebuildAmbientAura();
                requestUiRepaint();
            }
        }
        if (vinylSurface_ && !currentHasVideo_) InvalidateRect(vinylSurface_, nullptr, FALSE);
        return 0;
    }
    case WM_APP + 8:
        if (wParam == 1) {
            togglePlayback();
            syncPipOverlayWindow();
        } else if (wParam == 2) {
            if (pipMode_) togglePipMode();
            if (!IsZoomed(window_)) ShowWindow(window_, SW_MAXIMIZE);
        }
        return 0;
    case WM_COPYDATA: {
        const auto* cds = reinterpret_cast<const COPYDATASTRUCT*>(lParam);
        const auto handedOff = WindowsIntegration::parseHandoffCopyData(cds);
        if (!handedOff.empty()) openSources(handedOff);
        return TRUE;
    }
    case WM_APPCOMMAND: {
        switch (GET_APPCOMMAND_LPARAM(lParam)) {
        case APPCOMMAND_MEDIA_PLAY_PAUSE: togglePlayback(); return TRUE;
        case APPCOMMAND_MEDIA_PLAY: if (playback_) playback_->play(); return TRUE;
        case APPCOMMAND_MEDIA_PAUSE: if (playback_) playback_->pause(); return TRUE;
        case APPCOMMAND_MEDIA_STOP: stopPlayback(); return TRUE;
        case APPCOMMAND_MEDIA_NEXTTRACK: playNextItem(true); return TRUE;
        case APPCOMMAND_MEDIA_PREVIOUSTRACK: playPrevItem(); return TRUE;
        case APPCOMMAND_VOLUME_MUTE: toggleMute(); return TRUE;
        case APPCOMMAND_VOLUME_UP: changeVolume(5); return TRUE;
        case APPCOMMAND_VOLUME_DOWN: changeVolume(-5); return TRUE;
        default: break;
        }
        break;
    }
    case TrayCallbackMessage:
        if (lParam == WM_LBUTTONDBLCLK) { ShowWindow(window_, SW_RESTORE); SetForegroundWindow(window_); }
        else if (lParam == WM_RBUTTONUP) showTrayMenu();
        return 0;
    case WM_DROPFILES: {
        HDROP drop = reinterpret_cast<HDROP>(wParam);
        const UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
        std::vector<std::wstring> dropped;
        for (UINT i = 0; i < count; ++i) {
            const UINT length = DragQueryFileW(drop, i, nullptr, 0);
            std::wstring path(length + 1, L'\0');
            DragQueryFileW(drop, i, path.data(), length + 1);
            path.resize(length);
            dropped.push_back(std::move(path));
        }
        DragFinish(drop);
        openSources(dropped);
        return 0;
    }
    case WM_GETMINMAXINFO: {
        auto* info = reinterpret_cast<MINMAXINFO*>(lParam);
        if (fullscreen_) return 0;
        if (!pipMode_) {
            info->ptMinTrackSize = {dpiScale(760), dpiScale(460)};
        } else {
            info->ptMinTrackSize = {dpiScale(260), dpiScale(160)};
        }
        MONITORINFO mi{sizeof(mi)};
        if (GetMonitorInfoW(MonitorFromWindow(window_, MONITOR_DEFAULTTONEAREST), &mi)) {
            info->ptMaxPosition.x = mi.rcWork.left - mi.rcMonitor.left;
            info->ptMaxPosition.y = mi.rcWork.top - mi.rcMonitor.top;
            info->ptMaxSize.x = mi.rcWork.right - mi.rcWork.left;
            info->ptMaxSize.y = mi.rcWork.bottom - mi.rcWork.top;
        }
        return 0;
    }
    case WM_DESTROY: {
        if (urlResolveCancel_) urlResolveCancel_->store(true);
        KillTimer(window_, TimerPlayback);
        KillTimer(window_, TimerVinyl);
        KillTimer(window_, TimerResizeFlush);
        KillTimer(window_, TimerUiAnim);
        uiAnimTimerActive_ = false;
        if (hoverPreviewWnd_) {
            DestroyWindow(hoverPreviewWnd_);
            hoverPreviewWnd_ = nullptr;
        }
        if (fullscreenOverlayWnd_) {
            DestroyWindow(fullscreenOverlayWnd_);
            fullscreenOverlayWnd_ = nullptr;
        }
        if (pipOverlayWnd_) {
            DestroyWindow(pipOverlayWnd_);
            pipOverlayWnd_ = nullptr;
        }
        if (vinylSurface_) {
            DestroyWindow(vinylSurface_);
            vinylSurface_ = nullptr;
        }
        removeTrayIcon();
        WindowsIntegration::clearTaskbarProgress(window_);
        scanner_.cancel();
        saveResumePosition();
        releasePlayer();
        if (playback_) playback_->shutdown();
        database_.close();
        if (!fullscreen_ && !pipMode_) {
            RECT r{};
            GetWindowRect(window_, &r);
            settings_.width = r.right - r.left;
            settings_.height = r.bottom - r.top;
        }
        settings_.sidebarVisible = drawerVisible_;
        settings_.sidebarWidth = drawerWidthPx_;
        settingsStore_.save(settings_);
        Logger::info(L"Application window closed.");
        PostQuitMessage(0);
        return 0;
    }
    }
    return DefWindowProcW(window_, message, wParam, lParam);
}

}  // namespace aurora
