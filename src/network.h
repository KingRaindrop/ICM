#pragma once

#include <string>
#include <vector>

namespace icm {

struct Connection {
    bool tcp{}, v6{};
    unsigned pid{}, state{}, localPort{}, remotePort{};
    unsigned long long birth{};   // Process creation FILETIME, 0 when unavailable.
    std::wstring local, remote, name, path;
    bool operator==(const Connection&) const = default;
};

// A snapshot can be partial if an individual protocol table is unavailable.
// Management operations always use scan() for fresh process paths.
std::vector<Connection> scan(std::wstring& error);
// For successive UI refreshes on one thread only. Endpoint tables and
// process creation times are still queried on every call.
std::vector<Connection> scanForDisplay(std::wstring& error);
std::wstring stateName(const Connection& c);
bool canTerminate(const Connection& c);
bool isCurrent(const Connection& c);
std::wstring terminateTcp(const Connection& c);

} // namespace icm
