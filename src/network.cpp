#include "network.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>

#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <iterator>
#include <memory>
#include <new>
#include <optional>
#include <unordered_map>

namespace icm {
namespace {

struct ProcessInfo {
    unsigned long long birth{};
    ProcessImage image;
    unsigned long long seen{}, pathTime{};
    unsigned lastTable{};
};

using ProcessHandle = std::unique_ptr<void, decltype(&CloseHandle)>;

ProcessHandle openProcess(unsigned pid) {
    return {OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid), CloseHandle};
}

unsigned long long creationTime(HANDLE process) {
    FILETIME created{}, exited{}, kernel{}, user{};
    if (!process || !GetProcessTimes(process, &created, &exited, &kernel, &user)) return 0;
    return (static_cast<unsigned long long>(created.dwHighDateTime) << 32) | created.dwLowDateTime;
}

void describe(ProcessInfo& info, unsigned pid, ULONGLONG now) {
    if (pid == 0 || pid == 4) {
        static const ProcessImage system{L"System", {}}, unowned{L"无所属进程", {}};
        info.image = pid ? system : unowned;
        return;
    }
    auto handle = openProcess(pid);
    const auto birth = creationTime(handle.get());
    // A PID alone can identify a different process on the next refresh.
    // Never keep a previous name/path after a failed identity check.
    if (birth && birth == info.birth && !info.image.path().empty() && now - info.pathTime < 30000)
        return;
    static const ProcessImage unknown{L"未知进程", {}};
    info = {birth, unknown};
    if (!handle) return;
    std::wstring fullPath;
    wchar_t path[MAX_PATH];
    DWORD size = MAX_PATH;
    if (QueryFullProcessImageNameW(handle.get(), 0, path, &size)) {
        fullPath.assign(path, size);
    } else {
        if (GetLastError() != ERROR_INSUFFICIENT_BUFFER) return;
        size = 32768;
        std::wstring longPath(size, L'\0');
        if (!QueryFullProcessImageNameW(handle.get(), 0, longPath.data(), &size)) return;
        fullPath.assign(longPath.data(), size);
    }
    auto name = fullPath.substr(fullPath.find_last_of(L'\\') + 1);
    info.image = {std::move(name), std::move(fullPath)};
    info.pathTime = now;
}

std::wstring address(const void* bytes, bool v6, DWORD scope = 0) {
    wchar_t text[INET6_ADDRSTRLEN]{};
    if (!InetNtopW(v6 ? AF_INET6 : AF_INET, bytes, text, INET6_ADDRSTRLEN)) return {};
    if (scope) return std::wstring(text) + L"%" + std::to_wstring(ntohl(scope));
    return text;
}

// Adjacent sockets often share a local address. Keep just one successful
// conversion per table, including the IPv6 scope, with no heap-backed key.
template<bool V6>
struct LocalAddress {
    unsigned char bytes[V6 ? 16 : 4]{};
    DWORD scope{};
    wchar_t text[INET6_ADDRSTRLEN + 11]{}; // Optional '%' and ten DWORD digits.

