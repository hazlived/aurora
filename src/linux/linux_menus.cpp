#include "linux_menus.h"
#include "../utilities/string_utils.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <tuple>

namespace aurora::linux_ui {
namespace {

GtkPopover* g_activePopover = nullptr;

struct CleanupIdleData {
    GtkWidget* popover = nullptr;
};

gboolean unparentPopoverIdle(gpointer data) {
    auto* d = static_cast<CleanupIdleData*>(data);
    if (d->popover) {
        if (g_activePopover == GTK_POPOVER(d->popover)) {
            g_activePopover = nullptr;
        }
        if (gtk_widget_get_parent(d->popover)) {
            gtk_widget_unparent(d->popover);
        }
        g_object_unref(d->popover);
    }
    delete d;
    return G_SOURCE_REMOVE;
}

void attachSingletonPopover(GtkPopover* pop, GtkWidget* anchorWidget,
                            const CairoRect& anchorRect, GtkPositionType pos) {
    dismissActiveCustomPopovers();
    g_activePopover = pop;
    g_object_ref_sink(pop);
    gtk_widget_set_parent(GTK_WIDGET(pop), anchorWidget);
    gtk_widget_add_css_class(GTK_WIDGET(pop), "aurora-custom-popover");
    gtk_popover_set_has_arrow(pop, FALSE);
    gtk_popover_set_autohide(pop, TRUE);
    gtk_popover_set_position(pop, pos);

    const GdkRectangle r{
        static_cast<int>(std::lround(anchorRect.x)),
        static_cast<int>(std::lround(anchorRect.y)),
        std::max(1, static_cast<int>(std::lround(anchorRect.w))),
        std::max(1, static_cast<int>(std::lround(anchorRect.h)))
    };
    gtk_popover_set_pointing_to(pop, &r);

    g_signal_connect(pop, "closed", G_CALLBACK(+[](GtkPopover* p, gpointer) {
        auto* d = new CleanupIdleData{GTK_WIDGET(p)};
        g_idle_add(unparentPopoverIdle, d);
    }), nullptr);
}

// ============================================================================
// 1. Custom Themed Dropdown / Context Menu (brutal_menu.cpp parity)
// ============================================================================

struct MenuHitRow {
    int itemIdx = -1;
    CairoRect rowRect{};
    std::vector<CairoRect> chipRects;
};

struct CustomMenuState {
    GtkPopover* popover = nullptr;
    GtkWidget* area = nullptr;
    ThemeMode mode = ThemeMode::NeoBrutal;
    bool darkMode = false;
    std::vector<ThemedMenuItem> items;
    std::vector<MenuHitRow> layoutRows;
    int hoveredRow = -1;
    int hoveredChip = -1;
    double widthPx = 360.0;
    double heightPx = 64.0;
    double marginPx = 8.0;
    int animStep = 0;
    guint animTimerId = 0;

