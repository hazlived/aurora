#include "liquid_glass.h"
#include "studio_skeuo.h"

#include <commctrl.h>
#include <dwmapi.h>
#include <uxtheme.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace aurora {
namespace {

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif
#ifndef DWMWA_SYSTEMBACKDROP_TYPE
#define DWMWA_SYSTEMBACKDROP_TYPE 38
#endif

// Undocumented Win10/Win11 DWM AccentPolicy structures loaded dynamically with safe fallback
enum AccentState {
    ACCENT_DISABLED = 0,
    ACCENT_ENABLE_GRADIENT = 1,
    ACCENT_ENABLE_TRANSPARENTGRADIENT = 2,
    ACCENT_ENABLE_BLURBEHIND = 3,
    ACCENT_ENABLE_ACRYLICBLURBEHIND = 4,
    ACCENT_ENABLE_HOSTBACKDROP = 5
};

struct AccentPolicy {
    int accentState;
    int accentFlags;
    DWORD gradientColor;
    int animationId;
};

struct WindowCompositionAttribData {
    int attrib;
    void* pvData;
    SIZE_T cbData;
};

using SetWindowCompositionAttribFn = BOOL(WINAPI*)(HWND, WindowCompositionAttribData*);
using SetPreferredAppModeFn = int(WINAPI*)(int);

void ensureAppUxDarkMode() {
    static bool attempted = false;
    if (attempted) return;
    attempted = true;
    if (HMODULE ux = GetModuleHandleW(L"uxtheme.dll")) {
        auto fn = reinterpret_cast<SetPreferredAppModeFn>(GetProcAddress(ux, MAKEINTRESOURCEA(135)));
        if (fn) fn(1);  // AllowDark
    }
}

void applyCompositionAccent(HWND hwnd, int accentState, DWORD abgrTint) {
    if (!hwnd || !IsWindow(hwnd)) return;
    HMODULE u32 = GetModuleHandleW(L"user32.dll");
    if (!u32) return;
    auto fn = reinterpret_cast<SetWindowCompositionAttribFn>(GetProcAddress(u32, "SetWindowCompositionAttribute"));
    if (!fn) return;
    AccentPolicy pol{};
    pol.accentState = accentState;
    pol.accentFlags = 2;
    pol.gradientColor = abgrTint;
    WindowCompositionAttribData data{19 /* WCA_ACCENT_POLICY */, &pol, sizeof(pol)};
    fn(hwnd, &data);
}

D2D1_COLOR_F lerpColor(const D2D1_COLOR_F& a, const D2D1_COLOR_F& b, float t) {
    const float u = std::clamp(t, 0.0f, 1.0f);
    return D2D1::ColorF(
        a.r + (b.r - a.r) * u,
        a.g + (b.g - a.g) * u,
        a.b + (b.b - a.b) * u,
        a.a + (b.a - a.a) * u);
}

template <typename T>
void safeRelease(T*& ptr) {
    if (ptr) {
        ptr->Release();
        ptr = nullptr;
    }
}

struct GlassDlgThemeState {
    bool darkMode = true;
    HBRUSH bgBrush{};
    HBRUSH panelBrush{};
    HBRUSH editBrush{};
};

LRESULT CALLBACK glassButtonSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR uIdSubclass, DWORD_PTR dwRefData) {
    const bool darkMode = dwRefData != 0;
    if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(hwnd, glassButtonSubclassProc, uIdSubclass);
        return DefSubclassProc(hwnd, msg, wParam, lParam);
    }
    if (msg == WM_PAINT) {
        const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
        const LONG_PTR type = style & BS_TYPEMASK;
        // Keep checkboxes/radios native themed, custom paint push buttons cleanly as Interactive Glass
        if (type == BS_PUSHBUTTON || type == BS_DEFPUSHBUTTON) {
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(hwnd, &ps);
            RECT cr{};
            GetClientRect(hwnd, &cr);
            const POINT ptScreen = []() { POINT p{}; GetCursorPos(&p); return p; }();
            RECT wr{};
            GetWindowRect(hwnd, &wr);
            const bool hovered = IsWindowEnabled(hwnd) && PtInRect(&wr, ptScreen) != FALSE;
            const bool pressed = (SendMessageW(hwnd, BM_GETSTATE, 0, 0) & BST_PUSHED) != 0;
            const bool isDefault = (type == BS_DEFPUSHBUTTON);

            wchar_t txt[128]{};
            GetWindowTextW(hwnd, txt, static_cast<int>(std::size(txt)));

            // Match the SecondaryGlass composited backdrop tone behind rounded button corners
            const COLORREF backRgb = darkMode ? RGB(24, 27, 35) : RGB(238, 241, 247);
            HBRUSH bg = CreateSolidBrush(backRgb);
            FillRect(dc, &cr, bg);
            DeleteObject(bg);

            static thread_local GlassRenderer btnRenderer;
            const UINT dpi = GetDpiForWindow(hwnd);
            const float sc = static_cast<float>(dpi > 0 ? dpi : 96) / 96.0f;
            if (btnRenderer.beginDraw(dc, cr, sc)) {
                btnRenderer.drawGlassButton(cr, txt, GlassIcon::None, darkMode, 7.0f * sc,
                                            hovered ? 1.0f : 0.0f, pressed, isDefault, sc,
                                            isDefault, false, true);
                btnRenderer.endDraw();
            }
            EndPaint(hwnd, &ps);
            return 0;
        }
    }
    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

LRESULT CALLBACK glassDialogSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR uIdSubclass, DWORD_PTR dwRefData) {
    auto* st = reinterpret_cast<GlassDlgThemeState*>(dwRefData);
    switch (msg) {
    case WM_NCDESTROY:
        if (st) {
            if (st->bgBrush) DeleteObject(st->bgBrush);
            if (st->panelBrush) DeleteObject(st->panelBrush);
            if (st->editBrush) DeleteObject(st->editBrush);
            delete st;
        }
        RemoveWindowSubclass(hwnd, glassDialogSubclassProc, uIdSubclass);
        break;
    case WM_ERASEBKGND:
        if (st) {
            HDC dc = reinterpret_cast<HDC>(wParam);
            RECT r{};
            GetClientRect(hwnd, &r);
            const UINT dpi = GetDpiForWindow(hwnd);
            const float sc = static_cast<float>(dpi > 0 ? dpi : 96) / 96.0f;
            static thread_local GlassRenderer dlgRenderer;
            if (dlgRenderer.beginDraw(dc, r, sc)) {
                dlgRenderer.drawDepthBackdrop(r, st->darkMode);
                RECT inner{r.left + 8, r.top + 8, r.right - 8, r.bottom - 8};
                if (inner.right > inner.left && inner.bottom > inner.top) {
                    dlgRenderer.drawGlassPanel(inner, GlassTier::Secondary, st->darkMode, 12.0f * sc, 0.0f, false, false, nullptr, false);
                }
                dlgRenderer.endDraw();
                return 1;
            }
        }
        break;
    case WM_CTLCOLORDLG:
        if (st && st->bgBrush) return reinterpret_cast<LRESULT>(st->bgBrush);
        break;
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN:
        if (st) {
            HDC dc = reinterpret_cast<HDC>(wParam);
            SetBkMode(dc, TRANSPARENT);
            SetBkColor(dc, st->darkMode ? RGB(20, 23, 30) : RGB(238, 241, 247));
            SetTextColor(dc, st->darkMode ? RGB(238, 242, 248) : RGB(20, 24, 34));
            return reinterpret_cast<LRESULT>(st->panelBrush);
        }
        break;
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX:
        if (st) {
            HDC dc = reinterpret_cast<HDC>(wParam);
            SetBkMode(dc, OPAQUE);
            SetBkColor(dc, st->darkMode ? RGB(28, 32, 42) : RGB(250, 252, 255));
            SetTextColor(dc, st->darkMode ? RGB(242, 246, 252) : RGB(18, 22, 30));
            return reinterpret_cast<LRESULT>(st->editBrush);
        }
        break;
    }
    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

}  // namespace