    std::wstring get(const void* src, DWORD zone = 0) {
        if (text[0] && zone == scope && !std::memcmp(bytes, src, sizeof(bytes))) return text;
        if (!InetNtopW(V6 ? AF_INET6 : AF_INET, src, text, INET6_ADDRSTRLEN)) {
            text[0] = 0;
            return {};
        }
        if (zone) {
            auto pos = std::wcslen(text);
            text[pos++] = L'%';
            if (_ultow_s(ntohl(zone), text + pos, std::size(text) - pos, 10)) {
                text[0] = 0;
                return {};
            }
        }
        std::memcpy(bytes, src, sizeof(bytes));
        scope = zone;
        return text;
    }
};

template<bool Tcp, bool V6, class Row>
Connection endpoint(const Row& row, LocalAddress<V6>& local) {
    Connection c;
    c.tcp = Tcp;
    c.v6 = V6;
    c.pid = row.dwOwningPid;
    c.localPort = ntohs(static_cast<u_short>(row.dwLocalPort));
    if constexpr (V6) c.local = local.get(row.ucLocalAddr, row.dwLocalScopeId);
    else c.local = local.get(&row.dwLocalAddr);
    if constexpr (Tcp) {
        c.state = row.dwState;
        if (c.state != MIB_TCP_STATE_LISTEN) {
            c.remotePort = ntohs(static_cast<u_short>(row.dwRemotePort));
            if constexpr (V6) c.remote = address(row.ucRemoteAddr, true, row.dwRemoteScopeId);
            else c.remote = address(&row.dwRemoteAddr, false);
        }
    }
    return c;
}

// IP Helper accepts a DWORD size. Keep the old scratch buffer available for
// the other protocol tables if the requested growth cannot be satisfied.
bool growTable(std::vector<std::byte>& buffer, DWORD size) {
    constexpr DWORD headroom = 4096;
    size = std::max(size, static_cast<DWORD>(buffer.size()));
    if (size > MAXDWORD - headroom) return false;
    try {
        buffer.resize(static_cast<size_t>(size) + headroom);
    } catch (const std::bad_alloc&) {
        return false;
    }
    return true;
}

template<bool Tcp, bool V6>
DWORD queryTable(void* buffer, DWORD* size) {
    constexpr auto family = V6 ? AF_INET6 : AF_INET;
    if constexpr (Tcp)
        return GetExtendedTcpTable(buffer, size, FALSE, family, TCP_TABLE_OWNER_PID_ALL, 0);
    else
        return GetExtendedUdpTable(buffer, size, FALSE, family, UDP_TABLE_OWNER_PID, 0);
}

// A size probe is only a hint. The real reads below still validate each
// table and sample its process identities in the original order.
template<bool Tcp, bool V6, class Table>
size_t estimateTableRows() {
    DWORD bytes = 0;
    constexpr auto header = offsetof(Table, table);
    if (queryTable<Tcp, V6>(nullptr, &bytes) != ERROR_INSUFFICIENT_BUFFER || bytes < header)
        return 0;
    return (bytes - header) / sizeof(Table::table[0]);
}

template<bool Tcp, bool V6, class Table, class Visitor>
DWORD visitTable(std::vector<std::byte>& buffer, unsigned onlyPid, Visitor& visit) {
    constexpr int attempts = 5;
    for (int attempt = 1; ; ++attempt) {
        DWORD size = static_cast<DWORD>(buffer.size());
        const DWORD result = queryTable<Tcp, V6>(buffer.data(), &size);
        if (result == ERROR_INSUFFICIENT_BUFFER) {
            if (attempt == attempts) return result;
            if (!growTable(buffer, size)) return ERROR_NOT_ENOUGH_MEMORY;
            continue;
        }
        if (result != NO_ERROR) return result;
        // A successful call may leave padding or the original buffer size.
        // Require only that the header and every claimed row fit.
        constexpr auto header = offsetof(Table, table);
        if (size < header || size > buffer.size()) return ERROR_INVALID_DATA;
        const auto* table = reinterpret_cast<const Table*>(buffer.data());
        if (table->dwNumEntries > (size - header) / sizeof(table->table[0]))
            return ERROR_INVALID_DATA;
        LocalAddress<V6> local;
        for (DWORD i = 0; i < table->dwNumEntries; ++i) {
            const auto& row = table->table[i];
            if (!onlyPid || row.dwOwningPid == onlyPid) {
                if (!visit(endpoint<Tcp, V6>(row, local), table->dwNumEntries - i)) break;
            }
        }
        return NO_ERROR;
    }
}

template<class Visitor>
DWORD visitEndpoints(std::vector<std::byte>& buffer, bool tcp, bool v6, unsigned pid, Visitor visit) {
    if (tcp) {
        if (v6) return visitTable<true, true, MIB_TCP6TABLE_OWNER_PID>(buffer, pid, visit);
        return visitTable<true, false, MIB_TCPTABLE_OWNER_PID>(buffer, pid, visit);
    }
    if (v6) return visitTable<false, true, MIB_UDP6TABLE_OWNER_PID>(buffer, pid, visit);
    return visitTable<false, false, MIB_UDPTABLE_OWNER_PID>(buffer, pid, visit);
}

bool hasAddresses(const Connection& c) {
    return !c.local.empty() && (!c.tcp || c.state == MIB_TCP_STATE_LISTEN || !c.remote.empty());
}

bool matchesCurrent(const Connection& c, HANDLE process) {
    if (!c.pid || !c.birth || !hasAddresses(c) || creationTime(process) != c.birth) return false;
    bool found = false;
    std::vector<std::byte> buffer(16384);
    auto error = visitEndpoints(buffer, c.tcp, c.v6, c.pid, [&](const Connection& now, DWORD) {
        found = now.state == c.state && now.localPort == c.localPort && now.remotePort == c.remotePort
            && now.local == c.local && now.remote == c.remote;
        return !found;
    });
    return error == NO_ERROR && found;
}

struct ScanBuffers {
    std::vector<std::byte> table = std::vector<std::byte>(16384);
    std::unordered_map<unsigned, ProcessInfo> processes;
    unsigned long long generation{};
    size_t reserveRows{256};
    size_t previousRows{};
    unsigned sparseScans{};
    static constexpr size_t maxHint = 16 * 1024 * 1024 / sizeof(Connection);

