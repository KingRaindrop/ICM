// Build this file alone, without any ICM production objects. Substitute the
// launcher, prompts and token queries in this translation unit only. Fake
// network, filter and firewall functions below cannot change Windows policy.
#include "../src/actions.h"
#include "../src/firewall.h"
#include "../src/pause.h"
#include "rule-fixture.h"
#include "allocation-failure.h"
#include <objbase.h>
#include <shellapi.h>
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdio>

namespace {
using namespace icm;
using std::wstring;

const wstring sampleGuid = L"{31415926-5358-9793-2384-626433832795}";
const Rule original{sampleGuid, L"C:\\Demo\\测试 app.exe", L"198.51.100.4", 443, 6, true};
enum class PauseCase { Normal, Stop, ParentExit, TargetExit, PreflightError, StartError, ReadyError, WaitError, Expiry };
struct Fake {
    Connection row;
    Connection* selectionDuringLaunch{};
    Rule added;
    HANDLE stop{};
    Job* timingJob{};
    ULONGLONG deadline{};
    wstring args, prompt, errorTitle, errorBody;
    bool admin = true, accept = true, current = true, cancelElevation{}, modified{};
    bool dialogError{}, disabled{}, toggleEnabled{}, hiddenDuplicate{}, tokenError{};
    bool failDetails{}, failRecheck{};
    PauseCase pause{};
    void (*onConfirm)(Connection&){};
    int scans{}, endpointChecks{}, duplicateAt{};
    int confirmations{}, errors{}, terminated{}, started{}, stopped{}, created{}, removed{}, lists{}, restrictedAt{};
} fake;

BOOL fakeToken(HANDLE, DWORD, PHANDLE token) {
    if (fake.tokenError) return FALSE;
    *token = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    return *token != nullptr;
}
BOOL fakeElevation(HANDLE, TOKEN_INFORMATION_CLASS kind, void* data, DWORD size, PDWORD written) {
    assert(kind == TokenElevation && size == sizeof(TOKEN_ELEVATION));
    static_cast<TOKEN_ELEVATION*>(data)->TokenIsElevated = fake.admin;
    *written = size;
    return TRUE;
}
BOOL fakeLaunch(SHELLEXECUTEINFOW* info) {
    assert(wstring(info->lpVerb) == L"runas" && (info->fMask & SEE_MASK_NOCLOSEPROCESS));
    if (fake.cancelElevation) {
        SetLastError(ERROR_CANCELLED);
        return FALSE;
    }
    fake.args = info->lpParameters;
    if (fake.selectionDuringLaunch) ++fake.selectionDuringLaunch->remotePort;
    info->hProcess = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    return info->hProcess != nullptr;
}
int fakeDialog(HWND, const wchar_t* text, const wchar_t* title, UINT style) {
    if ((style & MB_TYPEMASK) == MB_YESNO) {
        assert((style & MB_DEFMASK) == MB_DEFBUTTON2);
        ++fake.confirmations;
        fake.prompt = text;
        if (fake.dialogError) return 0;
        if (fake.accept && fake.onConfirm) fake.onConfirm(fake.row);
        if (fake.failRecheck) denyAfter=0;
        return fake.accept ? IDYES : IDNO;
    }
    assert(!fake.started || fake.stopped == 1); // Never keep a filter while reporting an error.
    ++fake.errors;
    fake.errorTitle = title;
    fake.errorBody = text;
    return IDOK;
}
DWORD fakeWait(DWORD count, const HANDLE* handles, BOOL all, DWORD timeout) {
    assert(count == 3 && !all);
    if (!timeout) {
        switch (fake.pause) {
        case PauseCase::Stop: return WAIT_OBJECT_0;
        case PauseCase::ParentExit: return WAIT_OBJECT_0 + 1;
        case PauseCase::TargetExit: return WAIT_OBJECT_0 + 2;
        case PauseCase::PreflightError: return WAIT_FAILED;
        default: break;
        }
    } else {
        assert(timeout == 60000 && fake.started == 1 && !fake.stopped);
        if (fake.pause == PauseCase::WaitError) return WAIT_FAILED;
        if (fake.pause == PauseCase::Expiry) return WAIT_TIMEOUT;
    }
    return WaitForMultipleObjects(count, handles, all, 0);
}
BOOL fakeReady(HANDLE event) {
    if (fake.pause == PauseCase::ReadyError || !SetEvent(event)) return FALSE;
    assert(fake.timingJob && WaitForSingleObject(fake.timingJob->ready, 0) == WAIT_OBJECT_0);
    fake.deadline = readPauseDeadline(*fake.timingJob);
    return TRUE;
}
} // namespace

