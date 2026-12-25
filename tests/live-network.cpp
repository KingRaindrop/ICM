// Optional admin-only test executable. Not part of tests/run.cmd or the release.
// Every test socket belongs to this test pair. No user-supplied PID, program
// path, firewall name, or unrestricted destination is accepted by either test.
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <objbase.h>
#include <shellapi.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <clocale>
#include <io.h>
#include <fcntl.h>
#include <stdexcept>
#include <string>
#include <utility>

// Use the production stop events, 60-second timer and helper lifetime. Do not
// request elevation or display dialogs in a test child on any error path.
static int logOnly(HWND, LPCWSTR text, LPCWSTR, UINT) {
    std::fprintf(stderr, "ICM helper: %ls\n", text);
    return IDNO;
}
static BOOL neverLaunch(SHELLEXECUTEINFOW*) { return FALSE; }
#define MessageBoxW logOnly
#define ShellExecuteExW neverLaunch
#include "../src/actions.cpp"
#undef ShellExecuteExW
#undef MessageBoxW

namespace {
using std::wstring;
using std::to_wstring;
using Handle = std::unique_ptr<void, decltype(&CloseHandle)>;
constexpr auto mainFile = L"ICM-LiveNetwork.exe";
constexpr auto controlFile = L"ICM-LiveControl.exe";

void require(bool ok, const char* why) {
    if (!ok) throw std::runtime_error(why);
}
void success(const wstring& error) {
    if (!error.empty()) {
        std::fprintf(stderr, "ICM: %ls\n", error.c_str());
        throw std::runtime_error("Production operation returned an error");
    }
}

wstring image(HANDLE process = GetCurrentProcess()) {
    wstring path(32768, L'\0');
    auto n = static_cast<DWORD>(path.size());
    require(QueryFullProcessImageNameW(process, 0, path.data(), &n) != FALSE, "Image path unavailable");
    path.resize(n);
    return path;
}
wstring sibling(const wchar_t* name) {
    const auto path = image();
    return path.substr(0, path.find_last_of(L'\\') + 1) + name;
}

// Refuse a different executable standing in for the independent-path control.
Handle lockTwin(const wstring& path) {
    auto open = [](const wstring& file) {
        auto h = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        require(h != INVALID_HANDLE_VALUE, "Cannot open test image");
        return Handle(h, CloseHandle);
    };
    auto original = open(image()), copy = open(path);
    std::array<char, 8192> a{}, b{};
    DWORD n{}, m{};
    do {
        require(ReadFile(original.get(), a.data(), DWORD(a.size()), &n, nullptr) &&
                ReadFile(copy.get(), b.data(), DWORD(b.size()), &m, nullptr) &&
                n == m && std::equal(a.begin(), a.begin() + n, b.begin()), "Test images differ");
    } while (n);
    return copy;
}

struct Peer {
    sockaddr_in endpoint{};
    wstring ip;
    unsigned port{};
};
Peer labPeer(const wstring& ip, const wstring& port) {
    Peer p{};
    auto& a = p.endpoint;
    a.sin_family = AF_INET;
    wchar_t text[INET_ADDRSTRLEN]{};
    require(InetPtonW(AF_INET, ip.c_str(), &a.sin_addr) == 1 &&
            InetNtopW(AF_INET, &a.sin_addr, text, INET_ADDRSTRLEN) && ip == text,
            "Use one literal lab IPv4 address");
    const auto bits = ntohl(a.sin_addr.s_addr);
    require((bits >> 24) == 10 || (bits >> 20) == 0xac1 || (bits >> 16) == 0xc0a8,
            "Only the explicitly supplied RFC1918 lab echo service is allowed");
    require(icm::parse(port, p.port) && p.port && p.port <= 65535, "Invalid echo port");
    a.sin_port = htons(static_cast<u_short>(p.port));
    p.ip = ip;
    return p;
}

struct Socket {
    SOCKET s;
    explicit Socket(SOCKET value = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP)) : s(value) {
        require(s != INVALID_SOCKET, "Socket creation failed");
        const DWORD ms = 3000;
        require(setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&ms), sizeof(ms)) == 0,
                "Socket timeout unavailable");
    }
    ~Socket() { closesocket(s); }
    Socket(const Socket&) = delete;
    Socket& operator=(const Socket&) = delete;

    sockaddr_in local() const {
        sockaddr_in a{};
        int length = sizeof(a);
        require(getsockname(s, reinterpret_cast<sockaddr*>(&a), &length) == 0, "Local endpoint unavailable");
        return a;
    }
    int dial(const Peer& p) {
        u_long nonblocking = 1;
        require(ioctlsocket(s, FIONBIO, &nonblocking) == 0, "Cannot bound connection time");
        int error = connect(s, reinterpret_cast<const sockaddr*>(&p.endpoint), sizeof(p.endpoint)) == 0
            ? 0 : WSAGetLastError();
        if (error == WSAEWOULDBLOCK) {
            fd_set ready{}, failed{};
            FD_SET(s, &ready);
            FD_SET(s, &failed);
            timeval timeout{3, 0};
            const int n = select(0, nullptr, &ready, &failed, &timeout);
            int length = sizeof(error);
            require(n > 0 && getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&error), &length) == 0,
                    "Connect failed or timed out; timeout does not prove blocking");
        }
        nonblocking = 0;
        require(ioctlsocket(s, FIONBIO, &nonblocking) == 0, "Cannot restore socket mode");
        return error;
    }
    void open(const Peer& p) { require(dial(p) == 0, "Expected TCP connection failed"); }
    bool readable(long ms) const {
        fd_set ready{};
        FD_SET(s, &ready);
        timeval timeout{ms / 1000, (ms % 1000) * 1000};
        const auto n = select(0, &ready, nullptr, nullptr, &timeout);
        require(n != SOCKET_ERROR, "Readiness check failed");
        return n > 0;
    }
    void put(char ch) const { require(send(s, &ch, 1, 0) == 1, "Test send failed"); }
    void expect(char ch, long ms = 3000) const {
        char received{};
        require(readable(ms) && recv(s, &received, 1, 0) == 1 && received == ch, "Missing or invalid echo");
    }
    void echo(char ch) const { put(ch); expect(ch); }
};

