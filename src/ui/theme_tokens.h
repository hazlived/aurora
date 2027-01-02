#pragma once

#include "../settings/settings_store.h"
#include <array>
#include <cstdint>

namespace aurora {

enum class ThemeSurfaceStyle {
    NeoBrutal = 0,
    Skeuomorphic = 1,
    LiquidGlass = 2,
    Studio = 3
};

enum class ThemeCursorKind {
    Arrow = 0,
    Hand = 1,
    SizeWE = 2
};

struct ThemeRgb {
    std::uint8_t r = 0;
    std::uint8_t g = 0;
    std::uint8_t b = 0;

    constexpr bool operator==(const ThemeRgb& o) const = default;
};

struct ThemeTokenPalette {
    ThemeRgb background;
    ThemeRgb gradientBottom;
    ThemeRgb sidebar;
    ThemeRgb surface;
    ThemeRgb panel;
    ThemeRgb panelHover;
    ThemeRgb border;
    ThemeRgb shadow;
    ThemeRgb bevelLight;
    ThemeRgb bevelDark;
    ThemeRgb text;
    ThemeRgb muted;
    ThemeRgb activeText;
    ThemeRgb accent;
    ThemeRgb accentDeep;
    ThemeRgb lime;
    ThemeRgb danger;

    ThemeSurfaceStyle style = ThemeSurfaceStyle::NeoBrutal;
    bool darkMode = false;
    int cornerRadius = 0;
    int borderWidth = 3;
    int shadowSize = 6;
};

inline const wchar_t* themeDisplayName(ThemeMode mode) {
    switch (mode) {
    case ThemeMode::NeoBrutal: return L"Neo-Brutalist (Default)";
    case ThemeMode::Skeuomorphic: return L"Restrained Skeuomorphic";
    case ThemeMode::LiquidGlass: return L"Liquid Glass";
    case ThemeMode::Studio: return L"Minimal Studio";
    }
    return L"Neo-Brutalist (Default)";
}

inline std::array<ThemeMode, 4> allThemeModes() {
    return {
        ThemeMode::NeoBrutal,
        ThemeMode::Skeuomorphic,
        ThemeMode::LiquidGlass,
        ThemeMode::Studio
    };
}

inline const ThemeTokenPalette& getThemeTokenPalette(ThemeMode mode, bool darkMode = false) {
    static const ThemeTokenPalette neoBrutalLight{
        {242, 239, 233}, {242, 239, 233}, {255, 255, 255}, {0, 0, 0},
        {255, 255, 255}, {255, 210, 63},  {0, 0, 0},       {0, 0, 0},
        {255, 255, 255}, {0, 0, 0},       {0, 0, 0},       {64, 62, 58},
        {0, 0, 0},       {59, 91, 255},   {255, 210, 63},  {198, 249, 31},
        {255, 77, 77},   ThemeSurfaceStyle::NeoBrutal, false, 0, 3, 6
    };
    static const ThemeTokenPalette neoBrutalDark{
        {24, 24, 28},    {24, 24, 28},    {34, 34, 40},    {0, 0, 0},
        {44, 44, 52},    {255, 210, 63},  {0, 0, 0},       {0, 0, 0},
        {72, 72, 82},    {0, 0, 0},       {242, 239, 233}, {178, 174, 168},
        {0, 0, 0},       {59, 91, 255},   {255, 210, 63},  {198, 249, 31},
        {255, 77, 77},   ThemeSurfaceStyle::NeoBrutal, true, 0, 3, 6
    };
    static const ThemeTokenPalette skeuomorphicLight{
        {224, 228, 234}, {198, 204, 214}, {234, 238, 243}, {12, 14, 18},
        {242, 245, 249}, {252, 253, 255}, {134, 142, 154}, {170, 176, 186},
        {255, 255, 255}, {194, 200, 210}, {26, 31, 39},    {90, 98, 110},
        {18, 22, 28},    {44, 108, 224},  {224, 150, 34},  {72, 170, 96},
        {208, 66, 62},   ThemeSurfaceStyle::Skeuomorphic, false, 5, 1, 2
    };
    static const ThemeTokenPalette skeuomorphicDark{
        {38, 42, 51},    {24, 27, 34},    {44, 49, 59},    {8, 10, 13},
        {56, 62, 74},    {68, 75, 89},    {16, 18, 24},    {10, 12, 16},
        {84, 92, 108},   {26, 30, 38},    {234, 238, 246}, {152, 160, 176},
        {16, 19, 24},    {74, 138, 242},  {236, 164, 48},  {68, 192, 118},
        {224, 76, 72},   ThemeSurfaceStyle::Skeuomorphic, true, 5, 1, 2
    };
    static const ThemeTokenPalette liquidGlassLight{
        {230, 234, 241}, {211, 218, 229}, {244, 247, 252}, {10, 12, 16},
        {248, 250, 253}, {255, 255, 255}, {190, 200, 214}, {184, 194, 208},
        {255, 255, 255}, {172, 184, 202}, {20, 24, 34},    {94, 104, 122},
        {18, 22, 30},    {54, 104, 196},  {255, 255, 255}, {64, 118, 212},
        {216, 68, 68},   ThemeSurfaceStyle::LiquidGlass, false, 12, 1, 4
    };
    static const ThemeTokenPalette liquidGlassDark{
        {11, 13, 18},    {17, 20, 27},    {22, 25, 34},    {6, 8, 12},
        {28, 32, 42},    {48, 54, 68},    {64, 72, 88},    {4, 6, 10},
        {124, 134, 152}, {10, 12, 16},    {244, 247, 252}, {162, 170, 186},
        {250, 252, 255}, {154, 196, 255}, {76, 84, 104},   {176, 208, 255},
        {232, 92, 92},   ThemeSurfaceStyle::LiquidGlass, true, 12, 1, 4
    };
    static const ThemeTokenPalette studioLight{
        {235, 237, 242}, {235, 237, 242}, {248, 249, 252}, {12, 14, 18},
        {255, 255, 255}, {228, 234, 244}, {202, 209, 222}, {210, 216, 226},
        {255, 255, 255}, {240, 242, 246}, {20, 24, 34},    {96, 106, 124},
        {16, 20, 28},    {37, 99, 235},   {245, 158, 11},  {16, 185, 129},
        {220, 38, 38},   ThemeSurfaceStyle::Studio, false, 4, 1, 0
    };
    static const ThemeTokenPalette studioDark{
        {13, 14, 18},    {13, 14, 18},    {21, 23, 30},    {0, 0, 0},
        {28, 31, 40},    {44, 49, 64},    {52, 58, 74},    {8, 9, 12},
        {68, 74, 92},    {16, 18, 24},    {236, 240, 248}, {140, 148, 166},
        {12, 14, 18},    {94, 139, 255},  {245, 158, 11},  {52, 211, 153},
        {239, 68, 68},   ThemeSurfaceStyle::Studio, true, 4, 1, 0
    };

    switch (mode) {
    case ThemeMode::Skeuomorphic: return darkMode ? skeuomorphicDark : skeuomorphicLight;
    case ThemeMode::LiquidGlass: return darkMode ? liquidGlassDark : liquidGlassLight;
    case ThemeMode::Studio: return darkMode ? studioDark : studioLight;
    case ThemeMode::NeoBrutal:
    default: return darkMode ? neoBrutalDark : neoBrutalLight;
    }
}

}  // namespace aurora