#define WaitForMultipleObjects fakeWait
#define SetEvent fakeReady
#define ShellExecuteExW fakeLaunch
#define MessageBoxW fakeDialog
#define OpenProcessToken fakeToken
#define GetTokenInformation fakeElevation
#include "../src/actions.cpp"
#undef GetTokenInformation
#undef OpenProcessToken
#undef MessageBoxW
#undef ShellExecuteExW
#undef SetEvent
#undef WaitForMultipleObjects

namespace icm {
std::vector<Connection> scan(std::wstring&) {
    ++fake.scans;
    if (fake.confirmations && !fake.current) return {};
    return {fake.row};
}
bool isCurrent(const Connection& c) {
    // The live endpoint lookup checks process creation, tuple and TCP state.
    // It does not read the executable path.
    ++fake.endpointChecks;
    return fake.current && c.birth && c.sameEndpoint(fake.row) && c.state == fake.row.state;
}
bool canTerminate(const Connection& c) { return c.tcp && c.state == 5 && !c.v6; }
bool canPause(const Connection& c) { return c.tcp && c.state == 5; }
std::wstring terminateTcp(const Connection& c) {
    assert(fake.accept && fake.confirmations == 1 && isCurrent(c));
    ++fake.terminated;
    return {};
}
std::wstring PauseFilter::start(const Connection& c) {
    assert(fake.accept && fake.confirmations == 1 && isCurrent(c));
    ++fake.started;
    if (fake.pause == PauseCase::StartError) return L"Filter start failed";
    assert(SetEvent(fake.stop)); // Manual resume without a real 60-second wait.
    return {};
}
PauseFilter::~PauseFilter() { ++fake.stopped; }
std::vector<Rule> listRules(std::wstring&) {
    Rule item = original;
    ++fake.lists;
    item.enabled = !fake.disabled;
    if (fake.toggleEnabled && fake.lists == 2) item.enabled = !item.enabled;
    if (fake.lists == fake.duplicateAt) {
        if (fake.hiddenDuplicate) {
            item.duplicateId = true;
            return {item};
        }
        Rule copy = item;
        copy.port = 8080;
        return fixtureRules({item, copy});
    }
    if (fake.lists == fake.restrictedAt) item.customScope = true;
    if (fake.modified && fake.lists == 2) item.path = L"C:\\Other.exe";
    std::vector<Rule> result{item};
    if (fake.failDetails) denyAfter=0;
    return result;
}
std::wstring validateRule(const Rule&) { return {}; }
std::wstring addRule(const Rule& r) {
    assert(fake.accept && fake.confirmations == 1 && fake.current);
    fake.added = r;
    ++fake.created;
    return {};
}
std::wstring removeRule(const std::wstring& key, const Rule* confirmed) {
    assert(fake.accept && fake.confirmations == 1 && key == sampleGuid && fake.lists == 2);
    auto expected = original;
    expected.enabled = !fake.disabled;
    assert(confirmed && *confirmed == expected);
    ++fake.removed;
    return {};
}
} // namespace icm