    ~CustomMenuState() {
        if (animTimerId > 0) {
            g_source_remove(animTimerId);
            animTimerId = 0;
        }
    }
};

void computeMenuLayout(CustomMenuState& st) {
    st.layoutRows.clear();
    const double pad = 8.0;
    double y = pad;
    const double contentW = st.widthPx - pad * 2.0;

    for (size_t i = 0; i < st.items.size(); ++i) {
        const auto& item = st.items[i];
        if (item.isSeparator) {
            y += 9.0 + 3.0;
            continue;
        }
        MenuHitRow hr;
        hr.itemIdx = static_cast<int>(i);
        const double rowH = item.inlineChips.empty() ? 32.0 : 60.0;
        hr.rowRect = {pad, y, contentW, rowH};
        if (!item.inlineChips.empty()) {
            const size_t n = item.inlineChips.size();
            const double chipGap = 4.0;
            const double innerW = contentW - 12.0;
            const double chipW = (innerW - chipGap * static_cast<double>(n - 1)) / static_cast<double>(n);
            for (size_t c = 0; c < n; ++c) {
                hr.chipRects.push_back({
                    pad + 6.0 + static_cast<double>(c) * (chipW + chipGap),
                    y + 28.0,
                    chipW,
                    26.0
                });
            }
        }
        st.layoutRows.push_back(std::move(hr));
        y += rowH + 3.0;
    }
    st.heightPx = std::max(44.0, y + pad - 3.0);
}

void drawCustomMenu(GtkDrawingArea*, cairo_t* cr, int, int, gpointer userData) {
    auto* st = static_cast<CustomMenuState*>(userData);
    if (!st) return;
    const ThemeTokenPalette& pal = getThemeTokenPalette(st->mode, st->darkMode);

    const double t = std::clamp(static_cast<double>(st->animStep) / 8.0, 0.0, 1.0);
    const double ease = 1.0 - std::pow(1.0 - t, 3.0);
    const double slideY = -8.0 * (1.0 - ease);
    const double panelAlpha = (pal.style == ThemeSurfaceStyle::LiquidGlass) ? (0.68 + 0.32 * ease) : 1.0;

    cairo_save(cr);
    cairo_translate(cr, 0.0, std::max(0.0, st->marginPx + slideY));

    const CairoRect panelRect{st->marginPx, 0.0, st->widthPx, st->heightPx};
    if (pal.style == ThemeSurfaceStyle::NeoBrutal) {
        cairoSetRgb(cr, pal.shadow);
        cairo_rectangle(cr, panelRect.x + 6.0, panelRect.y + 6.0, panelRect.w, panelRect.h);
        cairo_fill(cr);
        cairoSetRgb(cr, pal.sidebar, pal.darkMode ? 0.94 : 0.96);
        cairo_rectangle(cr, panelRect.x, panelRect.y, panelRect.w, panelRect.h);
        cairo_fill(cr);
        cairoSetRgb(cr, pal.border);
        cairo_set_line_width(cr, 3.0);
        cairo_rectangle(cr, panelRect.x + 1.5, panelRect.y + 1.5, panelRect.w - 3.0, panelRect.h - 3.0);
        cairo_stroke(cr);
    } else if (pal.style == ThemeSurfaceStyle::LiquidGlass) {
        drawGlassTierPanel(cr, panelRect, GlassTier::Secondary, pal.darkMode, false, false, false, nullptr, 12.0);
    } else {
        drawThemePanel(cr, panelRect, pal, true, pal.cornerRadius);
    }

    // Separators pass
    {
        const double pad = 8.0;
        double y = pad;
        for (const auto& item : st->items) {
            if (item.isSeparator) {
                if (pal.style == ThemeSurfaceStyle::NeoBrutal) {
                    cairoSetRgb(cr, pal.border);
                    cairo_rectangle(cr, panelRect.x + pad, y + 3.0, st->widthPx - pad * 2.0, 3.0);
                    cairo_fill(cr);
                } else {
                    cairoSetRgb(cr, pal.border, 0.55);
                    cairo_rectangle(cr, panelRect.x + pad, y + 4.0, st->widthPx - pad * 2.0, 1.0);
                    cairo_fill(cr);
                }
                y += 9.0 + 3.0;
            } else {
                y += (item.inlineChips.empty() ? 32.0 : 60.0) + 3.0;
            }
        }
    }

    for (size_t ri = 0; ri < st->layoutRows.size(); ++ri) {
        const auto& hr = st->layoutRows[ri];
        const auto& item = st->items[static_cast<size_t>(hr.itemIdx)];
        const CairoRect rr{panelRect.x + hr.rowRect.x, panelRect.y + hr.rowRect.y, hr.rowRect.w, hr.rowRect.h};
        const bool isRowHover = (static_cast<int>(ri) == st->hoveredRow && st->hoveredChip < 0);

        if (pal.style == ThemeSurfaceStyle::NeoBrutal) {
            const ThemeRgb bg = !item.enabled ? pal.panel
                              : item.checked ? pal.lime
                              : isRowHover ? pal.accentDeep
                              : pal.panel;
            cairoSetRgb(cr, bg);
            cairo_rectangle(cr, rr.x, rr.y, rr.w, rr.h);
            cairo_fill(cr);
            cairoSetRgb(cr, pal.border);
            cairo_set_line_width(cr, 2.0);
            cairo_rectangle(cr, rr.x + 1.0, rr.y + 1.0, rr.w - 2.0, rr.h - 2.0);
            cairo_stroke(cr);
        } else if (pal.style == ThemeSurfaceStyle::LiquidGlass) {
            if (item.checked || isRowHover) {
                drawGlassTierPanel(cr, rr, GlassTier::Interactive, pal.darkMode, isRowHover, false, item.checked, nullptr, 7.0);
            }
        } else {
            if (item.checked || isRowHover || !item.inlineChips.empty()) {
                const double rad = static_cast<double>(pal.cornerRadius);
                addRoundedRectPath(cr, rr.x, rr.y, rr.w, rr.h, rad);
                const ThemeRgb fill = item.checked
                    ? (pal.style == ThemeSurfaceStyle::Studio ? (pal.darkMode ? ThemeRgb{35, 42, 58} : ThemeRgb{237, 242, 253}) : pal.panelHover)
                    : (isRowHover ? pal.panelHover : pal.panel);
                cairoSetRgb(cr, fill, (item.checked || isRowHover) ? panelAlpha : 0.72);
                cairo_fill(cr);
                addRoundedRectPath(cr, rr.x + 0.5, rr.y + 0.5, rr.w - 1.0, rr.h - 1.0, rad);
                cairoSetRgb(cr, item.checked ? pal.accent : pal.border, 0.70);
                cairo_set_line_width(cr, 1.0);
                cairo_stroke(cr);
            }
        }

        std::string fullLabel = item.label;
        if (item.dynamicValueFn) {
            const std::string dyn = item.dynamicValueFn();
            if (!dyn.empty()) fullLabel += "  [" + dyn + "]";
        }

        const ThemeRgb ink = !item.enabled ? pal.muted
                           : (pal.style == ThemeSurfaceStyle::NeoBrutal && (item.checked || isRowHover)) ? pal.activeText
                           : (pal.style == ThemeSurfaceStyle::Studio && item.checked) ? pal.accent
                           : pal.text;

        const CairoRect textRect{
            rr.x + 10.0,
            rr.y + (item.inlineChips.empty() ? 2.0 : 2.0),
            rr.w - 20.0,
            item.inlineChips.empty() ? (rr.h - 4.0) : 24.0
        };
        drawPangoText(cr, textRect, fullLabel, ink, 1.0, 9.5, true, false, PANGO_ALIGN_LEFT);

        if (!item.shortcut.empty() && item.inlineChips.empty()) {
            const ThemeRgb scInk = (pal.style == ThemeSurfaceStyle::NeoBrutal && (item.checked || isRowHover))
                ? pal.activeText : pal.muted;
            drawPangoText(cr, textRect, item.shortcut, scInk, 0.92, 8.8, true, true, PANGO_ALIGN_RIGHT);
        }

        for (size_t ci = 0; ci < hr.chipRects.size(); ++ci) {
            const auto& chip = item.inlineChips[ci];
            const bool hl = chip.highlightedFn ? chip.highlightedFn() : chip.highlighted;
            const bool chHover = (static_cast<int>(ri) == st->hoveredRow && static_cast<int>(ci) == st->hoveredChip);
            const CairoRect crBox{
                panelRect.x + hr.chipRects[ci].x,
                panelRect.y + hr.chipRects[ci].y,
                hr.chipRects[ci].w,
                hr.chipRects[ci].h
            };

            if (pal.style == ThemeSurfaceStyle::NeoBrutal) {
                const ThemeRgb cFill = hl ? pal.lime : (chHover ? pal.accentDeep : pal.background);
                const ThemeRgb cInk = (hl || chHover) ? pal.activeText : pal.text;
                cairoSetRgb(cr, cFill);
                cairo_rectangle(cr, crBox.x, crBox.y, crBox.w, crBox.h);
                cairo_fill(cr);
                cairoSetRgb(cr, pal.border);
                cairo_set_line_width(cr, 2.0);
                cairo_rectangle(cr, crBox.x + 1.0, crBox.y + 1.0, crBox.w - 2.0, crBox.h - 2.0);
                cairo_stroke(cr);
                drawPangoText(cr, crBox, chip.label, cInk, 1.0, 8.5, true, true, PANGO_ALIGN_CENTER);
            } else {
                CairoButtonVisual cvis;
                cvis.active = hl;
                cvis.hovered = chHover;
                cvis.accentHighlight = hl;
                cvis.primaryAccent = hl && (pal.style == ThemeSurfaceStyle::Studio || pal.style == ThemeSurfaceStyle::LiquidGlass);
                cvis.fontSizePt = 8;
                cvis.monospace = true;
                drawThemeButton(cr, crBox, chip.label, pal, cvis);
            }
        }
    }

    cairo_restore(cr);
}

// ============================================================================
// 2. Anchored Speed Popup (speed_dialog.cpp parity)
// ============================================================================

struct SpeedPopupState {
    GtkPopover* popover = nullptr;
    GtkWidget* area = nullptr;
    GtkWidget* customEntry = nullptr;
    ThemeMode mode = ThemeMode::NeoBrutal;
    bool darkMode = false;
    double rate = 1.0;
    std::function<void(double)> onRateChanged;

    bool invalidInput = false;
    bool draggingSlider = false;
    int hoveredBtn = -1;  // 0..8 presets, 9="1X", 10="X", 11="SET"
    int pressedBtn = -1;
    int animStep = 0;
    guint animTimerId = 0;

    static constexpr double kPopW = 306.0;
    static constexpr double kPopH = 206.0;
    static constexpr double kPad = 10.0;
    static constexpr double kPresets[9] = {0.25, 0.50, 0.75, 1.00, 1.25, 1.50, 2.00, 3.00, 4.00};

    CairoRect cardRect() const { return {8.0, 8.0, kPopW, kPopH}; }
    CairoRect reset1xRect() const { return {8.0 + kPopW - kPad - 26.0 - 4.0 - 32.0, 8.0 + kPad, 32.0, 24.0}; }
    CairoRect closeRect() const { return {8.0 + kPopW - kPad - 26.0, 8.0 + kPad, 26.0, 24.0}; }
    CairoRect presetRect(int idx) const {
        const double contentW = kPopW - kPad * 2.0;
        const double bw = (contentW - 4.0 * 4.0) / 5.0;
        const int row = idx / 5;
        const int col = idx % 5;
        return {8.0 + kPad + col * (bw + 4.0), 8.0 + kPad + 32.0 + row * 32.0, bw, 28.0};
    }
    CairoRect sliderRect() const {
        const double barY = 8.0 + kPad + 32.0 + 2.0 * 32.0 + 6.0;
        return {8.0 + kPad, barY, kPopW - kPad * 2.0, 22.0};
    }
    CairoRect setBtnRect() const {
        const double barY = 8.0 + kPad + 32.0 + 2.0 * 32.0 + 6.0;
        const double contentW = kPopW - kPad * 2.0;
        return {8.0 + kPad + 206.0, barY + 34.0, contentW - 206.0, 26.0};
    }