    void compactProcesses() {
        // Erasing stale PIDs does not shrink the bucket array on MSVC.
        // Ignore short dips and keep the live images and their refresh times.
        if (processes.bucket_count() < 1024 || processes.size() >= processes.bucket_count() / 8) {
            sparseScans = 0;
            return;
        }
        if (++sparseScans < 4) return;
        sparseScans = 0;
        try {
            decltype(processes) smaller;
            smaller.reserve(processes.size());
            smaller.insert(processes.begin(), processes.end());
            processes.swap(smaller);
        } catch (const std::bad_alloc&) {
            // Compaction is optional. Retry after another four sparse scans.
        }
    }

    void recordSize(size_t rows) {
        // Beyond the normal 16K hint, require two consecutive large scans.
        // Cap speculative row storage at 16 MiB and shrink on the first drop.
        const auto confirmed = std::min(rows, previousRows);
        reserveRows = confirmed > 16384
            ? std::min(confirmed + confirmed / 8, maxHint)
            : std::clamp<size_t>(rows + rows / 8, 64, 16384);
        previousRows = rows;
    }

    void growRows(std::vector<Connection>& rows, size_t remaining, unsigned tableIndex) {
        // The table bounds have been checked. Grow by its remaining rows
        // instead of a geometric step which could greatly exceed the data.
        if (remaining > rows.max_size() - rows.size()) throw std::bad_alloc{};
        const auto needed = rows.size() + remaining;
        // On large reads, use current table sizes even on a cold start.
        // Wait for the whole estimate to fit the speculative budget instead
        // of reserving a near-full vector that the next table must copy.
        size_t hint = rows.empty() ? reserveRows : 0;
        if (tableIndex < 4 && std::max(needed, hint) >= 32768) {
            size_t extra = 0;
            if (tableIndex < 2) extra += estimateTableRows<true, true, MIB_TCP6TABLE_OWNER_PID>();
            if (tableIndex < 3) extra += estimateTableRows<false, false, MIB_UDPTABLE_OWNER_PID>();
            extra += estimateTableRows<false, true, MIB_UDP6TABLE_OWNER_PID>();
            // Later tables may change between sizing and reading. Leave
            // headroom even when almost every row was in the first table.
            const auto margin = (needed + extra) / 16;
            hint = extra <= maxHint ? needed + std::min(maxHint, extra + margin) : 0;
        }
        if (hint > needed) {
            try {
                rows.reserve(hint);
                return;
            } catch (const std::bad_alloc&) {
                reserveRows = 0;
                previousRows = 0; // A smaller snapshot can still fit.
            }
        }
        rows.reserve(needed);
    }
};

std::optional<ScanBuffers>& displayCache() {
    thread_local std::optional<ScanBuffers> cache;
    return cache;
}

std::vector<Connection> snapshot(std::wstring& error, ScanBuffers& buffers) {
    error.clear();
    const auto generation = ++buffers.generation;
    const auto now = GetTickCount64();
    std::vector<Connection> result;
    unsigned table{};
    bool missingAddress{};
    struct Run {
        size_t start{};
        ProcessImage recovered;
    };
    std::optional<std::unordered_map<unsigned, Run>> changed;
    auto collect = [&](Connection c, DWORD remaining) {
        auto& info = buffers.processes[c.pid];
        // The four tables are independent OS snapshots. A PID can be reused
        // between them. Recheck once per PID per table, never once per socket.
        const bool seen = info.seen == generation;
        if (!seen || (c.pid > 4 && info.lastTable != table)) {
            const auto previousBirth = info.birth;
            const auto previousImage = seen && !previousBirth ? info.image : ProcessImage{};
            const bool missingPath = seen && previousBirth && info.image.path().empty();
            describe(info, c.pid, now);
            if (seen && (previousBirth != info.birth || (!info.birth && previousImage != info.image))) {
                if (!changed) changed.emplace();
                (*changed)[c.pid] = {result.size(), {}};
            } else if (missingPath && !info.image.path().empty()) {
                // A later table recovered the path for the same creation time.
                // Backfill only this uninterrupted run, never a recycled PID.
                if (!changed) changed.emplace();
                (*changed)[c.pid].recovered = info.image;
            }
            info.seen = generation;
            info.lastTable = table;
        }
        // Even a row whose address conversion failed may reveal PID reuse.
        // Keep the identity check above, then skip only the incomplete row.
        if (!hasAddresses(c)) {
            missingAddress = true;
            return true;
        }
        c.birth = info.birth;
        c.image = info.image;
        if (result.size() == result.capacity()) buffers.growRows(result, remaining, table);
        result.push_back(std::move(c));
        return true;
    };
    for (bool tcp : {true, false}) {
        for (bool v6 : {false, true}) {
            ++table;
            missingAddress = false;
            auto code = visitEndpoints(buffers.table, tcp, v6, 0, collect);
            if (missingAddress) code = ERROR_INVALID_DATA;
            if (code == NO_ERROR) continue;
            if (!error.empty()) error += L"；";
            error += tcp ? L"TCP" : L"UDP";
            error += v6 ? L"v6" : L"v4";
            error += L" 读取失败（" + std::to_wstring(code) + L"）";
        }
    }
    if (changed) {
        // An unreadable identity may appear identical before and after PID
        // reuse. Only keep the last uninterrupted run of rows for each PID.
        size_t kept = 0;
        for (size_t i = 0; i < result.size(); ++i) {
            const auto run = changed->find(result[i].pid);
            if (run != changed->end()) {
                if (i < run->second.start) continue;
                if (!run->second.recovered.path().empty()) result[i].image = run->second.recovered;
            }
            if (kept != i) result[kept] = std::move(result[i]);
            ++kept;
        }
        result.resize(kept);
    }
    return result;
}

} // namespace

