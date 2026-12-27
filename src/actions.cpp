#include "actions.h"
#include "firewall.h"
#include "pause.h"

#include <objbase.h>
#include <shellapi.h>

#include <limits>
#include <memory>
#include <new>
#include <string_view>
#include <utility>
#include <vector>

namespace icm {
namespace {
using std::wstring;
using std::wstring_view;
using std::to_wstring;
using Handle = std::unique_ptr<void, decltype(&CloseHandle)>;

constexpr auto invalid = L"无效的管理请求。";
constexpr auto stale = L"连接或所属进程已变化，请刷新后重新选择。";
constexpr auto missing = L"拦截规则已变化，请刷新后重试。";

bool validGuid(const wstring& text) {
    GUID id{};
    wchar_t canonical[39]{};
    return text.size() == 38 && text.front() == L'{' && text.back() == L'}' &&
        SUCCEEDED(CLSIDFromString(text.c_str(), &id)) &&
        StringFromGUID2(id, canonical, 39) == 39 && text == canonical;
}

template<class Number>
bool parse(wstring_view text, Number& value) {
    if (text.empty()) return false;
    value = 0;
    for (auto ch : text) {
        if (ch < L'0' || ch > L'9') return false;
        const auto digit = static_cast<Number>(ch - L'0');
        if (value > (std::numeric_limits<Number>::max() - digit) / 10) return false;
        value = value * 10 + digit;
    }
    return true;
}

bool addressToken(const wstring& value) {
    return !value.empty() && value.size() <= 64 &&
           value.find_first_not_of(L"0123456789.:ABCDEFabcdef%") == wstring::npos;
}

bool validEndpointTokens(const Connection& c) {
    return c.localPort <= 65535 && c.remotePort <= 65535 &&
           addressToken(c.local) && (c.remote.empty() || addressToken(c.remote));
}

bool elevated() {
    HANDLE raw{};
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &raw)) return false;
    Handle token(raw, CloseHandle);
    TOKEN_ELEVATION value{};
    DWORD size{};
    return GetTokenInformation(token.get(), TokenElevation, &value, sizeof(value), &size)
        && value.TokenIsElevated;
}

unsigned long long processBirth(HANDLE handle) {
    FILETIME start{}, end{}, kernel{}, user{};
    if (!handle || !GetProcessTimes(handle, &start, &end, &kernel, &user)) return 0;
    return (static_cast<unsigned long long>(start.dwHighDateTime) << 32) | start.dwLowDateTime;
}

wstring eventName(const wstring& guid, bool ready) {
    return (ready ? L"Local\\ICM.Pause.Ready." : L"Local\\ICM.Pause.Stop.") + guid;
}

wstring clockName(const wstring& guid) { return L"Local\\ICM.Pause.Clock." + guid; }

// The helper owns a new page-file section for the duration of its wait. Never
// write to an existing object. Timing is informational and cannot extend a pause.
struct PauseClock {
    Handle section{nullptr, CloseHandle};
    ULONGLONG* view{};
    explicit PauseClock(const wstring& name) {
        section.reset(CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE,
                                          0, sizeof(ULONGLONG), name.c_str()));
        if (section && GetLastError() != ERROR_ALREADY_EXISTS)
            view = static_cast<ULONGLONG*>(MapViewOfFile(section.get(), FILE_MAP_WRITE, 0, 0, sizeof(ULONGLONG)));
    }
    ~PauseClock() { if (view) UnmapViewOfFile(view); }
};

