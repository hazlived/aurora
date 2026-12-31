#include "windows_integration.h"
#include "../utilities/logger.h"
#include "../utilities/string_utils.h"

#include <dbghelp.h>
#include <shlobj.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cwctype>
#include <filesystem>
#include <sstream>
#include <unordered_map>

namespace aurora {
namespace {

constexpr wchar_t ProgIdName[] = L"AuroraPlayer.Media";
constexpr wchar_t MainWindowClassName[] = L"AuroraPlayerMainWindow";
constexpr std::array<const wchar_t*, 18> AssociatedExtensions = {
    L".mp4", L".mkv", L".webm", L".avi", L".mov", L".wmv",
    L".flv", L".ts", L".mp3", L".flac", L".aac", L".ogg",
    L".opus", L".wav", L".m4a", L".m3u", L".m3u8", L".pls"
};

std::wstring currentExePath() {
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    return path;
}

bool regSetString(HKEY root, const std::wstring& subKey, const std::wstring& valueName, const std::wstring& value) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(root, subKey.c_str(), 0, nullptr, 0, KEY_WRITE, nullptr, &key, nullptr) != ERROR_SUCCESS) {
        return false;
    }
    const DWORD bytes = static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t));
    const LSTATUS st = RegSetValueExW(key, valueName.empty() ? nullptr : valueName.c_str(), 0, REG_SZ,
                                      reinterpret_cast<const BYTE*>(value.c_str()), bytes);
    RegCloseKey(key);
    return st == ERROR_SUCCESS;
}

bool g_crashDumpsEnabled = false;