namespace {
void reset() {
    fake = {};
    fake.row = {true, false, GetCurrentProcessId(), 5, 54321, 443,
        icm::processBirth(GetCurrentProcess()), L"192.0.2.3", original.address,
        {L"测试 app.exe", original.path}};
}

int dispatch(const wstring& args, bool english = false) {
    int argc{};
    auto argv = CommandLineToArgvW((L"test.exe " + args).c_str(), &argc);
    assert(argv);
    auto result = manage(argc, argv, english);
    LocalFree(argv);
    return result;
}

void rejectField(const wstring& args, int field, wstring replacement) {
    reset();
    int argc{};
    auto argv = CommandLineToArgvW((L"test.exe " + args).c_str(), &argc);
    assert(argv && field < argc);
    argv[field] = replacement.data();
    assert(manage(argc, argv) == 1 && fake.errors == 1);
    assert(!fake.scans && !fake.confirmations && !fake.created && !fake.started);
    LocalFree(argv);
}

int run(Op op, bool reselect = false) {
    Job job{};
    Connection input = fake.row;
    input.image = {L"Untrusted.exe", L"C:\\Untrusted.exe"};
    assert(fake.row.path() == original.path);
    const auto submitted = input;
    if (reselect) fake.selectionDuringLaunch = &input;
    bool cancelled=true;
    assert(launchAction(nullptr, op, input, sampleGuid, job, cancelled).empty() && !cancelled);
    fake.selectionDuringLaunch = nullptr;
    assert(!reselect || input.remotePort != submitted.remotePort);
    assert(job.process && job.op == op && job.connection == submitted);
    assert(fake.args.find(L".exe") == wstring::npos && fake.args.find(L"\\") == wstring::npos);
    if (op == Op::Pause) {
        assert(job.stop && job.ready && WaitForSingleObject(job.ready, 0) == WAIT_TIMEOUT);
        fake.stop = job.stop;
        assert(!job.clockName.empty() && !readPauseDeadline(job));
        fake.timingJob = &job;
    } else assert(!job.stop && !job.ready && job.clockName.empty());
    const auto before = pauseClockMs();
    int code = dispatch(fake.args);
    if (job.ready) {
        const bool published = !code || fake.pause == PauseCase::WaitError;
        assert(WaitForSingleObject(job.ready, 0) == (published ? WAIT_OBJECT_0 : WAIT_TIMEOUT));
        assert(published ? (fake.deadline >= before + pauseDurationMs &&
                            fake.deadline <= pauseClockMs() + pauseDurationMs) : !fake.deadline);
        assert(!readPauseDeadline(job)); // The helper released the clock on exit.
        fake.timingJob = nullptr;
        CloseHandle(job.ready);
        CloseHandle(job.stop);
    }
    CloseHandle(job.process);
    return code;
}
} // namespace

