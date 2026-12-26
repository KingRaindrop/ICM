#pragma once

#include "network.h"
#include <windows.h>

namespace icm {

enum class Op { Terminate, Pause, BlockTarget, BlockProgram, BlockIp, Remove };

// On launch success the UI owns all non-null handles. Only a pause has
// stop/ready events. Poll process before ready because ready stays signalled.
struct Job {
    HANDLE process{}, stop{}, ready{};
    Op op{};
    Connection connection;
    std::wstring clockName;
};

inline constexpr DWORD pauseDurationMs = 60000;
// Like the helper's relative wait on Windows 10+, exclude time spent asleep.
inline ULONGLONG pauseClockMs() {
    ULONGLONG time{};
    return QueryUnbiasedInterruptTime(&time) ? time / 10000 : 0;
}
// Read only after the ready event. Zero means the countdown is unavailable.
ULONGLONG readPauseDeadline(const Job& job);

std::wstring launchAction(HWND owner, Op op, const Connection& c, const std::wstring& ruleId, Job& job);
// Exit codes: 0 completed, 1 reported error, 2 cancelled.
int manage(int argc, wchar_t** argv, bool english = false);

} // namespace icm
