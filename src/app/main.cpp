#include "main_window.h"
#include "../settings/settings_store.h"
#include "../utilities/logger.h"
#include "../windows/windows_integration.h"

#include <windows.h>
#include <objbase.h>
#include <shellapi.h>
#include <memory>
#include <vector>

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int showCommand) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const HRESULT comResult = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(comResult)) {
        MessageBoxW(nullptr, L"The Windows COM apartment could not be initialized.", L"Aurora Player", MB_ICONERROR | MB_OK);
        return 1;
    }
    aurora::Logger::initialize();

    int count = 0;
    LPWSTR* args = CommandLineToArgvW(GetCommandLineW(), &count);
    std::vector<std::wstring> sources;
    if (args) {
        for (int i = 1; i < count; ++i) sources.emplace_back(args[i]);
        LocalFree(args);
    }

    aurora::SettingsStore earlySettingsStore;
    const aurora::AppSettings earlySettings = earlySettingsStore.load();
    aurora::WindowsIntegration::setCrashDumpsEnabled(earlySettings.optInCrashDumps);

    HANDLE singleInstanceMutex = nullptr;
    if (earlySettings.singleInstance) {
        singleInstanceMutex = CreateMutexW(nullptr, FALSE, L"Local\\AuroraPlayerSingleInstance");
        if (singleInstanceMutex && GetLastError() == ERROR_ALREADY_EXISTS) {
            if (aurora::WindowsIntegration::tryHandoffToExistingInstance(sources)) {
                CloseHandle(singleInstanceMutex);
                CoUninitialize();
                return 0;
            }
        }
    }

    aurora::MainWindow window(instance);
    if (!window.create()) {
        aurora::Logger::error(L"Failed to create the main window.");
        MessageBoxW(nullptr, L"Aurora Player could not create its main window.", L"Aurora Player", MB_ICONERROR | MB_OK);
        if (singleInstanceMutex) CloseHandle(singleInstanceMutex);
        CoUninitialize();
        return 1;
    }

    window.openSources(sources);
    ShowWindow(window.handle(), showCommand);
    UpdateWindow(window.handle());

    HACCEL acceleratorTable = aurora::WindowsIntegration::buildAcceleratorTable(earlySettings.customShortcuts);
    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        if (message.message == WM_APP + 5 && message.hwnd == window.handle()) {
            if (acceleratorTable) DestroyAcceleratorTable(acceleratorTable);
            acceleratorTable = aurora::WindowsIntegration::buildAcceleratorTable(window.settings().customShortcuts);
            continue;
        }
        if (!acceleratorTable || !TranslateAcceleratorW(window.handle(), acceleratorTable, &message)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
    if (acceleratorTable) DestroyAcceleratorTable(acceleratorTable);
    if (singleInstanceMutex) CloseHandle(singleInstanceMutex);
    CoUninitialize();
    return static_cast<int>(message.wParam);
}
