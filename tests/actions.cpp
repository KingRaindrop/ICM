// Build this file alone, without any ICM production objects. Substitute the
// launcher, prompts and token queries in this translation unit only. Fake
// network, filter and firewall functions below cannot change Windows policy.
#include "../src/actions.h"
#include "../src/firewall.h"
#include "../src/pause.h"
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
struct Fake {
    Connection row;
    Rule added;
    HANDLE stop{};
    wstring args, prompt;
    bool admin = true, accept = true, current = true, cancelElevation{}, modified{};
    int confirmations{}, errors{}, terminated{}, started{}, stopped{}, created{}, removed{}, lists{};
} fake;

BOOL fakeToken(HANDLE, DWORD, PHANDLE token) {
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
    info->hProcess = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    return info->hProcess != nullptr;
}
int fakeDialog(HWND, const wchar_t* text, const wchar_t*, UINT style) {
    if ((style & MB_TYPEMASK) == MB_YESNO) {
        assert((style & MB_DEFMASK) == MB_DEFBUTTON2);
        ++fake.confirmations;
        fake.prompt = text;
        return fake.accept ? IDYES : IDNO;
    }
    ++fake.errors;
    return IDOK;
}
} // namespace

#define ShellExecuteExW fakeLaunch
#define MessageBoxW fakeDialog
#define OpenProcessToken fakeToken
#define GetTokenInformation fakeElevation
#include "../src/actions.cpp"
#undef GetTokenInformation
#undef OpenProcessToken
#undef MessageBoxW
#undef ShellExecuteExW

namespace icm {
std::vector<Connection> scan(std::wstring&) { return {fake.row}; }
bool isCurrent(const Connection& c) { return fake.current && c == fake.row; }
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
    assert(SetEvent(fake.stop)); // Manual resume without a real 60-second wait.
    return {};
}
PauseFilter::~PauseFilter() { ++fake.stopped; }
std::vector<Rule> listRules(std::wstring&) {
    Rule item = original;
    ++fake.lists;
    if (fake.modified && fake.lists == 2) item.path = L"C:\\Other.exe";
    return {item};
}
std::wstring validateRule(const Rule&) { return {}; }
std::wstring addRule(const Rule& r) {
    assert(fake.accept && fake.confirmations == 1 && fake.current);
    fake.added = r;
    ++fake.created;
    return {};
}
std::wstring removeRule(const std::wstring& key) {
    assert(fake.accept && fake.confirmations == 1 && key == sampleGuid && fake.lists == 2);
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

int run(Op op) {
    Job job{};
    Connection input = fake.row;
    input.image = {L"Untrusted.exe", L"C:\\Untrusted.exe"};
    assert(fake.row.path() == original.path);
    assert(launchAction(nullptr, op, input, sampleGuid, job).empty());
    assert(job.process && job.op == op && job.connection == input);
    assert(fake.args.find(L".exe") == wstring::npos && fake.args.find(L"\\") == wstring::npos);
    if (op == Op::Pause) {
        assert(job.stop && job.ready && WaitForSingleObject(job.ready, 0) == WAIT_TIMEOUT);
        fake.stop = job.stop;
    } else assert(!job.stop && !job.ready);
    int code = dispatch(fake.args);
    if (job.ready) {
        assert(WaitForSingleObject(job.ready, 0) == (code ? WAIT_TIMEOUT : WAIT_OBJECT_0));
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
    }
    reset();
    assert(run(Op::Terminate) == 0 && fake.terminated == 1);
    assert(fake.prompt.find(original.path) != wstring::npos);
    reset();
    fake.row.v6 = true;
    fake.row.local = L"2001:db8::1";
    fake.row.remote = L"2001:db8::2";
    assert(run(Op::Pause) == 0 && fake.started == 1 && fake.stopped == 1);
    assert(fake.prompt.find(L"[2001:db8::2]:443") != wstring::npos);
    reset();
    assert(run(Op::BlockTarget) == 0 && fake.created == 1 && !fake.terminated);
    assert(fake.added.path == original.path && fake.added.address == original.address &&
           fake.added.port == 443 && fake.added.protocol == 6);
    reset();
    fake.row.tcp = false;
    fake.row.state = 0;
    fake.row.remote.clear();
    fake.row.remotePort = 0;
    assert(run(Op::BlockProgram) == 0 && fake.added.path == original.path);
    assert(fake.added.address.empty() && !fake.added.port && !fake.added.protocol);
    auto processArgs = fake.args;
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
    assert(!launchAction(nullptr, Op::Pause, fake.row, sampleGuid, job).empty());
    assert(!job.process && !job.ready && !job.stop);
    fake.cancelElevation = false;
    fake.row.local = L"127.0.0.1 --manage 1";
    assert(!launchAction(nullptr, Op::Terminate, fake.row, sampleGuid, job).empty() && fake.args.empty());
    std::puts("PASS: simulated helper requests, confirmation, scope, stale data and pause signalling");
}
