#pragma once

#include "../settings/settings_store.h"
#include <d2d1.h>
#include <dwrite.h>
#include <windows.h>

namespace aurora {

enum class GlassTier {
    Primary = 0,     // Floating top nav, floating playback dock, fullscreen overlay, hover tooltip (45-70% bg visibility)
    Secondary = 1,   // Sidebar drawer, popup menus, settings panels & dialog containers (25-45% bg visibility)
    Interactive = 2, // Buttons, nav items, segmented tabs, selectable rows
    SubtleTrack = 3  // Recessed seekbar groove, volume track, segmented bar housing
};

enum class GlassIcon {
    None = 0,
    AuroraPrism,
    Play,
    Pause,
    Back10,
    Fwd10,
    Next,
    Shuffle,
    Repeat,
    AbRepeat,
    VolumeHigh,
    VolumeMuted,
    BoostBolt,
    Subtitles,
    Speed,
    Snapshot,
    Pip,
    Fullscreen,
    FullscreenExit,
    Sidebar,
    Sun,
    Moon,
    Palette,
    OpenFolder,
    PlusFile,
    LinkUrl,
    ScanFolder,
    Minimize,
    Theater,
    Close
};

enum class GlassTextRole {
    Body = 0,        // 13pt Segoe UI Variable Regular/Medium
    Button = 1,      // 12pt Segoe UI Variable SemiBold
    Title = 2,       // 13.5pt Segoe UI Variable SemiBold
    Heading = 3,     // 16pt Segoe UI Variable SemiBold
    Caption = 4,     // 11pt Segoe UI Variable Medium
    Mono = 5,        // 12pt Cascadia Mono tabular figures
    SmallMono = 6    // 10.5pt Cascadia Mono technical badges
};

struct GlassMaterialSpec {
    D2D1_COLOR_F tint;
    D2D1_COLOR_F tintHover;
    D2D1_COLOR_F tintPressed;
    D2D1_COLOR_F tintSelected;
    D2D1_COLOR_F topHighlight;      // Inner bright edge along top & left
    D2D1_COLOR_F bottomEdge;        // Opposite darker edge along bottom & right
    D2D1_COLOR_F outerOutline;      // Subtle translucent border
    D2D1_COLOR_F sheenTop;          // Restrained upper optical reflection
    D2D1_COLOR_F shadowColor;       // Soft multi-pass ambient depth shadow
    float cornerRadius = 12.0f;
    float shadowDepth = 10.0f;
    float strokeWidth = 1.0f;
    int animDurationMs = 180;
};

const GlassMaterialSpec& getGlassMaterial(GlassTier tier, bool darkMode);

// Windows DWM & composition integration (acrylic/blur behind + rounded corners + dark frame; graceful fallback)
void configureGlassPopupWindow(HWND hwnd, bool enabled, bool darkMode, bool enableAcrylicBlur = true);
void configureGlassDialogWindow(HWND hwnd, bool enabled, bool darkMode);
void applyGlassDialogTheme(HWND dlg, ThemeMode theme, bool darkMode);
void setGlassRoundedRegion(HWND childHwnd, bool enabled, int radiusPx);

// Reusable hardware Direct2D + DirectWrite renderer bound cleanly onto existing GDI back-buffers
class GlassRenderer {
public:
    GlassRenderer() = default;
    ~GlassRenderer();

    GlassRenderer(const GlassRenderer&) = delete;
    GlassRenderer& operator=(const GlassRenderer&) = delete;

    bool beginDraw(HDC hdc, RECT bounds, float dpiScale = 1.0f);
    void endDraw();

    void clearTransparent();

    // Neutral architectural depth backdrop + optional blurred video ambient aura
    void drawDepthBackdrop(const RECT& r, bool darkMode, HBITMAP ambientBmp = nullptr, float ambientAlpha = 0.22f);

    // Core optical glass primitive: multi-layer ambient shadow + frosted fill + directional specular edges
    void drawGlassPanel(const RECT& r, GlassTier tier, bool darkMode, float radiusOverride = -1.0f,
                        float hoverAmt = 0.0f, bool pressed = false, bool selected = false,
                        const D2D1_COLOR_F* accentTint = nullptr, bool drawShadow = true);

    void drawGlassButton(const RECT& r, const wchar_t* label, GlassIcon icon, bool darkMode,
                         float radiusPx, float hoverAmt, bool pressed, bool selected,
                         float dpiScale, bool primaryAccent = false, bool dangerAccent = false,
                         bool showRestBorder = false);

    void drawText(const RECT& r, const wchar_t* text, GlassTextRole role, D2D1_COLOR_F color,
                  DWRITE_TEXT_ALIGNMENT hAlign = DWRITE_TEXT_ALIGNMENT_LEADING,
                  DWRITE_PARAGRAPH_ALIGNMENT vAlign = DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
                  bool singleLine = true);

    void drawIcon(const RECT& r, GlassIcon icon, D2D1_COLOR_F color, float dpiScale);

    void drawSeekbar(const RECT& trackRect, double progress01, double hoverAnim,
                     double hoverRatio, bool showHoverTick, bool abActive,
                     double aRatio, double bRatio, bool darkMode, float dpiScale);

    void drawVolumeSlider(const RECT& trackRect, int volume, bool boost, bool muted,
                          bool darkMode, float dpiScale);

    void drawDivider(const RECT& r, bool darkMode);

    ID2D1DCRenderTarget* rt() const { return rt_; }

private:
    bool ensureResources();
    void releaseTarget();

    ID2D1Factory* factory_ = nullptr;
    IDWriteFactory* dwrite_ = nullptr;
    ID2D1DCRenderTarget* rt_ = nullptr;
    ID2D1SolidColorBrush* solidBrush_ = nullptr;

    IDWriteTextFormat* fmtBody_ = nullptr;
    IDWriteTextFormat* fmtButton_ = nullptr;
    IDWriteTextFormat* fmtTitle_ = nullptr;
    IDWriteTextFormat* fmtHeading_ = nullptr;
    IDWriteTextFormat* fmtCaption_ = nullptr;
    IDWriteTextFormat* fmtMono_ = nullptr;
    IDWriteTextFormat* fmtSmallMono_ = nullptr;
    float currentDpiScale_ = 1.0f;
    bool drawing_ = false;
};

}  // namespace aurora
