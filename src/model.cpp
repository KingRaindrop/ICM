#include "model.h"

#include <windows.h>
#include <algorithm>
#include <cstdlib>
#include <optional>
#include <tuple>
#include <unordered_map>
#include <unordered_set>

namespace icm {
namespace {
using std::wstring;

void formatEndpoint(wstring& out, const wstring& address, unsigned port, bool v6) {
    if (address.empty()) {
        out = L"—";
        return;
    }
    out.clear();
    if (v6) out += L'[';
    out += address;
    if (v6) out += L']';
    out += L':';
    wchar_t digits[16];
    _ultow_s(port, digits, 10);
    out += digits;
}

wstring endpoint(const wstring& address, unsigned port, bool v6) {
    wstring text;
    formatEndpoint(text, address, port, v6);
    return text;
}

bool established(const Connection& c) { return c.tcp && c.state == 5; }
bool listening(const Connection& c) { return c.tcp && c.state == 2; }

bool accepts(const Connection& c, int filter) {
    switch (filter) {
    case 1: return established(c);
    case 2: return c.tcp;
    case 3: return !c.tcp;
    case 4: return listening(c);
    default: return true;
    }
}

struct SearchScratch {
    wstring endpoint;
    const wstring* lastPath{};
    bool lastHit{};
    std::optional<std::unordered_map<const wstring*, bool>> interleaved;

