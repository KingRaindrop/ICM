// Local-only smoke test. No call to SetTcpEntry and no external network traffic.
#include "../src/network.h"
#include "../src/model.h"
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <memory>
#include <stdexcept>

namespace {

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

struct Socket {
    SOCKET value;
    explicit Socket(SOCKET s) : value(s) { require(s != INVALID_SOCKET, "socket creation failed"); }
    Socket(const Socket&) = delete;
    Socket& operator=(const Socket&) = delete;
    ~Socket() { closesocket(value); }
};

unsigned long long creationTime(HANDLE process) {
    FILETIME created{}, exited{}, kernel{}, user{};
    require(GetProcessTimes(process, &created, &exited, &kernel, &user) != FALSE,
            "process creation time unavailable");
    return (static_cast<unsigned long long>(created.dwHighDateTime) << 32) | created.dwLowDateTime;
}

struct LoopbackPair {
    Socket tcp{socket(AF_INET, SOCK_STREAM, IPPROTO_TCP)};
    Socket udp{socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP)};

    LoopbackPair() {
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        for (SOCKET s : {tcp.value, udp.value})
            require(bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0, "pair bind");
        require(listen(tcp.value, 1) == 0, "pair listen");
    }
};

using Handle = std::unique_ptr<void, decltype(&CloseHandle)>;

Handle testEvent(const std::wstring& key, bool ready, bool child) {
    const auto name = L"Local\\ICM.NetworkTest." + key + (ready ? L".ready" : L".stop");
    Handle event(child ? OpenEventW(ready ? EVENT_MODIFY_STATE : SYNCHRONIZE, FALSE, name.c_str())
                       : CreateEventW(nullptr, TRUE, FALSE, name.c_str()), CloseHandle);
    require(event && (child || GetLastError() != ERROR_ALREADY_EXISTS), "test event unavailable");
    return event;
}

void runChild(const std::wstring& key) {
    require(!key.empty() && key.size() <= 10 && key.find_first_not_of(L"0123456789") == std::wstring::npos,
            "bad test key");
    auto ready = testEvent(key, true, true);
    auto stop = testEvent(key, false, true);
    LoopbackPair sockets;
    require(SetEvent(ready.get()) != FALSE, "child ready signal");
    // Even if the parent crashes, both loopback endpoints have a finite lifetime.
    require(WaitForSingleObject(stop.get(), 20000) == WAIT_OBJECT_0, "child stop timed out");
}

struct ChildGuard {
    HANDLE process, stop;
    ~ChildGuard() {
        SetEvent(stop);
        WaitForSingleObject(process, 5000);
        CloseHandle(process);
    }
};

