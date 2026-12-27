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

// Reject only the deliberately large requests in this isolated test.
// A regression in DWORD handling must never try to allocate several GiB.
constexpr DWORD largeRequest = 1024 * 1024;
static unsigned blocked{}, largeAllocations{};
static bool limitScratch{};
static size_t allocationLimit = largeRequest;
static size_t largeRowBytes{};
void* operator new(size_t n) {
    if (n >= largeRequest) ++largeAllocations;
    // Sum the large row allocations in a scan. This also bounds their
    // simultaneous size while a vector moves to new storage.
    if (n >= 6000000) largeRowBytes += n;
    if (limitScratch && n >= allocationLimit) {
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
unsigned current{}, opened{}, closed{}, paths{}, rowsPerTable{};
std::array<unsigned, 4> tableSizes{};
bool diversePids{};
enum class Reply { Normal, Retry, Exhausted, NoMemory, Overflow, ShortHeader, Truncated, BadCount, BadSize };
Reply reply{};
unsigned target{}, attempts{};
unsigned addressIndex{}, failedAddresses{}, conversions{};
bool connectedFirst{}, denyProcess{}, sharedLocals{};
ULONGLONG now{};
ULONGLONG ticks() { return now; }
PCWSTR WSAAPI ntop(INT family, const void* bytes, PWSTR text, size_t capacity) {
    ++conversions;
    if (current == target && addressIndex < 32 && (failedAddresses & (1u << addressIndex++))) {
        SetLastError(WSAEFAULT);
        return nullptr;
    }
    return InetNtopW(family, bytes, text, capacity);
}

unsigned sizeReads{};
enum class Probe { Normal, Fail, Overflow, GrowAfterProbe } probe{};
template<class Table>
DWORD read(void* buffer, DWORD* bytes, unsigned table) {
    const auto count = tableSizes[table] ? tableSizes[table] : rowsPerTable;
    if (!buffer) {
        // Sizing must not change the identity of the table being decoded.
        assert(!*bytes);
        ++sizeReads;
        if (probe == Probe::Fail) return ERROR_ACCESS_DENIED;
        unsigned estimate = count ? count : 6;
        if (probe == Probe::GrowAfterProbe && table == 3) --estimate;
        *bytes = probe == Probe::Overflow ? MAXDWORD :
            static_cast<DWORD>(offsetof(Table, table) + estimate * sizeof(Table::table[0]));
        return ERROR_INSUFFICIENT_BUFFER;
    }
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
    if (count) {
        const auto needed = static_cast<DWORD>(offsetof(Table, table) + count * sizeof(data->table[0]));
        if (*bytes < needed) {
            *bytes = needed;
            return ERROR_INSUFFICIENT_BUFFER;
        }
        data->dwNumEntries = count;
        for (unsigned i = 0; i < count; ++i) {
            auto& row = data->table[i];
            row = {};
            row.dwOwningPid = diversePids ? 1000 + table * count + i : 100;
            row.dwLocalPort = htons(static_cast<u_short>(6000 + i));
            if constexpr (requires { row.dwState; }) row.dwState = MIB_TCP_STATE_LISTEN;
        }
        return NO_ERROR;
    }
    assert(*bytes >= sizeof(Table) + 5 * sizeof(data->table[0]));
    data->dwNumEntries = 0;
    for (DWORD pid : {100u, 100u, 200u, 300u, 0u, 4u}) {
        auto& row = data->table[data->dwNumEntries++];
        row = {};
        row.dwOwningPid = pid;
        row.dwLocalPort = htons(static_cast<u_short>(8000 + table * 10 + data->dwNumEntries));
        // Keep separate inputs for per-call conversion faults. For the reuse
        // case, vary only scope between the first two pairs of IPv6 rows.
        const auto i = data->dwNumEntries - 1;
        const auto id = sharedLocals ? (i < 4 ? 1u : 2u) : i + 1;
        if constexpr (requires { row.dwLocalAddr; }) {
            row.dwLocalAddr = htonl(0xc0000200u + id);
        } else {
            row.ucLocalAddr[0] = 0xfe;
            row.ucLocalAddr[1] = 0x80;
            row.ucLocalAddr[15] = static_cast<UCHAR>(id);
            if (sharedLocals) row.dwLocalScopeId = htonl(i < 2 ? 3u : i < 4 ? MAXDWORD : 0u);
        }
        if constexpr (requires { row.dwState; }) {
            row.dwState = MIB_TCP_STATE_LISTEN;
            if (sharedLocals || (connectedFirst && data->dwNumEntries == 1)) {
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
    assert(pid == 100 || pid == 200 || pid == 300 || (diversePids && pid >= 1000));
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

void checkAddressReuse() {
    using namespace icm;
    fake::tables.fill(fake::a);
    fake::sharedLocals = true;
    for (auto read : {scan, scanForDisplay}) {
        std::wstring error;
        fake::conversions = 0;
        const auto saved = read(error);
        assert(error.empty() && saved.size() == 24);
        // Two local v4 and three local v6 runs per protocol. Every TCP
        // remote address must still be converted, even if all are equal.
        assert(fake::conversions == 2 * (2 + 3) + 12);
        for (unsigned i = 0; i < saved.size(); ++i) {
            const auto& row = saved[i];
            const auto pos = i % 6;
            assert(row.localPort == 8001 + i / 6 * 10 + pos);
            if (row.v6)
                assert(row.local == (pos < 2 ? L"fe80::1%3" : pos < 4 ? L"fe80::1%4294967295" : L"fe80::2"));
            else
                assert(row.local == (pos < 4 ? L"192.0.2.1" : L"192.0.2.2"));
            if (row.tcp) assert(row.remote == (row.v6 ? L"::" : L"0.0.0.0"));
        }
        for (unsigned table = 0; table < 4; ++table) {
            fake::target = table;
            fake::failedAddresses = 1;
            auto expected = saved;
            expected.erase(expected.begin() + 6 * table);
            // Only the first row is lost. The identical second address
            // must be retried even after a previous successful snapshot.
            assert(read(error) == expected && !error.empty());
            fake::failedAddresses = 0;
            assert(read(error) == saved && error.empty());
        }
        releaseDisplayCache();
    }
    fake::sharedLocals = false;
    assert(fake::opened == fake::closed);
    puts("PASS: per-table local address reuse, IPv6 scope changes, remote conversions and failed retries");
}

void checkRowReservation() {
    using namespace icm;
    releaseDisplayCache();
    fake::tables.fill(fake::a);
    std::wstring error;
    const auto small = scanForDisplay(error);
    assert(small.size() == 24 && error.empty());
    fake::rowsPerTable = 2500;
    assert(scanForDisplay(error).size() == 10000 && error.empty());
    // The previous estimate is now over 1 MiB. Only that estimate is
    // refused, and the next 24 rows must fit without a second large request.
    fake::rowsPerTable = 0;
    blocked = 0;
    limitScratch = true;
    for (int i = 0; i < 3; ++i) assert(scanForDisplay(error) == small && error.empty());
    assert(blocked == 1);

    // A genuine failure while appending rows must not return an incomplete
    // snapshot. The UI handles the exception and the next read starts clean.
    fake::rowsPerTable = 2500;
    try {
        (void)scanForDisplay(error);
        assert(false);
    } catch (const std::bad_alloc&) {
        assert(blocked == 2 && !displayCache());
    }
    fake::rowsPerTable = 0;
    assert(scanForDisplay(error) == small && error.empty());
    limitScratch = false;

    for (unsigned n : {40000u, 100000u}) {
        fake::rowsPerTable = n / 4;
        const auto first = scanForDisplay(error);
        assert(first.size() == n && error.empty());
        assert(displayCache()->reserveRows <= 16384);
        assert(scanForDisplay(error) == first && error.empty());
        largeAllocations = 0;
        const auto steady = scanForDisplay(error);
        assert(steady == first && error.empty() && largeAllocations == 1);
        fake::rowsPerTable = 0;
        assert(scanForDisplay(error) == small && error.empty());
        assert(!displayCache() || displayCache()->reserveRows <= 256);
    }
    ScanBuffers estimate;
    estimate.recordSize(500000);
    estimate.recordSize(500000);
    assert(estimate.reserveRows * sizeof(Connection) <= 16 * 1024 * 1024);
    // A 160K-row snapshot fits a single 21 MiB allocation. Geometric
    // growth from a saturated 16 MiB hint used to fail every third read.
    allocationLimit = 21u * 1024 * 1024;
    limitScratch = true;
    blocked = 0;
    for (unsigned n : {149796u, 149800u, 160000u}) {
        releaseDisplayCache();
        fake::rowsPerTable = n / 4;
        for (unsigned i = 0; i < 12; ++i) {
            largeAllocations = 0;
            const auto rows = scanForDisplay(error);
            assert(rows.size() == n && error.empty() && !blocked);
            assert(i < 2 || largeAllocations == 1);
        }
        fake::rowsPerTable = 0;
        assert(scanForDisplay(error) == small && error.empty());
        assert(!displayCache() || displayCache()->reserveRows <= 256);
    }
    limitScratch = false;
    allocationLimit = largeRequest;
    puts("PASS: 36 large scans around the 16 MiB hint cap under a 21 MiB allocation limit");
    assert(fake::opened == fake::closed);
    releaseDisplayCache();
    puts("PASS: refused row reservation, real allocation failure, sustained large snapshots and shrink");
}

void checkSkewedTables() {
    using namespace icm;
    fake::tables.fill(fake::a);
    std::wstring error;
    fake::sizeReads = 0;
    assert(scanForDisplay(error).size() == 24 && !fake::sizeReads && error.empty());
    for (const auto& shape : {std::array<unsigned, 4>{5000, 5000, 60000, 90000},
                              std::array<unsigned, 4>{20000, 20000, 60000, 60000},
                              std::array<unsigned, 4>{80000, 60000, 10000, 10000},
                              std::array<unsigned, 4>{10000, 10000, 60000, 80000}}) {
        releaseDisplayCache();
        fake::tableSizes = shape;
        // Cross the old 160K + 1/16 capacity boundary from a steady scan.
        constexpr unsigned changes[]{0,1,0,4096,0,9999,0,10000,0,10001,0,15000};
        for (unsigned i = 0; i < 36; ++i) {
            const unsigned extra = i < 12 ? 0 : changes[i % std::size(changes)];
            fake::tableSizes.back() = shape.back() + extra;
            largeRowBytes = 0;
            const auto rows = scanForDisplay(error);
            assert(error.empty() && rows.size() == 160000 + extra);
            assert(largeRowBytes >= rows.size() * sizeof(Connection) && largeRowBytes <= 30u * 1024 * 1024);
        }
    }
    assert(fake::sizeReads);
    // An earlier, smaller table must not force a near-full reservation
    // before the first batch of a larger, differently distributed snapshot.
    releaseDisplayCache();
    fake::tableSizes.fill(30000);
    for (int i = 0; i < 2; ++i) assert(scanForDisplay(error).size() == 120000 && error.empty());
    fake::tableSizes = {5000, 5000, 60000, 90000};
    largeRowBytes = 0;
    assert(scanForDisplay(error).size() == 160000 && error.empty());
    assert(largeRowBytes <= 30u * 1024 * 1024);
    releaseDisplayCache();
    fake::probe = fake::Probe::GrowAfterProbe;
    fake::tableSizes = {159980, 5, 5, 11};
    largeRowBytes = 0;
    assert(scanForDisplay(error).size() == 160001 && error.empty());
    assert(largeRowBytes <= 30u * 1024 * 1024);
    for (auto mode : {fake::Probe::Fail, fake::Probe::Overflow}) {
        releaseDisplayCache();
        fake::probe = mode;
        fake::tableSizes = {80000, 60000, 10000, 10000};
        const auto rows = scanForDisplay(error);
        assert(rows.size() == 160000 && error.empty());
    }
    fake::probe = fake::Probe::Normal;
    fake::tableSizes.fill(0);
    releaseDisplayCache();
    puts("PASS: 144 skewed 160K scans within 30 MiB of large row allocations, failed and oversized size hints");
}

void checkSparseCache() {
    using namespace icm;
    releaseDisplayCache();
    std::wstring error;
    for (unsigned round = 0; round < 2; ++round) {
        fake::rowsPerTable = 4000;
        fake::diversePids = true;
        assert(scanForDisplay(error).size() == 16000 && error.empty());
        const auto buckets = displayCache()->processes.bucket_count();
        assert(buckets >= 16000);
        fake::rowsPerTable = 1024;
        fake::diversePids = false;
        const auto saved = scanForDisplay(error);
        assert(saved.size() == 4096 && error.empty());
        const auto paths = fake::paths;
        // Rebound after three sparse scans. Only a sustained drop should
        // release the buckets, without invalidating the remaining image.
        for (unsigned i = 1; i < (round ? 15u : 3u); ++i) {
            assert(scanForDisplay(error) == saved && error.empty() && fake::paths == paths);
            assert(displayCache() && displayCache()->processes.size() == 1);
            const auto current = displayCache()->processes.bucket_count();
            assert(i < 3 ? current == buckets : current < 1024);
        }
    }
    assert(fake::opened == fake::closed);
    fake::rowsPerTable = 0;
    releaseDisplayCache();
    puts("PASS: transient and sustained PID cache sparsity with unchanged process images");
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
    checkAddressReuse();
    checkCacheRecovery();
    checkRowReservation();
    checkSkewedTables();
    checkSparseCache();
    puts("PASS: address conversion failures, PID reuse, cache expiration and access recovery");
    return 0;
}