    ~SpeedPopupState() {
        if (animTimerId > 0) g_source_remove(animTimerId);
    }
};

void setSpeedFromPopup(SpeedPopupState* st, double r, bool updateEntry) {
    st->rate = std::clamp(r, 0.10, 8.00);
    st->invalidInput = false;
    if (updateEntry && st->customEntry) {
        char buf[32]{};
        std::snprintf(buf, sizeof(buf), "%.2f", st->rate);
        gtk_editable_set_text(GTK_EDITABLE(st->customEntry), buf);
    }
    if (st->onRateChanged) st->onRateChanged(st->rate);
    if (st->area) gtk_widget_queue_draw(st->area);
}

void drawSpeedPopup(GtkDrawingArea*, cairo_t* cr, int, int, gpointer userData) {
    auto* st = static_cast<SpeedPopupState*>(userData);
    if (!st) return;
    const ThemeTokenPalette& pal = getThemeTokenPalette(st->mode, st->darkMode);
    const CairoRect card = st->cardRect();

    if (pal.style == ThemeSurfaceStyle::NeoBrutal) {
        cairoSetRgb(cr, pal.shadow);
        cairo_rectangle(cr, card.x + 6.0, card.y + 6.0, card.w, card.h);
        cairo_fill(cr);
        cairoSetRgb(cr, pal.panel);
        cairo_rectangle(cr, card.x, card.y, card.w, card.h);
        cairo_fill(cr);
        cairoSetRgb(cr, pal.border);
        cairo_set_line_width(cr, 3.0);
        cairo_rectangle(cr, card.x + 1.5, card.y + 1.5, card.w - 3.0, card.h - 3.0);
        cairo_stroke(cr);
    } else if (pal.style == ThemeSurfaceStyle::LiquidGlass) {
        drawGlassTierPanel(cr, card, GlassTier::Secondary, pal.darkMode, false, false, false, nullptr, 12.0);
    } else {
        drawThemePanel(cr, card, pal, true, pal.cornerRadius);
    }

    char hdr[64]{};
    if (pal.style == ThemeSurfaceStyle::NeoBrutal) std::snprintf(hdr, sizeof(hdr), "SPEED // %.2fX", st->rate);
    else std::snprintf(hdr, sizeof(hdr), "Speed  %.2fx", st->rate);
    const CairoRect hdrRect{card.x + SpeedPopupState::kPad, card.y + SpeedPopupState::kPad,
                            card.w - SpeedPopupState::kPad * 2.0 - 66.0, 24.0};
    drawPangoText(cr, hdrRect, hdr, pal.text, 1.0, 10.5, true, pal.style == ThemeSurfaceStyle::NeoBrutal, PANGO_ALIGN_LEFT);

    {
        CairoButtonVisual vis;
        vis.fill = pal.accentDeep;
        vis.hasCustomFill = (pal.style == ThemeSurfaceStyle::NeoBrutal);
        vis.hovered = (st->hoveredBtn == 9);
        vis.pressed = (st->pressedBtn == 9);
        vis.fontSizePt = 9;
        vis.monospace = true;
        drawThemeButton(cr, st->reset1xRect(), pal.style == ThemeSurfaceStyle::NeoBrutal ? "1X" : "1x", pal, vis);
    }
    {
        CairoButtonVisual vis;
        vis.dangerAccent = true;
        if (pal.style == ThemeSurfaceStyle::NeoBrutal) { vis.fill = pal.danger; vis.hasCustomFill = true; }
        else vis.icon = AuroraIcon::Close;
        vis.hovered = (st->hoveredBtn == 10);
        vis.pressed = (st->pressedBtn == 10);
        vis.fontSizePt = 9;
        drawThemeButton(cr, st->closeRect(), "X", pal, vis);
    }

    for (int i = 0; i < 9; ++i) {
        char lbl[16]{};
        std::snprintf(lbl, sizeof(lbl), "%.2gx", SpeedPopupState::kPresets[i]);
        CairoButtonVisual vis;
        vis.active = std::abs(st->rate - SpeedPopupState::kPresets[i]) < 0.015;
        vis.accentHighlight = true;
        vis.primaryAccent = vis.active;
        vis.hovered = (st->hoveredBtn == i);
        vis.pressed = (st->pressedBtn == i);
        vis.fontSizePt = 9;
        vis.monospace = true;
        drawThemeButton(cr, st->presetRect(i), lbl, pal, vis);
    }

    const CairoRect sr = st->sliderRect();
    const double frac = std::clamp((st->rate - 0.25) / (4.00 - 0.25), 0.0, 1.0);
    if (pal.style == ThemeSurfaceStyle::NeoBrutal) {
        cairoSetRgb(cr, pal.background);
        cairo_rectangle(cr, sr.x, sr.y, sr.w, sr.h);
        cairo_fill(cr);
        cairoSetRgb(cr, pal.accent);
        cairo_rectangle(cr, sr.x, sr.y, sr.w * frac, sr.h);
        cairo_fill(cr);
        cairoSetRgb(cr, pal.border);
        cairo_set_line_width(cr, 2.0);
        cairo_rectangle(cr, sr.x + 1.0, sr.y + 1.0, sr.w - 2.0, sr.h - 2.0);
        cairo_stroke(cr);

        const double kx = std::clamp(sr.x + sr.w * frac - 6.0, sr.x, sr.x + sr.w - 12.0);
        cairoSetRgb(cr, pal.lime);
        cairo_rectangle(cr, kx, sr.y - 3.0, 12.0, sr.h + 6.0);
        cairo_fill(cr);
        cairoSetRgb(cr, pal.border);
        cairo_rectangle(cr, kx, sr.y - 3.0, 12.0, sr.h + 6.0);
        cairo_stroke(cr);
    } else {
        drawTimelineTrack(cr, sr, frac, -1.0, st->draggingSlider, st->draggingSlider, -1.0, -1.0, {}, pal);
    }

    const CairoRect statusR{card.x + SpeedPopupState::kPad, sr.y + 34.0, 112.0, 26.0};
    drawPangoText(cr, statusR, st->invalidInput ? "ERR: 0.1-8.0" : "CUSTOM (0.1-8):",
                  st->invalidInput ? pal.danger : pal.muted, 1.0, 8.5, true, true, PANGO_ALIGN_LEFT);

    {
        CairoButtonVisual vis;
        vis.primaryAccent = true;
        if (pal.style == ThemeSurfaceStyle::NeoBrutal) { vis.fill = pal.lime; vis.hasCustomFill = true; }
        vis.hovered = (st->hoveredBtn == 11);
        vis.pressed = (st->pressedBtn == 11);
        vis.fontSizePt = 9;
        vis.monospace = true;
        drawThemeButton(cr, st->setBtnRect(), "SET", pal, vis);
    }
}

// ============================================================================
// 3. Anchored Subtitle Popup (subtitle_popup.cpp parity)
// ============================================================================

struct SubBtn {
    CairoRect rect{};
    std::string label;
    bool active = false;
    bool hasSwatch = false;
    ThemeRgb swatch{};
    std::function<void()> onClick;
};

struct SubRowGroup {
    std::string header;
    CairoRect headerRect{};
};

struct SubtitlePopupState {
    GtkPopover* popover = nullptr;
    GtkWidget* area = nullptr;
    PlaybackController* controller = nullptr;
    AppSettings* settings = nullptr;
    std::function<void()> onStateChanged;
    std::function<void()> onRequestAddExternalSub;
    std::function<void()> onAutoScan;