icm::Connection owned(DWORD pid, const wstring& path, unsigned port, const Peer& p) {
    wstring error;
    auto rows = icm::scan(error);
    success(error);
    for (const auto& c : rows) {
        if (c.pid == pid && c.path() == path && c.tcp && !c.v6 && c.state == 5 && c.localPort == port &&
            c.remote == p.ip && c.remotePort == p.port && icm::isCurrent(c)) return c;
    }
    throw std::runtime_error("Exact test connection not found");
}

void loopback() {
    Socket listener;
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    require(bind(listener.s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0 &&
            listen(listener.s, 2) == 0, "Cannot create loopback listener");
    const Peer p{listener.local(), L"127.0.0.1", ntohs(listener.local().sin_port)};
    Socket target, control;
    target.open(p);
    Socket peer(accept(listener.s, nullptr, nullptr));
    control.open(p);
    Socket other(accept(listener.s, nullptr, nullptr));
    auto check = [](const Socket& a, const Socket& b) {
        a.put('a'); b.expect('a');
        b.put('b'); a.expect('b');
    };
    check(target, peer);
    check(control, other);
    const auto c = owned(GetCurrentProcessId(), image(), ntohs(target.local().sin_port), p);
    require(c.local == p.ip && icm::canTerminate(c), "Not a loopback test connection");
    success(icm::terminateTcp(c));
    char ch{};
    require(target.readable(3000) && recv(target.s, &ch, 1, 0) <= 0 && !icm::isCurrent(c),
            "TCP termination not observed");
    check(control, other);
}

// Never infer an ID from a list difference. Remove only the ID returned by
// this Add, after checking the path, address, TCP port and enabled state.
struct TestRule {
    icm::Rule scope;
    wstring id;

    bool exists() const {
        wstring error;
        const auto rules = icm::listRules(error);
        success(error);
        bool found = false;
        for (const auto& r : rules) {
            if (r.id != id) continue;
            require(!found && r.enabled && r.protocol == IPPROTO_TCP && r.address == scope.address &&
                    r.port == scope.port && r.path.size() == scope.path.size() &&
                    _wcsicmp(r.path.c_str(), scope.path.c_str()) == 0, "Changed or ambiguous test rule");
            found = true;
        }
        return found;
    }

    void create() {
        require(!scope.path.empty() && !scope.address.empty() && scope.port &&
                scope.protocol == IPPROTO_TCP && scope.path == sibling(mainFile), "Unsafe test scope");
        success(icm::addRule(scope, &id));
        std::fprintf(stderr, "Created ICM Block %ls for %ls -> %ls:%u/TCP\n",
                     id.c_str(), scope.path.c_str(), scope.address.c_str(), scope.port);
        require(icm::validGuid(id) && exists(), "Cannot verify newly created rule");
    }

    void remove() {
        require(exists(), "Missing test rule before removal");
        success(icm::removeRule(id));
        require(!exists(), "Test rule remained after removal");
        id.clear();
    }

    ~TestRule() {
        if (id.empty()) return;
        for (int n = 0; n < 3; ++n) {
            Sleep(250);
            try {
                if (!exists()) return;
                remove();
                std::fputs("CLEANUP  Test rule removed on retry\n", stderr);
                return;
            } catch (...) {}
        }
        std::fprintf(stderr, "FAIL  Verify ICM Block %ls manually; cleanup could not be confirmed\n", id.c_str());
    }
};

// The independent-path guard owns the firewall mutation. A closed parent
// handle, a stop request or a timeout all cause cleanup before the helper exits.
int helper(bool guard, const Peer& p, wchar_t** args) {
    DWORD pid{};
    unsigned long long birth{};
    unsigned local{};
    const wstring token = args[3];
    require(icm::parse(args[0], pid) && pid > 4 && pid != GetCurrentProcessId() &&
            icm::parse(args[1], birth) && birth && icm::parse(args[2], local) && local && local <= 65535 &&
            icm::validGuid(token), "Invalid internal test arguments");
    Handle parent(OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid), CloseHandle);
    require(parent && icm::processBirth(parent.get()) == birth && image(parent.get()) == sibling(mainFile) &&
            image() == sibling(guard ? controlFile : mainFile), "Expected the test parent and helper");
    auto peerImage = lockTwin(image(parent.get()));
    const auto row = owned(pid, image(parent.get()), local, p);
    require(row.birth == birth && icm::canPause(row), "Not an active non-loopback lab socket");
    if (!guard) {
        wchar_t* parameters[]{args[0], args[1], args[3]};
        return icm::pauseConfirmed(row, parameters);
    }
    Handle ready(OpenEventW(EVENT_MODIFY_STATE, FALSE, icm::eventName(token, true).c_str()), CloseHandle);
    Handle stop(OpenEventW(SYNCHRONIZE, FALSE, icm::eventName(token, false).c_str()), CloseHandle);
    HANDLE waits[]{stop.get(), parent.get()};
    require(ready && stop && WaitForMultipleObjects(2, waits, FALSE, 0) == WAIT_TIMEOUT &&
            icm::isCurrent(row), "Test parent no longer ready");

    TestRule rule{{{}, row.path(), row.remote, row.remotePort, IPPROTO_TCP, true}, {}};
    rule.create();
    Socket control;
    control.open(p);
    control.echo('g');
    require(SetEvent(ready.get()) != FALSE, "Cannot signal rule readiness");
    auto reason = WaitForMultipleObjects(2, waits, FALSE, 15000);
    control.echo('h');
    rule.remove();
    require(reason == WAIT_OBJECT_0, "Rule guard timed out or parent exited");
    return 0;
}

