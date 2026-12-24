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
};

std::wstring launchAction(HWND owner, Op op, const Connection& c, const std::wstring& ruleId, Job& job);
// Exit codes: 0 completed, 1 reported error, 2 cancelled.
int manage(int argc, wchar_t** argv, bool english = false);

} // namespace icm