    std::vector<SubBtn> buttons;
    std::vector<SubRowGroup> groups;
    int hoveredIdx = -1;
    int pressedIdx = -1;
    double widthPx = 424.0;
    double heightPx = 360.0;
};

void rebuildSubtitlePopupLayout(SubtitlePopupState* st) {
    st->buttons.clear();
    st->groups.clear();

    const double pad = 12.0;
    const double originX = 8.0;
    const double originY = 8.0;
    const double contentW = st->widthPx - pad * 2.0;
    double y = originY + pad;

    // Header buttons: RESET (62x24), X (28x24)
    st->buttons.push_back({{originX + st->widthPx - pad - 28.0 - 6.0 - 62.0, y, 62.0, 24.0}, "RESET", false, false, {}, [st]() {
        st->settings->subtitleDelaySeconds = 0.0;
        st->settings->subtitleStyle = SubtitleStyle{};
        st->controller->setSubtitleDelay(0.0);
        st->controller->applySubtitleStyle(st->settings->subtitleStyle);
        if (st->onStateChanged) st->onStateChanged();
        rebuildSubtitlePopupLayout(st);
        gtk_widget_queue_draw(st->area);
    }});
    st->buttons.push_back({{originX + st->widthPx - pad - 28.0, y, 28.0, 24.0}, "X", false, false, {}, [st]() {
        if (st->popover) gtk_popover_popdown(st->popover);
    }});
    y += 30.0;

    // Track selector
    const auto tracks = st->controller->tracks();
    std::vector<TrackInfo> subTracks;
    for (const auto& t : tracks) {
        if (t.type == TrackType::Subtitle) subTracks.push_back(t);
    }
    bool anySelected = false;
    for (const auto& t : subTracks) if (t.selected) anySelected = true;

    st->buttons.push_back({{originX + pad, y, contentW, 26.0}, "OFF // DISABLE SUBTITLES", !anySelected, false, {}, [st]() {
        st->controller->disableSubtitles();
        if (st->onStateChanged) st->onStateChanged();
        rebuildSubtitlePopupLayout(st);
        gtk_widget_queue_draw(st->area);
    }});
    y += 28.0;

    const size_t shown = std::min<size_t>(subTracks.size(), 4);
    if (shown == 0) {
        st->buttons.push_back({{originX + pad, y, contentW, 26.0}, "NO SUBTITLE TRACKS DETECTED", false, false, {}, nullptr});
        y += 28.0;
    } else {
        for (size_t i = 0; i < shown; ++i) {
            const auto& tr = subTracks[i];
            std::string lbl = "#" + std::to_string(tr.id);
            if (!tr.language.empty()) lbl += " [" + toUtf8(tr.language) + "]";
            if (!tr.title.empty()) lbl += " " + toUtf8(tr.title);
            const int64_t tid = tr.id;
            st->buttons.push_back({{originX + pad, y, contentW, 26.0}, lbl, tr.selected, false, {}, [st, tid]() {
                st->controller->setSubtitleTrack(tid);
                if (st->onStateChanged) st->onStateChanged();
                rebuildSubtitlePopupLayout(st);
                gtk_widget_queue_draw(st->area);
            }});
            y += 28.0;
        }
    }
    y += 6.0;

    // Action row: + ADD SUB FILE | AUTO-SCAN
    const double halfW = (contentW - 6.0) * 0.5;
    st->buttons.push_back({{originX + pad, y, halfW, 28.0}, "+ ADD SUB FILE", false, false, {}, [st]() {
        auto cb = st->onRequestAddExternalSub;
        if (st->popover) gtk_popover_popdown(st->popover);
        if (cb) cb();
    }});
    st->buttons.push_back({{originX + pad + halfW + 6.0, y, halfW, 28.0}, "AUTO-SCAN", false, false, {}, [st]() {
        if (st->onAutoScan) st->onAutoScan();
        rebuildSubtitlePopupLayout(st);
        gtk_widget_queue_draw(st->area);
    }});
    y += 34.0;

    auto addChipRow = [&](const std::string& hdr, const std::vector<std::tuple<std::string, bool, bool, ThemeRgb, std::function<void()>>>& chips) {
        st->groups.push_back({hdr, {originX + pad, y, 96.0, 26.0}});
        const double cwAvail = contentW - 96.0;
        const double gap = 4.0;
        const double cw = (cwAvail - gap * static_cast<double>(chips.size() - 1)) / static_cast<double>(chips.size());
        for (size_t i = 0; i < chips.size(); ++i) {
            const auto& [lbl, act, hasSw, sw, fn] = chips[i];
            st->buttons.push_back({{originX + pad + 96.0 + i * (cw + gap), y, cw, 26.0}, lbl, act, hasSw, sw, fn});
        }
        y += 32.0;
    };

    char buf[48]{};
    std::snprintf(buf, sizeof(buf), "DELAY %+.1fS", st->settings->subtitleDelaySeconds);
    addChipRow(buf, {
        {"-0.5", false, false, {}, [st]() { st->settings->subtitleDelaySeconds = std::clamp(st->settings->subtitleDelaySeconds - 0.5, -60.0, 60.0); st->controller->setSubtitleDelay(st->settings->subtitleDelaySeconds); if (st->onStateChanged) st->onStateChanged(); }},
        {"-0.1", false, false, {}, [st]() { st->settings->subtitleDelaySeconds = std::clamp(st->settings->subtitleDelaySeconds - 0.1, -60.0, 60.0); st->controller->setSubtitleDelay(st->settings->subtitleDelaySeconds); if (st->onStateChanged) st->onStateChanged(); }},
        {"0.0S", std::abs(st->settings->subtitleDelaySeconds) < 0.05, false, {}, [st]() { st->settings->subtitleDelaySeconds = 0.0; st->controller->setSubtitleDelay(0.0); if (st->onStateChanged) st->onStateChanged(); }},
        {"+0.1", false, false, {}, [st]() { st->settings->subtitleDelaySeconds = std::clamp(st->settings->subtitleDelaySeconds + 0.1, -60.0, 60.0); st->controller->setSubtitleDelay(st->settings->subtitleDelaySeconds); if (st->onStateChanged) st->onStateChanged(); }},
        {"+0.5", false, false, {}, [st]() { st->settings->subtitleDelaySeconds = std::clamp(st->settings->subtitleDelaySeconds + 0.5, -60.0, 60.0); st->controller->setSubtitleDelay(st->settings->subtitleDelaySeconds); if (st->onStateChanged) st->onStateChanged(); }},
    });

    const int fs = st->settings->subtitleStyle.fontSize;
    std::snprintf(buf, sizeof(buf), "SIZE %dPT", fs);
    addChipRow(buf, {
        {"-4", false, false, {}, [st]() { st->settings->subtitleStyle.fontSize = std::clamp(st->settings->subtitleStyle.fontSize - 4, 12, 120); st->controller->applySubtitleStyle(st->settings->subtitleStyle); if (st->onStateChanged) st->onStateChanged(); }},
        {"26", fs == 26, false, {}, [st]() { st->settings->subtitleStyle.fontSize = 26; st->controller->applySubtitleStyle(st->settings->subtitleStyle); if (st->onStateChanged) st->onStateChanged(); }},
        {"36", fs == 36, false, {}, [st]() { st->settings->subtitleStyle.fontSize = 36; st->controller->applySubtitleStyle(st->settings->subtitleStyle); if (st->onStateChanged) st->onStateChanged(); }},
        {"46", fs == 46, false, {}, [st]() { st->settings->subtitleStyle.fontSize = 46; st->controller->applySubtitleStyle(st->settings->subtitleStyle); if (st->onStateChanged) st->onStateChanged(); }},
        {"56", fs == 56, false, {}, [st]() { st->settings->subtitleStyle.fontSize = 56; st->controller->applySubtitleStyle(st->settings->subtitleStyle); if (st->onStateChanged) st->onStateChanged(); }},
        {"+4", false, false, {}, [st]() { st->settings->subtitleStyle.fontSize = std::clamp(st->settings->subtitleStyle.fontSize + 4, 12, 120); st->controller->applySubtitleStyle(st->settings->subtitleStyle); if (st->onStateChanged) st->onStateChanged(); }},
    });

    const std::wstring& colHex = st->settings->subtitleStyle.colorHex;
    addChipRow("COLOR", {
        {"YELLOW", colHex == L"#FFFFD23F", true, {255, 210, 63}, [st]() { st->settings->subtitleStyle.colorHex = L"#FFFFD23F"; st->controller->applySubtitleStyle(st->settings->subtitleStyle); if (st->onStateChanged) st->onStateChanged(); }},
        {"WHITE",  colHex == L"#FFFFFFFF", true, {255, 255, 255}, [st]() { st->settings->subtitleStyle.colorHex = L"#FFFFFFFF"; st->controller->applySubtitleStyle(st->settings->subtitleStyle); if (st->onStateChanged) st->onStateChanged(); }},
        {"LIME",   colHex == L"#FFC6F91F", true, {198, 249, 31}, [st]() { st->settings->subtitleStyle.colorHex = L"#FFC6F91F"; st->controller->applySubtitleStyle(st->settings->subtitleStyle); if (st->onStateChanged) st->onStateChanged(); }},
        {"CYAN",   colHex == L"#FF00E5FF", true, {0, 229, 255}, [st]() { st->settings->subtitleStyle.colorHex = L"#FF00E5FF"; st->controller->applySubtitleStyle(st->settings->subtitleStyle); if (st->onStateChanged) st->onStateChanged(); }},
    });

    const double bs = st->settings->subtitleStyle.borderSize;
    std::snprintf(buf, sizeof(buf), "BORDER %.1f", bs);
    addChipRow(buf, {
        {"0.0PX", std::abs(bs - 0.0) < 0.2, false, {}, [st]() { st->settings->subtitleStyle.borderSize = 0.0; st->controller->applySubtitleStyle(st->settings->subtitleStyle); if (st->onStateChanged) st->onStateChanged(); }},
        {"2.0PX", std::abs(bs - 2.0) < 0.2, false, {}, [st]() { st->settings->subtitleStyle.borderSize = 2.0; st->controller->applySubtitleStyle(st->settings->subtitleStyle); if (st->onStateChanged) st->onStateChanged(); }},
        {"3.5PX", std::abs(bs - 3.5) < 0.2, false, {}, [st]() { st->settings->subtitleStyle.borderSize = 3.5; st->controller->applySubtitleStyle(st->settings->subtitleStyle); if (st->onStateChanged) st->onStateChanged(); }},
        {"5.0PX", std::abs(bs - 5.0) < 0.2, false, {}, [st]() { st->settings->subtitleStyle.borderSize = 5.0; st->controller->applySubtitleStyle(st->settings->subtitleStyle); if (st->onStateChanged) st->onStateChanged(); }},
    });

    const int py = st->settings->subtitleStyle.positionY;
    std::snprintf(buf, sizeof(buf), "POS %d%%", py);
    addChipRow(buf, {
        {"TOP 10", py == 10, false, {}, [st]() { st->settings->subtitleStyle.positionY = 10; st->controller->applySubtitleStyle(st->settings->subtitleStyle); if (st->onStateChanged) st->onStateChanged(); }},
        {"MID 50", py == 50, false, {}, [st]() { st->settings->subtitleStyle.positionY = 50; st->controller->applySubtitleStyle(st->settings->subtitleStyle); if (st->onStateChanged) st->onStateChanged(); }},
        {"LOW 82", py == 82, false, {}, [st]() { st->settings->subtitleStyle.positionY = 82; st->controller->applySubtitleStyle(st->settings->subtitleStyle); if (st->onStateChanged) st->onStateChanged(); }},
        {"BOT 92", py == 92, false, {}, [st]() { st->settings->subtitleStyle.positionY = 92; st->controller->applySubtitleStyle(st->settings->subtitleStyle); if (st->onStateChanged) st->onStateChanged(); }},
    });

    const std::wstring& fn = st->settings->subtitleStyle.fontName;
    addChipRow("FONT", {
        {"BAHN",      fn == L"Bahnschrift SemiBold", false, {}, [st]() { st->settings->subtitleStyle.fontName = L"Bahnschrift SemiBold"; st->controller->applySubtitleStyle(st->settings->subtitleStyle); if (st->onStateChanged) st->onStateChanged(); }},
        {"ARIAL BLK", fn == L"Arial Black",          false, {}, [st]() { st->settings->subtitleStyle.fontName = L"Arial Black";          st->controller->applySubtitleStyle(st->settings->subtitleStyle); if (st->onStateChanged) st->onStateChanged(); }},
        {"MONO",      fn == L"Cascadia Mono",        false, {}, [st]() { st->settings->subtitleStyle.fontName = L"Cascadia Mono";        st->controller->applySubtitleStyle(st->settings->subtitleStyle); if (st->onStateChanged) st->onStateChanged(); }},
        {"SEGOE",     fn == L"Segoe UI",             false, {}, [st]() { st->settings->subtitleStyle.fontName = L"Segoe UI";             st->controller->applySubtitleStyle(st->settings->subtitleStyle); if (st->onStateChanged) st->onStateChanged(); }},
    });

    const std::wstring& enc = st->settings->subtitleStyle.codepage;
    addChipRow("ENCODING", {
        {"AUTO",      enc == L"auto",         false, {}, [st]() { st->settings->subtitleStyle.codepage = L"auto";         st->controller->applySubtitleStyle(st->settings->subtitleStyle); if (st->onStateChanged) st->onStateChanged(); }},
        {"UTF-8",     enc == L"utf-8",        false, {}, [st]() { st->settings->subtitleStyle.codepage = L"utf-8";        st->controller->applySubtitleStyle(st->settings->subtitleStyle); if (st->onStateChanged) st->onStateChanged(); }},
        {"WIN1252",   enc == L"windows-1252", false, {}, [st]() { st->settings->subtitleStyle.codepage = L"windows-1252"; st->controller->applySubtitleStyle(st->settings->subtitleStyle); if (st->onStateChanged) st->onStateChanged(); }},
        {"SHIFT_JIS", enc == L"shift_jis",    false, {}, [st]() { st->settings->subtitleStyle.codepage = L"shift_jis";    st->controller->applySubtitleStyle(st->settings->subtitleStyle); if (st->onStateChanged) st->onStateChanged(); }},
    });

    st->heightPx = y + pad - 6.0;
}

void drawSubtitlePopup(GtkDrawingArea*, cairo_t* cr, int, int, gpointer userData) {
    auto* st = static_cast<SubtitlePopupState*>(userData);
    if (!st) return;
    const ThemeTokenPalette& pal = getThemeTokenPalette(st->settings->theme, st->settings->darkMode);
    const CairoRect card{8.0, 8.0, st->widthPx, st->heightPx};

    if (pal.style == ThemeSurfaceStyle::NeoBrutal) {
        cairoSetRgb(cr, pal.shadow);
        cairo_rectangle(cr, card.x + 6.0, card.y + 6.0, card.w, card.h);
        cairo_fill(cr);
        cairoSetRgb(cr, pal.panel);
        cairo_rectangle(cr, card.x, card.y, card.w, card.h);
        cairo_fill(cr);
        cairoSetRgb(cr, pal.border);
        cairo_set_line_width(cr, 3.0);
        cairo_rectangle(cr, card.x + 1.5, card.y + 1.5, card.w - 3.0, card.h - 3.0);
        cairo_stroke(cr);
    } else if (pal.style == ThemeSurfaceStyle::LiquidGlass) {
        drawGlassTierPanel(cr, card, GlassTier::Secondary, pal.darkMode, false, false, false, nullptr, 12.0);
    } else {
        drawThemePanel(cr, card, pal, true, pal.cornerRadius);
    }

    drawPangoText(cr, {card.x + 12.0, card.y + 12.0, card.w - 120.0, 24.0},
                  pal.style == ThemeSurfaceStyle::NeoBrutal ? "SUBTITLES & STYLING" : "Subtitles & Styling",
                  pal.text, 1.0, 10.5, true, pal.style == ThemeSurfaceStyle::NeoBrutal, PANGO_ALIGN_LEFT);

    for (const auto& grp : st->groups) {
        drawPangoText(cr, grp.headerRect, grp.header, pal.muted, 1.0, 8.2, true, true, PANGO_ALIGN_LEFT);
    }

    for (size_t i = 0; i < st->buttons.size(); ++i) {
        const auto& b = st->buttons[i];
        CairoButtonVisual vis;
        vis.active = b.active;
        vis.accentHighlight = true;
        vis.primaryAccent = b.active;
        vis.hovered = (static_cast<int>(i) == st->hoveredIdx);
        vis.pressed = (static_cast<int>(i) == st->pressedIdx);
        vis.fontSizePt = 8;
        vis.monospace = true;
        if (b.label == "X") {
            vis.dangerAccent = true;
            if (pal.style == ThemeSurfaceStyle::NeoBrutal) { vis.fill = pal.danger; vis.hasCustomFill = true; }
            else vis.icon = AuroraIcon::Close;
        } else if (b.label == "RESET" && pal.style == ThemeSurfaceStyle::NeoBrutal) {
            vis.fill = pal.accentDeep;
            vis.hasCustomFill = true;
        } else if (b.hasSwatch) {
            vis.fill = b.swatch;
            vis.hasCustomFill = true;
        }
        drawThemeButton(cr, b.rect, b.label, pal, vis);
        if (b.hasSwatch && b.active) {
            cairoSetRgb(cr, pal.border);
            cairo_set_line_width(cr, 3.0);
            addRoundedRectPath(cr, b.rect.x + 1.5, b.rect.y + 1.5, b.rect.w - 3.0, b.rect.h - 3.0,
                               pal.style == ThemeSurfaceStyle::NeoBrutal ? 0.0 : pal.cornerRadius);
            cairo_stroke(cr);
        }
    }
}

}  // namespace

void dismissActiveCustomPopovers() {
    if (g_activePopover) {
        GtkPopover* p = g_activePopover;
        g_activePopover = nullptr;
        gtk_popover_popdown(p);
    }
}

void showCustomThemedMenu(GtkWidget* anchorWidget, const CairoRect& anchorRect,
                          ThemeMode mode, bool darkMode, bool contextAtCursor,
                          std::vector<ThemedMenuItem> items) {
    if (!anchorWidget) return;
    auto st = std::make_shared<CustomMenuState>();
    st->mode = mode;
    st->darkMode = darkMode;
    st->items = std::move(items);
    computeMenuLayout(*st);

    GtkWidget* popW = gtk_popover_new();
    st->popover = GTK_POPOVER(popW);
    attachSingletonPopover(st->popover, anchorWidget, anchorRect, contextAtCursor ? GTK_POS_RIGHT : GTK_POS_BOTTOM);

    st->area = gtk_drawing_area_new();
    gtk_widget_set_size_request(st->area,
        static_cast<int>(std::ceil(st->widthPx + st->marginPx * 2.0)),
        static_cast<int>(std::ceil(st->heightPx + st->marginPx * 2.0)));
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(st->area), drawCustomMenu, st.get(), nullptr);