void checkSameExecutable() {
    std::wstring exe(32768, L'\0');
    DWORD length = static_cast<DWORD>(exe.size());
    require(QueryFullProcessImageNameW(GetCurrentProcess(), 0, exe.data(), &length) != FALSE, "test path");
    exe.resize(length);
    const DWORD parent = GetCurrentProcessId();
    const auto key = std::to_wstring(parent);
    auto ready = testEvent(key, true, false);
    auto stop = testEvent(key, false, false);
    LoopbackPair sockets;
    std::wstring command = L"\"" + exe + L"\" --loopback-child " + key;
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION pi{};
    require(CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                           nullptr, nullptr, &startup, &pi) != FALSE, "launch test child");
    ChildGuard guard{pi.hProcess, stop.get()};
    CloseHandle(pi.hThread);
    const HANDLE waits[]{pi.hProcess, ready.get()};
    require(WaitForMultipleObjects(2, waits, FALSE, 10000) == WAIT_OBJECT_0 + 1, "child did not become ready");

    std::wstring error;
    const auto rows = icm::scanForDisplay(error);
    require(error.empty(), "two-process display refresh");
    const auto pathView = icm::project(rows, {}, 0, -1, false, 0, exe);
    const auto groups = icm::project(rows, {}, 0, -1, false, 0, exe, icm::ViewKind::Groups);
    std::vector<std::size_t> parentEndpoints;
    for (auto index : pathView.rows)
        require(CompareStringOrdinal(rows.at(index).path().c_str(), -1, exe.c_str(), -1, TRUE) == CSTR_EQUAL,
                "path view admitted an unrelated program");
    for (DWORD pid : {parent, pi.dwProcessId}) {
        const auto birth = creationTime(pid == parent ? GetCurrentProcess() : pi.hProcess);
        const auto byPid = icm::project(rows, {}, 0, -1, false, pid);
        require(!byPid.rows.empty(), "missing process endpoints");
        const auto& first = rows.at(byPid.rows.front());
        bool listener = false, datagram = false;
        for (auto index : byPid.rows) {
            const auto& c = rows.at(index);
            require(c.pid == pid && c.birth == birth, "PID view crossed process identities");
            require(&first.name() == &c.name() && &first.path() == &c.path(),
                    "same PID did not share its display metadata");
            require(std::find(pathView.rows.begin(), pathView.rows.end(), index) != pathView.rows.end(),
                    "path view omitted an instance");
            if (c.v6 || c.local != L"127.0.0.1" || !c.localPort || !c.remote.empty()) continue;
            require(icm::isCurrent(c), "loopback endpoint ownership");
            if (c.tcp && c.state == 2) listener = true;
            if (!c.tcp && c.state == 0) datagram = true;
            if (pid == parent) parentEndpoints.push_back(index);
        }
        require(listener && datagram, "missing TCP listener or UDP endpoint for instance");
        require(std::count_if(groups.groups.begin(), groups.groups.end(), [&](const icm::Group& g) {
            return rows.at(g.first).pid == pid && g.tcp && g.udp;
        }) == 1, "same executable instances not grouped by PID");
    }

    require(SetEvent(stop.get()) && WaitForSingleObject(pi.hProcess, 5000) == WAIT_OBJECT_0, "child exit timeout");
    DWORD code{};
    require(GetExitCodeProcess(pi.hProcess, &code) && code == 0, "child failed");
    // Simulate hiding the window while a job keeps the UI thread alive.
    // Previously saved rows must survive display cache release and refill.
    icm::releaseDisplayCache();
    const auto after = icm::scanForDisplay(error);
    require(error.empty() && std::none_of(after.begin(), after.end(), [&](const icm::Connection& c) {
        return c.pid == pi.dwProcessId;
    }), "child endpoints survived exit");
    const auto remaining = icm::project(after, {}, 0, -1, false, parent, exe);
    for (auto before : parentEndpoints)
        require(std::any_of(remaining.rows.begin(), remaining.rows.end(), [&](std::size_t index) {
            return after.at(index) == rows.at(before);
        }), "parent lost an endpoint after child exit");
    std::puts("Same EXE, two PIDs: path filter, PID filter, groups and child cleanup passed.");
}

