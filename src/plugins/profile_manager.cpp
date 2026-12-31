#include "profile_manager.h"
#include "../utilities/string_utils.h"

#include <windows.h>
#include <algorithm>
#include <sstream>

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

std::wstring readIniStr(const wchar_t* sec, const wchar_t* key, const std::wstring& defVal, const std::wstring& p) {
    wchar_t buf[512]{};
    GetPrivateProfileStringW(sec, key, defVal.c_str(), buf, static_cast<DWORD>(std::size(buf)), p.c_str());
    return buf;
}

}  // namespace

ProfileManager::ProfileManager(const std::filesystem::path& profilesIniPath) {
    if (!profilesIniPath.empty()) {
        iniPath_ = profilesIniPath;
    } else {
        wchar_t appData[MAX_PATH]{};
        const DWORD len = GetEnvironmentVariableW(L"APPDATA", appData, MAX_PATH);
        if (len > 0 && len < MAX_PATH) {
            iniPath_ = std::filesystem::path(appData) / L"AuroraPlayer" / L"profiles.ini";
        }
    }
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

    wchar_t sections[8192]{};
    const DWORD read = GetPrivateProfileSectionNamesW(sections, static_cast<DWORD>(std::size(sections)), iniPath_.wstring().c_str());
    const wchar_t* cur = sections;
    while (cur < sections + read && *cur) {
        const std::wstring name(cur);
        const auto res = getProfile(name);
        if (res.succeeded()) {
            // Replace if same name, else append
            auto it = std::find_if(list.begin(), list.end(), [&](const PlaybackProfile& p) { return p.name == name; });
            if (it != list.end()) *it = res.value;
            else list.push_back(res.value);
        }
        cur += name.size() + 1;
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
    const std::wstring p = iniPath_.wstring();
    const std::wstring check = readIniStr(name.c_str(), L"Scale", L"", p);
    if (check.empty()) {
        return Result<PlaybackProfile>::failure(makeError(MediaErrorCode::FileNotFound, L"Profile not found: " + name));
    }

    PlaybackProfile prof;
    prof.name = name;
    prof.description = readIniStr(name.c_str(), L"Description", L"Custom profile", p);
    prof.video.scaleAlgorithm = check;
    prof.video.hwdecMode = readIniStr(name.c_str(), L"Hwdec", L"auto-safe", p);
    prof.video.toneMapping = readIniStr(name.c_str(), L"ToneMapping", L"auto", p);
    prof.video.brightness = GetPrivateProfileIntW(name.c_str(), L"Brightness", 0, p.c_str());
    prof.video.contrast = GetPrivateProfileIntW(name.c_str(), L"Contrast", 0, p.c_str());
    prof.video.saturation = GetPrivateProfileIntW(name.c_str(), L"Saturation", 0, p.c_str());
    prof.equalizerEnabled = GetPrivateProfileIntW(name.c_str(), L"EqEnabled", 0, p.c_str()) != 0;
    prof.networkCacheMs = std::clamp<int>(GetPrivateProfileIntW(name.c_str(), L"CacheMs", 3000, p.c_str()), 500, 60000);
    return Result<PlaybackProfile>::success(std::move(prof));
}

VoidResult ProfileManager::saveCustomProfile(const PlaybackProfile& profile) {
    if (iniPath_.empty() || profile.name.empty()) {
        return VoidResult::failure(makeError(MediaErrorCode::InvalidSource, L"Profile name is required."));
    }
    const std::wstring p = iniPath_.wstring();
    const wchar_t* sec = profile.name.c_str();
    WritePrivateProfileStringW(sec, L"Description", profile.description.c_str(), p.c_str());
    WritePrivateProfileStringW(sec, L"Scale", profile.video.scaleAlgorithm.c_str(), p.c_str());
    WritePrivateProfileStringW(sec, L"Hwdec", profile.video.hwdecMode.c_str(), p.c_str());
    WritePrivateProfileStringW(sec, L"ToneMapping", profile.video.toneMapping.c_str(), p.c_str());
    WritePrivateProfileStringW(sec, L"Brightness", std::to_wstring(profile.video.brightness).c_str(), p.c_str());
    WritePrivateProfileStringW(sec, L"Contrast", std::to_wstring(profile.video.contrast).c_str(), p.c_str());
    WritePrivateProfileStringW(sec, L"Saturation", std::to_wstring(profile.video.saturation).c_str(), p.c_str());
    WritePrivateProfileStringW(sec, L"EqEnabled", profile.equalizerEnabled ? L"1" : L"0", p.c_str());
    WritePrivateProfileStringW(sec, L"CacheMs", std::to_wstring(profile.networkCacheMs).c_str(), p.c_str());
    return VoidResult::success();
}

VoidResult ProfileManager::deleteCustomProfile(const std::wstring& name) {
    if (iniPath_.empty()) return VoidResult::success();
    WritePrivateProfileStringW(name.c_str(), nullptr, nullptr, iniPath_.wstring().c_str());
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