LONG WINAPI auroraUnhandledExceptionFilter(EXCEPTION_POINTERS* info) {
    if (!g_crashDumpsEnabled) return EXCEPTION_CONTINUE_SEARCH;

    wchar_t appData[MAX_PATH]{};
    const DWORD len = GetEnvironmentVariableW(L"APPDATA", appData, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) return EXCEPTION_CONTINUE_SEARCH;

    const auto crashDir = std::filesystem::path(appData) / L"AuroraPlayer" / L"crashes";
    std::error_code ec;
    std::filesystem::create_directories(crashDir, ec);

    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t fileName[64]{};
    std::swprintf(fileName, std::size(fileName), L"aurora-%04u%02u%02u-%02u%02u%02u.dmp",
                  st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    const auto dmpPath = crashDir / fileName;

    HMODULE dbgHelp = LoadLibraryW(L"dbghelp.dll");
    if (dbgHelp) {
        using WriteDumpFn = BOOL(WINAPI*)(HANDLE, DWORD, HANDLE, MINIDUMP_TYPE,
                                          PMINIDUMP_EXCEPTION_INFORMATION, PMINIDUMP_USER_STREAM_INFORMATION, PMINIDUMP_CALLBACK_INFORMATION);
        auto writeDump = reinterpret_cast<WriteDumpFn>(GetProcAddress(dbgHelp, "MiniDumpWriteDump"));
        if (writeDump) {
            HANDLE hFile = CreateFileW(dmpPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (hFile != INVALID_HANDLE_VALUE) {
                MINIDUMP_EXCEPTION_INFORMATION mei{};
                mei.ThreadId = GetCurrentThreadId();
                mei.ExceptionPointers = info;
                mei.ClientPointers = FALSE;
                writeDump(GetCurrentProcess(), GetCurrentProcessId(), hFile, MiniDumpNormal, info ? &mei : nullptr, nullptr, nullptr);
                CloseHandle(hFile);
            }
        }
        FreeLibrary(dbgHelp);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

WORD commandIdFromName(const std::wstring& name) {
    // Explicit IDs match enum PlayerCommand in src/app/main_window.h (3001..3056)
    static const std::unordered_map<std::wstring, WORD> map = {
        {L"CommandTogglePlayback", 3001},
        {L"CommandStop", 3002},
        {L"CommandSeekBack", 3003},
        {L"CommandSeekForward", 3004},
        {L"CommandSeekBackLong", 3005},
        {L"CommandSeekForwardLong", 3006},
        {L"CommandVolumeUp", 3007},
        {L"CommandVolumeDown", 3008},
        {L"CommandMute", 3009},
        {L"CommandFullscreen", 3010},
        {L"CommandOpen", 3011},
        {L"CommandMediaInfo", 3012},
        {L"CommandExitFullscreen", 3013},
        {L"CommandSpeedDown", 3014},
        {L"CommandSpeedUp", 3015},
        {L"CommandFrameStepForward", 3016},
        {L"CommandFrameStepBackward", 3017},
        {L"CommandNextItem", 3018},
        {L"CommandPrevItem", 3019},
        {L"CommandCycleRepeat", 3020},
        {L"CommandToggleShuffle", 3021},
        {L"CommandAbRepeat", 3022},
        {L"CommandNextChapter", 3023},
        {L"CommandPrevChapter", 3024},
        {L"CommandScreenshot", 3025},
        {L"CommandStatsOverlay", 3026},
        {L"CommandStatsDialog", 3027},
        {L"CommandToggleTheme", 3028},
        {L"CommandAudioDialog", 3029},
        {L"CommandAudioEqualizer", 3030},
        {L"CommandAudioDelayPlus", 3031},
        {L"CommandAudioDelayMinus", 3032},
        {L"CommandSubtitleDialog", 3033},
        {L"CommandLoadExternalSub", 3034},
        {L"CommandDisableSubtitles", 3035},
        {L"CommandSubDelayPlus", 3036},
        {L"CommandSubDelayMinus", 3037},
        {L"CommandVideoDialog", 3038},
        {L"CommandToggleDeinterlace", 3039},
        {L"CommandRotate90", 3040},
        {L"CommandToggleHwdec", 3041},
        {L"CommandOpenUrl", 3042},
        {L"CommandBookmarks", 3043},
        {L"CommandUtilities", 3044},
        {L"CommandPalette", 3045},
        {L"CommandProfilesPlugins", 3046},
        {L"CommandPropertyInspector", 3047},
        {L"CommandDiagnosticsLogs", 3048},
        {L"CommandPreferences", 3049},
        {L"CommandCheckUpdates", 3050},
        {L"CommandTogglePip", 3051},
        {L"CommandToggleTheater", 3052},
        {L"CommandToggleDrawer", 3053},
        {L"CommandToggleSubtitles", 3054},
        {L"CommandSpeedDialog", 3055},
        {L"CommandCycleAspectRatio", 3056}
    };
    const auto it = map.find(name);
    return it != map.end() ? it->second : 0;
}

}  // namespace

bool WindowsIntegration::tryHandoffToExistingInstance(const std::vector<std::wstring>& sources) {
    HWND existing = FindWindowW(MainWindowClassName, nullptr);
    if (!existing) return false;

    std::wstring joined;
    for (size_t i = 0; i < sources.size(); ++i) {
        if (i > 0) joined.push_back(L'\n');
        joined += sources[i];
    }

    COPYDATASTRUCT cds{};
    cds.dwData = AuroraCopyDataSourcesTag;
    cds.cbData = static_cast<DWORD>((joined.size() + 1) * sizeof(wchar_t));
    cds.lpData = const_cast<wchar_t*>(joined.c_str());

    SendMessageTimeoutW(existing, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&cds), SMTO_ABORTIFHUNG, 2000, nullptr);
    ShowWindow(existing, SW_RESTORE);
    SetForegroundWindow(existing);
    return true;
}

std::vector<std::wstring> WindowsIntegration::parseHandoffCopyData(const COPYDATASTRUCT* cds) {
    std::vector<std::wstring> out;
    if (!cds || cds->dwData != AuroraCopyDataSourcesTag || !cds->lpData || cds->cbData < sizeof(wchar_t)) return out;
    const size_t charCount = cds->cbData / sizeof(wchar_t);
    std::wstring text(static_cast<const wchar_t*>(cds->lpData), charCount);
    while (!text.empty() && text.back() == L'\0') text.pop_back();
    std::wstringstream ss(text);
    std::wstring line;
    while (std::getline(ss, line)) {
        line = trim(line);
        if (!line.empty()) out.push_back(line);
    }
    return out;
}

VoidResult WindowsIntegration::registerFileAssociations() {
    const std::wstring exe = currentExePath();
    if (exe.empty()) {
        return VoidResult::failure(makeError(MediaErrorCode::Unknown, L"Could not resolve executable path."));
    }

    const std::wstring baseProg = std::wstring(L"Software\\Classes\\") + ProgIdName;
    bool ok = regSetString(HKEY_CURRENT_USER, baseProg, L"", L"Aurora Player Media File");
    ok = ok && regSetString(HKEY_CURRENT_USER, baseProg + L"\\DefaultIcon", L"", L"\"" + exe + L"\",0");
    ok = ok && regSetString(HKEY_CURRENT_USER, baseProg + L"\\shell\\open\\command", L"", L"\"" + exe + L"\" \"%1\"");

    const std::wstring appKey = L"Software\\Classes\\Applications\\AuroraPlayer.exe";
    ok = ok && regSetString(HKEY_CURRENT_USER, appKey + L"\\shell\\open\\command", L"", L"\"" + exe + L"\" \"%1\"");

    for (const wchar_t* ext : AssociatedExtensions) {
        const std::wstring extKey = std::wstring(L"Software\\Classes\\") + ext + L"\\OpenWithProgids";
        ok = ok && regSetString(HKEY_CURRENT_USER, extKey, ProgIdName, L"");
        ok = ok && regSetString(HKEY_CURRENT_USER, appKey + L"\\SupportedTypes", ext, L"");
    }

    if (!ok) {
        return VoidResult::failure(makeError(MediaErrorCode::AccessDenied, L"Could not write user file association keys."));
    }
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    Logger::info(L"Registered per-user Open With file associations.");
    return VoidResult::success();
}

VoidResult WindowsIntegration::unregisterFileAssociations() {
    RegDeleteTreeW(HKEY_CURRENT_USER, (std::wstring(L"Software\\Classes\\") + ProgIdName).c_str());
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Classes\\Applications\\AuroraPlayer.exe");
    for (const wchar_t* ext : AssociatedExtensions) {
        HKEY key = nullptr;
        const std::wstring extKey = std::wstring(L"Software\\Classes\\") + ext + L"\\OpenWithProgids";
        if (RegOpenKeyExW(HKEY_CURRENT_USER, extKey.c_str(), 0, KEY_SET_VALUE, &key) == ERROR_SUCCESS) {
            RegDeleteValueW(key, ProgIdName);
            RegCloseKey(key);
        }
    }
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    Logger::info(L"Removed per-user Open With file associations.");
    return VoidResult::success();
}

bool WindowsIntegration::areFileAssociationsRegistered() {
    HKEY key = nullptr;
    const std::wstring baseProg = std::wstring(L"Software\\Classes\\") + ProgIdName + L"\\shell\\open\\command";
    if (RegOpenKeyExW(HKEY_CURRENT_USER, baseProg.c_str(), 0, KEY_READ, &key) == ERROR_SUCCESS) {
        RegCloseKey(key);
        return true;
    }
    return false;
}

namespace {

ITaskbarList3* cachedTaskbarList() {
    static Microsoft::WRL::ComPtr<ITaskbarList3> tb;
    static bool attempted = false;
    if (!attempted) {
        attempted = true;
        if (SUCCEEDED(CoCreateInstance(CLSID_TaskbarList, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&tb))) && tb) {
            if (FAILED(tb->HrInit())) tb.Reset();
        }
    }
    return tb.Get();
}

}  // namespace

void WindowsIntegration::setTaskbarProgress(HWND hwnd, ULONGLONG completed, ULONGLONG total, bool paused, bool error) {
    if (!hwnd) return;
    ITaskbarList3* tb = cachedTaskbarList();
    if (!tb) return;
    if (error) {
        tb->SetProgressState(hwnd, TBPF_ERROR);
        tb->SetProgressValue(hwnd, 1, 1);
    } else if (total > 0) {
        tb->SetProgressState(hwnd, paused ? TBPF_PAUSED : TBPF_NORMAL);
        tb->SetProgressValue(hwnd, completed, total);
    } else {
        tb->SetProgressState(hwnd, TBPF_NOPROGRESS);
    }
}

void WindowsIntegration::clearTaskbarProgress(HWND hwnd) {
    if (!hwnd) return;
    ITaskbarList3* tb = cachedTaskbarList();
    if (tb) tb->SetProgressState(hwnd, TBPF_NOPROGRESS);
}

void WindowsIntegration::setCrashDumpsEnabled(bool enabled) {
    g_crashDumpsEnabled = enabled;
    SetUnhandledExceptionFilter(enabled ? auroraUnhandledExceptionFilter : nullptr);
}

std::vector<ShortcutBinding> WindowsIntegration::defaultShortcutBindings() {
    return {
        {L"CommandTogglePlayback", L"Space"},
        {L"CommandStop", L"S"},
        {L"CommandSeekBack", L"Left"},
        {L"CommandSeekForward", L"Right"},
        {L"CommandSeekBackLong", L"Shift+Left"},
        {L"CommandSeekForwardLong", L"Shift+Right"},
        {L"CommandVolumeUp", L"Up"},
        {L"CommandVolumeDown", L"Down"},
        {L"CommandMute", L"M"},
        {L"CommandFullscreen", L"F11"},
        {L"CommandFullscreenAlt", L"F"},
        {L"CommandExitFullscreen", L"Esc"},
        {L"CommandTogglePip", L"P"},
        {L"CommandToggleTheater", L"T"},
        {L"CommandToggleDrawer", L"H"},
        {L"CommandToggleSubtitles", L"C"},
        {L"CommandCycleAspectRatio", L"A"},
        {L"CommandSpeedDown", L"["},
        {L"CommandSpeedUp", L"]"},
        {L"CommandFrameStepForward", L"."},
        {L"CommandFrameStepBackward", L","},
        {L"CommandNextItem", L"PgDn"},
        {L"CommandPrevItem", L"PgUp"},
        {L"CommandNextChapter", L"Shift+PgDn"},
        {L"CommandPrevChapter", L"Shift+PgUp"},
        {L"CommandCycleRepeat", L"R"},
        {L"CommandToggleShuffle", L"Ctrl+H"},
        {L"CommandAbRepeat", L"L"},
        {L"CommandScreenshot", L"F12"},
        {L"CommandStatsOverlay", L"I"},
        {L"CommandStatsDialog", L"Shift+I"},
        {L"CommandOpen", L"Ctrl+O"},
        {L"CommandOpenUrl", L"Ctrl+U"},
        {L"CommandBookmarks", L"Ctrl+B"},
        {L"CommandPalette", L"Ctrl+P"},
        {L"CommandMediaInfo", L"Ctrl+I"}
    };
}

bool WindowsIntegration::parseShortcutString(const std::wstring& keyText, ACCEL& outAccel, WORD commandId) {
    if (keyText.empty() || commandId == 0) return false;
    BYTE flags = FVIRTKEY;
    std::wstring remainder = trim(keyText);

    auto stripMod = [&](const std::wstring& prefix, BYTE flag) {
        const std::wstring low = toLower(remainder);
        if (low.rfind(prefix, 0) == 0) {
            flags = static_cast<BYTE>(flags | flag);
            remainder = trim(remainder.substr(prefix.size()));
            return true;
        }
        return false;
    };

    for (int i = 0; i < 3; ++i) {
        if (!stripMod(L"ctrl+", FCONTROL) && !stripMod(L"shift+", FSHIFT) && !stripMod(L"alt+", FALT)) break;
    }

    const std::wstring low = toLower(remainder);
    WORD vk = 0;
    if (low == L"space") vk = VK_SPACE;
    else if (low == L"left") vk = VK_LEFT;
    else if (low == L"right") vk = VK_RIGHT;
    else if (low == L"up") vk = VK_UP;
    else if (low == L"down") vk = VK_DOWN;
    else if (low == L"esc" || low == L"escape") vk = VK_ESCAPE;
    else if (low == L"pgup" || low == L"pageup") vk = VK_PRIOR;
    else if (low == L"pgdn" || low == L"pagedown") vk = VK_NEXT;
    else if (low == L"enter" || low == L"return") vk = VK_RETURN;
    else if (low.size() >= 2 && low[0] == L'f') {
        try {
            const int fn = std::stoi(low.substr(1));
            if (fn >= 1 && fn <= 24) vk = static_cast<WORD>(VK_F1 + fn - 1);
        } catch (...) {}
    } else if (remainder.size() == 1) {
        const wchar_t ch = remainder[0];
        if ((ch >= L'A' && ch <= L'Z') || (ch >= L'a' && ch <= L'z') || (ch >= L'0' && ch <= L'9')) {
            vk = static_cast<WORD>(std::towupper(ch));
        } else if (ch == L'[') {
            vk = VK_OEM_4;
        } else if (ch == L']') {
            vk = VK_OEM_6;
        } else {
            // Character accelerator (like '.', ',')
            flags = static_cast<BYTE>(flags & ~FVIRTKEY);
            vk = static_cast<WORD>(ch);
        }
    }

    if (vk == 0) return false;
    outAccel.fVirt = flags;
    outAccel.key = vk;
    outAccel.cmd = commandId;
    return true;
}

HACCEL WindowsIntegration::buildAcceleratorTable(const std::vector<ShortcutBinding>& customBindings) {
    auto bindings = defaultShortcutBindings();
    for (const auto& custom : customBindings) {
        auto it = std::find_if(bindings.begin(), bindings.end(), [&](const ShortcutBinding& b) {
            return b.commandId == custom.commandId;
        });
        if (it != bindings.end()) it->keyText = custom.keyText;
        else bindings.push_back(custom);
    }

    std::vector<ACCEL> accels;
    accels.reserve(bindings.size() + 1);
    for (const auto& b : bindings) {
        ACCEL a{};
        WORD cmd = commandIdFromName(b.commandId);
        if (b.commandId == L"CommandFullscreenAlt") cmd = 3010;  // maps 'F' to CommandFullscreen
        if (parseShortcutString(b.keyText, a, cmd)) {
            accels.push_back(a);
        }
    }
    if (accels.empty()) return nullptr;
    return CreateAcceleratorTableW(accels.data(), static_cast<int>(accels.size()));
}

}  // namespace aurora
