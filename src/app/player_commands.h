#pragma once

#include "../settings/settings_store.h"
#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace aurora {

enum PlayerCommand : int {
    CommandTogglePlayback = 3001,
    CommandStop = 3002,
    CommandSeekBack = 3003,
    CommandSeekForward = 3004,
    CommandSeekBackLong = 3005,
    CommandSeekForwardLong = 3006,
    CommandVolumeUp = 3007,
    CommandVolumeDown = 3008,
    CommandMute = 3009,
    CommandFullscreen = 3010,
    CommandOpen = 3011,
    CommandMediaInfo = 3012,
    CommandExitFullscreen = 3013,
    CommandSpeedDown = 3014,
    CommandSpeedUp = 3015,
    CommandFrameStepForward = 3016,
    CommandFrameStepBackward = 3017,
    CommandNextItem = 3018,
    CommandPrevItem = 3019,
    CommandCycleRepeat = 3020,
    CommandToggleShuffle = 3021,
    CommandAbRepeat = 3022,
    CommandNextChapter = 3023,
    CommandPrevChapter = 3024,
    CommandScreenshot = 3025,
    CommandStatsOverlay = 3026,
    CommandStatsDialog = 3027,
    CommandToggleTheme = 3028,
    CommandAudioDialog = 3029,
    CommandAudioEqualizer = 3030,
    CommandAudioDelayPlus = 3031,
    CommandAudioDelayMinus = 3032,
    CommandSubtitleDialog = 3033,
    CommandLoadExternalSub = 3034,
    CommandDisableSubtitles = 3035,
    CommandSubDelayPlus = 3036,
    CommandSubDelayMinus = 3037,
    CommandVideoDialog = 3038,
    CommandToggleDeinterlace = 3039,
    CommandRotate90 = 3040,
    CommandToggleHwdec = 3041,
    CommandOpenUrl = 3042,
    CommandBookmarks = 3043,
    CommandUtilities = 3044,
    CommandPalette = 3045,
    CommandProfilesPlugins = 3046,
    CommandPropertyInspector = 3047,
    CommandDiagnosticsLogs = 3048,
    CommandPreferences = 3049,
    CommandCheckUpdates = 3050,
    CommandTogglePip = 3051,
    CommandToggleTheater = 3052,
    CommandToggleDrawer = 3053,
    CommandToggleSubtitles = 3054,
    CommandSpeedDialog = 3055,
    CommandCycleAspectRatio = 3056,
    CommandThemeNeoBrutal = 3057,
    CommandThemeSkeuomorphic = 3058,
    CommandThemeLiquidGlass = 3059,
    CommandThemeStudio = 3060
};

enum class DrawerTab {
    Queue = 0,
    Chapters = 1,
    Library = 2
};