    auto* holder = new std::shared_ptr<CustomMenuState>(st);
    g_object_set_data_full(G_OBJECT(popW), "aurora-menu-state", holder, [](gpointer p) {
        delete static_cast<std::shared_ptr<CustomMenuState>*>(p);
    });

    GtkEventController* motion = gtk_event_controller_motion_new();
    const auto onMenuMotion = +[](GtkEventControllerMotion*, double x, double y, gpointer data) {
        auto* s = static_cast<CustomMenuState*>(data);
        const double mx = x - s->marginPx;
        const double my = y - s->marginPx;
        int newRow = -1;
        int newChip = -1;
        for (size_t ri = 0; ri < s->layoutRows.size(); ++ri) {
            const auto& hr = s->layoutRows[ri];
            if (!hr.rowRect.contains(mx, my)) continue;
            newRow = static_cast<int>(ri);
            for (size_t ci = 0; ci < hr.chipRects.size(); ++ci) {
                if (hr.chipRects[ci].contains(mx, my)) {
                    newChip = static_cast<int>(ci);
                    break;
                }
            }
            break;
        }
        if (newRow != s->hoveredRow || newChip != s->hoveredChip) {
            s->hoveredRow = newRow;
            s->hoveredChip = newChip;
            gtk_widget_set_cursor(s->area, getThemeCursor(s->mode, s->darkMode,
                                                          newRow >= 0 ? ThemeCursorKind::Hand : ThemeCursorKind::Arrow));
            gtk_widget_queue_draw(s->area);
        }
    };
    g_signal_connect(motion, "motion", G_CALLBACK(onMenuMotion), st.get());
    g_signal_connect(motion, "leave", G_CALLBACK(+[](GtkEventControllerMotion*, gpointer data) {
        auto* s = static_cast<CustomMenuState*>(data);
        s->hoveredRow = -1;
        s->hoveredChip = -1;
        gtk_widget_queue_draw(s->area);
    }), st.get());
    gtk_widget_add_controller(st->area, motion);

