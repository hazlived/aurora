#include "settings_store.h"
#include "../platform/platform.h"
#include "../utilities/string_utils.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <vector>

namespace aurora {
namespace {

using IniData = std::map<std::wstring, std::map<std::wstring, std::wstring>>;

IniData parseIniFile(const std::filesystem::path& filePath) {
    IniData doc;
    std::ifstream in(filePath, std::ios::binary);
    if (!in) return doc;

    std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (bytes.empty()) return doc;

    std::wstring text;
    if (bytes.size() >= 2 && static_cast<unsigned char>(bytes[0]) == 0xFF &&
        static_cast<unsigned char>(bytes[1]) == 0xFE) {
        // Legacy UTF-16LE BOM from Windows WritePrivateProfileStringW
        for (size_t i = 2; i + 1 < bytes.size(); i += 2) {
            const wchar_t ch = static_cast<wchar_t>(
                static_cast<unsigned char>(bytes[i]) | (static_cast<unsigned char>(bytes[i + 1]) << 8));
            text.push_back(ch);
        }
    } else {
        if (bytes.size() >= 3 &&
            static_cast<unsigned char>(bytes[0]) == 0xEF &&
            static_cast<unsigned char>(bytes[1]) == 0xBB &&
            static_cast<unsigned char>(bytes[2]) == 0xBF) {
            bytes.erase(0, 3);
        }
        text = fromUtf8(bytes);
    }

    std::wstring curSection;
    std::wstringstream ss(text);
    std::wstring line;
    while (std::getline(ss, line)) {
        if (!line.empty() && line.back() == L'\r') line.pop_back();
        const std::wstring trimmed = trim(line);
        if (trimmed.empty() || trimmed[0] == L';' || trimmed[0] == L'#') continue;
        if (trimmed.front() == L'[' && trimmed.back() == L']' && trimmed.size() >= 2) {
            curSection = trim(trimmed.substr(1, trimmed.size() - 2));
            continue;
        }
        const size_t eq = trimmed.find(L'=');
        if (eq != std::wstring::npos && eq > 0) {
            const std::wstring key = trim(trimmed.substr(0, eq));
            const std::wstring val = trimmed.substr(eq + 1);
            doc[curSection][key] = val;
        }
    }
    return doc;
}

std::wstring readStr(const IniData& doc, const wchar_t* section, const wchar_t* key, const std::wstring& defVal) {
    const auto sit = doc.find(section);
    if (sit == doc.end()) return defVal;
    const auto kit = sit->second.find(key);
    return (kit == sit->second.end()) ? defVal : kit->second;
}

int readInt(const IniData& doc, const wchar_t* section, const wchar_t* key, int defVal) {
    const std::wstring val = readStr(doc, section, key, {});
    if (val.empty()) return defVal;
    try {
        return std::stoi(val);
    } catch (...) {
        return defVal;
    }
}

double readDbl(const IniData& doc, const wchar_t* section, const wchar_t* key, double defVal) {
    const std::wstring val = readStr(doc, section, key, {});
    if (val.empty()) return defVal;
    try {
        return std::stod(val);
    } catch (...) {
        return defVal;
    }
}

struct IniWriter {
    std::vector<std::wstring> sectionOrder;
    std::map<std::wstring, std::vector<std::pair<std::wstring, std::wstring>>> entries;

    void setStr(const wchar_t* sec, const wchar_t* key, const std::wstring& val) {
        if (entries.find(sec) == entries.end()) sectionOrder.emplace_back(sec);
        entries[sec].emplace_back(key, val);
    }
    void setInt(const wchar_t* sec, const wchar_t* key, int val) {
        setStr(sec, key, std::to_wstring(val));
    }
    void setDbl(const wchar_t* sec, const wchar_t* key, double val) {
        setStr(sec, key, std::to_wstring(val));
    }

