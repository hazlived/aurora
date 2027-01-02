#include "plugin_manager.h"
#include "../platform/platform.h"
#include "../utilities/ini_file.h"
#include "../utilities/logger.h"
#include "../utilities/string_utils.h"

#include <fstream>

namespace aurora {
namespace {

std::string jsonField(const std::string& json, const std::string& key) {
    const std::string pat = "\"" + key + "\"";
    const size_t pos = json.find(pat);
    if (pos == std::string::npos) return {};
    const size_t colon = json.find(':', pos + pat.size());
    if (colon == std::string::npos) return {};
    const size_t q1 = json.find('"', colon + 1);
    if (q1 == std::string::npos) return {};
    const size_t q2 = json.find('"', q1 + 1);
    if (q2 == std::string::npos) return {};
    return json.substr(q1 + 1, q2 - q1 - 1);
}

}  // namespace

PluginManager::PluginManager(const std::filesystem::path& pluginsRoot, const std::filesystem::path& trustIniPath) {
    const std::filesystem::path base = platform::configDir();
    pluginsRoot_ = pluginsRoot.empty() ? (base / "plugins") : pluginsRoot;
    trustIniPath_ = trustIniPath.empty() ? (base / "plugins_trust.ini") : trustIniPath;

    std::error_code ec;
    std::filesystem::create_directories(pluginsRoot_, ec);
    std::filesystem::create_directories(trustIniPath_.parent_path(), ec);
}

std::vector<PluginManifest> PluginManager::discoverPlugins() const {
    std::vector<PluginManifest> list;
    std::error_code ec;
    if (!std::filesystem::exists(pluginsRoot_, ec) || !std::filesystem::is_directory(pluginsRoot_, ec)) {
        return list;
    }

    const ini::Document trustDoc = ini::parseFile(trustIniPath_);
    for (const auto& entry : std::filesystem::directory_iterator(pluginsRoot_, ec)) {
        if (!entry.is_directory(ec)) continue;
        const auto manifestPath = entry.path() / "manifest.json";
        if (!std::filesystem::exists(manifestPath, ec)) continue;

        std::ifstream in(manifestPath, std::ios::binary);
        if (!in) continue;
        std::string json((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());

        PluginManifest m;
        m.id = pathToWide(entry.path().filename());
        m.name = fromUtf8(jsonField(json, "name"));
        if (m.name.empty()) m.name = m.id;
        m.version = fromUtf8(jsonField(json, "version"));
        m.apiVersion = fromUtf8(jsonField(json, "api_version"));
        m.entryExecutable = fromUtf8(jsonField(json, "entry"));
        m.permissions = fromUtf8(jsonField(json, "permissions"));
        m.directory = entry.path();

        m.trusted = ini::getInt(trustDoc, m.id, L"Trusted", 0) != 0;
        m.enabled = m.trusted && (ini::getInt(trustDoc, m.id, L"Enabled", 0) != 0);
        list.push_back(std::move(m));
    }
    return list;
}

VoidResult PluginManager::setPluginEnabled(const std::wstring& pluginId, bool enabled, bool userConfirmedTrust) {
    if (pluginId.empty()) return VoidResult::failure(makeError(MediaErrorCode::InvalidSource, L"Invalid plugin ID."));
    if (enabled && !userConfirmedTrust) {
        return VoidResult::failure(makeError(
            MediaErrorCode::AccessDenied,
            L"Enabling a plugin requires explicit user trust confirmation.",
            L"Untrusted plugins are disabled by default."));
    }
    ini::Document trustDoc = ini::parseFile(trustIniPath_);
    if (userConfirmedTrust) ini::setString(trustDoc, pluginId, L"Trusted", L"1");
    ini::setString(trustDoc, pluginId, L"Enabled", enabled ? L"1" : L"0");
    ini::writeFile(trustIniPath_, trustDoc);
    Logger::info(L"Plugin '" + pluginId + (enabled ? L"' enabled by user." : L"' disabled."));
    return VoidResult::success();
}

Result<std::wstring> PluginManager::executePlugin(const PluginManifest& plugin, const std::wstring& eventName, const std::wstring& payload) {
    if (!plugin.enabled || !plugin.trusted) {
        return Result<std::wstring>::failure(makeError(MediaErrorCode::AccessDenied, L"Plugin is disabled or untrusted."));
    }
    if (plugin.apiVersion != SupportedApiVersion) {
        return Result<std::wstring>::failure(makeError(
            MediaErrorCode::UnsupportedFormat,
            L"Incompatible plugin API version: " + plugin.apiVersion));
    }

    const auto entryPath = (plugin.directory / pathFromWide(plugin.entryExecutable)).lexically_normal();
    std::error_code ec;
    if (plugin.entryExecutable.empty() || !std::filesystem::exists(entryPath, ec)) {
        return Result<std::wstring>::failure(makeError(MediaErrorCode::FileNotFound, L"Plugin entrypoint not found."));
    }

    platform::ProcessOptions opts;
    opts.timeoutSeconds = 5;
    opts.maxStdoutBytes = 65536;
    opts.workingDirectory = plugin.directory;
    opts.mergeStderrToStdout = true;

    const platform::ProcessResult res = platform::runProcess(entryPath, {eventName, payload}, opts);
    if (!res.started) {
        return Result<std::wstring>::failure(makeError(MediaErrorCode::Unknown, L"Failed to start plugin process."));
    }
    if (res.timedOut) {
        return Result<std::wstring>::failure(makeError(MediaErrorCode::Timeout, L"Plugin execution timed out (5s limit)."));
    }
    if (res.exitCode != 0) {
        Logger::warn(L"Plugin '" + plugin.id + L"' exited with error " + std::to_wstring(res.exitCode));
        return Result<std::wstring>::failure(
            makeError(MediaErrorCode::Unknown, L"Plugin failed safely.", platform::decodeProcessOutput(res.stdoutData)));
    }
    return Result<std::wstring>::success(platform::decodeProcessOutput(res.stdoutData));
}

}  // namespace aurora