const GlassMaterialSpec& getGlassMaterial(GlassTier tier, bool darkMode) {
    // Carefully calibrated iOS 26 optical glass hierarchy (restrained, translucent, directional highlights)
    static const GlassMaterialSpec primaryDark{
        D2D1::ColorF(0.11f, 0.13f, 0.17f, 0.44f),  // ~56% background visibility
        D2D1::ColorF(0.15f, 0.17f, 0.22f, 0.50f),
        D2D1::ColorF(0.19f, 0.22f, 0.28f, 0.56f),
        D2D1::ColorF(0.18f, 0.21f, 0.27f, 0.54f),
        D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.28f),  // crisp top-left catchlight
        D2D1::ColorF(0.00f, 0.00f, 0.00f, 0.46f),  // bottom-right glass thickness edge
        D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.14f),  // delicate neutral translucent rim
        D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.08f),  // subtle upper internal reflection
        D2D1::ColorF(0.00f, 0.00f, 0.00f, 0.42f),  // soft ambient depth shadow
        16.0f, 10.0f, 1.0f, 180
    };
    static const GlassMaterialSpec secondaryDark{
        D2D1::ColorF(0.08f, 0.09f, 0.13f, 0.68f),  // ~32% background visibility (more opaque than Primary)
        D2D1::ColorF(0.11f, 0.13f, 0.18f, 0.74f),
        D2D1::ColorF(0.14f, 0.16f, 0.22f, 0.78f),
        D2D1::ColorF(0.13f, 0.15f, 0.21f, 0.76f),
        D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.20f),
        D2D1::ColorF(0.00f, 0.00f, 0.00f, 0.52f),
        D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.11f),
        D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.05f),
        D2D1::ColorF(0.00f, 0.00f, 0.00f, 0.50f),
        16.0f, 12.0f, 1.0f, 180
    };
    static const GlassMaterialSpec interactiveDark{
        D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.04f),  // transparent resting state
        D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.14f),  // brighter surface on hover
        D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.24f),  // pronounced highlight when pressed
        D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.20f),  // brighter translucent fill when selected
        D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.34f),
        D2D1::ColorF(0.00f, 0.00f, 0.00f, 0.30f),
        D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.12f),
        D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.07f),
        D2D1::ColorF(0.00f, 0.00f, 0.00f, 0.22f),
        8.0f, 4.0f, 1.0f, 160
    };
    static const GlassMaterialSpec trackDark{
        D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.08f),
        D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.12f),
        D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.16f),
        D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.15f),
        D2D1::ColorF(0.00f, 0.00f, 0.00f, 0.22f),
        D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.12f),
        D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.08f),
        D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.00f),
        D2D1::ColorF(0.00f, 0.00f, 0.00f, 0.00f),
        8.0f, 0.0f, 1.0f, 160
    };

    static const GlassMaterialSpec primaryLight{
        D2D1::ColorF(0.97f, 0.98f, 1.00f, 0.48f),  // airy translucent crystal (~52% bg visibility)
        D2D1::ColorF(0.99f, 0.99f, 1.00f, 0.58f),
        D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.68f),
        D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.64f),
        D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.88f),  // crisp white specular edge
        D2D1::ColorF(0.42f, 0.48f, 0.58f, 0.26f),  // subtle cool slate thickness shadow
        D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.58f),
        D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.26f),
        D2D1::ColorF(0.10f, 0.14f, 0.22f, 0.14f),
        16.0f, 10.0f, 1.0f, 180
    };
    static const GlassMaterialSpec secondaryLight{
        D2D1::ColorF(0.95f, 0.97f, 0.99f, 0.72f),  // ~28-35% background visibility
        D2D1::ColorF(0.98f, 0.99f, 1.00f, 0.78f),
        D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.84f),
        D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.82f),
        D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.82f),
        D2D1::ColorF(0.40f, 0.46f, 0.56f, 0.30f),
        D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.52f),
        D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.18f),
        D2D1::ColorF(0.10f, 0.14f, 0.22f, 0.18f),
        16.0f, 12.0f, 1.0f, 180
    };
    static const GlassMaterialSpec interactiveLight{
        D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.18f),
        D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.52f),
        D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.72f),
        D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.68f),
        D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.85f),
        D2D1::ColorF(0.46f, 0.52f, 0.62f, 0.22f),
        D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.48f),
        D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.20f),
        D2D1::ColorF(0.12f, 0.16f, 0.24f, 0.10f),
        8.0f, 4.0f, 1.0f, 160
    };
    static const GlassMaterialSpec trackLight{
        D2D1::ColorF(0.12f, 0.16f, 0.24f, 0.08f),
        D2D1::ColorF(0.12f, 0.16f, 0.24f, 0.12f),
        D2D1::ColorF(0.12f, 0.16f, 0.24f, 0.16f),
        D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.35f),
        D2D1::ColorF(0.35f, 0.42f, 0.52f, 0.16f),
        D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.55f),
        D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.38f),
        D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.00f),
        D2D1::ColorF(0.00f, 0.00f, 0.00f, 0.00f),
        8.0f, 0.0f, 1.0f, 160
    };

    switch (tier) {
    case GlassTier::Primary: return darkMode ? primaryDark : primaryLight;
    case GlassTier::Secondary: return darkMode ? secondaryDark : secondaryLight;
    case GlassTier::Interactive: return darkMode ? interactiveDark : interactiveLight;
    case GlassTier::SubtleTrack:
    default: return darkMode ? trackDark : trackLight;
    }
}

void configureGlassPopupWindow(HWND hwnd, bool enabled, bool darkMode, bool enableAcrylicBlur) {
    if (!hwnd || !IsWindow(hwnd)) return;
    ensureAppUxDarkMode();

    const BOOL darkFlag = (enabled && darkMode) ? TRUE : FALSE;
    DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &darkFlag, sizeof(darkFlag));

    const DWORD cornerPref = enabled ? 2 /* DWMWCP_ROUND */ : 1 /* DWMWCP_DONOTROUND */;
    DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &cornerPref, sizeof(cornerPref));

    if (enabled) {
        MARGINS m{-1, -1, -1, -1};
        DwmExtendFrameIntoClientArea(hwnd, &m);
        if (enableAcrylicBlur) {
            // Subtle neutral Acrylic/BlurBehind so live video frames & desktop content optically blur underneath
            const DWORD abgr = darkMode ? 0x6612151Cu : 0x55ECF0F6u;
            applyCompositionAccent(hwnd, ACCENT_ENABLE_ACRYLICBLURBEHIND, abgr);
        } else {
            applyCompositionAccent(hwnd, ACCENT_ENABLE_BLURBEHIND, 0);
        }
    } else {
        MARGINS m{0, 0, 0, 0};
        DwmExtendFrameIntoClientArea(hwnd, &m);
        applyCompositionAccent(hwnd, ACCENT_DISABLED, 0);
    }
}

