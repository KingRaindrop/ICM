#pragma once
#include "icm_build.h"
#include <windows.h>
#include <string>

#ifdef ICM_TEST_TAG
#define ICM_SUFFIX L".Test" ICM_TEST_TAG
#define ICM_PREFS L"Software\\ICMTest" ICM_TEST_TAG L"\\Preferences"
#else
#define ICM_SUFFIX L""
#define ICM_PREFS L"Software\\ICM\\Preferences"
#endif
#ifdef ICM_PREVIEW
#define ICM_CHANNEL L".Preview" ICM_SUFFIX
#elif defined(ICM_INSTALLED)
#define ICM_CHANNEL L".Installed" ICM_SUFFIX
#elif defined(ICM_DEVELOPMENT)
#define ICM_CHANNEL L".Development" ICM_SUFFIX
#else
#define ICM_CHANNEL L".Portable" ICM_SUFFIX
#endif

namespace icm {
inline constexpr auto trayClass = L"ICM.Network.Tray.1" ICM_CHANNEL;
inline constexpr auto appClass = L"ICM.Network.Window.1" ICM_CHANNEL;
inline constexpr auto trayMutex = L"Local\\ICM.Network.Tray.Start.1" ICM_CHANNEL;
inline constexpr UINT checkTrayIcon = WM_APP + 12;
inline constexpr UINT openAccepted = WM_APP + 15;
inline constexpr UINT pauseFailed = WM_APP + 16;
inline constexpr UINT windowReady = WM_APP + 18;
// Legacy windows report success with 0, newer windows with TRUE.
inline constexpr LRESULT openUnavailable = 0x49434D02;
// Retries carry the same ID. A legacy request with no ID is always new.
inline bool acceptWindowOpen(WPARAM request, WPARAM& previous) {
    if (!request) return true;
    if (request == previous) return false;
    previous = request;
    return true;
}
inline constexpr auto version = L"" ICM_VERSION_TEXT;
#ifdef ICM_PREVIEW
inline constexpr auto edition = L"预览版";
#elif defined(ICM_INSTALLED)
inline constexpr auto edition = L"安装版";
#elif defined(ICM_DEVELOPMENT)
inline constexpr auto edition = L"开发版";
#else
inline constexpr auto edition = L"便携版";
#endif

bool validInspectPath(const std::wstring& path);
// On the window hop a valid duplicate is acknowledged with an empty path.
// Only a fresh, validated host request may return openUnavailable on shutdown.
LRESULT receiveInspect(WPARAM wp, LPARAM lp, std::wstring& path, HWND expected = nullptr,
                       bool closing = false);
int requestTrayExit();
// Settings may only close the tray process that owns this window.
bool requestOwnedTrayExit(HANDLE process);
int runTray(bool startHidden, std::wstring inspect = {});
int runInspect(const wchar_t* selected);
}
