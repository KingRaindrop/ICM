#pragma once

#include "network.h"
#include <cstddef>

namespace icm {

enum class ViewKind { Rows, Groups };

struct Group {
    std::size_t first{};
    unsigned tcp{}, udp{}, established{}, total{};
    bool operator==(const Group&) const = default;
};

// Both rows and Group::first index the source snapshot. Rebuild the view
// whenever the source is replaced or reordered. Keep selections as Connection values.
struct View {
    std::vector<std::size_t> rows;
    std::vector<Group> groups;
    unsigned established{}, udp{}, listen{}, processes{};
};

// Only the requested list is built. Counts describe the entire snapshot.
// Protocol, sort and PID only affect rows. Any matching row includes its group.
View project(const std::vector<Connection>& source, const std::wstring& query,
             int filter, int sort, bool descending, unsigned onlyPid = 0,
             const std::wstring& onlyPath = {}, ViewKind kind = ViewKind::Rows);
std::wstring localText(const Connection& c);
std::wstring remoteText(const Connection& c);

} // namespace icm