void configureGlassDialogWindow(HWND hwnd, bool enabled, bool darkMode) {
    if (!hwnd || !IsWindow(hwnd)) return;
    ensureAppUxDarkMode();
    const BOOL darkFlag = (enabled && darkMode) ? TRUE : FALSE;
    DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &darkFlag, sizeof(darkFlag));
    const DWORD cornerPref = enabled ? 2 /* DWMWCP_ROUND */ : 0 /* DWMWCP_DEFAULT */;
    DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &cornerPref, sizeof(cornerPref));
    const int backdrop = enabled ? 3 /* DWMSBT_TRANSIENTWINDOW */ : 0;
    DwmSetWindowAttribute(hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &backdrop, sizeof(backdrop));
}

void applyGlassDialogTheme(HWND dlg, ThemeMode theme, bool darkMode) {
    if (theme == ThemeMode::Skeuomorphic || theme == ThemeMode::Studio) {
        applyStudioSkeuoDialogTheme(dlg, theme, darkMode);
        return;
    }
    if (theme != ThemeMode::LiquidGlass || !dlg || !IsWindow(dlg)) return;

    configureGlassDialogWindow(dlg, true, darkMode);

    auto* st = new GlassDlgThemeState{};
    st->darkMode = darkMode;
    st->bgBrush = CreateSolidBrush(darkMode ? RGB(14, 17, 23) : RGB(230, 235, 242));
    st->panelBrush = CreateSolidBrush(darkMode ? RGB(20, 23, 30) : RGB(238, 241, 247));
    st->editBrush = CreateSolidBrush(darkMode ? RGB(28, 32, 42) : RGB(250, 252, 255));
    SetWindowSubclass(dlg, glassDialogSubclassProc, 901, reinterpret_cast<DWORD_PTR>(st));

    const DWORD_PTR childFlag = darkMode ? 1 : 0;
    EnumChildWindows(dlg, [](HWND child, LPARAM lp) -> BOOL {
        const bool isDark = lp != 0;
        wchar_t cls[64]{};
        GetClassNameW(child, cls, static_cast<int>(std::size(cls)));
        if (_wcsicmp(cls, L"BUTTON") == 0) {
            SetWindowTheme(child, isDark ? L"DarkMode_Explorer" : L"Explorer", nullptr);
            SetWindowSubclass(child, glassButtonSubclassProc, 902, lp);
        } else {
            SetWindowTheme(child, isDark ? L"DarkMode_Explorer" : L"Explorer", nullptr);
        }
        return TRUE;
    }, static_cast<LPARAM>(childFlag));

    InvalidateRect(dlg, nullptr, TRUE);
}

void setGlassRoundedRegion(HWND childHwnd, bool enabled, int radiusPx) {
    if (!childHwnd || !IsWindow(childHwnd)) return;
    if (!enabled || radiusPx <= 0) {
        SetWindowRgn(childHwnd, nullptr, TRUE);
        return;
    }
    RECT r{};
    GetClientRect(childHwnd, &r);
    if (r.right <= 0 || r.bottom <= 0) return;
    HRGN rgn = CreateRoundRectRgn(0, 0, r.right + 1, r.bottom + 1, radiusPx * 2, radiusPx * 2);
    if (rgn && !SetWindowRgn(childHwnd, rgn, TRUE)) {
        DeleteObject(rgn);
    }
}

GlassRenderer::~GlassRenderer() {
    releaseTarget();
    safeRelease(fmtBody_);
    safeRelease(fmtButton_);
    safeRelease(fmtTitle_);
    safeRelease(fmtHeading_);
    safeRelease(fmtCaption_);
    safeRelease(fmtMono_);
    safeRelease(fmtSmallMono_);
    safeRelease(dwrite_);
    safeRelease(factory_);
}

void GlassRenderer::releaseTarget() {
    safeRelease(solidBrush_);
    safeRelease(rt_);
}

bool GlassRenderer::ensureResources() {
    if (!factory_) {
        if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &factory_))) {
            return false;
        }
    }
    if (!dwrite_) {
        if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                       reinterpret_cast<IUnknown**>(&dwrite_)))) {
            return false;
        }
    }
    if (!rt_) {
        D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            96.0f, 96.0f);
        if (FAILED(factory_->CreateDCRenderTarget(&props, &rt_))) {
            return false;
        }
        rt_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        rt_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    }
    if (!solidBrush_ && rt_) {
        if (FAILED(rt_->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &solidBrush_))) {
            return false;
        }
    }
    if (dwrite_ && (!fmtBody_ || std::abs(currentDpiScale_ - 0.0f) < 0.001f)) {
        // Initialized on demand per currentDpiScale_ below
    }
    return rt_ && solidBrush_ && dwrite_;
}

bool GlassRenderer::beginDraw(HDC hdc, RECT bounds, float dpiScale) {
    if (!hdc || bounds.right <= bounds.left || bounds.bottom <= bounds.top) return false;
    if (!ensureResources()) return false;
    const float sc = (std::max)(0.75f, dpiScale);
    if (!fmtBody_ || std::abs(sc - currentDpiScale_) > 0.02f) {
        currentDpiScale_ = sc;
        safeRelease(fmtBody_);
        safeRelease(fmtButton_);
        safeRelease(fmtTitle_);
        safeRelease(fmtHeading_);
        safeRelease(fmtCaption_);
        safeRelease(fmtMono_);
        safeRelease(fmtSmallMono_);
        auto makeFmt = [&](const wchar_t* family, DWRITE_FONT_WEIGHT weight, float sz, IDWriteTextFormat** out) {
            dwrite_->CreateTextFormat(family, nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                                      DWRITE_FONT_STRETCH_NORMAL, sz * currentDpiScale_, L"en-us", out);
            if (*out) {
                (*out)->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                (*out)->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                IDWriteInlineObject* trimSign = nullptr;
                if (SUCCEEDED(dwrite_->CreateEllipsisTrimmingSign(*out, &trimSign))) {
                    DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
                    (*out)->SetTrimming(&trim, trimSign);
                    trimSign->Release();
                }
            }
        };
        makeFmt(L"Segoe UI Variable", DWRITE_FONT_WEIGHT_NORMAL, 12.5f, &fmtBody_);
        makeFmt(L"Segoe UI Variable", DWRITE_FONT_WEIGHT_SEMI_BOLD, 11.5f, &fmtButton_);
        makeFmt(L"Segoe UI Variable", DWRITE_FONT_WEIGHT_SEMI_BOLD, 13.0f, &fmtTitle_);
        makeFmt(L"Segoe UI Variable", DWRITE_FONT_WEIGHT_SEMI_BOLD, 16.0f, &fmtHeading_);
        makeFmt(L"Segoe UI Variable", DWRITE_FONT_WEIGHT_MEDIUM, 10.5f, &fmtCaption_);
        makeFmt(L"Cascadia Mono", DWRITE_FONT_WEIGHT_SEMI_BOLD, 11.5f, &fmtMono_);
        makeFmt(L"Cascadia Mono", DWRITE_FONT_WEIGHT_SEMI_BOLD, 10.0f, &fmtSmallMono_);
    }
    if (FAILED(rt_->BindDC(hdc, &bounds))) {
        releaseTarget();
        if (!ensureResources() || FAILED(rt_->BindDC(hdc, &bounds))) return false;
    }
    rt_->BeginDraw();
    drawing_ = true;
    return true;
}

void GlassRenderer::endDraw() {
    if (!drawing_ || !rt_) return;
    drawing_ = false;
    const HRESULT hr = rt_->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        releaseTarget();
    }
}

void GlassRenderer::clearTransparent() {
    if (!drawing_ || !rt_) return;
    rt_->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
}

