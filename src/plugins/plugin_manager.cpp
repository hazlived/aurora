#include "plugin_manager.h"
#include "../streaming/ytdlp_resolver.h"
#include "../utilities/logger.h"
#include "../utilities/string_utils.h"

#include <windows.h>
#include <chrono>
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
    wchar_t appData[MAX_PATH]{};
    const DWORD len = GetEnvironmentVariableW(L"APPDATA", appData, MAX_PATH);
    const std::filesystem::path base = (len > 0 && len < MAX_PATH)
        ? (std::filesystem::path(appData) / L"AuroraPlayer")
        : std::filesystem::current_path();
    pluginsRoot_ = pluginsRoot.empty() ? (base / L"plugins") : pluginsRoot;
    trustIniPath_ = trustIniPath.empty() ? (base / L"plugins_trust.ini") : trustIniPath;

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

    for (const auto& entry : std::filesystem::directory_iterator(pluginsRoot_, ec)) {
        if (!entry.is_directory(ec)) continue;
        const auto manifestPath = entry.path() / L"manifest.json";
        if (!std::filesystem::exists(manifestPath, ec)) continue;

        std::ifstream in(manifestPath, std::ios::binary);
        if (!in) continue;
        std::string json((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());

        PluginManifest m;
        m.id = entry.path().filename().wstring();
        m.name = fromUtf8(jsonField(json, "name"));
        if (m.name.empty()) m.name = m.id;
        m.version = fromUtf8(jsonField(json, "version"));
        m.apiVersion = fromUtf8(jsonField(json, "api_version"));
        m.entryExecutable = fromUtf8(jsonField(json, "entry"));
        m.permissions = fromUtf8(jsonField(json, "permissions"));
        m.directory = entry.path();

        const std::wstring trustPath = trustIniPath_.wstring();
        m.trusted = GetPrivateProfileIntW(m.id.c_str(), L"Trusted", 0, trustPath.c_str()) != 0;
        m.enabled = m.trusted && (GetPrivateProfileIntW(m.id.c_str(), L"Enabled", 0, trustPath.c_str()) != 0);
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
    const std::wstring p = trustIniPath_.wstring();
    if (userConfirmedTrust) WritePrivateProfileStringW(pluginId.c_str(), L"Trusted", L"1", p.c_str());
    WritePrivateProfileStringW(pluginId.c_str(), L"Enabled", enabled ? L"1" : L"0", p.c_str());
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

    const auto entryPath = (plugin.directory / plugin.entryExecutable).lexically_normal();
    std::error_code ec;
    if (plugin.entryExecutable.empty() || !std::filesystem::exists(entryPath, ec)) {
        return Result<std::wstring>::failure(makeError(MediaErrorCode::FileNotFound, L"Plugin entrypoint not found."));
    }

    std::wstring cmdLine = YtdlpResolver::quoteWin32Arg(entryPath.wstring()) + L" " +
                           YtdlpResolver::quoteWin32Arg(eventName) + L" " +
                           YtdlpResolver::quoteWin32Arg(payload);

    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE outRead = nullptr, outWrite = nullptr;
    if (!CreatePipe(&outRead, &outWrite, &sa, 0)) {
        return Result<std::wstring>::failure(makeError(MediaErrorCode::Unknown, L"Failed to create plugin pipe."));
    }
    SetHandleInformation(outRead, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{sizeof(si)};
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.hStdOutput = outWrite;
    si.hStdError = outWrite;
    si.wShowWindow = SW_HIDE;

    PROCESS_INFORMATION pi{};
    const BOOL ok = CreateProcessW(entryPath.c_str(), cmdLine.data(), nullptr, nullptr, TRUE,
                                   CREATE_NO_WINDOW, nullptr, plugin.directory.c_str(), &si, &pi);
    CloseHandle(outWrite);
    if (!ok) {
        CloseHandle(outRead);
        return Result<std::wstring>::failure(makeError(MediaErrorCode::Unknown, L"Failed to start plugin process."));
    }

    const DWORD wait = WaitForSingleObject(pi.hProcess, 5000);
    if (wait == WAIT_TIMEOUT) {
        TerminateProcess(pi.hProcess, 1);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
        CloseHandle(outRead);
        return Result<std::wstring>::failure(makeError(MediaErrorCode::Timeout, L"Plugin execution timed out (5s limit)."));
    }

    std::string out;
    char buf[1024];
    DWORD rd = 0;
    DWORD avail = 0;
    while (PeekNamedPipe(outRead, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
        if (!ReadFile(outRead, buf, sizeof(buf), &rd, nullptr) || rd == 0) break;
        out.append(buf, rd);
        if (out.size() > 65536) break;
    }

    DWORD exitCode = 1;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    CloseHandle(outRead);

    if (exitCode != 0) {
        Logger::warn(L"Plugin '" + plugin.id + L"' exited with error " + std::to_wstring(exitCode));
        return Result<std::wstring>::failure(makeError(MediaErrorCode::Unknown, L"Plugin failed safely.", fromUtf8(out)));
    }
    return Result<std::wstring>::success(fromUtf8(out));
}

}  // namespace aurora