Handle event(const wstring& token, bool ready) {
    Handle h(CreateEventW(nullptr, TRUE, FALSE, icm::eventName(token, ready).c_str()), CloseHandle);
    require(h && GetLastError() != ERROR_ALREADY_EXISTS, "Test event unavailable");
    return h;
}

struct Child {
    Handle process{nullptr, CloseHandle};
    Handle stop{nullptr, CloseHandle};

    void start(bool guard, const Peer& p, const Socket& target) {
        GUID guid{};
        wchar_t value[39]{};
        require(SUCCEEDED(CoCreateGuid(&guid)) && StringFromGUID2(guid, value, 39) == 39, "New test GUID failed");
        auto ready = event(value, true);
        stop = event(value, false);
        const auto exe = sibling(guard ? controlFile : mainFile);
        auto trusted = lockTwin(exe);
        const auto local = ntohs(target.local().sin_port);
        auto row = owned(GetCurrentProcessId(), image(), local, p);
        require(icm::canPause(row), "Expected a test lab TCP connection");
        auto command = L"\"" + exe + (guard ? L"\" --guard " : L"\" --pause ") + p.ip +
            L" " + to_wstring(p.port) + L" " + to_wstring(row.pid) + L" " + to_wstring(row.birth) +
            L" " + to_wstring(local) + L" " + value;
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
        HANDLE input = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
        require(input != INVALID_HANDLE_VALUE, "Open child stdin");
        Handle inputGuard(input, CloseHandle);
        startup.dwFlags = STARTF_USESTDHANDLES;
        startup.hStdInput = input;
        startup.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
        startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);
        PROCESS_INFORMATION pi{};
        require(CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, TRUE, CREATE_NEW_PROCESS_GROUP,
                               nullptr, nullptr, &startup, &pi) != FALSE, "Start test child");
        process.reset(pi.hProcess);
        CloseHandle(pi.hThread);
        HANDLE waits[]{process.get(), ready.get()};
        require(WaitForMultipleObjects(2, waits, FALSE, 12000) == WAIT_OBJECT_0 + 1,
                "Test helper failed to report readiness");
    }
    void finish(bool request, DWORD timeout, DWORD expected = 0) {
        if (request) require(SetEvent(stop.get()) != FALSE, "Signal test helper");
        DWORD result{};
        require(WaitForSingleObject(process.get(), timeout) == WAIT_OBJECT_0 &&
                GetExitCodeProcess(process.get(), &result) && expected == result,
                "Test helper failed; inspect its cleanup output");
        process.reset();
    }
    ~Child() {
        if (!process) return;
        SetEvent(stop.get());
        if (WaitForSingleObject(process.get(), 20000) != WAIT_OBJECT_0)
            std::fputs("FAIL  Test helper cleanup not yet confirmed\n", stderr);
    }
};