// No paths, program names or raw firewall expressions cross the UAC boundary.
// A parsed tuple is only a hint for selecting a fresh row from the OS.
wstring readConnection(wchar_t** args, Connection& result, bool processOnly) {
    Connection key;
    unsigned tcp{}, v6{};
    if (!parse(args[0], key.pid) || key.pid <= 4 || !parse(args[1], key.birth) || !key.birth ||
        !parse(args[2], tcp) || tcp > 1 || !parse(args[3], v6) || v6 > 1 ||
        !parse(args[4], key.state) || !parse(args[6], key.localPort) ||
        !parse(args[8], key.remotePort)) return invalid;
    key.tcp = tcp != 0;
    key.v6 = v6 != 0;
    key.local = args[5];
    if (wstring_view(args[7]) != L"-") key.remote = args[7];
    // A program-wide request may outlive its socket, but must still use
    // the launcher's wire format, including '-' for an absent peer.
    if (!*args[7] || !validEndpointTokens(key)) return invalid;
    wstring error;
    for (const auto& c : scan(error)) {
        if (c.pid != key.pid || c.birth != key.birth) continue;
        if (processOnly || (c.tcp == key.tcp && c.v6 == key.v6 &&
            c.state == key.state && c.local == key.local && c.localPort == key.localPort &&
            c.remote == key.remote && c.remotePort == key.remotePort)) {
            result = c;
            return {};
        }
    }
    return error.empty() ? stale : error;
}

wstring validateAction(Op op, const Connection& c, Rule& rule) {
    if (c.pid <= 4 || !c.birth) return L"无法核验此进程的身份。";
    switch (op) {
    case Op::Terminate:
        if (!canTerminate(c)) return L"只能终止已建立的 IPv4 TCP 连接。";
        return {};
    case Op::Pause:
        if (!canPause(c)) return L"请选择已建立且可识别的非本机 TCP 连接。";
        return {};
    case Op::BlockTarget:
    case Op::BlockIp:
        if (!c.tcp || c.state != 5 || c.remote.empty() || !c.remotePort)
            return L"请先选择具有远程地址的已建立 TCP 连接。";
        rule.address = c.remote;
        if (op == Op::BlockIp) break;
        rule.protocol = 6;
        rule.port = c.remotePort;
        [[fallthrough]];
    case Op::BlockProgram:
        if (c.path().empty()) return L"无法读取程序完整路径。";
        rule.path = c.path();
        break;
    default:
        return invalid;
    }
    return validateRule(rule);
}

wstring endpoint(const wstring& address, unsigned port, bool v6) {
    return (v6 ? L"[" + address + L"]" : address) + L":" + to_wstring(port);
}

wstring ruleDetails(const Rule& rule) {
    wstring text = L"出站程序　";
    text += rule.path.empty() ? L"本机所有程序" : rule.path;
    text += L"\n远程地址　";
    text += rule.address.empty() ? L"所有地址" : rule.address;
    text += L"\n协议端口　";
    if (rule.port) {
        text += rule.protocol == 6 ? L"TCP " : L"UDP ";
        text += to_wstring(rule.port);
    } else text += L"全部协议和端口";
    return text;
}