void GlassRenderer::drawDepthBackdrop(const RECT& r, bool darkMode, HBITMAP ambientBmp, float ambientAlpha) {
    if (!drawing_ || !rt_) return;
    const D2D1_RECT_F rect = D2D1::RectF(
        static_cast<float>(r.left), static_cast<float>(r.top),
        static_cast<float>(r.right), static_cast<float>(r.bottom));

    // Restrained architectural neutral slate-obsidian (Dark) or cool alabaster-stone (Light)
    D2D1_GRADIENT_STOP stops[2]{};
    if (darkMode) {
        stops[0] = {0.0f, D2D1::ColorF(0.043f, 0.051f, 0.071f, 1.0f)};  // #0B0D12
        stops[1] = {1.0f, D2D1::ColorF(0.067f, 0.078f, 0.106f, 1.0f)};  // #11141B
    } else {
        stops[0] = {0.0f, D2D1::ColorF(0.902f, 0.918f, 0.945f, 1.0f)};  // #E6EAF1
        stops[1] = {1.0f, D2D1::ColorF(0.827f, 0.855f, 0.898f, 1.0f)};  // #D3DAE5
    }
    ID2D1GradientStopCollection* sc = nullptr;
    ID2D1LinearGradientBrush* lg = nullptr;
    if (SUCCEEDED(rt_->CreateGradientStopCollection(stops, 2, &sc))) {
        if (SUCCEEDED(rt_->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties({rect.left, rect.top}, {rect.left, rect.bottom}), sc, &lg))) {
            rt_->FillRectangle(rect, lg);
            lg->Release();
        }
        sc->Release();
    }

    // Subtle radial depth lighting (extremely restrained ambient illumination)
    D2D1_GRADIENT_STOP radStops[2]{};
    radStops[0] = {0.0f, darkMode ? D2D1::ColorF(0.14f, 0.18f, 0.25f, 0.36f)
                                  : D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.55f)};
    radStops[1] = {1.0f, D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f)};
    ID2D1GradientStopCollection* rsc = nullptr;
    ID2D1RadialGradientBrush* rg = nullptr;
    const float w = rect.right - rect.left;
    const float h = rect.bottom - rect.top;
    if (SUCCEEDED(rt_->CreateGradientStopCollection(radStops, 2, &rsc))) {
        if (SUCCEEDED(rt_->CreateRadialGradientBrush(
                D2D1::RadialGradientBrushProperties({rect.left + w * 0.34f, rect.top + h * 0.28f}, {0, 0}, w * 0.52f, h * 0.56f),
                rsc, &rg))) {
            rt_->FillRectangle(rect, rg);
            rg->Release();
        }
        rsc->Release();
    }

    // Subtle blurred video/album ambient aura when playing media (zero-stall sampled off-thread frame)
    if (ambientBmp && ambientAlpha > 0.01f) {
        BITMAP bm{};
        if (GetObjectW(ambientBmp, sizeof(bm), &bm) > 0 && bm.bmWidth > 0 && bm.bmHeight > 0) {
            BITMAPINFO bi{};
            bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bi.bmiHeader.biWidth = bm.bmWidth;
            bi.bmiHeader.biHeight = -bm.bmHeight;
            bi.bmiHeader.biPlanes = 1;
            bi.bmiHeader.biBitCount = 32;
            bi.bmiHeader.biCompression = BI_RGB;
            std::vector<uint32_t> px(static_cast<size_t>(bm.bmWidth) * bm.bmHeight);
            HDC tmp = CreateCompatibleDC(nullptr);
            if (GetDIBits(tmp, ambientBmp, 0, static_cast<UINT>(bm.bmHeight), px.data(), &bi, DIB_RGB_COLORS)) {
                for (uint32_t& c : px) c |= 0xFF000000u;
                ID2D1Bitmap* bmp = nullptr;
                D2D1_BITMAP_PROPERTIES bp = D2D1::BitmapProperties(
                    D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE));
                if (SUCCEEDED(rt_->CreateBitmap(D2D1::SizeU(bm.bmWidth, bm.bmHeight), px.data(),
                                                static_cast<UINT32>(bm.bmWidth * 4), bp, &bmp))) {
                    rt_->DrawBitmap(bmp, rect, std::clamp(ambientAlpha, 0.0f, 0.35f),
                                    D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                    bmp->Release();
                }
            }
            if (tmp) DeleteDC(tmp);
        }
    }
}

void GlassRenderer::drawGlassPanel(const RECT& r, GlassTier tier, bool darkMode, float radiusOverride,
                                   float hoverAmt, bool pressed, bool selected,
                                   const D2D1_COLOR_F* accentTint, bool drawShadow) {
    if (!drawing_ || !rt_ || !solidBrush_) return;
    if (r.right <= r.left || r.bottom <= r.top) return;

    const GlassMaterialSpec& spec = getGlassMaterial(tier, darkMode);
    const float w = static_cast<float>(r.right - r.left);
    const float h = static_cast<float>(r.bottom - r.top);
    const float rawRad = (radiusOverride >= 0.0f) ? radiusOverride : spec.cornerRadius;
    const float rad = std::clamp(rawRad, 0.0f, (std::min)(w, h) * 0.5f);

    const D2D1_RECT_F rect = D2D1::RectF(
        static_cast<float>(r.left), static_cast<float>(r.top),
        static_cast<float>(r.right), static_cast<float>(r.bottom));

    // 1. Multi-layer soft ambient depth shadow
    if (drawShadow && spec.shadowDepth > 0.5f && spec.shadowColor.a > 0.01f) {
        const float layers[3] = {1.0f, 0.62f, 0.30f};
        const float alphas[3] = {0.22f, 0.42f, 0.65f};
        for (int i = 0; i < 3; ++i) {
            const float pad = spec.shadowDepth * layers[i];
            const float yOff = pad * 0.42f;
            D2D1_ROUNDED_RECT sr = D2D1::RoundedRect(
                D2D1::RectF(rect.left - pad * 0.35f, rect.top + yOff,
                            rect.right + pad * 0.35f, rect.bottom + pad * 0.85f),
                rad + pad * 0.35f, rad + pad * 0.35f);
            D2D1_COLOR_F sc = spec.shadowColor;
            sc.a *= alphas[i];
            solidBrush_->SetColor(sc);
            rt_->FillRoundedRectangle(sr, solidBrush_);
        }
    }

    // 2. Frosted translucent glass fill blended cleanly across states
    D2D1_COLOR_F fillCol = lerpColor(spec.tint, spec.tintHover, hoverAmt);
    if (selected) fillCol = lerpColor(fillCol, spec.tintSelected, 0.85f);
    if (pressed) fillCol = lerpColor(fillCol, spec.tintPressed, 0.90f);
    if (accentTint) fillCol = lerpColor(fillCol, *accentTint, 0.55f);

    const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(rect, rad, rad);
    solidBrush_->SetColor(fillCol);
    rt_->FillRoundedRectangle(rr, solidBrush_);

    // 3. Restrained vertical internal reflection sheen
    if (spec.sheenTop.a > 0.005f && h >= 10.0f) {
        D2D1_GRADIENT_STOP stops[2]{
            {0.0f, pressed ? D2D1::ColorF(0, 0, 0, spec.sheenTop.a * 0.6f) : spec.sheenTop},
            {0.58f, D2D1::ColorF(1, 1, 1, 0.0f)}
        };
        ID2D1GradientStopCollection* sc = nullptr;
        ID2D1LinearGradientBrush* lg = nullptr;
        if (SUCCEEDED(rt_->CreateGradientStopCollection(stops, 2, &sc))) {
            if (SUCCEEDED(rt_->CreateLinearGradientBrush(
                    D2D1::LinearGradientBrushProperties({rect.left, rect.top}, {rect.left, rect.bottom}), sc, &lg))) {
                rt_->FillRoundedRectangle(rr, lg);
                lg->Release();
            }
            sc->Release();
        }
    }

    // 4. Delicate outer translucent outline
    if (spec.outerOutline.a > 0.01f) {
        D2D1_ROUNDED_RECT borderR = D2D1::RoundedRect(
            D2D1::RectF(rect.left + 0.5f, rect.top + 0.5f, rect.right - 0.5f, rect.bottom - 0.5f),
            (std::max)(0.0f, rad - 0.5f), (std::max)(0.0f, rad - 0.5f));
        solidBrush_->SetColor(spec.outerOutline);
        rt_->DrawRoundedRectangle(borderR, solidBrush_, spec.strokeWidth);
    }

    // 5. Directional physical glass rim: top-left specular highlight fading seamlessly into bottom-right shadow edge
    if (w >= 8.0f && h >= 8.0f) {
        D2D1_COLOR_F hi = spec.topHighlight;
        hi.a = std::clamp(hi.a * (1.0f + hoverAmt * 0.35f + (selected ? 0.30f : 0.0f)), 0.0f, 0.95f);
        D2D1_GRADIENT_STOP rimStops[3]{
            {0.0f, pressed ? spec.bottomEdge : hi},
            {0.48f, D2D1::ColorF(1, 1, 1, 0.02f)},
            {1.0f, pressed ? hi : spec.bottomEdge}
        };
        ID2D1GradientStopCollection* sc = nullptr;
        ID2D1LinearGradientBrush* lg = nullptr;
        if (SUCCEEDED(rt_->CreateGradientStopCollection(rimStops, 3, &sc))) {
            if (SUCCEEDED(rt_->CreateLinearGradientBrush(
                    D2D1::LinearGradientBrushProperties({rect.left, rect.top}, {rect.right, rect.bottom}), sc, &lg))) {
                D2D1_ROUNDED_RECT innerRim = D2D1::RoundedRect(
                    D2D1::RectF(rect.left + 1.25f, rect.top + 1.25f, rect.right - 1.25f, rect.bottom - 1.25f),
                    (std::max)(0.0f, rad - 1.25f), (std::max)(0.0f, rad - 1.25f));
                rt_->DrawRoundedRectangle(innerRim, lg, 1.0f);
                lg->Release();
            }
            sc->Release();
        }
    }
}