enum class End { Early, Expiry, Crash };
void pause(const Peer& p, End end) {
    Socket target, control;
    target.open(p);
    control.open(p);
    target.echo('t');
    control.echo('c');
    Child child;
    child.start(false, p, target);
    auto start = GetTickCount64();
    if (end == End::Expiry) {
        // No outstanding sends during the long idle interval. Probe near expiry
        // so the TCP stack does not abandon the connection before unblocking.
        require(WaitForSingleObject(child.process.get(), 56000) == WAIT_TIMEOUT, "Pause ended too soon");
    }
    target.put('x');
    require(!target.readable(1400), "Target echoed or closed during pause");
    control.echo('y');
    require(WaitForSingleObject(child.process.get(), 0) == WAIT_TIMEOUT && !target.readable(0),
            "Pause stopped blocking early");
    if (end == End::Crash) {
        // Only this newly launched, non-persistent WFP helper can be stopped.
        require(TerminateProcess(child.process.get(), 91) != FALSE, "Cannot simulate helper crash");
        child.finish(false, 5000, 91);
    } else if (end == End::Early) {
        child.finish(true, 5000);
    } else {
        child.finish(false, 9000);
        const auto elapsed = GetTickCount64() - start;
        std::printf("Observed pause duration: %llu ms\n", elapsed);
        require(elapsed >= 59000 && elapsed <= 65000, "Pause duration outside expected 60 s interval");
    }
    target.expect('x', 15000);
    target.echo('a');
    control.echo('b');
}

