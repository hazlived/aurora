#pragma once

#include "liquid_glass.h"
#include "../settings/settings_store.h"
#include <d2d1.h>
#include <windows.h>

namespace aurora {

// Centralized design tokens for Restrained Skeuomorphic (Light/Dark) and Minimal Studio (Light/Dark)
struct StudioSkeuoTokens {
    bool isSkeuomorphic = true;
    bool darkMode = false;

    D2D1_COLOR_F canvasTop;
    D2D1_COLOR_F canvasBot;
    D2D1_COLOR_F panelTop;
    D2D1_COLOR_F panelBot;
    D2D1_COLOR_F secondarySurface;
    D2D1_COLOR_F wellFill;
    D2D1_COLOR_F wellInnerShadow;
    D2D1_COLOR_F wellBottomRim;

    D2D1_COLOR_F btnTop;
    D2D1_COLOR_F btnBot;
    D2D1_COLOR_F btnHoverTop;
    D2D1_COLOR_F btnHoverBot;
    D2D1_COLOR_F btnPressedTop;
    D2D1_COLOR_F btnPressedBot;

    D2D1_COLOR_F border;
    D2D1_COLOR_F subtleBorder;
    D2D1_COLOR_F topHighlight;
    D2D1_COLOR_F bottomShadow;

    D2D1_COLOR_F textPrimary;
    D2D1_COLOR_F textSecondary;
    D2D1_COLOR_F textTertiary;

    D2D1_COLOR_F accent;
    D2D1_COLOR_F accentHover;
    D2D1_COLOR_F selectedFill;
    D2D1_COLOR_F ledActive;       // Subtle active hardware indicator LED (Skeuo) / same as accent (Studio)
    D2D1_COLOR_F ledAlert;        // Boost / danger indicator

    float cornerRadiusPanel = 6.0f;
    float cornerRadiusButton = 5.0f;
    float buttonDepth = 2.0f;
    int animDurationMs = 170;
};

const StudioSkeuoTokens& getStudioSkeuoTokens(ThemeMode mode, bool darkMode);

// Backdrop, surfaces & interactive controls rendered cleanly via shared Direct2D GlassRenderer
void drawStudioSkeuoBackdrop(GlassRenderer& g, const RECT& r, ThemeMode mode, bool darkMode);
void drawStudioSkeuoPanel(GlassRenderer& g, const RECT& r, ThemeMode mode, bool darkMode,
                          bool recessed = false, float radiusOverride = -1.0f);
void drawStudioSkeuoButton(GlassRenderer& g, const RECT& r, const wchar_t* label, GlassIcon icon,
                           ThemeMode mode, bool darkMode, float hoverAmt, bool pressed,
                           bool selected, float dpiScale, bool primaryAccent = false,
                           bool dangerAccent = false, bool silentRest = false, float radiusOverride = -1.0f);
void drawStudioSkeuoSeekbar(GlassRenderer& g, const RECT& trackRect, double progress01, double hoverAnim,
                            double hoverRatio, bool showHoverTick, bool abActive,
                            double aRatio, double bRatio, ThemeMode mode, bool darkMode, float dpiScale);
void drawStudioSkeuoVolume(GlassRenderer& g, const RECT& areaRect, int volume, bool boost, bool muted,
                           ThemeMode mode, bool darkMode, float dpiScale);
void drawStudioSkeuoDivider(GlassRenderer& g, const RECT& r, ThemeMode mode, bool darkMode);

// Uniform dialog theme application for Skeuomorphic and Studio (Light + Dark)
void applyStudioSkeuoDialogTheme(HWND dlg, ThemeMode mode, bool darkMode);

}  // namespace aurora
