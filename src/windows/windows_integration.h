#pragma once

#include "../settings/settings_store.h"
#include "../utilities/error.h"
#include <windows.h>
#include <string>
#include <vector>

namespace aurora {

constexpr ULONG_PTR AuroraCopyDataSourcesTag = 0x41555231;  // 'AUR1'

class WindowsIntegration {
public:
    // Single-instance handoff
    static bool tryHandoffToExistingInstance(const std::vector<std::wstring>& sources);
    static std::vector<std::wstring> parseHandoffCopyData(const COPYDATASTRUCT* cds);

    // Per-user file associations (HKCU\Software\Classes - no admin required)
    static VoidResult registerFileAssociations();
    static VoidResult unregisterFileAssociations();
    static bool areFileAssociationsRegistered();

    // Taskbar progress (ITaskbarList3)
    static void setTaskbarProgress(HWND hwnd, ULONGLONG completed, ULONGLONG total, bool paused, bool error);
    static void clearTaskbarProgress(HWND hwnd);

    // Crash minidump (opt-in only)
    static void setCrashDumpsEnabled(bool enabled);

    // Custom accelerator table builder from ShortcutBinding
    static bool parseShortcutString(const std::wstring& keyText, ACCEL& outAccel, WORD commandId);
    static HACCEL buildAcceleratorTable(const std::vector<ShortcutBinding>& customBindings);
    static std::vector<ShortcutBinding> defaultShortcutBindings();
};

}  // namespace aurora