void persistent(const Peer& p) {
    Socket target;
    target.open(p);
    target.echo('p');
    Child guard;
    guard.start(true, p, target);
    int error{};
    for (unsigned attempt = 0; attempt < 4; ++attempt) {
        Sleep(250);
        Socket blocked;
        error = blocked.dial(p);
        if (error) break;
    }
    // A timeout, remote refusal or broken VM route must not pass this test.
    std::printf("New TCP connection result %d, expected WSAEACCES (%d)\n", error, WSAEACCES);
    guard.finish(true, 15000);
    require(error == WSAEACCES, "No explicit local firewall denial observed");
    Sleep(500);
    Socket recovered;
    recovered.open(p);
    recovered.echo('r');
}

// The caller can launch one elevated process directly. The child helpers write
// to the same inherited stream, including the exact ID before any rule checks.
void openLog() {
    GUID guid{};
    wchar_t text[39]{};
    require(SUCCEEDED(CoCreateGuid(&guid)) && StringFromGUID2(guid, text, 39) == 39, "Log identifier failed");
    const auto file = sibling((wstring(L"ICM-LiveNetwork-") + text + L".log").c_str());
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE h = CreateFileW(file.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, &sa, CREATE_NEW,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    require(h != INVALID_HANDLE_VALUE, "Cannot create new test log beside executable");
    const int fd = _open_osfhandle(reinterpret_cast<intptr_t>(h), _O_WRONLY | _O_BINARY);
    require(fd >= 0 && _dup2(fd, _fileno(stdout)) == 0 && _dup2(fd, _fileno(stderr)) == 0,
            "Cannot bind log stream");
    require(SetStdHandle(STD_OUTPUT_HANDLE, h) && SetStdHandle(STD_ERROR_HANDLE, h), "Cannot set log handle");
    // Keep the original inheritable handle alive for subsequent child creation.
}

int run(bool lab, const Peer& p) {
    require(image() == sibling(mainFile), "Use ICM-LiveNetwork.exe under its original name");
    require(icm::elevated(), "Administrator token required; this program never requests elevation");
    int failures{};
    auto check = [&](const char* name, auto test) {
        std::printf("START  %s\n", name);
        try {
            test();
            std::printf("PASS   %s\n", name);
        } catch (const std::exception& e) {
            ++failures;
            std::fprintf(stderr, "FAIL   %s: %s\n", name, e.what());
        }
    };
    check("IPv4 TCP loopback termination with unaffected control", loopback);
    if (lab) {
        std::printf("Lab TCP echo: %ls:%u\n", p.ip.c_str(), p.port);
        check("WFP early resume with control", [&] { pause(p, End::Early); });
        check("WFP 60 s expiry with control", [&] { pause(p, End::Expiry); });
        check("WFP helper crash recovery with control", [&] { pause(p, End::Crash); });
        check("Scoped firewall deny, control, removal and reconnect", [&] { persistent(p); });
    } else {
        std::puts("SKIP   WFP and firewall tests require --lab with a private echo peer");
    }
    std::printf("RESULT %s (%d failed)\n", failures ? "FAIL" : "PASS", failures);
    return failures ? 1 : 0;
}
} // namespace

int wmain(int argc, wchar_t** argv) {
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
    std::setlocale(LC_ALL, ".UTF8");
    int code = 1;
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa)) return 1;
    try {
        const wstring mode = argc > 1 ? argv[1] : L"";
        const bool lab = mode == L"--lab" && argc == 4;
        const bool internal = argc == 8 && (mode == L"--pause" || mode == L"--guard");
        if (!internal && !lab && !(argc == 2 && mode == L"--loopback")) {
            std::fputs("Usage: ICM-LiveNetwork.exe --loopback | --lab <private-IPv4> <echo-port>\n", stderr);
            WSACleanup();
            return 2;
        }
        if (!internal) openLog();
        setvbuf(stdout, nullptr, _IONBF, 0);
        setvbuf(stderr, nullptr, _IONBF, 0);
        if (internal) {
            require(icm::elevated(), "Missing helper elevation");
            code = helper(mode == L"--guard", labPeer(argv[2], argv[3]), argv + 4);
        } else {
            code = run(lab, lab ? labPeer(argv[2], argv[3]) : Peer{});
        }
    } catch (const std::exception& e) {
        std::fprintf(stderr, "FAIL   %s\n", e.what());
    }
    WSACleanup();
    return code;
}
