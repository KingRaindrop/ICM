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
#ifdef ICM_INSTALLED
#define ICM_CHANNEL L".Installed" ICM_SUFFIX
#else
#define ICM_CHANNEL L".Portable" ICM_SUFFIX
#endif

namespace icm {
inline constexpr auto trayClass = L"ICM.Network.Tray.1" ICM_CHANNEL;
inline constexpr auto appClass = L"ICM.Network.Window.1" ICM_CHANNEL;
inline constexpr auto trayMutex = L"Local\\ICM.Network.Tray.Start.1" ICM_CHANNEL;
inline constexpr auto version = L"" ICM_VERSION_TEXT;
#ifdef ICM_INSTALLED
inline constexpr auto edition = L"安装版";
#else
inline constexpr auto edition = L"便携版";
#endif

bool validInspectPath(const std::wstring& path);
bool receiveInspect(WPARAM wp, LPARAM lp, std::wstring& path, HWND expected = nullptr);
int runTray(bool startHidden, const std::wstring& inspect = {});
}