inline std::uint16_t commandIdFromName(const std::wstring& name) {
    struct Entry { const wchar_t* name; std::uint16_t id; };
    static const Entry map[] = {
        {L"CommandTogglePlayback", CommandTogglePlayback},
        {L"CommandStop", CommandStop},
        {L"CommandSeekBack", CommandSeekBack},
        {L"CommandSeekForward", CommandSeekForward},
        {L"CommandSeekBackLong", CommandSeekBackLong},
        {L"CommandSeekForwardLong", CommandSeekForwardLong},
        {L"CommandVolumeUp", CommandVolumeUp},
        {L"CommandVolumeDown", CommandVolumeDown},
        {L"CommandMute", CommandMute},
        {L"CommandFullscreen", CommandFullscreen},
        {L"CommandFullscreenAlt", CommandFullscreen},
        {L"CommandExitFullscreen", CommandExitFullscreen},
        {L"CommandTogglePip", CommandTogglePip},
        {L"CommandToggleTheater", CommandToggleTheater},
        {L"CommandToggleDrawer", CommandToggleDrawer},
        {L"CommandToggleSubtitles", CommandToggleSubtitles},
        {L"CommandCycleAspectRatio", CommandCycleAspectRatio},
        {L"CommandOpen", CommandOpen},
        {L"CommandMediaInfo", CommandMediaInfo},
        {L"CommandSpeedDown", CommandSpeedDown},
        {L"CommandSpeedUp", CommandSpeedUp},
        {L"CommandSpeedDialog", CommandSpeedDialog},
        {L"CommandFrameStepForward", CommandFrameStepForward},
        {L"CommandFrameStepBackward", CommandFrameStepBackward},
        {L"CommandNextItem", CommandNextItem},
        {L"CommandPrevItem", CommandPrevItem},
        {L"CommandCycleRepeat", CommandCycleRepeat},
        {L"CommandToggleShuffle", CommandToggleShuffle},
        {L"CommandAbRepeat", CommandAbRepeat},
        {L"CommandNextChapter", CommandNextChapter},
        {L"CommandPrevChapter", CommandPrevChapter},
        {L"CommandScreenshot", CommandScreenshot},
        {L"CommandStatsOverlay", CommandStatsOverlay},
        {L"CommandStatsDialog", CommandStatsDialog},
        {L"CommandOpenUrl", CommandOpenUrl},
        {L"CommandBookmarks", CommandBookmarks},
        {L"CommandPalette", CommandPalette},
        {L"CommandPreferences", CommandPreferences},
        {L"CommandToggleTheme", CommandToggleTheme},
        {L"CommandAudioDialog", CommandAudioDialog},
        {L"CommandAudioEqualizer", CommandAudioEqualizer},
        {L"CommandSubtitleDialog", CommandSubtitleDialog},
        {L"CommandVideoDialog", CommandVideoDialog},
        {L"CommandUtilities", CommandUtilities},
        {L"CommandProfilesPlugins", CommandProfilesPlugins},
        {L"CommandPropertyInspector", CommandPropertyInspector},
        {L"CommandDiagnosticsLogs", CommandDiagnosticsLogs}
    };
    for (const auto& e : map) {
        if (name == e.name) return e.id;
    }
    return 0;
}

inline std::vector<ShortcutBinding> defaultPlayerShortcutBindings() {
    return {
        {L"CommandTogglePlayback", L"Space"},
        {L"CommandStop", L"S"},
        {L"CommandSeekBack", L"Left"},
        {L"CommandSeekForward", L"Right"},
        {L"CommandSeekBackLong", L"Shift+Left"},
        {L"CommandSeekForwardLong", L"Shift+Right"},
        {L"CommandVolumeUp", L"Up"},
        {L"CommandVolumeDown", L"Down"},
        {L"CommandMute", L"M"},
        {L"CommandFullscreen", L"F11"},
        {L"CommandFullscreenAlt", L"F"},
        {L"CommandExitFullscreen", L"Esc"},
        {L"CommandTogglePip", L"P"},
        {L"CommandToggleTheater", L"T"},
        {L"CommandToggleDrawer", L"H"},
        {L"CommandToggleSubtitles", L"C"},
        {L"CommandCycleAspectRatio", L"A"},
        {L"CommandSpeedDown", L"["},
        {L"CommandSpeedUp", L"]"},
        {L"CommandFrameStepForward", L"."},
        {L"CommandFrameStepBackward", L","},
        {L"CommandNextItem", L"PgDn"},
        {L"CommandPrevItem", L"PgUp"},
        {L"CommandNextChapter", L"Shift+PgDn"},
        {L"CommandPrevChapter", L"Shift+PgUp"},
        {L"CommandCycleRepeat", L"R"},
        {L"CommandToggleShuffle", L"Ctrl+H"},
        {L"CommandAbRepeat", L"L"},
        {L"CommandScreenshot", L"F12"},
        {L"CommandStatsOverlay", L"I"},
        {L"CommandStatsDialog", L"Shift+I"},
        {L"CommandOpen", L"Ctrl+O"},
        {L"CommandOpenUrl", L"Ctrl+U"},
        {L"CommandBookmarks", L"Ctrl+B"},
        {L"CommandPalette", L"Ctrl+P"},
        {L"CommandMediaInfo", L"Ctrl+I"}
    };
}

inline std::vector<ShortcutBinding> mergeShortcutBindings(const std::vector<ShortcutBinding>& customBindings) {
    auto bindings = defaultPlayerShortcutBindings();
    for (const auto& custom : customBindings) {
        auto it = std::find_if(bindings.begin(), bindings.end(), [&](const ShortcutBinding& b) {
            return b.commandId == custom.commandId;
        });
        if (it != bindings.end()) it->keyText = custom.keyText;
        else bindings.push_back(custom);
    }
    return bindings;
}

}  // namespace aurora
