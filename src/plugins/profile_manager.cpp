#include "profile_manager.h"
#include "../platform/platform.h"
#include "../utilities/ini_file.h"
#include "../utilities/string_utils.h"

#include <algorithm>

namespace aurora {
namespace {

std::vector<PlaybackProfile> builtInProfiles() {
    std::vector<PlaybackProfile> list;

    PlaybackProfile def;
    def.name = L"Default";
    def.description = L"Balanced hardware decoding, spline36 scaling, and neutral audio.";
    def.builtIn = true;
    list.push_back(def);

    PlaybackProfile cinema;
    cinema.name = L"Cinema";
    cinema.description = L"High-quality ewa_lanczos scaling, bt.2390 tone mapping, and Cinema EQ.";
    cinema.builtIn = true;
    cinema.video.scaleAlgorithm = L"ewa_lanczos";
    cinema.video.toneMapping = L"bt.2390";
    cinema.video.saturation = 4;
    cinema.equalizerEnabled = true;
    cinema.equalizerBands = {4, 3, 1, 0, -1, 0, 2, 3, 4, 3};
    list.push_back(cinema);

    PlaybackProfile lowLat;
    lowLat.name = L"Low-Latency Stream";
    lowLat.description = L"Fast bilinear scaling and reduced 750ms network cache for live streams.";
    lowLat.builtIn = true;
    lowLat.video.scaleAlgorithm = L"bilinear";
    lowLat.networkCacheMs = 750;
    list.push_back(lowLat);

    PlaybackProfile audioFocus;
    audioFocus.name = L"Audio Vocal Focus";
    audioFocus.description = L"Vocal clarity EQ curve for speech, podcasts, and dialogue.";
    audioFocus.builtIn = true;
    audioFocus.equalizerEnabled = true;
    audioFocus.equalizerBands = {-2, -1, 0, 2, 4, 5, 4, 2, 0, -1};
    list.push_back(audioFocus);

    return list;
}

PlaybackProfile profileFromIni(const ini::Document& doc, const std::wstring& name, const std::wstring& scale) {
    PlaybackProfile prof;
    prof.name = name;
    prof.description = ini::getString(doc, name, L"Description", L"Custom profile");
    prof.video.scaleAlgorithm = scale;
    prof.video.hwdecMode = ini::getString(doc, name, L"Hwdec", L"auto-safe");
    prof.video.toneMapping = ini::getString(doc, name, L"ToneMapping", L"auto");
    prof.video.brightness = ini::getInt(doc, name, L"Brightness", 0);
    prof.video.contrast = ini::getInt(doc, name, L"Contrast", 0);
    prof.video.saturation = ini::getInt(doc, name, L"Saturation", 0);
    prof.equalizerEnabled = ini::getInt(doc, name, L"EqEnabled", 0) != 0;
    prof.networkCacheMs = std::clamp<int>(ini::getInt(doc, name, L"CacheMs", 3000), 500, 60000);
    return prof;
}

}  // namespace

ProfileManager::ProfileManager(const std::filesystem::path& profilesIniPath) {
    iniPath_ = profilesIniPath.empty() ? (platform::configDir() / L"profiles.ini") : profilesIniPath;
    if (!iniPath_.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(iniPath_.parent_path(), ec);
    }
}

std::vector<PlaybackProfile> ProfileManager::listProfiles() const {
    auto list = builtInProfiles();
    if (iniPath_.empty()) return list;
    std::error_code ec;
    if (!std::filesystem::exists(iniPath_, ec)) return list;

    const ini::Document doc = ini::parseFile(iniPath_);
    for (const auto& [name, kv] : doc) {
        const auto it = kv.find(L"Scale");
        if (it == kv.end() || it->second.empty()) continue;
        PlaybackProfile prof = profileFromIni(doc, name, it->second);
        auto existing = std::find_if(list.begin(), list.end(), [&](const PlaybackProfile& p) { return p.name == name; });
        if (existing != list.end()) *existing = std::move(prof);
        else list.push_back(std::move(prof));
    }
    return list;
}

Result<PlaybackProfile> ProfileManager::getProfile(const std::wstring& name) const {
    const auto builtIns = builtInProfiles();
    for (const auto& p : builtIns) {
        if (p.name == name) return Result<PlaybackProfile>::success(p);
    }
    if (iniPath_.empty()) {
        return Result<PlaybackProfile>::failure(makeError(MediaErrorCode::FileNotFound, L"Profile not found."));
    }
    const ini::Document doc = ini::parseFile(iniPath_);
    const std::wstring check = ini::getString(doc, name, L"Scale");
    if (check.empty()) {
        return Result<PlaybackProfile>::failure(makeError(MediaErrorCode::FileNotFound, L"Profile not found: " + name));
    }
    return Result<PlaybackProfile>::success(profileFromIni(doc, name, check));
}

VoidResult ProfileManager::saveCustomProfile(const PlaybackProfile& profile) {
    if (iniPath_.empty() || profile.name.empty()) {
        return VoidResult::failure(makeError(MediaErrorCode::InvalidSource, L"Profile name is required."));
    }
    ini::Document doc = ini::parseFile(iniPath_);
    const std::wstring& sec = profile.name;
    ini::setString(doc, sec, L"Description", profile.description);
    ini::setString(doc, sec, L"Scale", profile.video.scaleAlgorithm);
    ini::setString(doc, sec, L"Hwdec", profile.video.hwdecMode);
    ini::setString(doc, sec, L"ToneMapping", profile.video.toneMapping);
    ini::setString(doc, sec, L"Brightness", std::to_wstring(profile.video.brightness));
    ini::setString(doc, sec, L"Contrast", std::to_wstring(profile.video.contrast));
    ini::setString(doc, sec, L"Saturation", std::to_wstring(profile.video.saturation));
    ini::setString(doc, sec, L"EqEnabled", profile.equalizerEnabled ? L"1" : L"0");
    ini::setString(doc, sec, L"CacheMs", std::to_wstring(profile.networkCacheMs));
    ini::writeFile(iniPath_, doc);
    return VoidResult::success();
}

VoidResult ProfileManager::deleteCustomProfile(const std::wstring& name) {
    if (iniPath_.empty()) return VoidResult::success();
    ini::Document doc = ini::parseFile(iniPath_);
    ini::removeSection(doc, name);
    ini::writeFile(iniPath_, doc);
    return VoidResult::success();
}

void ProfileManager::applyProfileToSettings(const PlaybackProfile& profile, AppSettings& settings) const {
    settings.activeProfile = profile.name;
    settings.video.scaleAlgorithm = profile.video.scaleAlgorithm;
    settings.video.hwdecMode = profile.video.hwdecMode;
    settings.video.toneMapping = profile.video.toneMapping;
    settings.video.brightness = profile.video.brightness;
    settings.video.contrast = profile.video.contrast;
    settings.video.saturation = profile.video.saturation;
    settings.equalizerEnabled = profile.equalizerEnabled;
    settings.equalizerBands = profile.equalizerBands;
    settings.networkCacheMs = profile.networkCacheMs;
}

VoidResult ProfileManager::exportProfile(const PlaybackProfile& profile, const std::filesystem::path& dst) {
    ProfileManager tmp(dst);
    return tmp.saveCustomProfile(profile);
}

Result<PlaybackProfile> ProfileManager::importProfile(const std::filesystem::path& src) {
    std::error_code ec;
    if (!std::filesystem::exists(src, ec)) {
        return Result<PlaybackProfile>::failure(makeError(MediaErrorCode::FileNotFound, L"Profile file not found."));
    }
    ProfileManager tmp(src);
    const auto list = tmp.listProfiles();
    for (const auto& p : list) {
        if (!p.builtIn) return Result<PlaybackProfile>::success(p);
    }
    return Result<PlaybackProfile>::failure(makeError(MediaErrorCode::UnsupportedFormat, L"No custom profile found in file."));
}

}  // namespace aurora