    GtkGesture* click = gtk_gesture_click_new();
    g_signal_connect(click, "released", G_CALLBACK(+[](GtkGestureClick*, gint, double x, double y, gpointer data) {
        auto* s = static_cast<CustomMenuState*>(data);
        const double mx = x - s->marginPx;
        const double my = y - s->marginPx;
        for (const auto& hr : s->layoutRows) {
            if (!hr.rowRect.contains(mx, my)) continue;
            auto& item = s->items[static_cast<size_t>(hr.itemIdx)];
            if (!item.enabled) return;
            for (size_t ci = 0; ci < hr.chipRects.size(); ++ci) {
                if (hr.chipRects[ci].contains(mx, my)) {
                    if (item.inlineChips[ci].onClick) item.inlineChips[ci].onClick();
                    gtk_widget_queue_draw(s->area);
                    return;
                }
            }
            if (item.onClick) {
                auto cb = item.onClick;
                gtk_popover_popdown(s->popover);
                cb();
            }
            return;
        }
    }), st.get());
    gtk_widget_add_controller(st->area, GTK_EVENT_CONTROLLER(click));

    GtkEventController* keyCtrl = gtk_event_controller_key_new();
    g_signal_connect(keyCtrl, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey*, guint keyval, guint, GdkModifierType, gpointer data) -> gboolean {
        auto* s = static_cast<CustomMenuState*>(data);
        if (keyval == GDK_KEY_Escape) {
            gtk_popover_popdown(s->popover);
            return TRUE;
        }
        if (s->layoutRows.empty()) return FALSE;
        if (keyval == GDK_KEY_Down) {
            s->hoveredRow = (s->hoveredRow + 1) % static_cast<int>(s->layoutRows.size());
            s->hoveredChip = -1;
            gtk_widget_queue_draw(s->area);
            return TRUE;
        }
        if (keyval == GDK_KEY_Up) {
            s->hoveredRow = (s->hoveredRow <= 0) ? static_cast<int>(s->layoutRows.size() - 1) : (s->hoveredRow - 1);
            s->hoveredChip = -1;
            gtk_widget_queue_draw(s->area);
            return TRUE;
        }
        if ((keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter) && s->hoveredRow >= 0 &&
            s->hoveredRow < static_cast<int>(s->layoutRows.size())) {
            const auto& item = s->items[static_cast<size_t>(s->layoutRows[static_cast<size_t>(s->hoveredRow)].itemIdx)];
            if (item.enabled && item.onClick) {
                auto cb = item.onClick;
                gtk_popover_popdown(s->popover);
                cb();
            }
            return TRUE;
        }
        return FALSE;
    }), st.get());
    gtk_widget_add_controller(popW, keyCtrl);

    st->animTimerId = g_timeout_add(16, +[](gpointer data) -> gboolean {
        auto* s = static_cast<CustomMenuState*>(data);
        if (!s || !s->area) return G_SOURCE_REMOVE;
        if (++s->animStep >= 8) {
            s->animTimerId = 0;
            gtk_widget_queue_draw(s->area);
            return G_SOURCE_REMOVE;
        }
        gtk_widget_queue_draw(s->area);
        return G_SOURCE_CONTINUE;
    }, st.get());

    gtk_popover_set_child(st->popover, st->area);
    gtk_popover_popup(st->popover);
}