void GlassRenderer::drawGlassButton(const RECT& r, const wchar_t* label, GlassIcon icon, bool darkMode,
                                    float radiusPx, float hoverAmt, bool pressed, bool selected,
                                    float dpiScale, bool primaryAccent, bool dangerAccent,
                                    bool showRestBorder) {
    if (!drawing_ || !rt_ || !solidBrush_) return;
    if (r.right <= r.left || r.bottom <= r.top) return;

    const bool hasFillAtRest = showRestBorder || selected || hoverAmt > 0.02f || pressed || primaryAccent || dangerAccent;
    D2D1_COLOR_F accentCol{};
    const D2D1_COLOR_F* accentPtr = nullptr;
    if (dangerAccent) {
        accentCol = D2D1::ColorF(0.86f, 0.24f, 0.24f, 0.45f);
        accentPtr = &accentCol;
    } else if (primaryAccent) {
        accentCol = darkMode ? D2D1::ColorF(0.88f, 0.92f, 1.00f, 0.30f) : D2D1::ColorF(0.20f, 0.44f, 0.85f, 0.28f);
        accentPtr = &accentCol;
    }

    if (hasFillAtRest) {
        drawGlassPanel(r, GlassTier::Interactive, darkMode, radiusPx, hoverAmt, pressed, selected, accentPtr, selected || primaryAccent);
    }

    const D2D1_COLOR_F fg = dangerAccent
        ? D2D1::ColorF(1.0f, 0.94f, 0.94f, 0.96f)
        : (darkMode ? D2D1::ColorF(0.96f, 0.97f, 0.99f, (selected || hoverAmt > 0.2f) ? 0.98f : 0.88f)
                    : D2D1::ColorF(0.08f, 0.10f, 0.14f, (selected || hoverAmt > 0.2f) ? 0.98f : 0.86f));

    const bool hasText = (label && *label);
    const bool hasIcon = (icon != GlassIcon::None);

    if (hasIcon && hasText) {
        const float iconBox = std::clamp(static_cast<float>(r.bottom - r.top) * 0.62f, 12.0f * dpiScale, 18.0f * dpiScale);
        RECT iconR{r.left + static_cast<LONG>(8.0f * dpiScale),
                   (r.top + r.bottom - static_cast<LONG>(iconBox)) / 2,
                   r.left + static_cast<LONG>(8.0f * dpiScale + iconBox),
                   (r.top + r.bottom + static_cast<LONG>(iconBox)) / 2};
        RECT textR{iconR.right + static_cast<LONG>(4.0f * dpiScale), r.top, r.right - static_cast<LONG>(6.0f * dpiScale), r.bottom};
        drawIcon(iconR, icon, fg, dpiScale);
        drawText(textR, label, GlassTextRole::Button, fg, DWRITE_TEXT_ALIGNMENT_LEADING);
    } else if (hasIcon) {
        drawIcon(r, icon, fg, dpiScale);
    } else if (hasText) {
        drawText(r, label, GlassTextRole::Button, fg, DWRITE_TEXT_ALIGNMENT_CENTER);
    }
}