int fail(const wchar_t* error, bool english = false) {
    MessageBoxW(nullptr, error, english ? L"ICM · Removal incomplete" : L"ICM · 操作未完成",
                MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
    return 1;
}

int fail(const wstring& error, bool english = false) {
    return fail(error.c_str(), english);
}

// Return the helper exit code for a failure or refusal. Only IDYES proceeds.
int confirmation(const wstring& details, bool english = false) {
    const int answer = MessageBoxW(nullptr, details.c_str(),
        english ? L"ICM · Confirm removal" : L"ICM · 确认网络操作",
        MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2 | MB_SETFOREGROUND);
    if (!answer) return fail(english ? L"Could not display the confirmation dialog."
                                    : L"无法显示确认窗口，未执行操作。", english);
    return answer == IDYES ? 0 : 2;
}

int finish(const wstring& error) {
    return error.empty() ? 0 : fail(error);
}

int removeConfirmed(const wstring& id, bool english) {
    auto report = [english](const wstring& zh, const wchar_t* en) {
        return fail(english ? en : zh, english);
    };
    constexpr auto changed = L"The rule has changed or is no longer available. Refresh the list and try again.";
    constexpr auto readFailed = L"Could not read the firewall rules. Check access and try again.";
    if (!validGuid(id)) return report(invalid, L"Invalid firewall rule ID.");
    wstring error;
    auto rules = listRules(error);
    if (!error.empty()) return report(error, readFailed);
    // Never let enumeration order choose between copies of the same ID,
    // even when the duplicate only exists in one of the two snapshots.
    auto uniqueRule = [&](const std::vector<Rule>& snapshot, const Rule*& found) {
        found = nullptr;
        for (const auto& item : snapshot) {
            if (item.id != id) continue;
            if (found || item.duplicateId)
                return report(L"多个规则使用同一编号，无法解除。请在 Windows 防火墙中核对。",
                    L"Multiple rules share this ID. Removal is unavailable. Check Windows Firewall.");
            found = &item;
        }
        return found ? 0 : report(missing, changed);
    };
    const Rule* rule{};
    if (int code = uniqueRule(rules, rule)) return code;
    if (rule->readOnly()) return report(L"此规则有额外限制，请在 Windows 防火墙中检查。",
        L"This rule has additional restrictions. Review it in Windows Firewall.");
    if (english) {
        wstring message = L"Remove this outbound firewall block?\n\nProgram    ";
        message += rule->path.empty() ? L"All programs" : rule->path;
        message += L"\nAddress    ";
        message += rule->address.empty() ? L"All remote addresses" : rule->address;
        message += L"\nProtocol    ";
        message += rule->port ? (rule->protocol == 6 ? L"TCP " : L"UDP ") + to_wstring(rule->port)
                              : wstring(L"All protocols and ports");
        message += rule->enabled ? L"\nStatus    Enabled" : L"\nStatus    Disabled";
        message += L"\nID    " + id + L"\n\nOther firewall rules remain in effect.";
        if (int code = confirmation(message, true)) return code;
    } else if (int code = confirmation(L"解除以下 Windows 防火墙出站拦截规则？\n\n" + ruleDetails(*rule)
        + (rule->enabled ? L"\n规则状态　已启用" : L"\n规则状态　已停用")
        + L"\n规则编号　" + id + L"\n\n删除后，其他防火墙规则仍然生效。")) return code;
    auto current = listRules(error);
    if (!error.empty()) return report(error, readFailed);
    const Rule* check{};
    if (int code = uniqueRule(current, check)) return code;
    if (*rule != *check) return report(missing, changed);
    error = removeRule(id, rule);
    return error.empty() ? 0 : report(error, L"Could not remove the rule. Refresh the list and check Windows Firewall.");
}

struct PauseRequest {
    unsigned pid{};
    unsigned long long birth{};
    wstring guid;

    bool read(wchar_t** args) {
        guid = args[2];
        return parse(args[0], pid) && pid > 4 &&
               parse(args[1], birth) && birth && validGuid(guid);
    }
};

int pauseConfirmed(const Connection& c, wchar_t** args) {
    // This entry point can also be called directly by the live test helper.
    PauseRequest request;
    if (!request.read(args)) return fail(invalid);
    constexpr auto unavailable = L"无法核验进程或建立恢复通道，未进行临时阻断。";
    constexpr auto access = SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION;
    Handle parent(OpenProcess(access, FALSE, request.pid), CloseHandle);
    Handle target(OpenProcess(access, FALSE, c.pid), CloseHandle);
    Handle stop(OpenEventW(SYNCHRONIZE, FALSE, eventName(request.guid, false).c_str()), CloseHandle);
    Handle ready(OpenEventW(EVENT_MODIFY_STATE, FALSE, eventName(request.guid, true).c_str()), CloseHandle);
    if (processBirth(parent.get()) != request.birth || processBirth(target.get()) != c.birth || !stop || !ready)
        return fail(unavailable);
    HANDLE signals[]{stop.get(), parent.get(), target.get()};
    const auto status = WaitForMultipleObjects(3, signals, FALSE, 0);
    if (status == WAIT_FAILED) return fail(unavailable);
    if (status != WAIT_TIMEOUT) return 2;
    wstring error;
    {
        PauseClock clock(clockName(request.guid));
        PauseFilter filter;
        error = filter.start(c);
        if (error.empty()) {
            const auto now = pauseClockMs();
            if (clock.view && now) *clock.view = now + pauseDurationMs;
            if (!SetEvent(ready.get()))
                error = L"恢复通道异常，已提前结束临时阻断。";
            else if (WaitForMultipleObjects(3, signals, FALSE, pauseDurationMs) == WAIT_FAILED) {
                // The controller now tracks the pause by this process handle.
                // Unwind the filter and exit immediately so the controller
                // can report the failure without a stale Resume button.
                return 1;
            }
        }
    } // Release WFP filters before displaying any error.
    return finish(error);
}

} // namespace