int main() {
    for (Op op : {Op::Terminate, Op::Pause, Op::BlockTarget, Op::BlockProgram, Op::BlockIp, Op::Remove}) {
        reset();
        fake.accept = false;
        assert(run(op) == 2 && fake.confirmations == 1 && !fake.errors);
        assert(!fake.terminated && !fake.started && !fake.created && !fake.removed);
        reset();
        fake.dialogError = true;
        assert(run(op) == 1 && fake.confirmations == 1 && fake.errors == 1);
        assert(!fake.terminated && !fake.started && !fake.created && !fake.removed);
    }
    reset();
    assert(run(Op::Terminate) == 0 && fake.terminated == 1);
    assert(fake.prompt.find(original.path) != wstring::npos);
    // A different row can be selected while the shell is handling elevation.
    // The task and the simulated confirmation must still refer to port 443.
    reset();
    assert(run(Op::Pause, true) == 0 && fake.started == 1 && fake.stopped == 1);
    assert(fake.prompt.find(L"198.51.100.4:443") != wstring::npos);
    reset();
    fake.row.v6 = true;
    fake.row.local = L"2001:db8::1";
    fake.row.remote = L"2001:db8::2";
    assert(run(Op::Pause) == 0 && fake.started == 1 && fake.stopped == 1);
    assert(fake.prompt.find(L"[2001:db8::2]:443") != wstring::npos);
    const auto pauseArgs = fake.args;
    rejectField(pauseArgs, 12, L"0");
    rejectField(pauseArgs, 13, L"18446744073709551616");
    rejectField(pauseArgs, 14, L"bad-guid");
    for (auto status : {PauseCase::Stop, PauseCase::ParentExit, PauseCase::TargetExit}) {
        reset();
        fake.pause = status;
        assert(run(Op::Pause) == 2 && !fake.started && !fake.errors);
    }
    for (auto status : {PauseCase::PreflightError, PauseCase::StartError, PauseCase::ReadyError,
                        PauseCase::WaitError, PauseCase::Expiry}) {
        reset();
        fake.pause = status;
        const bool expired = status == PauseCase::Expiry;
        assert(run(Op::Pause) == (expired ? 0 : 1));
        assert(fake.errors == (!expired && status != PauseCase::WaitError));
        assert(fake.started == (status != PauseCase::PreflightError) && fake.stopped == fake.started);
    }
    std::puts("PASS: pause preflight, shared deadline at readiness, cleanup and confirmation failures");
    reset();
    assert(run(Op::BlockTarget) == 0 && fake.created == 1 && !fake.terminated);
    assert(fake.added.path == original.path && fake.added.address == original.address &&
           fake.added.port == 443 && fake.added.protocol == 6);
    assert(fake.scans == 2 && fake.endpointChecks == 0);
    using Change = void (*)(Connection&);
    const Change moved = [](Connection& c) { c.image = {c.name(), L"C:\\Moved\\测试 app.exe"}; };
    const Change unreadable = [](Connection& c) { c.image = {}; };
    const Change reused = [](Connection& c) { ++c.birth; };
    const Change rotated = [](Connection& c) { ++c.localPort; };
    const Change closing = [](Connection& c) { c.state = 8; };
    for (const auto change : {moved, unreadable, reused, rotated, closing}) {
        reset();
        fake.onConfirm = change;
        assert(run(Op::BlockTarget) == 1 && !fake.created && fake.errors == 1);
        assert(fake.confirmations == 1 && fake.scans == 2 && !fake.endpointChecks);
    }
    for (const auto change : {moved, unreadable, reused}) {
        reset();
        fake.onConfirm = change;
        assert(run(Op::BlockProgram) == 1 && !fake.created && fake.errors == 1);
    }
    reset();
    fake.onConfirm = rotated;
    assert(run(Op::BlockProgram) == 0 && fake.created == 1 && fake.added.path == original.path);
    reset();
    fake.onConfirm = moved;
    assert(run(Op::BlockIp) == 0 && fake.created == 1 && fake.added.path.empty());
    assert(fake.scans == 1 && fake.endpointChecks == 1);
    reset();
    fake.onConfirm = closing;
    assert(run(Op::BlockIp) == 1 && !fake.created && fake.errors == 1);
    std::puts("PASS: rule scope, image path, process identity and endpoint changes during confirmation");
    reset();
    fake.row.tcp = false;
    fake.row.state = 0;
    fake.row.remote.clear();
    fake.row.remotePort = 0;
    assert(run(Op::BlockProgram) == 0 && fake.added.path == original.path);
    assert(fake.added.address.empty() && !fake.added.port && !fake.added.protocol);
    auto processArgs = fake.args;
    rejectField(processArgs, 8, L"C:\\Other.exe");
    rejectField(processArgs, 8, wstring(65, L'0'));
    rejectField(processArgs, 9, L"65536");
    rejectField(processArgs, 10, L"");
    rejectField(processArgs, 10, L"not-an-address");
    rejectField(processArgs, 11, L"4294967295");
    for (bool tcp : {false, true}) for (bool v6 : {false, true}) {
        reset();
        fake.row.tcp = tcp;
        fake.row.v6 = v6;
        fake.row.state = tcp ? 2 : 0;
        fake.row.local = v6 ? L"fe80::1%12" : L"0.0.0.0";
        fake.row.localPort = 65535;
        fake.row.remote.clear();
        fake.row.remotePort = 0;
        assert(run(Op::BlockProgram) == 0 && fake.added.path == original.path);
        assert(fake.added.address.empty() && !fake.added.port && !fake.added.protocol);
    }
    reset();
    ++fake.row.localPort;
    assert(dispatch(processArgs) == 0 && fake.created == 1);
    reset();
    ++fake.row.birth;
    assert(dispatch(processArgs) == 1 && !fake.created && !fake.confirmations);
    reset();
    assert(run(Op::BlockIp) == 0 && fake.added.path.empty());
    assert(fake.added.address == original.address && !fake.added.port && !fake.added.protocol);
    reset();
    assert(run(Op::Remove) == 0 && fake.removed == 1);
    const auto removeArgs = fake.args;
    for (bool english : {false, true}) for (bool after : {false, true}) {
        reset();
        fake.failDetails = !after;
        fake.failRecheck = after;
        assert(dispatch(removeArgs, english) == 1 && denyAfter == -1);
        assert(fake.confirmations == int(after) && fake.errors == 1 && !fake.removed);
        assert(fake.errorTitle.find(english ? L"Removal incomplete" : L"操作未完成") != wstring::npos);
        assert(fake.errorBody.find(english ? L"Not enough memory" : L"内存不足") != wstring::npos);
        assert(fake.errorBody.find(original.path) == wstring::npos);
    }
    std::puts("PASS: 4 bilingual allocation failures before confirmation and during revalidation");
    for (bool english : {false, true}) for (bool tokenError : {false, true}) {
        reset();
        fake.admin = false;
        fake.tokenError = tokenError;
        assert(dispatch(removeArgs, english) == 1 && fake.errors == 1);
        assert(!fake.lists && !fake.confirmations && !fake.removed);
        assert(fake.errorTitle.find(english ? L"Removal incomplete" : L"操作未完成") != wstring::npos);
        assert(fake.errorBody.find(english ? L"administrator" : L"管理员") != wstring::npos);
    }
    reset();
    fake.dialogError = true;
    assert(dispatch(removeArgs, true) == 1 && fake.errors == 1 && !fake.removed);
    assert(fake.errorTitle.find(L"Removal incomplete") != wstring::npos);
    for (int stage : {1, 2}) {
        for (bool english : {false, true}) for (bool hidden : {false, true}) {
            reset();
            fake.duplicateAt = stage;
            fake.hiddenDuplicate = hidden;
            assert(dispatch(removeArgs, english) == 1 && !fake.removed && fake.errors == 1);
            assert(fake.confirmations == stage - 1 && fake.lists == stage);
            assert(fake.errorBody.find(english ? L"share this ID" : L"同一编号") != wstring::npos);
        }
        reset();
        fake.restrictedAt = stage;
        assert(dispatch(removeArgs) == 1 && !fake.removed && fake.errors == 1);
        assert(fake.confirmations == stage - 1);
        reset();
        fake.restrictedAt = stage;
        assert(dispatch(removeArgs, true) == 1 && !fake.removed && fake.errors == 1);
        assert(fake.confirmations == stage - 1 && fake.errorTitle.find(L"Removal incomplete") != wstring::npos);
        assert(fake.errorBody.find(stage == 1 ? L"additional restrictions" : L"changed") != wstring::npos);
    }
    for (bool english : {false, true}) for (bool disabled : {false, true}) {
        reset();
        fake.disabled = disabled;
        assert(dispatch(removeArgs, english) == 0 && fake.removed == 1 && fake.lists == 2);
        const auto status = english ? (disabled ? L"Disabled" : L"Enabled") : (disabled ? L"已停用" : L"已启用");
        assert(fake.prompt.find(status) != wstring::npos && fake.prompt.find(sampleGuid) != wstring::npos);
        reset();
        fake.disabled = disabled;
        fake.toggleEnabled = true;
        assert(dispatch(removeArgs, english) == 1 && !fake.removed && fake.errors == 1);
        assert(fake.confirmations == 1 && fake.lists == 2);
    }
    std::puts("PASS: bilingual removal status, state changes and visible/hidden duplicate IDs in both snapshots");
    reset();
    fake.accept = false;
    assert(dispatch(removeArgs, true) == 2 && !fake.removed && fake.confirmations == 1);
    assert(fake.prompt.find(L"Remove this outbound firewall block?") != wstring::npos);
    assert(fake.prompt.find(original.path) != wstring::npos &&
           fake.prompt.find(original.address) != wstring::npos &&
           fake.prompt.find(sampleGuid) != wstring::npos &&
           fake.prompt.find(L"TCP 443") != wstring::npos);
    reset();
    assert(dispatch(removeArgs, true) == 0 && fake.removed == 1 && fake.lists == 2);
    reset();
    fake.modified = true;
    assert(dispatch(removeArgs, true) == 1 && !fake.removed && fake.errors == 1);
    reset();
    fake.modified = true;
    assert(run(Op::Remove) == 1 && !fake.removed && fake.errors == 1);
    reset();
    fake.current = false;
    assert(run(Op::BlockTarget) == 1 && !fake.created && fake.errors == 1);
    auto args = fake.args;
    reset();
    ++fake.row.birth;
    assert(dispatch(args) == 1 && !fake.confirmations && !fake.created);
    reset();
    fake.admin = false;
    assert(run(Op::Terminate) == 1 && !fake.confirmations && !fake.terminated);
    reset();
    assert(dispatch(L"--manage 999999999999999999999 sampleGuid") == 1);
    assert(dispatch(L"--manage 5 not-a-guid") == 1);
    assert(dispatch(args + L" extra") == 1 && !fake.confirmations);
    Job job{};
    fake.cancelElevation = true;
    bool cancelled=false;
    assert(!launchAction(nullptr, Op::Pause, fake.row, sampleGuid, job, cancelled).empty() && cancelled);
    assert(!job.process && !job.ready && !job.stop);
    fake.cancelElevation = false;
    fake.row.local = L"127.0.0.1 --manage 1";
    assert(!launchAction(nullptr, Op::Terminate, fake.row, sampleGuid, job, cancelled).empty() && !cancelled && fake.args.empty());
    std::puts("PASS: simulated helper requests, confirmation, scope, stale data and pause signalling");
}