    // Each shared string is immutable for the life of this projection.
    // Remember adjacent matches without allocation. Only add a table when
    // a PID recurs after a different long path, never for one-off processes.
    bool matchesLongPath(const wstring& path, bool repeatedPid, const auto& contains) {
        if (lastPath == &path) return lastHit;
        if (lastPath && repeatedPid) {
            if (!interleaved) interleaved.emplace();
            auto [entry, inserted] = interleaved->try_emplace(&path);
            if (inserted) entry->second = contains(path);
            lastHit = entry->second;
        } else {
            lastHit = contains(path);
        }
        lastPath = &path;
        return lastHit;
    }
};

bool matches(const Connection& c, const wstring& query, bool repeatedPid, SearchScratch& scratch) {
    if (query.empty()) return true;
    auto contains = [&](const wstring& text) {
        return text.size() >= query.size() && FindStringOrdinal(FIND_FROMSTART,
            text.c_str(), static_cast<int>(text.size()), query.c_str(),
            static_cast<int>(query.size()), TRUE) >= 0;
    };
    if (contains(c.name())) return true;
    const auto& path = c.path();
    if (path.size() < MAX_PATH) {
        if (contains(path)) return true;
    } else if (path.size() >= query.size() && scratch.matchesLongPath(path, repeatedPid, contains)) return true;
    if (contains(std::to_wstring(c.pid))) return true;
    formatEndpoint(scratch.endpoint, c.local, c.localPort, c.v6);
    if (contains(scratch.endpoint)) return true;
    if (c.remote.empty()) return false;
    formatEndpoint(scratch.endpoint, c.remote, c.remotePort, c.v6);
    return contains(scratch.endpoint);
}

unsigned char priority(const Connection& c) {
    if (!established(c)) return 2;
    return c.remote == L"::1" || c.remote.starts_with(L"127.") || c.remote.starts_with(L"::ffff:127.")
        ? 1 : 0;
}

template<class T>
int order(const T& a, const T& b) { return a < b ? -1 : b < a ? 1 : 0; }

int compareName(const Connection& a, const Connection& b) {
    const auto& left = a.name();
    const auto& right = b.name();
    if (&left == &right) return 0;
    return CompareStringOrdinal(left.data(), static_cast<int>(left.size()),
                                right.data(), static_cast<int>(right.size()), TRUE) - CSTR_EQUAL;
}

bool withinPriority(const Connection& a, const Connection& b, bool namesEqual = false) {
    if (!namesEqual) {
        if (int delta = compareName(a, b)) return delta < 0;
    }
    // API row order is not stable. Always break ties by process and endpoints.
    return std::tie(a.pid, a.tcp, a.v6, a.local, a.localPort, a.remote, a.remotePort, a.state)
         < std::tie(b.pid, b.tcp, b.v6, b.local, b.localPort, b.remote, b.remotePort, b.state);
}

bool defaultOrder(const Connection& a, const Connection& b, bool namesEqual = false) {
    if (int delta = order(priority(a), priority(b))) return delta < 0;
    return withinPriority(a, b, namesEqual);
}

int compareColumn(const Connection& a, const Connection& b, int sort) {
    switch (sort) {
    case 0: return compareName(a, b);
    case 1: return order(a.pid, b.pid);
    case 2: return order(std::pair{!a.tcp, a.v6}, std::pair{!b.tcp, b.v6});
    case 3: return order(std::tie(a.local, a.localPort), std::tie(b.local, b.localPort));
    case 4: return order(std::tie(a.remote, a.remotePort), std::tie(b.remote, b.remotePort));
    case 5: return order(a.state, b.state);
    default: return 0;
    }
}
} // namespace

wstring localText(const Connection& c) { return endpoint(c.local, c.localPort, c.v6); }
wstring remoteText(const Connection& c) { return endpoint(c.remote, c.remotePort, c.v6); }

View project(const std::vector<Connection>& source, const wstring& query,
             int filter, int sort, bool descending, unsigned onlyPid, const wstring& onlyPath,
             ViewKind kind) {
    View view;
    if (source.empty()) return view;
    const auto tally = [&](const Connection& c) {
        view.established += established(c);
        view.listen += listening(c);
        view.udp += !c.tcp;
    };
    // No search result or borrowed image reference survives a projection.
    SearchScratch scratch;
    const auto hit = [&](const Connection& c, bool repeatedPid) {
        return onlyPath.empty() ? matches(c, query, repeatedPid, scratch) :
            CompareStringOrdinal(onlyPath.c_str(), -1, c.path().c_str(), -1, TRUE) == CSTR_EQUAL;
    };

    if (kind == ViewKind::Rows) {
        std::unordered_set<unsigned> pids;
        view.rows.reserve(source.size());
        // Protocol and state have many ties. Cache the default tie-breaker
        // only for these columns and the default view.
        const bool cacheRank = sort < 0 || sort == 2 || sort == 5;
        std::vector<unsigned char> ranks;
        if (cacheRank) ranks.resize(source.size());
        for (std::size_t i = 0; i < source.size(); ++i) {
            const auto& c = source[i];
            tally(c);
            const bool repeatedPid = c.pid && !pids.insert(c.pid).second;
            if ((!onlyPid || c.pid == onlyPid) && accepts(c, filter) && hit(c, repeatedPid)) {
                if (cacheRank) ranks[i] = priority(c);
                view.rows.push_back(i);
            }
        }
        view.processes = static_cast<unsigned>(pids.size());
        const auto ranked = [&](std::size_t lhs, std::size_t rhs) {
            if (ranks[lhs] != ranks[rhs]) return ranks[lhs] < ranks[rhs];
            return withinPriority(source[lhs], source[rhs]);
        };
        if (sort < 0) {
            std::sort(view.rows.begin(), view.rows.end(), ranked);
        } else {
            std::sort(view.rows.begin(), view.rows.end(), [&](std::size_t lhs, std::size_t rhs) {
                const auto& a = source[lhs];
                const auto& b = source[rhs];
                if (int delta = compareColumn(a, b, sort)) return descending ? delta > 0 : delta < 0;
                return cacheRank ? ranked(lhs, rhs) : defaultOrder(a, b, sort == 0);
            });
        }
        return view;
    }

    struct Bucket {
        Group group;
        bool matched{};
    };
    std::unordered_map<unsigned, Bucket> buckets;
    for (std::size_t i = 0; i < source.size(); ++i) {
        const auto& c = source[i];
        tally(c);
        if (!c.pid) continue;
        auto& bucket = buckets[c.pid];
        // The representative and counts always cover the entire process.
        auto& g = bucket.group;
        if (!bucket.matched) bucket.matched = hit(c, g.total != 0);
        if (!g.total || defaultOrder(c, source[g.first])) g.first = i;
        ++g.total;
        g.tcp += c.tcp;
        g.udp += !c.tcp;
        g.established += established(c);
    }
    view.processes = static_cast<unsigned>(buckets.size());
    view.groups.reserve(buckets.size());
    for (const auto& [pid, bucket] : buckets) {
        if (bucket.matched) view.groups.push_back(bucket.group);
    }
    std::sort(view.groups.begin(), view.groups.end(), [&](const Group& a, const Group& b) {
        if (a.total != b.total) return a.total > b.total;
        const auto& left = source[a.first];
        const auto& right = source[b.first];
        if (int delta = compareName(left, right)) return delta < 0;
        return left.pid < right.pid;
    });
    return view;
}
} // namespace icm