    bool flush(const std::filesystem::path& filePath) const {
        std::error_code ec;
        if (!filePath.parent_path().empty()) {
            std::filesystem::create_directories(filePath.parent_path(), ec);
        }
        std::ofstream out(filePath, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        for (const auto& sec : sectionOrder) {
            const std::string header = "[" + toUtf8(sec) + "]\n";
            out.write(header.data(), static_cast<std::streamsize>(header.size()));
            const auto it = entries.find(sec);
            if (it != entries.end()) {
                for (const auto& [k, v] : it->second) {
                    const std::string line = toUtf8(k) + "=" + toUtf8(v) + "\n";
                    out.write(line.data(), static_cast<std::streamsize>(line.size()));
                }
            }
        }
        return out.good();
    }
};

}  // namespace

SettingsStore::SettingsStore(const std::filesystem::path& customIniPath) {
    if (!customIniPath.empty()) {
        path_ = customIniPath;
        std::error_code ec;
        if (!path_.parent_path().empty()) {
            std::filesystem::create_directories(path_.parent_path(), ec);
        }
        return;
    }
    const auto dir = platform::configDir();
    if (!dir.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        path_ = dir / L"settings.ini";
    }
}

AppSettings SettingsStore::load() const {
    AppSettings s;
    if (path_.empty()) return s;
    const IniData doc = parseIniFile(path_);
    if (doc.empty()) return s;

    s.width = std::clamp<int>(readInt(doc, L"Window", L"Width", s.width), 700, 10000);
    s.height = std::clamp<int>(readInt(doc, L"Window", L"Height", s.height), 480, 10000);
    s.sidebarVisible = readInt(doc, L"Window", L"SidebarVisible", 1) != 0;
    s.sidebarWidth = std::clamp<int>(readInt(doc, L"Window", L"SidebarWidth", s.sidebarWidth), 210, 560);
    const int darkRaw = readInt(doc, L"Window", L"DarkMode", -1);
    if (darkRaw == -1) {
        const int legacyTheme = readInt(doc, L"Window", L"Theme", 1);
        switch (legacyTheme) {
        case 0: s.theme = ThemeMode::NeoBrutal; s.darkMode = true; break;
        case 2: s.theme = ThemeMode::Skeuomorphic; s.darkMode = false; break;
        case 3: s.theme = ThemeMode::LiquidGlass; s.darkMode = false; break;
        case 4: s.theme = ThemeMode::Studio; s.darkMode = true; break;
        case 1:
        default: s.theme = ThemeMode::NeoBrutal; s.darkMode = false; break;
        }
    } else {
        const int themeRaw = std::clamp<int>(readInt(doc, L"Window", L"Theme", 0), 0, 3);
        s.theme = static_cast<ThemeMode>(themeRaw);
        s.darkMode = (darkRaw != 0);
    }

    s.resumeLastPlayback = readInt(doc, L"General", L"ResumeLastPlayback", 1) != 0;
    s.singleInstance = readInt(doc, L"General", L"SingleInstance", 0) != 0;
    s.showTrayIcon = readInt(doc, L"General", L"ShowTrayIcon", 0) != 0;
    s.minimizeToTray = readInt(doc, L"General", L"MinimizeToTray", 0) != 0;
    s.autoDiscoverSubtitles = readInt(doc, L"General", L"AutoDiscoverSubtitles", 1) != 0;
    s.optInCrashDumps = readInt(doc, L"General", L"OptInCrashDumps", 0) != 0;
    s.optInUpdateCheck = readInt(doc, L"General", L"OptInUpdateCheck", 0) != 0;
    const int logLvl = std::clamp<int>(readInt(doc, L"General", L"LogLevel", 2), 0, 3);
    s.logLevel = static_cast<LogLevel>(logLvl);
    s.activeProfile = readStr(doc, L"General", L"ActiveProfile", L"Default");
    s.screenshotDir = readStr(doc, L"General", L"ScreenshotDir", L"");

    s.volume = std::clamp<int>(readInt(doc, L"Audio", L"Volume", 80), 0, 200);
    s.volumeBoost = readInt(doc, L"Audio", L"VolumeBoost", 0) != 0;
    if (!s.volumeBoost && s.volume > 100) s.volume = 100;
    s.muted = readInt(doc, L"Audio", L"Muted", 0) != 0;
    s.audioDelaySeconds = readDbl(doc, L"Audio", L"Delay", 0.0);
    s.audioBalance = std::clamp(readDbl(doc, L"Audio", L"Balance", 0.0), -1.0, 1.0);
    s.equalizerEnabled = readInt(doc, L"Audio", L"EqEnabled", 0) != 0;
    for (size_t i = 0; i < 10; ++i) {
        const std::wstring key = L"EqBand" + std::to_wstring(i);
        s.equalizerBands[i] = std::clamp(readDbl(doc, L"Audio", key.c_str(), 0.0), -12.0, 12.0);
    }
    s.audioDevice = readStr(doc, L"Audio", L"Device", L"auto");
    s.audioChannelLayout = readStr(doc, L"Audio", L"ChannelLayout", L"auto");
    if (s.audioChannelLayout == L"auto-safe") s.audioChannelLayout = L"auto";
    s.audioPassthrough = readStr(doc, L"Audio", L"Passthrough", L"");
    s.replayGain = readStr(doc, L"Audio", L"ReplayGain", L"no");

    s.subtitleDelaySeconds = readDbl(doc, L"Subtitles", L"Delay", 0.0);
    s.subtitleStyle.fontName = readStr(doc, L"Subtitles", L"FontName", s.subtitleStyle.fontName);
    s.subtitleStyle.fontSize = std::clamp<int>(readInt(doc, L"Subtitles", L"FontSize", s.subtitleStyle.fontSize), 12, 120);
    s.subtitleStyle.colorHex = readStr(doc, L"Subtitles", L"ColorHex", s.subtitleStyle.colorHex);
    s.subtitleStyle.borderSize = std::clamp(readDbl(doc, L"Subtitles", L"BorderSize", s.subtitleStyle.borderSize), 0.0, 10.0);
    s.subtitleStyle.shadowOffset = std::clamp(readDbl(doc, L"Subtitles", L"ShadowOffset", s.subtitleStyle.shadowOffset), 0.0, 10.0);
    s.subtitleStyle.positionY = std::clamp<int>(readInt(doc, L"Subtitles", L"PositionY", s.subtitleStyle.positionY), 0, 100);
    s.subtitleStyle.codepage = readStr(doc, L"Subtitles", L"Codepage", s.subtitleStyle.codepage);
    if (s.subtitleStyle.fontName == L"Segoe UI" && s.subtitleStyle.colorHex == L"#FFFFFFFF" &&
        std::abs(s.subtitleStyle.borderSize - 2.5) < 0.01) {
        s.subtitleStyle.fontName = L"Bahnschrift SemiBold";
        s.subtitleStyle.fontSize = 46;
        s.subtitleStyle.colorHex = L"#FFFFD23F";
        s.subtitleStyle.borderSize = 3.5;
        s.subtitleStyle.shadowOffset = 2.0;
    }

    s.video.brightness = std::clamp<int>(readInt(doc, L"Video", L"Brightness", 0), -100, 100);
    s.video.contrast = std::clamp<int>(readInt(doc, L"Video", L"Contrast", 0), -100, 100);
    s.video.saturation = std::clamp<int>(readInt(doc, L"Video", L"Saturation", 0), -100, 100);
    s.video.gamma = std::clamp<int>(readInt(doc, L"Video", L"Gamma", 0), -100, 100);
    s.video.hue = std::clamp<int>(readInt(doc, L"Video", L"Hue", 0), -100, 100);
    s.video.sharpen = std::clamp<int>(readInt(doc, L"Video", L"Sharpen", 0), 0, 100);
    s.video.denoise = std::clamp<int>(readInt(doc, L"Video", L"Denoise", 0), 0, 100);
    s.video.deinterlace = readInt(doc, L"Video", L"Deinterlace", 0) != 0;
    s.video.hflip = readInt(doc, L"Video", L"HFlip", 0) != 0;
    s.video.vflip = readInt(doc, L"Video", L"VFlip", 0) != 0;
    s.video.rotateDegrees = readInt(doc, L"Video", L"Rotate", 0);
    s.video.aspectOverride = readStr(doc, L"Video", L"Aspect", L"-1");
    s.video.cropRect = readStr(doc, L"Video", L"Crop", L"");
    s.video.scaleAlgorithm = readStr(doc, L"Video", L"Scale", L"spline36");
    s.video.hwdecMode = readStr(doc, L"Video", L"Hwdec", L"auto-safe");
    s.video.toneMapping = readStr(doc, L"Video", L"ToneMapping", L"auto");
    s.video.targetTrc = readStr(doc, L"Video", L"TargetTrc", L"auto");
    s.video.targetPrim = readStr(doc, L"Video", L"TargetPrim", L"auto");

    const std::wstring shadersRaw = readStr(doc, L"Video", L"Shaders", L"");
    if (!shadersRaw.empty()) {
        std::wstringstream ss(shadersRaw);
        std::wstring item;
        while (std::getline(ss, item, L';')) {
            if (!item.empty()) s.activeShaders.push_back(item);
        }
    }

    s.networkCacheMs = std::clamp<int>(readInt(doc, L"Network", L"CacheMs", 3000), 500, 60000);
    s.networkTimeoutSec = std::clamp<int>(readInt(doc, L"Network", L"TimeoutSec", 15), 2, 120);
    s.proxyUrl = readStr(doc, L"Network", L"Proxy", L"");
    s.userAgent = readStr(doc, L"Network", L"UserAgent", L"");
    s.ytdlpPath = readStr(doc, L"Network", L"YtDlpPath", L"");
    s.ytdlpCookiesBrowser = readStr(doc, L"Network", L"CookiesBrowser", L"");
    s.ytdlpCookiesFile = readStr(doc, L"Network", L"CookiesFile", L"");

    const int shortcutCount = std::clamp<int>(readInt(doc, L"Shortcuts", L"Count", 0), 0, 100);
    for (int i = 0; i < shortcutCount; ++i) {
        const std::wstring val = readStr(doc, L"Shortcuts", (L"Bind" + std::to_wstring(i)).c_str(), L"");
        const size_t sep = val.find(L'=');
        if (sep != std::wstring::npos && sep > 0) {
            s.customShortcuts.push_back({val.substr(0, sep), val.substr(sep + 1)});
        }
    }

    return s;
}

bool SettingsStore::save(const AppSettings& s) const {
    if (path_.empty()) return false;
    IniWriter w;

    w.setInt(L"Window", L"Width", s.width);
    w.setInt(L"Window", L"Height", s.height);
    w.setInt(L"Window", L"SidebarVisible", s.sidebarVisible ? 1 : 0);
    w.setInt(L"Window", L"SidebarWidth", s.sidebarWidth);
    w.setInt(L"Window", L"Theme", static_cast<int>(s.theme));
    w.setInt(L"Window", L"DarkMode", s.darkMode ? 1 : 0);

    w.setInt(L"General", L"ResumeLastPlayback", s.resumeLastPlayback ? 1 : 0);
    w.setInt(L"General", L"SingleInstance", s.singleInstance ? 1 : 0);
    w.setInt(L"General", L"ShowTrayIcon", s.showTrayIcon ? 1 : 0);
    w.setInt(L"General", L"MinimizeToTray", s.minimizeToTray ? 1 : 0);
    w.setInt(L"General", L"AutoDiscoverSubtitles", s.autoDiscoverSubtitles ? 1 : 0);
    w.setInt(L"General", L"OptInCrashDumps", s.optInCrashDumps ? 1 : 0);
    w.setInt(L"General", L"OptInUpdateCheck", s.optInUpdateCheck ? 1 : 0);
    w.setInt(L"General", L"LogLevel", static_cast<int>(s.logLevel));
    w.setStr(L"General", L"ActiveProfile", s.activeProfile);
    w.setStr(L"General", L"ScreenshotDir", s.screenshotDir);

    w.setInt(L"Audio", L"Volume", s.volume);
    w.setInt(L"Audio", L"VolumeBoost", s.volumeBoost ? 1 : 0);
    w.setInt(L"Audio", L"Muted", s.muted ? 1 : 0);
    w.setDbl(L"Audio", L"Delay", s.audioDelaySeconds);
    w.setDbl(L"Audio", L"Balance", s.audioBalance);
    w.setInt(L"Audio", L"EqEnabled", s.equalizerEnabled ? 1 : 0);
    for (size_t i = 0; i < 10; ++i) {
        w.setDbl(L"Audio", (L"EqBand" + std::to_wstring(i)).c_str(), s.equalizerBands[i]);
    }
    w.setStr(L"Audio", L"Device", s.audioDevice);
    w.setStr(L"Audio", L"ChannelLayout", s.audioChannelLayout);
    w.setStr(L"Audio", L"Passthrough", s.audioPassthrough);
    w.setStr(L"Audio", L"ReplayGain", s.replayGain);

    w.setDbl(L"Subtitles", L"Delay", s.subtitleDelaySeconds);
    w.setStr(L"Subtitles", L"FontName", s.subtitleStyle.fontName);
    w.setInt(L"Subtitles", L"FontSize", s.subtitleStyle.fontSize);
    w.setStr(L"Subtitles", L"ColorHex", s.subtitleStyle.colorHex);
    w.setDbl(L"Subtitles", L"BorderSize", s.subtitleStyle.borderSize);
    w.setDbl(L"Subtitles", L"ShadowOffset", s.subtitleStyle.shadowOffset);
    w.setInt(L"Subtitles", L"PositionY", s.subtitleStyle.positionY);
    w.setStr(L"Subtitles", L"Codepage", s.subtitleStyle.codepage);

    w.setInt(L"Video", L"Brightness", s.video.brightness);
    w.setInt(L"Video", L"Contrast", s.video.contrast);
    w.setInt(L"Video", L"Saturation", s.video.saturation);
    w.setInt(L"Video", L"Gamma", s.video.gamma);
    w.setInt(L"Video", L"Hue", s.video.hue);
    w.setInt(L"Video", L"Sharpen", s.video.sharpen);
    w.setInt(L"Video", L"Denoise", s.video.denoise);
    w.setInt(L"Video", L"Deinterlace", s.video.deinterlace ? 1 : 0);
    w.setInt(L"Video", L"HFlip", s.video.hflip ? 1 : 0);
    w.setInt(L"Video", L"VFlip", s.video.vflip ? 1 : 0);
    w.setInt(L"Video", L"Rotate", s.video.rotateDegrees);
    w.setStr(L"Video", L"Aspect", s.video.aspectOverride);
    w.setStr(L"Video", L"Crop", s.video.cropRect);
    w.setStr(L"Video", L"Scale", s.video.scaleAlgorithm);
    w.setStr(L"Video", L"Hwdec", s.video.hwdecMode);
    w.setStr(L"Video", L"ToneMapping", s.video.toneMapping);
    w.setStr(L"Video", L"TargetTrc", s.video.targetTrc);
    w.setStr(L"Video", L"TargetPrim", s.video.targetPrim);

    std::wstring shadersJoined;
    for (size_t i = 0; i < s.activeShaders.size(); ++i) {
        if (i > 0) shadersJoined += L";";
        shadersJoined += s.activeShaders[i];
    }
    w.setStr(L"Video", L"Shaders", shadersJoined);

    w.setInt(L"Network", L"CacheMs", s.networkCacheMs);
    w.setInt(L"Network", L"TimeoutSec", s.networkTimeoutSec);
    w.setStr(L"Network", L"Proxy", s.proxyUrl);
    w.setStr(L"Network", L"UserAgent", s.userAgent);
    w.setStr(L"Network", L"YtDlpPath", s.ytdlpPath);
    w.setStr(L"Network", L"CookiesBrowser", s.ytdlpCookiesBrowser);
    w.setStr(L"Network", L"CookiesFile", s.ytdlpCookiesFile);

    w.setInt(L"Shortcuts", L"Count", static_cast<int>(s.customShortcuts.size()));
    for (size_t i = 0; i < s.customShortcuts.size(); ++i) {
        w.setStr(L"Shortcuts", (L"Bind" + std::to_wstring(i)).c_str(),
                 s.customShortcuts[i].commandId + L"=" + s.customShortcuts[i].keyText);
    }

    return w.flush(path_);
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
