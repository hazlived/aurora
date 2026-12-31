#pragma once

#include "../utilities/error.h"
#include <filesystem>
#include <string>
#include <vector>

namespace aurora {

struct PluginManifest {
    std::wstring id;
    std::wstring name;
    std::wstring version;
    std::wstring apiVersion;
    std::wstring entryExecutable;  // Relative to plugin folder
    std::wstring permissions;
    std::filesystem::path directory;
    bool enabled = false;
    bool trusted = false;
};

class PluginManager {
public:
    static constexpr const wchar_t* SupportedApiVersion = L"1.0";

    explicit PluginManager(const std::filesystem::path& pluginsRoot = {},
                           const std::filesystem::path& trustIniPath = {});

    std::vector<PluginManifest> discoverPlugins() const;
    VoidResult setPluginEnabled(const std::wstring& pluginId, bool enabled, bool userConfirmedTrust);
    Result<std::wstring> executePlugin(const PluginManifest& plugin, const std::wstring& eventName, const std::wstring& payload);

private:
    std::filesystem::path pluginsRoot_;
    std::filesystem::path trustIniPath_;
};

}  // namespace aurora