void showSpeedPopup(GtkWidget* anchorWidget, const CairoRect& anchorRect,
                    ThemeMode mode, bool darkMode, double initialRate,
                    std::function<void(double)> onRateChanged) {
    if (!anchorWidget) return;
    auto st = std::make_shared<SpeedPopupState>();
    st->mode = mode;
    st->darkMode = darkMode;
    st->rate = std::clamp(initialRate, 0.10, 8.00);
    st->onRateChanged = std::move(onRateChanged);

    GtkWidget* popW = gtk_popover_new();
    st->popover = GTK_POPOVER(popW);
    attachSingletonPopover(st->popover, anchorWidget, anchorRect, GTK_POS_TOP);

    GtkWidget* overlay = gtk_overlay_new();
    st->area = gtk_drawing_area_new();
    gtk_widget_set_size_request(st->area,
        static_cast<int>(SpeedPopupState::kPopW + 16),
        static_cast<int>(SpeedPopupState::kPopH + 16));
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(st->area), drawSpeedPopup, st.get(), nullptr);
    gtk_overlay_set_child(GTK_OVERLAY(overlay), st->area);

    st->customEntry = gtk_entry_new();
    gtk_widget_add_css_class(st->customEntry, "aurora-custom-entry");
    char initBuf[32]{};
    std::snprintf(initBuf, sizeof(initBuf), "%.2f", st->rate);
    gtk_editable_set_text(GTK_EDITABLE(st->customEntry), initBuf);
    gtk_widget_set_halign(st->customEntry, GTK_ALIGN_START);
    gtk_widget_set_valign(st->customEntry, GTK_ALIGN_START);
    const double barY = 8.0 + SpeedPopupState::kPad + 32.0 + 2.0 * 32.0 + 6.0;
    gtk_widget_set_margin_start(st->customEntry, static_cast<int>(8.0 + SpeedPopupState::kPad + 116.0));
    gtk_widget_set_margin_top(st->customEntry, static_cast<int>(barY + 34.0));
    gtk_widget_set_size_request(st->customEntry, 84, 26);
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), st->customEntry);

    auto* holder = new std::shared_ptr<SpeedPopupState>(st);
    g_object_set_data_full(G_OBJECT(popW), "aurora-speed-state", holder, [](gpointer p) {
        delete static_cast<std::shared_ptr<SpeedPopupState>*>(p);
    });

    auto applyCustomEntry = +[](SpeedPopupState* s) {
        const char* txt = gtk_editable_get_text(GTK_EDITABLE(s->customEntry));
        try {
            double val = std::stod(txt ? txt : "");
            if (std::isfinite(val) && val >= 0.10 && val <= 8.00) {
                setSpeedFromPopup(s, val, false);
                return;
            }
        } catch (...) {}
        s->invalidInput = true;
        gtk_widget_queue_draw(s->area);
    };

    g_signal_connect(st->customEntry, "activate", G_CALLBACK(+[](GtkEntry*, gpointer data) {
        auto* s = static_cast<SpeedPopupState*>(data);
        const char* txt = gtk_editable_get_text(GTK_EDITABLE(s->customEntry));
        try {
            double val = std::stod(txt ? txt : "");
            if (std::isfinite(val) && val >= 0.10 && val <= 8.00) {
                setSpeedFromPopup(s, val, false);
                return;
            }
        } catch (...) {}
        s->invalidInput = true;
        gtk_widget_queue_draw(s->area);
    }), st.get());
    (void)applyCustomEntry;

    auto hitBtn = [](SpeedPopupState* s, double x, double y) -> int {
        if (s->reset1xRect().contains(x, y)) return 9;
        if (s->closeRect().contains(x, y)) return 10;
        if (s->setBtnRect().contains(x, y)) return 11;
        for (int i = 0; i < 9; ++i) {
            if (s->presetRect(i).contains(x, y)) return i;
        }
        return -1;
    };

    GtkEventController* motion = gtk_event_controller_motion_new();
    g_signal_connect(motion, "motion", G_CALLBACK(+[](GtkEventControllerMotion*, double x, double y, gpointer data) {
        auto* s = static_cast<SpeedPopupState*>(data);
        if (s->draggingSlider) {
            const CairoRect sr = s->sliderRect();
            const double frac = std::clamp((x - sr.x) / std::max(1.0, sr.w), 0.0, 1.0);
            const double raw = 0.25 + frac * (4.00 - 0.25);
            const double snapped = std::clamp(std::round(raw * 20.0) / 20.0, 0.25, 4.00);
            setSpeedFromPopup(s, snapped, true);
            return;
        }
        int nh = -1;
        if (s->reset1xRect().contains(x, y)) nh = 9;
        else if (s->closeRect().contains(x, y)) nh = 10;
        else if (s->setBtnRect().contains(x, y)) nh = 11;
        else {
            for (int i = 0; i < 9; ++i) {
                if (s->presetRect(i).contains(x, y)) { nh = i; break; }
            }
        }
        if (nh != s->hoveredBtn) {
            s->hoveredBtn = nh;
            const bool hand = (nh >= 0 || s->sliderRect().contains(x, y));
            gtk_widget_set_cursor(s->area, getThemeCursor(s->mode, s->darkMode,
                                                          hand ? ThemeCursorKind::Hand : ThemeCursorKind::Arrow));
            gtk_widget_queue_draw(s->area);
        }
    }), st.get());
    gtk_widget_add_controller(st->area, motion);

    GtkGesture* click = gtk_gesture_click_new();
    g_signal_connect(click, "pressed", G_CALLBACK(+[](GtkGestureClick*, gint, double x, double y, gpointer data) {
        auto* s = static_cast<SpeedPopupState*>(data);
        const CairoRect sr = s->sliderRect();
        if (sr.contains(x, y)) {
            s->draggingSlider = true;
            const double frac = std::clamp((x - sr.x) / std::max(1.0, sr.w), 0.0, 1.0);
            const double raw = 0.25 + frac * (4.00 - 0.25);
            const double snapped = std::clamp(std::round(raw * 20.0) / 20.0, 0.25, 4.00);
            setSpeedFromPopup(s, snapped, true);
            return;
        }
        s->pressedBtn = -1;
        if (s->reset1xRect().contains(x, y)) s->pressedBtn = 9;
        else if (s->closeRect().contains(x, y)) s->pressedBtn = 10;
        else if (s->setBtnRect().contains(x, y)) s->pressedBtn = 11;
        else {
            for (int i = 0; i < 9; ++i) {
                if (s->presetRect(i).contains(x, y)) { s->pressedBtn = i; break; }
            }
        }
        gtk_widget_queue_draw(s->area);
    }), st.get());

    g_signal_connect(click, "released", G_CALLBACK(+[](GtkGestureClick*, gint, double x, double y, gpointer data) {
        auto* s = static_cast<SpeedPopupState*>(data);
        if (s->draggingSlider) {
            s->draggingSlider = false;
            gtk_widget_queue_draw(s->area);
            return;
        }
        int released = -1;
        if (s->reset1xRect().contains(x, y)) released = 9;
        else if (s->closeRect().contains(x, y)) released = 10;
        else if (s->setBtnRect().contains(x, y)) released = 11;
        else {
            for (int i = 0; i < 9; ++i) {
                if (s->presetRect(i).contains(x, y)) { released = i; break; }
            }
        }
        const int pressed = s->pressedBtn;
        s->pressedBtn = -1;
        if (released >= 0 && released == pressed) {
            if (released < 9) setSpeedFromPopup(s, SpeedPopupState::kPresets[released], true);
            else if (released == 9) setSpeedFromPopup(s, 1.0, true);
            else if (released == 10) gtk_popover_popdown(s->popover);
            else if (released == 11) {
                const char* txt = gtk_editable_get_text(GTK_EDITABLE(s->customEntry));
                try {
                    double val = std::stod(txt ? txt : "");
                    if (std::isfinite(val) && val >= 0.10 && val <= 8.00) {
                        setSpeedFromPopup(s, val, false);
                        return;
                    }
                } catch (...) {}
                s->invalidInput = true;
                gtk_widget_queue_draw(s->area);
            }
        } else {
            gtk_widget_queue_draw(s->area);
        }
    }), st.get());
    gtk_widget_add_controller(st->area, GTK_EVENT_CONTROLLER(click));
    (void)hitBtn;

    gtk_popover_set_child(st->popover, overlay);
    gtk_popover_popup(st->popover);
}

