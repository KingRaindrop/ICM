#include "network.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>

#include <algorithm>
#include <cstddef>
#include <memory>
#include <unordered_map>

namespace icm {
namespace {

struct ProcessInfo {
    unsigned long long birth{};
    ProcessImage image;
    unsigned long long seen{}, pathTime{};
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

template<bool Tcp, bool V6, class Row>
Connection endpoint(const Row& row) {
    Connection c;
    c.tcp = Tcp;
    c.v6 = V6;
    c.pid = row.dwOwningPid;
    c.localPort = ntohs(static_cast<u_short>(row.dwLocalPort));
    if constexpr (V6) c.local = address(row.ucLocalAddr, true, row.dwLocalScopeId);
    else c.local = address(&row.dwLocalAddr, false);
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

// Use one scratch buffer for all four snapshots. The table may grow between
// sizing and retrieval, so leave some headroom and retry a bounded number of times.
template<bool Tcp, bool V6, class Table, class Visitor>
DWORD visitTable(std::vector<std::byte>& buffer, unsigned onlyPid, Visitor& visit) {
    constexpr auto family = V6 ? AF_INET6 : AF_INET;
    for (int attempt = 0; attempt < 5; ++attempt) {
        DWORD size = static_cast<DWORD>(buffer.size());
        DWORD result;
        if constexpr (Tcp)
            result = GetExtendedTcpTable(buffer.data(), &size, FALSE, family, TCP_TABLE_OWNER_PID_ALL, 0);
        else
            result = GetExtendedUdpTable(buffer.data(), &size, FALSE, family, UDP_TABLE_OWNER_PID, 0);
        if (result == ERROR_INSUFFICIENT_BUFFER) {
            buffer.resize(static_cast<size_t>(size) + 4096);
            continue;
        }
        if (result != NO_ERROR) return result;
        const auto* table = reinterpret_cast<const Table*>(buffer.data());
        for (DWORD i = 0; i < table->dwNumEntries; ++i) {
            const auto& row = table->table[i];
            if (!onlyPid || row.dwOwningPid == onlyPid) {
                if (!visit(endpoint<Tcp, V6>(row))) break;
            }
        }
        return NO_ERROR;
    }
    return ERROR_INSUFFICIENT_BUFFER;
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

bool matchesCurrent(const Connection& c, HANDLE process) {
    if (!c.pid || !c.birth || creationTime(process) != c.birth) return false;
    bool found = false;
    std::vector<std::byte> buffer(16384);
    auto error = visitEndpoints(buffer, c.tcp, c.v6, c.pid, [&](const Connection& now) {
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
};

std::vector<Connection> snapshot(std::wstring& error, ScanBuffers& buffers) {
    error.clear();
    const auto generation = ++buffers.generation;
    const auto now = GetTickCount64();
    std::vector<Connection> result;
    result.reserve(buffers.reserveRows);
    auto collect = [&](Connection c) {
        auto& info = buffers.processes[c.pid];
        if (info.seen != generation) {
            describe(info, c.pid, now);
            info.seen = generation;
        }
        c.birth = info.birth;
        c.image = info.image;
        result.push_back(std::move(c));
        return true;
    };
    for (bool tcp : {true, false}) {
        for (bool v6 : {false, true}) {
            auto code = visitEndpoints(buffers.table, tcp, v6, 0, collect);
            if (code == NO_ERROR) continue;
            if (!error.empty()) error += L"；";
            error += tcp ? L"TCP" : L"UDP";
            error += v6 ? L"v6" : L"v4";
            error += L" 读取失败（" + std::to_wstring(code) + L"）";
        }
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
    thread_local ScanBuffers buffers;
    auto rows = snapshot(error, buffers);
    std::erase_if(buffers.processes, [&](const auto& entry) {
        const auto& info = entry.second;
        return info.seen != buffers.generation || !info.birth || info.image.path().empty();
    });
    // Leave room for a few more rows but discard large, transient spikes.
    buffers.reserveRows = std::clamp<size_t>(rows.size() + rows.size()/8, 64, 16384);
    if (buffers.table.capacity() > 256 * 1024 && rows.size() < buffers.table.capacity() / 128)
        buffers.table = std::vector<std::byte>(16384);
    return rows;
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
