#pragma once

#include "../settings/settings_store.h"
#include <windows.h>
#include <functional>
#include <string>
#include <vector>

namespace aurora {

struct BrutalMenuAction {
    std::wstring label;
    std::wstring shortcut;
    int commandId = 0;
    bool checked = false;
    bool separator = false;
    bool disabled = false;

    // Optional inline stepper / sub-buttons inside the menu item (e.g. Delay - / 0 / +)
    struct InlineChip {
        std::wstring text;
        std::function<void()> onClick;
        bool highlight = false;
    };
    std::vector<InlineChip> inlineChips;
    std::function<std::wstring()> dynamicValue;  // refreshed live after inline clicks
};

int showBrutalPopupMenu(HWND parent, POINT screenPt, const std::vector<BrutalMenuAction>& items,
                        ThemeMode theme, bool darkMode = false);

}  // namespace aurora
