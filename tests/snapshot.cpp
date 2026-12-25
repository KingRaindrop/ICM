// Model PID reuse between independent protocol tables. Every OS query used
// by the scanner is stubbed, including the TCP mutation entry point.
#include "../src/model.h"
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#include <array>
#include <cassert>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <new>

// Reject only the deliberately huge scratch requests in this isolated test.
// A regression in DWORD handling must never try to allocate several GiB.
constexpr DWORD largeRequest = 1024 * 1024;
static unsigned blocked{};
static bool limitScratch{};
void* operator new(size_t n) {
    if (limitScratch && n >= largeRequest) {
        ++blocked;
        throw std::bad_alloc{};
    }
    if (auto p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc{};
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, size_t) noexcept { std::free(p); }

namespace fake {
struct Instance { DWORD birth; const wchar_t* name; };
constexpr Instance a{40, L"A.exe"}, b{50, L"B.exe"};
std::array<Instance, 4> tables{};
unsigned current{}, opened{}, closed{}, paths{};
enum class Reply { Normal, Retry, Exhausted, NoMemory, Overflow, ShortHeader, Truncated, BadCount, BadSize };
Reply reply{};
unsigned target{}, attempts{};
unsigned addressIndex{}, failedAddresses{};
bool connectedFirst{}, denyProcess{};
ULONGLONG now{};
ULONGLONG ticks() { return now; }
PCWSTR WSAAPI ntop(INT family, const void* bytes, PWSTR text, size_t capacity) {
    if (current == target && (failedAddresses & (1u << addressIndex++))) {
        SetLastError(WSAEFAULT);
        return nullptr;
    }
    return InetNtopW(family, bytes, text, capacity);
}

template<class Table>
DWORD read(void* buffer, DWORD* bytes, unsigned table) {
    current = table;
    addressIndex = 0;
    if (table == target && reply != Reply::Normal) {
        ++attempts;
        if ((reply == Reply::Retry || reply == Reply::Exhausted) && attempts < 5) {
            *bytes += 8192;
            return ERROR_INSUFFICIENT_BUFFER;
        }
        if (reply == Reply::NoMemory || reply == Reply::Overflow || reply == Reply::Exhausted) {
            *bytes = reply == Reply::Overflow ? MAXDWORD : largeRequest;
            return ERROR_INSUFFICIENT_BUFFER;
        }
    }
    auto* data = static_cast<Table*>(buffer);
    assert(*bytes >= sizeof(Table) + 5 * sizeof(data->table[0]));
    data->dwNumEntries = 0;
    for (DWORD pid : {100u, 100u, 200u, 300u, 0u, 4u}) {
        auto& row = data->table[data->dwNumEntries++];
        row = {};
        row.dwOwningPid = pid;
        row.dwLocalPort = htons(static_cast<u_short>(8000 + table * 10 + data->dwNumEntries));
        if constexpr (requires { row.dwState; }) {
            row.dwState = MIB_TCP_STATE_LISTEN;
            if (connectedFirst && data->dwNumEntries == 1) {
                row.dwState = MIB_TCP_STATE_ESTAB;
                row.dwRemotePort = htons(443);
            }
        }
    }
    if (table == target) {
        constexpr DWORD header = offsetof(Table, table);
        constexpr DWORD used = header + 6 * sizeof(data->table[0]);
        if (reply == Reply::Retry) *bytes = used + 32; // Successful call with padding.
        if (reply == Reply::ShortHeader) *bytes = header - 1;
        if (reply == Reply::Truncated) *bytes = used - 1;
        if (reply == Reply::BadCount) data->dwNumEntries = MAXDWORD;
        if (reply == Reply::BadSize) ++*bytes;
    }
    return NO_ERROR;
}
DWORD tcp(void* p, DWORD* size, BOOL, ULONG family, TCP_TABLE_CLASS, ULONG) {
    return family == AF_INET ? read<MIB_TCPTABLE_OWNER_PID>(p, size, 0)
                             : read<MIB_TCP6TABLE_OWNER_PID>(p, size, 1);
}
DWORD udp(void* p, DWORD* size, BOOL, ULONG family, UDP_TABLE_CLASS, ULONG) {
    return family == AF_INET ? read<MIB_UDPTABLE_OWNER_PID>(p, size, 2)
                             : read<MIB_UDP6TABLE_OWNER_PID>(p, size, 3);
}
HANDLE open(DWORD, BOOL, DWORD pid) {
    assert(pid == 100 || pid == 200 || pid == 300);
    if (pid == 100 && denyProcess) return nullptr;
    if (pid == 300) return nullptr; // Permanently inaccessible service.
    ++opened;
    return reinterpret_cast<HANDLE>(static_cast<ULONG_PTR>(pid));
}
BOOL close(HANDLE) { ++closed; return TRUE; }
Instance image(HANDLE h) {
    return reinterpret_cast<ULONG_PTR>(h) == 100 ? tables[current] : Instance{60, L"Stable.exe"};
}
BOOL times(HANDLE h, FILETIME* created, FILETIME*, FILETIME*, FILETIME*) {
    created->dwLowDateTime = image(h).birth;
    return created->dwLowDateTime != 0;
}
BOOL name(HANDLE h, DWORD, wchar_t* dst, DWORD* length) {
    ++paths;
    if (!image(h).name) {
        SetLastError(ERROR_ACCESS_DENIED);
        return FALSE;
    }
    swprintf_s(dst, *length, L"C:\\%ls", image(h).name);
    *length = static_cast<DWORD>(wcslen(dst));
    return TRUE;
}
DWORD neverTerminate(MIB_TCPROW*) { std::abort(); }
}

#define OpenProcess fake::open
#define CloseHandle fake::close
#define GetProcessTimes fake::times
#define QueryFullProcessImageNameW fake::name
#define GetExtendedTcpTable fake::tcp
#define GetExtendedUdpTable fake::udp
#define GetTickCount64 fake::ticks
#define InetNtopW fake::ntop
#define SetTcpEntry fake::neverTerminate
#include "../src/network.cpp"

void checkAddressFailures() {
    using namespace icm;
    fake::connectedFirst = true;
    for (auto read : {scan, scanForDisplay}) {
        fake::tables.fill(fake::a);
        std::wstring error;
        const auto saved = read(error);
        assert(error.empty() && saved.size() == 24);
        for (unsigned table = 0; table < 4; ++table) {
            fake::target = table;
            const auto& target = saved[6 * table];
            for (unsigned field = 0; field < (target.tcp ? 2u : 1u); ++field) {
                fake::failedAddresses = 1u << field;
                const auto rows = read(error);
                const wchar_t* labels[] = {L"TCPv4", L"TCPv6", L"UDPv4", L"UDPv6"};
                assert(error.starts_with(labels[table]) && rows.size() == saved.size() - 1);
                auto expected = saved;
                expected.erase(expected.begin() + 6 * table);
                assert(rows == expected);
                auto broken = target;
                (field ? broken.remote : broken.local).clear();
                assert(!isCurrent(broken) && !isCurrent(target));
                fake::failedAddresses = 0;
                assert(isCurrent(target) && read(error) == saved && error.empty());
            }
        }
        // A new instance whose only two rows fail conversion still retires
        // the earlier process, including its rows from healthy tables.
        fake::tables.back() = fake::b;
        fake::failedAddresses = 3;
        const auto rows = read(error);
        assert(rows.size() == 16 && error.starts_with(L"UDPv6"));
        for (const auto& row : rows) assert(row.pid != 100);
        fake::failedAddresses = 0;
        releaseDisplayCache();
    }
    fake::connectedFirst = false;
    assert(fake::opened == fake::closed);
}

void checkCacheRecovery() {
    using namespace icm;
    std::wstring error;
    fake::tables.fill(fake::a);
    const auto saved = scanForDisplay(error);
    assert(saved.front().path() == L"C:\\A.exe");
    fake::tables.fill({fake::a.birth, nullptr});
    fake::now += 29999;
    assert(scanForDisplay(error) == saved);
    ++fake::now;
    const auto expired = scanForDisplay(error);
    assert(expired.front().birth == fake::a.birth && expired.front().path().empty());
    fake::tables.fill(fake::a);
    assert(scanForDisplay(error) == saved);
    fake::denyProcess = true;
    const auto denied = scanForDisplay(error);
    assert(!denied.front().birth && denied.front().path().empty());
    fake::denyProcess = false;
    fake::tables.fill(fake::b);
    const auto current = scanForDisplay(error);
    assert(current.front().birth == fake::b.birth && current.front().path() == L"C:\\B.exe");
    assert(saved.front().path() == L"C:\\A.exe" && fake::opened == fake::closed);
    releaseDisplayCache();
}

int main() {
    using namespace icm;
    using fake::a;
    using fake::b;
    for (auto read : {scan, scanForDisplay}) {
        auto check = [&](std::array<fake::Instance, 4> entries, unsigned firstTable) {
            fake::tables = entries;
            fake::opened = fake::closed = fake::paths = 0;
            std::wstring error;
            auto rows = read(error);
            assert(error.empty() && fake::opened == 8 && fake::closed == fake::opened);
            const auto current = entries.back();
            const auto total = 2 * (4 - firstTable);
            assert(rows.size() == 16 + total);
            auto view = project(rows, {}, 0, -1, false, 100);
            assert(view.rows.size() == total);
            for (auto index : view.rows) {
                const auto& c = rows[index];
                assert(c.birth == current.birth && c.name() == current.name);
                assert(c.localPort >= 8000 + 10 * firstTable);
            }
            assert(project(rows, {}, 0, -1, false, 200).rows.size() == 4);
            assert(project(rows, {}, 0, -1, false, 300).rows.size() == 4);
            auto groups = project(rows, {}, 0, -1, false, 0, {}, ViewKind::Groups);
            assert(groups.groups.size() == 4);
            for (const auto& group : groups.groups)
                assert(group.total == (rows[group.first].pid == 100 ? total : 4));
            return rows;
        };
        const auto saved = check({a, a, a, a}, 0);
        assert(fake::paths == 2);
        check({a, a, b, b}, 2);
        assert(fake::paths == (read == scan ? 3u : 1u));
        assert(project(saved, {}, 0, -1, false, 0, L"C:\\A.exe").rows.size() == 8);
        check({a, b, b, b}, 1);
        check({a, a, a, {50, L"A.exe"}}, 3); // Same path, new process.
        constexpr fake::Instance noTime{0, L"A.exe"};
        check({noTime, noTime, noTime, noTime}, 0);
        check({noTime, noTime, noTime, {0, L"B.exe"}}, 3);
        check({noTime, a, a, a}, 1);
        check({a, noTime, noTime, noTime}, 1);
        // Equal endpoints of an identity sequence do not imply continuity.
        check({noTime, b, b, noTime}, 3);
        check({a, noTime, a, a}, 2);
        check({noTime, a, noTime, a}, 3);
        check({a, a, a, a}, 0);
        releaseDisplayCache();

        // A failed path query can recover while later protocol tables are
        // being scanned. Only the same verified instance may share that path.
        constexpr fake::Instance missing{a.birth, nullptr}, unknown{0, nullptr};
        const auto recovered = check({missing, missing, a, a}, 0);
        const auto matching = project(recovered, {}, 0, -1, false, 0, L"C:\\A.exe");
        assert(matching.rows.size() == 8);
        for (auto index : matching.rows)
            assert(&recovered[index].path() == &recovered[matching.rows.front()].path());
        releaseDisplayCache();
        check({missing, b, missing, a}, 2);
        releaseDisplayCache();
        check({missing, unknown, missing, a}, 2);
        releaseDisplayCache();
        check({missing, a, b, b}, 2);
        check({unknown, noTime, noTime, noTime}, 1);
        assert(project(recovered, {}, 0, -1, false, 0, L"C:\\A.exe").rows.size() == 8);
        releaseDisplayCache();
    }
    puts("PASS: cross-table PID reuse, stable and hidden processes, fresh and cached snapshots");

    using fake::Reply;
    fake::tables.fill(a);
    for (auto read : {scan, scanForDisplay}) for (unsigned table = 0; table < 4; ++table) {
        fake::target = table;
        for (auto reply : {Reply::Retry, Reply::Exhausted, Reply::NoMemory, Reply::Overflow,
                           Reply::ShortHeader, Reply::Truncated, Reply::BadCount, Reply::BadSize}) {
            releaseDisplayCache();
            fake::reply = reply;
            fake::attempts = blocked = 0;
            std::wstring error;
            limitScratch = true;
            const auto rows = read(error);
            limitScratch = false;
            assert(fake::attempts == (reply == Reply::Retry || reply == Reply::Exhausted ? 5u : 1u));
            assert(blocked == (reply == Reply::NoMemory ? 1u : 0u));
            if (reply == Reply::Retry) {
                assert(rows.size() == 24 && error.empty());
            } else {
                assert(rows.size() == 18);
                const wchar_t* labels[] = {L"TCPv4", L"TCPv6", L"UDPv4", L"UDPv6"};
                const auto code = reply == Reply::Exhausted ? ERROR_INSUFFICIENT_BUFFER :
                    reply == Reply::NoMemory || reply == Reply::Overflow ? ERROR_NOT_ENOUGH_MEMORY :
                    ERROR_INVALID_DATA;
                assert(error.starts_with(labels[table]) && error.find(std::to_wstring(code)) != error.npos);
                for (const auto& c : rows) assert((c.localPort - 8000) / 10 != table);
            }
            fake::reply = Reply::Normal;
            const auto fresh = read(error);
            assert(error.empty() && fresh.size() == 24 && fake::opened == fake::closed);
            // Even an exact first-row hit cannot verify a malformed table.
            if (reply == Reply::Truncated || reply == Reply::BadCount) {
                const auto& saved = fresh[table * 6];
                fake::reply = reply;
                assert(!isCurrent(saved));
                fake::reply = Reply::Normal;
                assert(isCurrent(saved) && fake::opened == fake::closed);
            }
        }
    }
    releaseDisplayCache();
    puts("PASS: bounded table retries, allocation failure, malformed replies and recovery");
    checkAddressFailures();
    checkCacheRecovery();
    puts("PASS: address conversion failures, PID reuse, cache expiration and access recovery");
}
