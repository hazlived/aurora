#pragma once

#include "../settings/settings_store.h"
#include "../utilities/error.h"
#include <filesystem>
#include <string>
#include <vector>

namespace aurora {

struct PlaybackProfile {
    std::wstring name;
    std::wstring description;
    bool builtIn = false;
    VideoAdjustments video;
    bool equalizerEnabled = false;
    std::array<double, 10> equalizerBands{};
    int networkCacheMs = 3000;
};

class ProfileManager {
public:
    explicit ProfileManager(const std::filesystem::path& profilesIniPath = {});

    std::vector<PlaybackProfile> listProfiles() const;
    Result<PlaybackProfile> getProfile(const std::wstring& name) const;
    VoidResult saveCustomProfile(const PlaybackProfile& profile);
    VoidResult deleteCustomProfile(const std::wstring& name);
    void applyProfileToSettings(const PlaybackProfile& profile, AppSettings& settings) const;

    static VoidResult exportProfile(const PlaybackProfile& profile, const std::filesystem::path& dst);
    static Result<PlaybackProfile> importProfile(const std::filesystem::path& src);

private:
    std::filesystem::path iniPath_;
};

}  // namespace aurora
