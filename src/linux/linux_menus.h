#pragma once

#include "../engine/playback_controller.h"
#include "../settings/settings_store.h"
#include "cairo_theme.h"

#include <gtk/gtk.h>
#include <functional>
#include <string>
#include <vector>

namespace aurora::linux_ui {

struct ThemedMenuChip {
    std::string label;
    bool highlighted = false;
    std::function<bool()> highlightedFn;
    std::function<void()> onClick;
};

struct ThemedMenuItem {
    std::string label;
    std::string shortcut;
    bool checked = false;
    bool enabled = true;
    bool isSeparator = false;
    std::function<std::string()> dynamicValueFn;
    std::function<void()> onClick;
    std::vector<ThemedMenuChip> inlineChips;
};

/**
 * Show a 1:1 Windows-matched custom Cairo-rendered dropdown / context menu
 * (Neo-Brutalist, Restrained Skeuomorphic, Liquid Glass, Minimal Studio)
 * anchored to `anchorWidget` at `anchorRect`.
 */
void showCustomThemedMenu(GtkWidget* anchorWidget, const CairoRect& anchorRect,
                          ThemeMode mode, bool darkMode, bool contextAtCursor,
                          std::vector<ThemedMenuItem> items);

/**
 * Show the anchored Speed Control popup directly above the `1X` speed button.
 */
void showSpeedPopup(GtkWidget* anchorWidget, const CairoRect& anchorRect,
                    ThemeMode mode, bool darkMode, double initialRate,
                    std::function<void(double)> onRateChanged);

/**
 * Show the anchored Subtitles & Styling popup directly above the `CC` button.
 */
void showSubtitlePopup(GtkWidget* anchorWidget, const CairoRect& anchorRect,
                       PlaybackController& controller, AppSettings& settings,
                       std::function<void()> onStateChanged,
                       std::function<void()> onRequestAddExternalSub,
                       std::function<void()> onAutoScan);

/** Dismiss any currently open Aurora custom popover (menu / speed / subtitle). */
void dismissActiveCustomPopovers();

}  // namespace aurora::linux_ui
