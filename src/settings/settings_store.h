#pragma once

#include "../engine/playback_engine.h"
#include "../utilities/logger.h"
#include <array>
#include <filesystem>
#include <string>
#include <vector>

namespace aurora {

enum class ThemeMode {
    NeoBrutal = 0,
    Skeuomorphic = 1,
    LiquidGlass = 2,
    Studio = 3
};

struct ShortcutBinding {
    std::wstring commandId;
    std::wstring keyText;  // e.g. "Space", "Ctrl+O", "Shift+Left"
};

struct AppSettings {
    // Window & UI
    int width = 1200;
    int height = 760;
    bool sidebarVisible = true;
    int sidebarWidth = 276;
    ThemeMode theme = ThemeMode::NeoBrutal;
    bool darkMode = false;
    bool resumeLastPlayback = true;
    bool singleInstance = false;
    bool showTrayIcon = false;
    bool minimizeToTray = false;
    bool autoDiscoverSubtitles = true;
    bool optInCrashDumps = false;
    bool optInUpdateCheck = false;
    LogLevel logLevel = LogLevel::Info;

    // Audio
    int volume = 80;
    bool volumeBoost = false;
    bool muted = false;
    double audioDelaySeconds = 0.0;
    double audioBalance = 0.0;
    bool equalizerEnabled = false;
    std::array<double, 10> equalizerBands{};
    std::wstring audioDevice = L"auto";
    std::wstring audioChannelLayout = L"auto";
    std::wstring audioPassthrough;
    std::wstring replayGain = L"no";

    // Subtitles
    double subtitleDelaySeconds = 0.0;
    SubtitleStyle subtitleStyle{};

    // Video
    VideoAdjustments video{};
    std::vector<std::wstring> activeShaders;
    std::wstring activeProfile = L"Default";

    // Network & Tools
    int networkCacheMs = 3000;
    int networkTimeoutSec = 15;
    std::wstring proxyUrl;
    std::wstring userAgent;
    std::wstring ytdlpPath;
    std::wstring ytdlpCookiesBrowser;
    std::wstring ytdlpCookiesFile;
    std::wstring screenshotDir;

    // Shortcuts
    std::vector<ShortcutBinding> customShortcuts;
};

using WindowSettings = AppSettings;

class SettingsStore {
public:
    explicit SettingsStore(const std::filesystem::path& customIniPath = {});
    AppSettings load() const;
    bool save(const AppSettings& settings) const;
    std::filesystem::path filePath() const { return path_; }

    static bool exportToFile(const AppSettings& settings, const std::filesystem::path& dst);
    static bool importFromFile(const std::filesystem::path& src, AppSettings& outSettings);

private:
    std::filesystem::path path_;
};

}  // namespace aurora