std::vector<Connection> scan(std::wstring& error) {
    ScanBuffers fresh;
    return snapshot(error, fresh);
}

std::vector<Connection> scanForDisplay(std::wstring& error) {
    // Retain neither process handles nor prior connection snapshots.
    auto& cache = displayCache();
    if (!cache) cache.emplace();
    auto& buffers = *cache;
    std::vector<Connection> rows;
    try {
        rows = snapshot(error, buffers);
    } catch (const std::bad_alloc&) {
        // The actual rows could not fit. Release incomplete process state
        // and large scratch buffers before the UI retries with a clean cache.
        cache.reset();
        throw;
    }
    std::erase_if(buffers.processes, [&](const auto& entry) {
        const auto& info = entry.second;
        return info.seen != buffers.generation || !info.birth || info.image.path().empty();
    });
    buffers.recordSize(rows.size());
    if (buffers.table.capacity() > 256 * 1024 && rows.size() < buffers.table.capacity() / 128)
        cache.reset();
    else
        buffers.compactProcesses();
    return rows;
}

void releaseDisplayCache() {
    displayCache().reset();
}

std::wstring stateName(const Connection& c) {
    if (!c.tcp) return L"UDP 端点";
    switch (c.state) {
    case MIB_TCP_STATE_CLOSED:     return L"已关闭";
    case MIB_TCP_STATE_LISTEN:     return L"监听中";
    case MIB_TCP_STATE_SYN_SENT:   return L"连接中";
    case MIB_TCP_STATE_SYN_RCVD:   return L"等待握手";
    case MIB_TCP_STATE_ESTAB:      return L"已连接";
    case MIB_TCP_STATE_FIN_WAIT1:  return L"等待确认";
    case MIB_TCP_STATE_FIN_WAIT2:  return L"等待断开";
    case MIB_TCP_STATE_CLOSE_WAIT: return L"等待关闭";
    case MIB_TCP_STATE_CLOSING:    return L"关闭中";
    case MIB_TCP_STATE_LAST_ACK:   return L"最终确认";
    case MIB_TCP_STATE_TIME_WAIT:  return L"延时等待";
    case MIB_TCP_STATE_DELETE_TCB: return L"已终止";
    default:                       return L"未知状态";
    }
}

bool canTerminate(const Connection& c) {
    return c.tcp && !c.v6 && c.state == MIB_TCP_STATE_ESTAB && c.pid > 4 && c.birth
        && !c.local.empty() && !c.remote.empty()
        && c.localPort && c.localPort <= 65535 && c.remotePort && c.remotePort <= 65535;
}

bool isCurrent(const Connection& c) {
    auto process = openProcess(c.pid);
    return matchesCurrent(c, process.get());
}

std::wstring terminateTcp(const Connection& c) {
    if (!canTerminate(c)) return L"只能终止可核验所属进程的已连接 IPv4 TCP 会话。";
    MIB_TCPROW row{};
    row.dwState = MIB_TCP_STATE_DELETE_TCB;
    row.dwLocalPort = htons(static_cast<u_short>(c.localPort));
    row.dwRemotePort = htons(static_cast<u_short>(c.remotePort));
    if (InetPtonW(AF_INET, c.local.c_str(), &row.dwLocalAddr) != 1
        || InetPtonW(AF_INET, c.remote.c_str(), &row.dwRemoteAddr) != 1)
        return L"IPv4 地址格式无效。";

    // SetTcpEntry only identifies a connection by its four-tuple. Re-read the
    // owner table immediately before the call, keeping the process handle open.
    auto process = openProcess(c.pid);
    if (!matchesCurrent(c, process.get())) return L"连接或进程已变化，已取消终止。";
    const auto code = SetTcpEntry(&row);
    if (code == NO_ERROR) return {};
    if (code == ERROR_ACCESS_DENIED || code == ERROR_MR_MID_NOT_FOUND)
        return L"权限不足，请使用管理员权限终止连接。";
    return L"终止失败，连接可能已经断开（" + std::to_wstring(code) + L"）。";
}

} // namespace icm