void GlassRenderer::drawText(const RECT& r, const wchar_t* text, GlassTextRole role, D2D1_COLOR_F color,
                             DWRITE_TEXT_ALIGNMENT hAlign, DWRITE_PARAGRAPH_ALIGNMENT vAlign, bool singleLine) {
    if (!drawing_ || !rt_ || !solidBrush_ || !text || !*text) return;
    IDWriteTextFormat* fmt = fmtBody_;
    switch (role) {
    case GlassTextRole::Button: fmt = fmtButton_; break;
    case GlassTextRole::Title: fmt = fmtTitle_; break;
    case GlassTextRole::Heading: fmt = fmtHeading_; break;
    case GlassTextRole::Caption: fmt = fmtCaption_; break;
    case GlassTextRole::Mono: fmt = fmtMono_; break;
    case GlassTextRole::SmallMono: fmt = fmtSmallMono_; break;
    case GlassTextRole::Body:
    default: fmt = fmtBody_; break;
    }
    if (!fmt) return;
    fmt->SetTextAlignment(hAlign);
    fmt->SetParagraphAlignment(vAlign);
    fmt->SetWordWrapping(singleLine ? DWRITE_WORD_WRAPPING_NO_WRAP : DWRITE_WORD_WRAPPING_WRAP);
    solidBrush_->SetColor(color);
    const D2D1_RECT_F layout = D2D1::RectF(
        static_cast<float>(r.left), static_cast<float>(r.top),
        static_cast<float>(r.right), static_cast<float>(r.bottom));
    rt_->DrawTextW(text, static_cast<UINT32>(wcslen(text)), fmt, layout, solidBrush_,
                   D2D1_DRAW_TEXT_OPTIONS_CLIP | D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
}

void GlassRenderer::drawIcon(const RECT& r, GlassIcon icon, D2D1_COLOR_F color, float dpiScale) {
    if (!drawing_ || !rt_ || !solidBrush_ || icon == GlassIcon::None) return;
    const float w = static_cast<float>(r.right - r.left);
    const float h = static_cast<float>(r.bottom - r.top);
    const float cx = r.left + w * 0.5f;
    const float cy = r.top + h * 0.5f;
    const float u = std::clamp((std::min)(w, h) * 0.28f, 4.5f * dpiScale, 9.0f * dpiScale);
    const float stroke = (std::max)(1.35f, 1.5f * dpiScale);

    solidBrush_->SetColor(color);
    ID2D1StrokeStyle* roundCap = nullptr;
    D2D1_STROKE_STYLE_PROPERTIES sp = D2D1::StrokeStyleProperties(
        D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND);
    factory_->CreateStrokeStyle(&sp, nullptr, 0, &roundCap);

    auto drawPath = [&](const D2D1_POINT_2F* pts, size_t n, bool closed, bool filled) {
        ID2D1PathGeometry* geo = nullptr;
        if (FAILED(factory_->CreatePathGeometry(&geo))) return;
        ID2D1GeometrySink* sink = nullptr;
        if (SUCCEEDED(geo->Open(&sink))) {
            sink->BeginFigure(pts[0], filled ? D2D1_FIGURE_BEGIN_FILLED : D2D1_FIGURE_BEGIN_HOLLOW);
            for (size_t i = 1; i < n; ++i) sink->AddLine(pts[i]);
            sink->EndFigure(closed ? D2D1_FIGURE_END_CLOSED : D2D1_FIGURE_END_OPEN);
            sink->Close();
            sink->Release();
            if (filled) rt_->FillGeometry(geo, solidBrush_);
            else rt_->DrawGeometry(geo, solidBrush_, stroke, roundCap);
        }
        geo->Release();
    };

    switch (icon) {
    case GlassIcon::AuroraPrism: {
        D2D1_POINT_2F outer[4] = {{cx, cy - u}, {cx + u * 0.9f, cy}, {cx, cy + u}, {cx - u * 0.9f, cy}};
        drawPath(outer, 4, true, false);
        rt_->FillEllipse(D2D1::Ellipse({cx, cy}, u * 0.28f, u * 0.28f), solidBrush_);
        break;
    }
    case GlassIcon::Play: {
        D2D1_POINT_2F tri[3] = {{cx - u * 0.48f, cy - u * 0.78f}, {cx + u * 0.74f, cy}, {cx - u * 0.48f, cy + u * 0.78f}};
        drawPath(tri, 3, true, true);
        break;
    }
    case GlassIcon::Pause: {
        const float bw = (std::max)(2.2f, u * 0.34f);
        const float bh = u * 1.45f;
        rt_->FillRoundedRectangle(D2D1::RoundedRect({cx - u * 0.56f, cy - bh * 0.5f, cx - u * 0.56f + bw, cy + bh * 0.5f}, 1.2f, 1.2f), solidBrush_);
        rt_->FillRoundedRectangle(D2D1::RoundedRect({cx + u * 0.56f - bw, cy - bh * 0.5f, cx + u * 0.56f, cy + bh * 0.5f}, 1.2f, 1.2f), solidBrush_);
        break;
    }
    case GlassIcon::Back10: {
        D2D1_POINT_2F p1[3] = {{cx, cy - u * 0.55f}, {cx - u * 0.65f, cy}, {cx, cy + u * 0.55f}};
        D2D1_POINT_2F p2[3] = {{cx + u * 0.65f, cy - u * 0.55f}, {cx, cy}, {cx + u * 0.65f, cy + u * 0.55f}};
        drawPath(p1, 3, true, true);
        drawPath(p2, 3, true, true);
        break;
    }
    case GlassIcon::Fwd10: {
        D2D1_POINT_2F p1[3] = {{cx - u * 0.65f, cy - u * 0.55f}, {cx, cy}, {cx - u * 0.65f, cy + u * 0.55f}};
        D2D1_POINT_2F p2[3] = {{cx, cy - u * 0.55f}, {cx + u * 0.65f, cy}, {cx, cy + u * 0.55f}};
        drawPath(p1, 3, true, true);
        drawPath(p2, 3, true, true);
        break;
    }
    case GlassIcon::Next: {
        D2D1_POINT_2F p1[3] = {{cx - u * 0.65f, cy - u * 0.6f}, {cx + u * 0.35f, cy}, {cx - u * 0.65f, cy + u * 0.6f}};
        drawPath(p1, 3, true, true);
        rt_->DrawLine({cx + u * 0.58f, cy - u * 0.56f}, {cx + u * 0.58f, cy + u * 0.56f}, solidBrush_, stroke * 1.15f, roundCap);
        break;
    }
    case GlassIcon::Shuffle: {
        D2D1_POINT_2F a[2] = {{cx - u * 0.8f, cy + u * 0.45f}, {cx + u * 0.7f, cy - u * 0.45f}};
        D2D1_POINT_2F b[2] = {{cx - u * 0.8f, cy - u * 0.45f}, {cx + u * 0.7f, cy + u * 0.45f}};
        drawPath(a, 2, false, false);
        drawPath(b, 2, false, false);
        break;
    }
    case GlassIcon::Repeat: {
        rt_->DrawRoundedRectangle(D2D1::RoundedRect({cx - u * 0.8f, cy - u * 0.45f, cx + u * 0.8f, cy + u * 0.45f}, u * 0.35f, u * 0.35f), solidBrush_, stroke, roundCap);
        break;
    }
    case GlassIcon::VolumeHigh:
    case GlassIcon::VolumeMuted: {
        D2D1_POINT_2F spk[6] = {
            {cx - u * 0.85f, cy - u * 0.3f}, {cx - u * 0.42f, cy - u * 0.3f},
            {cx + u * 0.08f, cy - u * 0.72f}, {cx + u * 0.08f, cy + u * 0.72f},
            {cx - u * 0.42f, cy + u * 0.3f}, {cx - u * 0.85f, cy + u * 0.3f}
        };
        drawPath(spk, 6, true, true);
        if (icon == GlassIcon::VolumeMuted) {
            rt_->DrawLine({cx + u * 0.35f, cy - u * 0.38f}, {cx + u * 0.9f, cy + u * 0.38f}, solidBrush_, stroke, roundCap);
            rt_->DrawLine({cx + u * 0.9f, cy - u * 0.38f}, {cx + u * 0.35f, cy + u * 0.38f}, solidBrush_, stroke, roundCap);
        } else {
            D2D1_POINT_2F arc1[3] = {{cx + u * 0.38f, cy - u * 0.38f}, {cx + u * 0.56f, cy}, {cx + u * 0.38f, cy + u * 0.38f}};
            D2D1_POINT_2F arc2[3] = {{cx + u * 0.65f, cy - u * 0.62f}, {cx + u * 0.90f, cy}, {cx + u * 0.65f, cy + u * 0.62f}};
            drawPath(arc1, 3, false, false);
            drawPath(arc2, 3, false, false);
        }
        break;
    }
    case GlassIcon::Subtitles: {
        rt_->DrawRoundedRectangle(D2D1::RoundedRect({cx - u * 0.9f, cy - u * 0.62f, cx + u * 0.9f, cy + u * 0.62f}, 2.5f, 2.5f), solidBrush_, stroke, roundCap);
        rt_->DrawLine({cx - u * 0.55f, cy + u * 0.16f}, {cx - u * 0.08f, cy + u * 0.16f}, solidBrush_, stroke, roundCap);
        rt_->DrawLine({cx + u * 0.12f, cy + u * 0.16f}, {cx + u * 0.55f, cy + u * 0.16f}, solidBrush_, stroke, roundCap);
        break;
    }
    case GlassIcon::Snapshot: {
        rt_->DrawRoundedRectangle(D2D1::RoundedRect({cx - u * 0.85f, cy - u * 0.55f, cx + u * 0.85f, cy + u * 0.62f}, 2.5f, 2.5f), solidBrush_, stroke, roundCap);
        rt_->DrawEllipse(D2D1::Ellipse({cx, cy + u * 0.04f}, u * 0.32f, u * 0.32f), solidBrush_, stroke);
        break;
    }
    case GlassIcon::Pip: {
        rt_->DrawRoundedRectangle(D2D1::RoundedRect({cx - u * 0.88f, cy - u * 0.62f, cx + u * 0.88f, cy + u * 0.62f}, 2.0f, 2.0f), solidBrush_, stroke, roundCap);
        rt_->FillRoundedRectangle(D2D1::RoundedRect({cx + u * 0.04f, cy, cx + u * 0.68f, cy + u * 0.44f}, 1.5f, 1.5f), solidBrush_);
        break;
    }
    case GlassIcon::Fullscreen: {
        const float k = u * 0.78f, t = u * 0.42f;
        D2D1_POINT_2F tl[3] = {{cx - k, cy - k + t}, {cx - k, cy - k}, {cx - k + t, cy - k}};
        D2D1_POINT_2F tr[3] = {{cx + k - t, cy - k}, {cx + k, cy - k}, {cx + k, cy - k + t}};
        D2D1_POINT_2F br[3] = {{cx + k, cy + k - t}, {cx + k, cy + k}, {cx + k - t, cy + k}};
        D2D1_POINT_2F bl[3] = {{cx - k + t, cy + k}, {cx - k, cy + k}, {cx - k, cy + k - t}};
        drawPath(tl, 3, false, false);
        drawPath(tr, 3, false, false);
        drawPath(br, 3, false, false);
        drawPath(bl, 3, false, false);
        break;
    }
    case GlassIcon::FullscreenExit: {
        const float k = u * 0.35f, m = u * 0.82f;
        D2D1_POINT_2F tl[3] = {{cx - m, cy - k}, {cx - k, cy - k}, {cx - k, cy - m}};
        D2D1_POINT_2F tr[3] = {{cx + m, cy - k}, {cx + k, cy - k}, {cx + k, cy - m}};
        D2D1_POINT_2F br[3] = {{cx + m, cy + k}, {cx + k, cy + k}, {cx + k, cy + m}};
        D2D1_POINT_2F bl[3] = {{cx - m, cy + k}, {cx - k, cy + k}, {cx - k, cy + m}};
        drawPath(tl, 3, false, false);
        drawPath(tr, 3, false, false);
        drawPath(br, 3, false, false);
        drawPath(bl, 3, false, false);
        break;
    }
    case GlassIcon::Sidebar: {
        rt_->DrawRoundedRectangle(D2D1::RoundedRect({cx - u * 0.88f, cy - u * 0.66f, cx + u * 0.88f, cy + u * 0.66f}, 2.0f, 2.0f), solidBrush_, stroke, roundCap);
        rt_->DrawLine({cx + u * 0.28f, cy - u * 0.62f}, {cx + u * 0.28f, cy + u * 0.62f}, solidBrush_, stroke, roundCap);
        break;
    }
    case GlassIcon::Sun: {
        rt_->DrawEllipse(D2D1::Ellipse({cx, cy}, u * 0.42f, u * 0.42f), solidBrush_, stroke);
        for (int a = 0; a < 8; ++a) {
            const float rad = a * 0.785398f;
            rt_->DrawLine({cx + std::cos(rad) * u * 0.65f, cy + std::sin(rad) * u * 0.65f},
                          {cx + std::cos(rad) * u * 0.90f, cy + std::sin(rad) * u * 0.90f}, solidBrush_, stroke, roundCap);
        }
        break;
    }
    case GlassIcon::Moon: {
        ID2D1PathGeometry* geo = nullptr;
        if (SUCCEEDED(factory_->CreatePathGeometry(&geo))) {
            ID2D1GeometrySink* sink = nullptr;
            if (SUCCEEDED(geo->Open(&sink))) {
                const float rOuter = u * 0.82f;
                const float rInner = u * 0.68f;
                D2D1_POINT_2F pTop{cx + rOuter * 0.35f, cy - rOuter * 0.86f};
                D2D1_POINT_2F pBot{cx + rOuter * 0.35f, cy + rOuter * 0.86f};
                sink->BeginFigure(pTop, D2D1_FIGURE_BEGIN_FILLED);
                sink->AddArc(D2D1::ArcSegment(pBot, {rOuter, rOuter}, 0.0f,
                                              D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE, D2D1_ARC_SIZE_LARGE));
                sink->AddArc(D2D1::ArcSegment(pTop, {rInner, rInner}, 0.0f,
                                              D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
                sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                sink->Close();
                sink->Release();
                rt_->FillGeometry(geo, solidBrush_);
            }
            geo->Release();
        }
        break;
    }
    case GlassIcon::Minimize: {
        rt_->DrawLine({cx - u * 0.62f, cy + u * 0.22f}, {cx + u * 0.62f, cy + u * 0.22f}, solidBrush_, stroke, roundCap);
        break;
    }
    case GlassIcon::Theater: {
        rt_->DrawRoundedRectangle(D2D1::RoundedRect({cx - u * 0.85f, cy - u * 0.55f, cx + u * 0.85f, cy + u * 0.55f}, 2.0f, 2.0f), solidBrush_, stroke, roundCap);
        break;
    }
    case GlassIcon::Close: {
        rt_->DrawLine({cx - u * 0.58f, cy - u * 0.58f}, {cx + u * 0.58f, cy + u * 0.58f}, solidBrush_, stroke, roundCap);
        rt_->DrawLine({cx + u * 0.58f, cy - u * 0.58f}, {cx - u * 0.58f, cy + u * 0.58f}, solidBrush_, stroke, roundCap);
        break;
    }
    case GlassIcon::OpenFolder:
    case GlassIcon::PlusFile:
    case GlassIcon::LinkUrl:
    case GlassIcon::ScanFolder:
    case GlassIcon::Palette:
    case GlassIcon::Speed:
    case GlassIcon::BoostBolt:
    case GlassIcon::AbRepeat:
    default: {
        if (icon == GlassIcon::BoostBolt) {
            D2D1_POINT_2F bolt[4] = {{cx + u * 0.12f, cy - u * 0.82f}, {cx - u * 0.42f, cy + u * 0.04f},
                                     {cx + u * 0.08f, cy + u * 0.04f}, {cx - u * 0.12f, cy + u * 0.82f}};
            drawPath(bolt, 4, false, false);
        } else if (icon == GlassIcon::LinkUrl) {
            rt_->DrawRoundedRectangle(D2D1::RoundedRect({cx - u * 0.82f, cy - u * 0.34f, cx + u * 0.10f, cy + u * 0.34f}, u * 0.3f, u * 0.3f), solidBrush_, stroke, roundCap);
            rt_->DrawRoundedRectangle(D2D1::RoundedRect({cx - u * 0.10f, cy - u * 0.34f, cx + u * 0.82f, cy + u * 0.34f}, u * 0.3f, u * 0.3f), solidBrush_, stroke, roundCap);
        } else if (icon == GlassIcon::PlusFile) {
            rt_->DrawLine({cx - u * 0.58f, cy}, {cx + u * 0.58f, cy}, solidBrush_, stroke, roundCap);
            rt_->DrawLine({cx, cy - u * 0.58f}, {cx, cy + u * 0.58f}, solidBrush_, stroke, roundCap);
        } else {
            rt_->DrawEllipse(D2D1::Ellipse({cx, cy}, u * 0.55f, u * 0.55f), solidBrush_, stroke);
        }
        break;
    }
    }

    if (roundCap) roundCap->Release();
}

void GlassRenderer::drawSeekbar(const RECT& trackRect, double progress01, double hoverAnim,
                                double hoverRatio, bool showHoverTick, bool abActive,
                                double aRatio, double bRatio, bool darkMode, float dpiScale) {
    if (!drawing_ || !rt_ || !solidBrush_) return;
    if (trackRect.right <= trackRect.left || trackRect.bottom <= trackRect.top) return;

    const float cy = (trackRect.top + trackRect.bottom) * 0.5f;
    const float left = static_cast<float>(trackRect.left);
    const float right = static_cast<float>(trackRect.right);
    const float span = (std::max)(1.0f, right - left);
    const float trackHalfH = (1.8f + 1.5f * static_cast<float>(hoverAnim)) * dpiScale;

    // Subtle translucent recessed seekbar track
    const D2D1_ROUNDED_RECT groove = D2D1::RoundedRect(
        D2D1::RectF(left, cy - trackHalfH, right, cy + trackHalfH), trackHalfH, trackHalfH);
    solidBrush_->SetColor(darkMode ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.16f)
                                   : D2D1::ColorF(0.10f, 0.14f, 0.22f, 0.16f));
    rt_->FillRoundedRectangle(groove, solidBrush_);

    // A -> B Repeat soft translucent span
    if (abActive) {
        const float ax = left + span * static_cast<float>(std::clamp(aRatio, 0.0, 1.0));
        const float bx = left + span * static_cast<float>(std::clamp(bRatio, 0.0, 1.0));
        const D2D1_ROUNDED_RECT abR = D2D1::RoundedRect(
            D2D1::RectF((std::min)(ax, bx), cy - trackHalfH, (std::max)(ax + 3.0f, bx), cy + trackHalfH),
            trackHalfH, trackHalfH);
        solidBrush_->SetColor(darkMode ? D2D1::ColorF(0.42f, 0.72f, 1.0f, 0.34f)
                                       : D2D1::ColorF(0.18f, 0.45f, 0.85f, 0.28f));
        rt_->FillRoundedRectangle(abR, solidBrush_);
    }

    // Hover phantom preview indicator
    if (showHoverTick) {
        const float hx = left + span * static_cast<float>(std::clamp(hoverRatio, 0.0, 1.0));
        if (hx > left + 2.0f) {
            solidBrush_->SetColor(darkMode ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.22f)
                                           : D2D1::ColorF(0.10f, 0.14f, 0.22f, 0.20f));
            rt_->FillRoundedRectangle(D2D1::RoundedRect(
                D2D1::RectF(left, cy - trackHalfH, hx, cy + trackHalfH), trackHalfH, trackHalfH), solidBrush_);
        }
    }

    // Brighter luminous progress fill
    const float fillX = left + span * static_cast<float>(std::clamp(progress01, 0.0, 1.0));
    if (fillX > left + 1.0f) {
        // Subtle ambient bloom under progress track
        solidBrush_->SetColor(darkMode ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.10f)
                                       : D2D1::ColorF(0.20f, 0.45f, 0.85f, 0.14f));
        rt_->FillRoundedRectangle(D2D1::RoundedRect(
            D2D1::RectF(left, cy - trackHalfH - 1.5f * dpiScale, fillX, cy + trackHalfH + 1.5f * dpiScale),
            trackHalfH + 1.5f * dpiScale, trackHalfH + 1.5f * dpiScale), solidBrush_);

        solidBrush_->SetColor(darkMode ? D2D1::ColorF(0.96f, 0.98f, 1.00f, 0.86f)
                                       : D2D1::ColorF(0.16f, 0.36f, 0.72f, 0.82f));
        rt_->FillRoundedRectangle(D2D1::RoundedRect(
            D2D1::RectF(left, cy - trackHalfH, fillX, cy + trackHalfH), trackHalfH, trackHalfH), solidBrush_);
    }

    // Small luminous circular playback thumb with soft optical halo
    const float thumbR = (4.6f + 2.2f * static_cast<float>(hoverAnim)) * dpiScale;
    const float thumbX = std::clamp(fillX, left + thumbR, right - thumbR);
    solidBrush_->SetColor(darkMode ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.18f + 0.14f * static_cast<float>(hoverAnim))
                                   : D2D1::ColorF(0.18f, 0.42f, 0.82f, 0.20f));
    rt_->FillEllipse(D2D1::Ellipse({thumbX, cy}, thumbR + 3.0f * dpiScale, thumbR + 3.0f * dpiScale), solidBrush_);

    solidBrush_->SetColor(darkMode ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.96f)
                                   : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.98f));
    rt_->FillEllipse(D2D1::Ellipse({thumbX, cy}, thumbR, thumbR), solidBrush_);

    if (!darkMode) {
        solidBrush_->SetColor(D2D1::ColorF(0.16f, 0.36f, 0.72f, 0.55f));
        rt_->DrawEllipse(D2D1::Ellipse({thumbX, cy}, thumbR, thumbR), solidBrush_, 1.0f * dpiScale);
    }
}