void showSubtitlePopup(GtkWidget* anchorWidget, const CairoRect& anchorRect,
                       PlaybackController& controller, AppSettings& settings,
                       std::function<void()> onStateChanged,
                       std::function<void()> onRequestAddExternalSub,
                       std::function<void()> onAutoScan) {
    if (!anchorWidget) return;
    auto st = std::make_shared<SubtitlePopupState>();
    st->controller = &controller;
    st->settings = &settings;
    st->onStateChanged = std::move(onStateChanged);
    st->onRequestAddExternalSub = std::move(onRequestAddExternalSub);
    st->onAutoScan = std::move(onAutoScan);

    st->area = gtk_drawing_area_new();
    rebuildSubtitlePopupLayout(st.get());

    GtkWidget* popW = gtk_popover_new();
    st->popover = GTK_POPOVER(popW);
    attachSingletonPopover(st->popover, anchorWidget, anchorRect, GTK_POS_TOP);

    gtk_widget_set_size_request(st->area,
        static_cast<int>(st->widthPx + 16.0),
        static_cast<int>(st->heightPx + 16.0));
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(st->area), drawSubtitlePopup, st.get(), nullptr);

    auto* holder = new std::shared_ptr<SubtitlePopupState>(st);
    g_object_set_data_full(G_OBJECT(popW), "aurora-sub-state", holder, [](gpointer p) {
        delete static_cast<std::shared_ptr<SubtitlePopupState>*>(p);
    });

    GtkEventController* motion = gtk_event_controller_motion_new();
    g_signal_connect(motion, "motion", G_CALLBACK(+[](GtkEventControllerMotion*, double x, double y, gpointer data) {
        auto* s = static_cast<SubtitlePopupState*>(data);
        int nh = -1;
        for (size_t i = 0; i < s->buttons.size(); ++i) {
            if (s->buttons[i].rect.contains(x, y)) {
                nh = static_cast<int>(i);
                break;
            }
        }
        if (nh != s->hoveredIdx) {
            s->hoveredIdx = nh;
            gtk_widget_set_cursor(s->area, getThemeCursor(s->settings->theme, s->settings->darkMode,
                                                          nh >= 0 ? ThemeCursorKind::Hand : ThemeCursorKind::Arrow));
            gtk_widget_queue_draw(s->area);
        }
    }), st.get());
    gtk_widget_add_controller(st->area, motion);

    GtkGesture* click = gtk_gesture_click_new();
    g_signal_connect(click, "pressed", G_CALLBACK(+[](GtkGestureClick*, gint, double x, double y, gpointer data) {
        auto* s = static_cast<SubtitlePopupState*>(data);
        s->pressedIdx = -1;
        for (size_t i = 0; i < s->buttons.size(); ++i) {
            if (s->buttons[i].rect.contains(x, y)) {
                s->pressedIdx = static_cast<int>(i);
                break;
            }
        }
        gtk_widget_queue_draw(s->area);
    }), st.get());
    g_signal_connect(click, "released", G_CALLBACK(+[](GtkGestureClick*, gint, double x, double y, gpointer data) {
        auto* s = static_cast<SubtitlePopupState*>(data);
        int rel = -1;
        for (size_t i = 0; i < s->buttons.size(); ++i) {
            if (s->buttons[i].rect.contains(x, y)) {
                rel = static_cast<int>(i);
                break;
            }
        }
        const int pressed = s->pressedIdx;
        s->pressedIdx = -1;
        if (rel >= 0 && rel == pressed && s->buttons[static_cast<size_t>(rel)].onClick) {
            auto fn = s->buttons[static_cast<size_t>(rel)].onClick;
            fn();
            if (g_activePopover == s->popover) {
                rebuildSubtitlePopupLayout(s);
                gtk_widget_queue_draw(s->area);
            }
        } else {
            gtk_widget_queue_draw(s->area);
        }
    }), st.get());
    gtk_widget_add_controller(st->area, GTK_EVENT_CONTROLLER(click));

    gtk_popover_set_child(st->popover, st->area);
    gtk_popover_popup(st->popover);
}

}  // namespace aurora::linux_ui