ULONGLONG readPauseDeadline(const Job& job) {
    if (job.clockName.empty()) return 0;
    Handle section(OpenFileMappingW(FILE_MAP_READ, FALSE, job.clockName.c_str()), CloseHandle);
    if (!section) return 0;
    auto view = static_cast<const ULONGLONG*>(MapViewOfFile(section.get(), FILE_MAP_READ, 0, 0, sizeof(ULONGLONG)));
    if (!view) return 0;
    const auto deadline = *view;
    UnmapViewOfFile(view);
    const auto now = pauseClockMs();
    return now && deadline <= now + pauseDurationMs ? deadline : 0;
}

wstring launchAction(HWND owner, Op op, const Connection& c, const wstring& ruleId,
                     Job& job, bool& cancelled) {
    cancelled = false;
    if (job.process || job.stop || job.ready) return L"已有操作正在处理。";
    wstring args = L"--manage " + to_wstring(static_cast<unsigned>(op));
    Handle stop(nullptr, CloseHandle), ready(nullptr, CloseHandle);
    wstring timing;
    if (op == Op::Remove) {
        if (!validGuid(ruleId)) return invalid;
        args += L" " + ruleId;
    } else {
        Rule rule;
        if (auto error = validateAction(op, c, rule); !error.empty()) return error;
        if (!validEndpointTokens(c)) return invalid;
        args += L" " + to_wstring(c.pid) + L" " + to_wstring(c.birth) +
            L" " + to_wstring(c.tcp) + L" " + to_wstring(c.v6) +
            L" " + to_wstring(c.state) + L" " + c.local + L" " + to_wstring(c.localPort) +
            L" " + (c.remote.empty() ? L"-" : c.remote) + L" " + to_wstring(c.remotePort);
        if (op == Op::Pause) {
            GUID guid{};
            wchar_t key[39]{};
            const auto birth = processBirth(GetCurrentProcess());
            if (!birth || FAILED(CoCreateGuid(&guid)) || StringFromGUID2(guid, key, 39) != 39)
                return L"无法生成临时阻断编号。";
            stop.reset(CreateEventW(nullptr, TRUE, FALSE, eventName(key, false).c_str()));
            if (!stop || GetLastError() == ERROR_ALREADY_EXISTS) return L"无法创建恢复通道。";
            ready.reset(CreateEventW(nullptr, TRUE, FALSE, eventName(key, true).c_str()));
            if (!ready || GetLastError() == ERROR_ALREADY_EXISTS) return L"无法创建确认通道。";
            timing = clockName(key);
            args += L" " + to_wstring(GetCurrentProcessId()) + L" " + to_wstring(birth) + L" " + key;
        }
    }
    wstring exe(32768, L'\0');
    const auto length = GetModuleFileNameW(nullptr, exe.data(), static_cast<DWORD>(exe.size()));
    if (!length || length >= exe.size()) return L"无法确定 ICM 程序路径。";
    exe.resize(length);
    SHELLEXECUTEINFOW launch{sizeof(launch)};
    launch.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
    launch.hwnd = owner;
    launch.lpVerb = L"runas";
    launch.lpFile = exe.c_str();
    launch.lpParameters = args.c_str();
    launch.nShow = SW_SHOWNORMAL;
    // The shell can dispatch window messages while elevation is pending.
    // Copy the submitted row before the selection can change or handles
    // are released into the job.
    Connection submitted = c;
    const auto started = ShellExecuteExW(&launch);
    if (!started || !launch.hProcess) {
        const DWORD code = started ? ERROR_INVALID_HANDLE : GetLastError();
        cancelled = code == ERROR_CANCELLED;
        if (cancelled) return L"已取消管理员授权。";
        return L"无法以管理员身份启动 ICM（" + to_wstring(code) + L"）。";
    }
    job = {launch.hProcess, stop.release(), ready.release(), op, std::move(submitted), std::move(timing)};
    return {};
}