void GlassRenderer::drawVolumeSlider(const RECT& trackRect, int volume, bool boost, bool muted,
                                     bool darkMode, float dpiScale) {
    if (!drawing_ || !rt_ || !solidBrush_) return;
    if (trackRect.right <= trackRect.left || trackRect.bottom <= trackRect.top) return;

    const float cy = (trackRect.top + trackRect.bottom) * 0.5f;
    const float left = static_cast<float>(trackRect.left);
    const float right = static_cast<float>(trackRect.right);
    const float span = (std::max)(1.0f, right - left);
    const float halfH = 2.4f * dpiScale;

    solidBrush_->SetColor(darkMode ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.15f)
                                   : D2D1::ColorF(0.10f, 0.14f, 0.22f, 0.16f));
    rt_->FillRoundedRectangle(D2D1::RoundedRect(
        D2D1::RectF(left, cy - halfH, right, cy + halfH), halfH, halfH), solidBrush_);

    const int maxVol = boost ? 200 : 100;
    const float ratio = muted ? 0.0f : std::clamp(static_cast<float>(volume) / static_cast<float>(maxVol), 0.0f, 1.0f);
    const float fillX = left + span * ratio;
    if (fillX > left + 1.0f) {
        const D2D1_COLOR_F col = (boost && volume > 100)
            ? D2D1::ColorF(0.95f, 0.52f, 0.44f, 0.88f)
            : (darkMode ? D2D1::ColorF(0.94f, 0.97f, 1.00f, 0.82f) : D2D1::ColorF(0.16f, 0.36f, 0.72f, 0.80f));
        solidBrush_->SetColor(col);
        rt_->FillRoundedRectangle(D2D1::RoundedRect(
            D2D1::RectF(left, cy - halfH, fillX, cy + halfH), halfH, halfH), solidBrush_);
    }

    const float tr = 4.2f * dpiScale;
    const float tx = std::clamp(fillX, left + tr, right - tr);
    solidBrush_->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.96f));
    rt_->FillEllipse(D2D1::Ellipse({tx, cy}, tr, tr), solidBrush_);
    if (!darkMode) {
        solidBrush_->SetColor(D2D1::ColorF(0.20f, 0.32f, 0.52f, 0.45f));
        rt_->DrawEllipse(D2D1::Ellipse({tx, cy}, tr, tr), solidBrush_, 1.0f);
    }
}

void GlassRenderer::drawDivider(const RECT& r, bool darkMode) {
    if (!drawing_ || !rt_ || !solidBrush_) return;
    solidBrush_->SetColor(darkMode ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.12f)
                                   : D2D1::ColorF(0.15f, 0.22f, 0.32f, 0.14f));
    const float y = (r.top + r.bottom) * 0.5f;
    rt_->DrawLine({static_cast<float>(r.left), y}, {static_cast<float>(r.right), y}, solidBrush_, 1.0f);
}

}  // namespace aurora