icm::Connection checkFamily(bool v6) {
    const int family = v6 ? AF_INET6 : AF_INET;
    Socket server(socket(family, SOCK_STREAM, IPPROTO_TCP));
    Socket client(socket(family, SOCK_STREAM, IPPROTO_TCP));
    Socket udp(socket(family, SOCK_DGRAM, IPPROTO_UDP));
    const std::wstring loopback = v6 ? L"::1" : L"127.0.0.1";
    SOCKADDR_INET dest{};
    dest.si_family = static_cast<ADDRESS_FAMILY>(family);
    if (v6) dest.Ipv6.sin6_addr = in6addr_loopback;
    else dest.Ipv4.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int size = v6 ? sizeof(sockaddr_in6) : sizeof(sockaddr_in);
    auto* address = reinterpret_cast<sockaddr*>(&dest);
    require(bind(udp.value, address, size) == 0, "UDP loopback bind");
    require(bind(server.value, address, size) == 0, "TCP loopback bind");
    require(listen(server.value, 1) == 0, "loopback listen");
    require(getsockname(server.value, address, &size) == 0, "server address");
    const auto port = [&] { return ntohs(v6 ? dest.Ipv6.sin6_port : dest.Ipv4.sin_port); };
    const auto serverPort = port();
    require(connect(client.value, address, size) == 0, "loopback connect");
    Socket peer(accept(server.value, nullptr, nullptr));
    require(getsockname(client.value, address, &size) == 0, "client address");
    const auto clientPort = port();
    require(getsockname(udp.value, address, &size) == 0, "UDP address");
    const auto udpPort = port();

    std::wstring error;
    const auto rows = icm::scan(error);
    require(error.empty(), "incomplete protocol tables");
    auto find = [&](bool tcp, unsigned local, unsigned remote, unsigned state) {
        auto it = std::find_if(rows.begin(), rows.end(), [&](const icm::Connection& c) {
            return c.tcp == tcp && c.v6 == v6 && c.pid == GetCurrentProcessId()
                && c.localPort == local && c.remotePort == remote
                && c.local == loopback && c.remote == (remote ? loopback : L"") && c.state == state;
        });
        require(it != rows.end(), "missing endpoint");
        require(it->birth && !it->name().empty() && it->path().ends_with(it->name()), "process metadata");
        require(icm::isCurrent(*it), "current endpoint not found");
        require(!icm::stateName(*it).empty(), "empty state");
        return *it;
    };
    auto listener = find(true, serverPort, 0, 2);
    auto datagram = find(false, udpPort, 0, 0);
    auto connection = find(true, clientPort, serverPort, 5);
    require(&connection.name() == &listener.name() && &connection.path() == &datagram.path(),
            "same PID did not share fresh TCP and UDP metadata");
    require(connection.birth == creationTime(GetCurrentProcess()), "connection creation identity mismatch");
    for (int round = 0; round < 3; ++round) {
        error = L"previous scan error";
        auto display = icm::scanForDisplay(error);
        require(error.empty(), "display table error");
        for (const auto* item : {&listener, &datagram, &connection}) {
            auto it = std::find(display.begin(), display.end(), *item);
            require(it != display.end(), "display and fresh metadata differ");
            // Altering returned values must not change the cache or the next scan.
            it->image = {};
            it->birth = 0;
        }
    }
    const auto fresh = icm::scan(error);
    require(error.empty() && std::find(fresh.begin(), fresh.end(), connection) != fresh.end(),
            "management snapshot changed after display refresh");
    require(!icm::canTerminate(listener) && !icm::canTerminate(datagram), "non-TCP or listener eligible");
    require(icm::canTerminate(connection) == !v6, "termination capability");
    auto stale = connection;
    ++stale.birth;
    require(!icm::isCurrent(stale), "reused PID accepted");
    stale.birth = 0;
    require(!icm::canTerminate(stale), "missing creation time accepted");
    stale = connection;
    stale.state = 11;
    require(!icm::isCurrent(stale) && !icm::canTerminate(stale), "stale state accepted");
    stale = connection;
    stale.remotePort = 65536;
    require(!icm::isCurrent(stale) && !icm::canTerminate(stale), "invalid remote port accepted");
    stale = connection;
    stale.local.clear();
    require(!icm::isCurrent(stale) && !icm::canTerminate(stale), "missing local address accepted");
    return datagram;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa)) return 1;
    try {
        if (argc == 3 && std::wstring(argv[1]) == L"--loopback-child") {
            runChild(argv[2]);
            WSACleanup();
            return 0;
        }
        require(argc == 1, "unexpected test arguments");
        checkSameExecutable();
        for (bool v6 : {false, true}) {
            auto closed = checkFamily(v6);
            std::wstring error;
            const auto display = icm::scanForDisplay(error);
            require(error.empty() && std::find(display.begin(), display.end(), closed) == display.end(),
                    "closed UDP endpoint survived display refresh");
            require(!icm::isCurrent(closed), "closed endpoint still current");
            std::printf("IPv%d loopback, display refresh, process identity and stale checks passed.\n", v6 ? 6 : 4);
        }
        WSACleanup();
        // The GUI does not need WSAStartup for table enumeration and address conversion.
        using Clock = std::chrono::steady_clock;
        for (auto read : {&icm::scan, &icm::scanForDisplay}) {
            auto start = Clock::now();
            for (int n = 0; n < 10; ++n) {
                std::wstring error;
                auto rows = read(error);
                require(error.empty() && !rows.empty(), "scan failed");
                for (auto& row : rows) require(!row.local.empty(), "address formatting failed");
            }
            auto ms = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
            std::printf("Average over 10 read-only %s snapshots: %.2f ms.\n",
                        read == &icm::scan ? "fresh" : "display", ms / 10);
        }
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%s (WSA error %d)\n", e.what(), WSAGetLastError());
        return 1;
    }
    return 0;
}