int manage(int argc, wchar_t** argv, bool english) try {
    unsigned action{};
    if (argc < 4 || wstring_view(argv[1]) != L"--manage" || !parse(argv[2], action) ||
        action > static_cast<unsigned>(Op::Remove)) return fail(invalid);
    if (!elevated()) return fail(english ? L"Start the operation from ICM and approve the administrator prompt."
                                        : L"请在 ICM 主窗口发起操作并允许管理员授权。", english);
    auto op = static_cast<Op>(action);
    if (op == Op::Remove) return argc == 4 ? removeConfirmed(argv[3], english) : fail(invalid);
    if (argc != (op == Op::Pause ? 15 : 12)) return fail(invalid);

    if (op == Op::Pause && !PauseRequest{}.read(argv + 12)) return fail(invalid);
    Connection c;
    Rule rule;
    if (auto error = readConnection(argv + 3, c, op == Op::BlockProgram); !error.empty()) return fail(error);
    if (auto error = validateAction(op, c, rule); !error.empty()) return fail(error);
    const wstring process = (c.path().empty() ? c.name() : c.path()) + L"  (PID " + to_wstring(c.pid) + L")";
    if (op == Op::Terminate || op == Op::Pause) {
        const auto detail = process + L"\n本地　" + endpoint(c.local, c.localPort, c.v6)
            + L"\n远程　" + endpoint(c.remote, c.remotePort, c.v6);
        if (op == Op::Terminate) {
            if (int code = confirmation(L"立即终止这条 TCP 连接？\n\n" + detail +
                L"\n\n正在传输的数据可能丢失。程序会继续运行，并可重新连接。")) return code;
            return finish(terminateTcp(c));
        }
        if (int code = confirmation(L"双向阻断这条 TCP 连接 60 秒？\n\n" + detail +
            L"\n\n可提前恢复。连接可能超时断开，期间复用同一对地址和端口的通信也会受影响。")) return code;
        return pauseConfirmed(c, argv + 12);
    }
    if (int code = confirmation(L"添加持久的 Windows 防火墙出站拦截规则？\n\n" + ruleDetails(rule)
        + L"\n\n此范围内的其他连接也可能受影响。该规则在退出 ICM 或重启后仍有效，"
          L"可在拦截规则中解除。不会主动终止当前连接。")) return code;
    if (op == Op::BlockProgram || op == Op::BlockTarget) {
        // Verify the confirmed path and process in the same fresh snapshot.
        // Only a program-wide rule may tolerate a different socket.
        Connection now;
        if (!readConnection(argv + 3, now, op == Op::BlockProgram).empty() || now.path() != rule.path)
            return fail(stale);
    } else if (!isCurrent(c)) return fail(stale);
    return finish(addRule(rule));
} catch (const std::bad_alloc&) {
    // An error can also occur after confirmation. Do not repeat the action.
    return fail(english ? L"Not enough memory. Check the firewall rules before trying again."
                        : L"内存不足，请检查当前状态后再重试。", english);
}

} // namespace icm
