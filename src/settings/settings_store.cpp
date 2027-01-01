#include "settings_store.h"
#include "../utilities/string_utils.h"

#include <windows.h>
#include <algorithm>
#include <filesystem>
#include <sstream>

namespace aurora {
namespace {

std::wstring readString(const wchar_t* section, const wchar_t* key, const std::wstring& defVal, const std::wstring& path) {
    wchar_t buf[2048]{};
    GetPrivateProfileStringW(section, key, defVal.c_str(), buf, static_cast<DWORD>(std::size(buf)), path.c_str());
    return buf;
}

double readDouble(const wchar_t* section, const wchar_t* key, double defVal, const std::wstring& path) {
    const std::wstring text = readString(section, key, std::to_wstring(defVal), path);
    try {
        return std::stod(text);
    } catch (...) {
        return defVal;
    }
}

void writeString(const wchar_t* section, const wchar_t* key, const std::wstring& val, const std::wstring& path) {
    WritePrivateProfileStringW(section, key, val.c_str(), path.c_str());
}

void writeInt(const wchar_t* section, const wchar_t* key, int val, const std::wstring& path) {
    writeString(section, key, std::to_wstring(val), path);
}

void writeDouble(const wchar_t* section, const wchar_t* key, double val, const std::wstring& path) {
    writeString(section, key, std::to_wstring(val), path);
}

}  // namespace

SettingsStore::SettingsStore(const std::filesystem::path& customIniPath) {
    if (!customIniPath.empty()) {
        path_ = customIniPath;
        std::error_code ec;
        std::filesystem::create_directories(path_.parent_path(), ec);
        return;
    }
    wchar_t appData[MAX_PATH]{};
    const DWORD length = GetEnvironmentVariableW(L"APPDATA", appData, MAX_PATH);
    if (length > 0 && length < MAX_PATH) {
        std::filesystem::path dir = std::filesystem::path(appData) / L"AuroraPlayer";
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        path_ = dir / L"settings.ini";
    }
}

AppSettings SettingsStore::load() const {
    AppSettings s;
    if (path_.empty()) return s;
    const std::wstring p = path_.wstring();

    s.width = std::clamp<int>(GetPrivateProfileIntW(L"Window", L"Width", s.width, p.c_str()), 700, 10000);
    s.height = std::clamp<int>(GetPrivateProfileIntW(L"Window", L"Height", s.height, p.c_str()), 480, 10000);
    s.sidebarVisible = GetPrivateProfileIntW(L"Window", L"SidebarVisible", 1, p.c_str()) != 0;
    s.sidebarWidth = std::clamp<int>(GetPrivateProfileIntW(L"Window", L"SidebarWidth", s.sidebarWidth, p.c_str()), 210, 560);
    const int darkRaw = GetPrivateProfileIntW(L"Window", L"DarkMode", -1, p.c_str());
    if (darkRaw == -1) {
        // Migrate legacy single-enum Theme values (0=BrutalDark, 1=BrutalLight, 2=Skeuo, 3=LiquidGlass, 4=MidnightStudio)
        const int legacyTheme = GetPrivateProfileIntW(L"Window", L"Theme", 1, p.c_str());
        switch (legacyTheme) {
        case 0: s.theme = ThemeMode::NeoBrutal; s.darkMode = true; break;
        case 2: s.theme = ThemeMode::Skeuomorphic; s.darkMode = false; break;
        case 3: s.theme = ThemeMode::LiquidGlass; s.darkMode = false; break;
        case 4: s.theme = ThemeMode::Studio; s.darkMode = true; break;
        case 1:
        default: s.theme = ThemeMode::NeoBrutal; s.darkMode = false; break;
        }
    } else {
        const int themeRaw = std::clamp<int>(GetPrivateProfileIntW(L"Window", L"Theme", 0, p.c_str()), 0, 3);
        s.theme = static_cast<ThemeMode>(themeRaw);
        s.darkMode = (darkRaw != 0);
    }

    s.resumeLastPlayback = GetPrivateProfileIntW(L"General", L"ResumeLastPlayback", 1, p.c_str()) != 0;
    s.singleInstance = GetPrivateProfileIntW(L"General", L"SingleInstance", 0, p.c_str()) != 0;
    s.showTrayIcon = GetPrivateProfileIntW(L"General", L"ShowTrayIcon", 0, p.c_str()) != 0;
    s.minimizeToTray = GetPrivateProfileIntW(L"General", L"MinimizeToTray", 0, p.c_str()) != 0;
    s.autoDiscoverSubtitles = GetPrivateProfileIntW(L"General", L"AutoDiscoverSubtitles", 1, p.c_str()) != 0;
    s.optInCrashDumps = GetPrivateProfileIntW(L"General", L"OptInCrashDumps", 0, p.c_str()) != 0;
    s.optInUpdateCheck = GetPrivateProfileIntW(L"General", L"OptInUpdateCheck", 0, p.c_str()) != 0;
    const int logLvl = std::clamp<int>(GetPrivateProfileIntW(L"General", L"LogLevel", 2, p.c_str()), 0, 3);
    s.logLevel = static_cast<LogLevel>(logLvl);
    s.activeProfile = readString(L"General", L"ActiveProfile", L"Default", p);
    s.screenshotDir = readString(L"General", L"ScreenshotDir", L"", p);

    s.volume = std::clamp<int>(GetPrivateProfileIntW(L"Audio", L"Volume", 80, p.c_str()), 0, 200);
    s.volumeBoost = GetPrivateProfileIntW(L"Audio", L"VolumeBoost", 0, p.c_str()) != 0;
    if (!s.volumeBoost && s.volume > 100) s.volume = 100;
    s.muted = GetPrivateProfileIntW(L"Audio", L"Muted", 0, p.c_str()) != 0;
    s.audioDelaySeconds = readDouble(L"Audio", L"Delay", 0.0, p);
    s.audioBalance = std::clamp(readDouble(L"Audio", L"Balance", 0.0, p), -1.0, 1.0);
    s.equalizerEnabled = GetPrivateProfileIntW(L"Audio", L"EqEnabled", 0, p.c_str()) != 0;
    for (size_t i = 0; i < 10; ++i) {
        const std::wstring key = L"EqBand" + std::to_wstring(i);
        s.equalizerBands[i] = std::clamp(readDouble(L"Audio", key.c_str(), 0.0, p), -12.0, 12.0);
    }
    s.audioDevice = readString(L"Audio", L"Device", L"auto", p);
    s.audioChannelLayout = readString(L"Audio", L"ChannelLayout", L"auto", p);
    if (s.audioChannelLayout == L"auto-safe") s.audioChannelLayout = L"auto";
    s.audioPassthrough = readString(L"Audio", L"Passthrough", L"", p);
    s.replayGain = readString(L"Audio", L"ReplayGain", L"no", p);

    s.subtitleDelaySeconds = readDouble(L"Subtitles", L"Delay", 0.0, p);
    s.subtitleStyle.fontName = readString(L"Subtitles", L"FontName", s.subtitleStyle.fontName, p);
    s.subtitleStyle.fontSize = std::clamp<int>(GetPrivateProfileIntW(L"Subtitles", L"FontSize", s.subtitleStyle.fontSize, p.c_str()), 12, 120);
    s.subtitleStyle.colorHex = readString(L"Subtitles", L"ColorHex", s.subtitleStyle.colorHex, p);
    s.subtitleStyle.borderSize = std::clamp(readDouble(L"Subtitles", L"BorderSize", s.subtitleStyle.borderSize, p), 0.0, 10.0);
    s.subtitleStyle.shadowOffset = std::clamp(readDouble(L"Subtitles", L"ShadowOffset", s.subtitleStyle.shadowOffset, p), 0.0, 10.0);
    s.subtitleStyle.positionY = std::clamp<int>(GetPrivateProfileIntW(L"Subtitles", L"PositionY", s.subtitleStyle.positionY, p.c_str()), 0, 100);
    s.subtitleStyle.codepage = readString(L"Subtitles", L"Codepage", s.subtitleStyle.codepage, p);
    // Migrate previous default white Segoe UI subtitle style to retro yellow with black outline
    if (s.subtitleStyle.fontName == L"Segoe UI" && s.subtitleStyle.colorHex == L"#FFFFFFFF" &&
        std::abs(s.subtitleStyle.borderSize - 2.5) < 0.01) {
        s.subtitleStyle.fontName = L"Bahnschrift SemiBold";
        s.subtitleStyle.fontSize = 46;
        s.subtitleStyle.colorHex = L"#FFFFD23F";
        s.subtitleStyle.borderSize = 3.5;
        s.subtitleStyle.shadowOffset = 2.0;
    }

    s.video.brightness = std::clamp<int>(GetPrivateProfileIntW(L"Video", L"Brightness", 0, p.c_str()), -100, 100);
    s.video.contrast = std::clamp<int>(GetPrivateProfileIntW(L"Video", L"Contrast", 0, p.c_str()), -100, 100);
    s.video.saturation = std::clamp<int>(GetPrivateProfileIntW(L"Video", L"Saturation", 0, p.c_str()), -100, 100);
    s.video.gamma = std::clamp<int>(GetPrivateProfileIntW(L"Video", L"Gamma", 0, p.c_str()), -100, 100);
    s.video.hue = std::clamp<int>(GetPrivateProfileIntW(L"Video", L"Hue", 0, p.c_str()), -100, 100);
    s.video.sharpen = std::clamp<int>(GetPrivateProfileIntW(L"Video", L"Sharpen", 0, p.c_str()), 0, 100);
    s.video.denoise = std::clamp<int>(GetPrivateProfileIntW(L"Video", L"Denoise", 0, p.c_str()), 0, 100);
    s.video.deinterlace = GetPrivateProfileIntW(L"Video", L"Deinterlace", 0, p.c_str()) != 0;
    s.video.hflip = GetPrivateProfileIntW(L"Video", L"HFlip", 0, p.c_str()) != 0;
    s.video.vflip = GetPrivateProfileIntW(L"Video", L"VFlip", 0, p.c_str()) != 0;
    s.video.rotateDegrees = GetPrivateProfileIntW(L"Video", L"Rotate", 0, p.c_str());
    s.video.aspectOverride = readString(L"Video", L"Aspect", L"-1", p);
    s.video.cropRect = readString(L"Video", L"Crop", L"", p);
    s.video.scaleAlgorithm = readString(L"Video", L"Scale", L"spline36", p);
    s.video.hwdecMode = readString(L"Video", L"Hwdec", L"auto-safe", p);
    s.video.toneMapping = readString(L"Video", L"ToneMapping", L"auto", p);
    s.video.targetTrc = readString(L"Video", L"TargetTrc", L"auto", p);
    s.video.targetPrim = readString(L"Video", L"TargetPrim", L"auto", p);

    const std::wstring shadersRaw = readString(L"Video", L"Shaders", L"", p);
    if (!shadersRaw.empty()) {
        std::wstringstream ss(shadersRaw);
        std::wstring item;
        while (std::getline(ss, item, L';')) {
            if (!item.empty()) s.activeShaders.push_back(item);
        }
    }

    s.networkCacheMs = std::clamp<int>(GetPrivateProfileIntW(L"Network", L"CacheMs", 3000, p.c_str()), 500, 60000);
    s.networkTimeoutSec = std::clamp<int>(GetPrivateProfileIntW(L"Network", L"TimeoutSec", 15, p.c_str()), 2, 120);
    s.proxyUrl = readString(L"Network", L"Proxy", L"", p);
    s.userAgent = readString(L"Network", L"UserAgent", L"", p);
    s.ytdlpPath = readString(L"Network", L"YtDlpPath", L"", p);
    s.ytdlpCookiesBrowser = readString(L"Network", L"CookiesBrowser", L"", p);
    s.ytdlpCookiesFile = readString(L"Network", L"CookiesFile", L"", p);

    const int shortcutCount = std::clamp<int>(GetPrivateProfileIntW(L"Shortcuts", L"Count", 0, p.c_str()), 0, 100);
    for (int i = 0; i < shortcutCount; ++i) {
        const std::wstring val = readString(L"Shortcuts", (L"Bind" + std::to_wstring(i)).c_str(), L"", p);
        const size_t sep = val.find(L'=');
        if (sep != std::wstring::npos && sep > 0) {
            s.customShortcuts.push_back({val.substr(0, sep), val.substr(sep + 1)});
        }
    }

    return s;
}

bool SettingsStore::save(const AppSettings& s) const {
    if (path_.empty()) return false;
    const std::wstring p = path_.wstring();

    writeInt(L"Window", L"Width", s.width, p);
    writeInt(L"Window", L"Height", s.height, p);
    writeInt(L"Window", L"SidebarVisible", s.sidebarVisible ? 1 : 0, p);
    writeInt(L"Window", L"SidebarWidth", s.sidebarWidth, p);
    writeInt(L"Window", L"Theme", static_cast<int>(s.theme), p);
    writeInt(L"Window", L"DarkMode", s.darkMode ? 1 : 0, p);

    writeInt(L"General", L"ResumeLastPlayback", s.resumeLastPlayback ? 1 : 0, p);
    writeInt(L"General", L"SingleInstance", s.singleInstance ? 1 : 0, p);
    writeInt(L"General", L"ShowTrayIcon", s.showTrayIcon ? 1 : 0, p);
    writeInt(L"General", L"MinimizeToTray", s.minimizeToTray ? 1 : 0, p);
    writeInt(L"General", L"AutoDiscoverSubtitles", s.autoDiscoverSubtitles ? 1 : 0, p);
    writeInt(L"General", L"OptInCrashDumps", s.optInCrashDumps ? 1 : 0, p);
    writeInt(L"General", L"OptInUpdateCheck", s.optInUpdateCheck ? 1 : 0, p);
    writeInt(L"General", L"LogLevel", static_cast<int>(s.logLevel), p);
    writeString(L"General", L"ActiveProfile", s.activeProfile, p);
    writeString(L"General", L"ScreenshotDir", s.screenshotDir, p);

    writeInt(L"Audio", L"Volume", s.volume, p);
    writeInt(L"Audio", L"VolumeBoost", s.volumeBoost ? 1 : 0, p);
    writeInt(L"Audio", L"Muted", s.muted ? 1 : 0, p);
    writeDouble(L"Audio", L"Delay", s.audioDelaySeconds, p);
    writeDouble(L"Audio", L"Balance", s.audioBalance, p);
    writeInt(L"Audio", L"EqEnabled", s.equalizerEnabled ? 1 : 0, p);
    for (size_t i = 0; i < 10; ++i) {
        writeDouble(L"Audio", (L"EqBand" + std::to_wstring(i)).c_str(), s.equalizerBands[i], p);
    }
    writeString(L"Audio", L"Device", s.audioDevice, p);
    writeString(L"Audio", L"ChannelLayout", s.audioChannelLayout, p);
    writeString(L"Audio", L"Passthrough", s.audioPassthrough, p);
    writeString(L"Audio", L"ReplayGain", s.replayGain, p);

    writeDouble(L"Subtitles", L"Delay", s.subtitleDelaySeconds, p);
    writeString(L"Subtitles", L"FontName", s.subtitleStyle.fontName, p);
    writeInt(L"Subtitles", L"FontSize", s.subtitleStyle.fontSize, p);
    writeString(L"Subtitles", L"ColorHex", s.subtitleStyle.colorHex, p);
    writeDouble(L"Subtitles", L"BorderSize", s.subtitleStyle.borderSize, p);
    writeDouble(L"Subtitles", L"ShadowOffset", s.subtitleStyle.shadowOffset, p);
    writeInt(L"Subtitles", L"PositionY", s.subtitleStyle.positionY, p);
    writeString(L"Subtitles", L"Codepage", s.subtitleStyle.codepage, p);

    writeInt(L"Video", L"Brightness", s.video.brightness, p);
    writeInt(L"Video", L"Contrast", s.video.contrast, p);
    writeInt(L"Video", L"Saturation", s.video.saturation, p);
    writeInt(L"Video", L"Gamma", s.video.gamma, p);
    writeInt(L"Video", L"Hue", s.video.hue, p);
    writeInt(L"Video", L"Sharpen", s.video.sharpen, p);
    writeInt(L"Video", L"Denoise", s.video.denoise, p);
    writeInt(L"Video", L"Deinterlace", s.video.deinterlace ? 1 : 0, p);
    writeInt(L"Video", L"HFlip", s.video.hflip ? 1 : 0, p);
    writeInt(L"Video", L"VFlip", s.video.vflip ? 1 : 0, p);
    writeInt(L"Video", L"Rotate", s.video.rotateDegrees, p);
    writeString(L"Video", L"Aspect", s.video.aspectOverride, p);
    writeString(L"Video", L"Crop", s.video.cropRect, p);
    writeString(L"Video", L"Scale", s.video.scaleAlgorithm, p);
    writeString(L"Video", L"Hwdec", s.video.hwdecMode, p);
    writeString(L"Video", L"ToneMapping", s.video.toneMapping, p);
    writeString(L"Video", L"TargetTrc", s.video.targetTrc, p);
    writeString(L"Video", L"TargetPrim", s.video.targetPrim, p);

    std::wstring shadersJoined;
    for (size_t i = 0; i < s.activeShaders.size(); ++i) {
        if (i > 0) shadersJoined += L";";
        shadersJoined += s.activeShaders[i];
    }
    writeString(L"Video", L"Shaders", shadersJoined, p);

    writeInt(L"Network", L"CacheMs", s.networkCacheMs, p);
    writeInt(L"Network", L"TimeoutSec", s.networkTimeoutSec, p);
    writeString(L"Network", L"Proxy", s.proxyUrl, p);
    writeString(L"Network", L"UserAgent", s.userAgent, p);
    writeString(L"Network", L"YtDlpPath", s.ytdlpPath, p);
    writeString(L"Network", L"CookiesBrowser", s.ytdlpCookiesBrowser, p);
    writeString(L"Network", L"CookiesFile", s.ytdlpCookiesFile, p);

    writeInt(L"Shortcuts", L"Count", static_cast<int>(s.customShortcuts.size()), p);
    for (size_t i = 0; i < s.customShortcuts.size(); ++i) {
        writeString(L"Shortcuts", (L"Bind" + std::to_wstring(i)).c_str(),
                    s.customShortcuts[i].commandId + L"=" + s.customShortcuts[i].keyText, p);
    }

    return true;
}

bool SettingsStore::exportToFile(const AppSettings& settings, const std::filesystem::path& dst) {
    SettingsStore tmp(dst);
    return tmp.save(settings);
}

bool SettingsStore::importFromFile(const std::filesystem::path& src, AppSettings& outSettings) {
    std::error_code ec;
    if (!std::filesystem::exists(src, ec)) return false;
    SettingsStore tmp(src);
    outSettings = tmp.load();
    return true;
}

}  // namespace aurora
