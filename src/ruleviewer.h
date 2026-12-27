#pragma once

#include <windows.h>
#include <string>

namespace icm {
// On success, the caller owns the process handle.
std::wstring openRuleViewer(HWND owner, HANDLE& process, bool& cancelled);
int runRuleViewer(bool english);
}
