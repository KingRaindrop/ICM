#include "model.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <algorithm>
#include <array>
#include <cstdlib>
#include <cwchar>
#include <tuple>
#include <unordered_map>

// Standalone model tests also use the system's numeric IP parser.
#pragma comment(lib, "ws2_32.lib")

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

struct Search {
    const wstring& query;
    const wstring& exactPath;
    wstring endpoint;
    bool checkPid{}, checkEndpoint{};

    Search(const wstring& text, const wstring& path) : query(text), exactPath(path) {
        if (query.empty() || !path.empty()) return;
        checkPid = query.size() <= 10 && query.find_first_not_of(L"0123456789") == wstring::npos;
        // IP Helper returns numeric addresses and scope IDs. Keep A-F for
        // IPv6 and fall back to ordinal comparison for non-ASCII input.
        checkEndpoint = checkPid || std::none_of(query.begin(), query.end(), [](wchar_t ch) {
            return (ch >= L'g' && ch <= L'z') || (ch >= L'G' && ch <= L'Z');
        });
    }

    bool contains(const wstring& text) const {
        return text.size() >= query.size() && FindStringOrdinal(FIND_FROMSTART,
            text.c_str(), static_cast<int>(text.size()), query.c_str(),
            static_cast<int>(query.size()), TRUE) >= 0;
    }
};

struct AllImages {
    bool matches(const Connection&, Search&) const { return true; }
};

// Reuse the PID table already needed for counts and groups. Check the
// immutable image identity as well, even when a PID appears more than once.
struct ImageMatch {
    const wstring* path{};
    bool hit{};

    bool matches(const Connection& c, Search& search) {
        if (path != &c.path()) {
            path = &c.path();
            if (!search.exactPath.empty())
                hit = CompareStringOrdinal(search.exactPath.c_str(), -1, path->c_str(), -1, TRUE) == CSTR_EQUAL;
            else
                hit = search.contains(c.name()) || search.contains(*path) ||
                      (search.checkPid && search.contains(std::to_wstring(c.pid)));
        }
        if (hit || !search.checkEndpoint) return hit;
        formatEndpoint(search.endpoint, c.local, c.localPort, c.v6);
        if (search.contains(search.endpoint)) return true;
        if (c.remote.empty()) return false;
        formatEndpoint(search.endpoint, c.remote, c.remotePort, c.v6);
        return search.contains(search.endpoint);
    }
};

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

struct AddressKey {
    enum Family { Empty, IPv4, IPv6, Invalid } family{};
    std::array<unsigned char, 16> bytes{};
    unsigned scope{};
    auto operator<=>(const AddressKey&) const = default;
};

AddressKey addressKey(const wstring& text) {
    if (text.empty()) return {};
    constexpr AddressKey invalid{AddressKey::Invalid};
    if (text.find(L'\0') != wstring::npos) return invalid;
    const bool v6 = text.find(L':') != wstring::npos;
    AddressKey key{v6 ? AddressKey::IPv6 : AddressKey::IPv4};
    const wchar_t* address = text.c_str();
    wchar_t unscoped[INET6_ADDRSTRLEN];
    if (const auto zone = text.find(L'%'); zone != wstring::npos) {
        if (!v6 || zone >= std::size(unscoped) || zone + 1 == text.size()) return invalid;
        for (auto i = zone + 1; i < text.size(); ++i) {
            const unsigned digit = text[i] - L'0';
            if (digit > 9 || key.scope > (MAXDWORD - digit) / 10) return invalid;
            key.scope = key.scope * 10 + digit;
        }
        std::wmemcpy(unscoped, address, zone);
        unscoped[zone] = L'\0';
        address = unscoped;
    }
    // Network byte order also sorts IPv6 compression and mapped IPv4 correctly.
    if (InetPtonW(v6 ? AF_INET6 : AF_INET, address, key.bytes.data()) != 1) return invalid;
    return key;
}

void sortAddresses(std::vector<std::size_t>& rows, const std::vector<Connection>& source,
                   bool remote, bool descending) {
    if (rows.size() < 2) return;
    const auto address = remote ? &Connection::remote : &Connection::local;
    const auto port = remote ? &Connection::remotePort : &Connection::localPort;
    // Decode only the matching endpoints of the selected column.
    struct Entry { std::size_t index; AddressKey key; };
    std::vector<Entry> entries;
    entries.reserve(rows.size());
    if (remote) {
        for (const auto i : rows) entries.push_back({i, addressKey(source[i].remote)});
    } else {
        // Many connections share the same adapter. Keep the last local key
        // per family for this projection only, including the full scope ID.
        struct Cached { const wstring* text{}; AddressKey key{}; };
        Cached last[2]{};
        for (const auto i : rows) {
            const auto& c = source[i];
            auto& cached = last[c.v6];
            if (!cached.text || *cached.text != c.local) {
                cached.text = &c.local;
                cached.key = addressKey(c.local);
            }
            entries.push_back({i, cached.key});
        }
    }
    std::sort(entries.begin(), entries.end(), [&](const Entry& left, const Entry& right) {
        if (auto delta = left.key <=> right.key; delta != 0) return descending ? delta > 0 : delta < 0;
        const auto& a = source[left.index];
        const auto& b = source[right.index];
        if (left.key.family == AddressKey::Invalid) {
            if (int delta = order(a.*address, b.*address)) return descending ? delta > 0 : delta < 0;
        }
        if (int delta = order(a.*port, b.*port)) return descending ? delta > 0 : delta < 0;
        return defaultOrder(a, b);
    });
    for (std::size_t i = 0; i < entries.size(); ++i) rows[i] = entries[i].index;
}

int compareColumn(const Connection& a, const Connection& b, int sort) {
    switch (sort) {
    case 0: return compareName(a, b);
    case 1: return order(a.pid, b.pid);
    case 2: return order(std::pair{!a.tcp, a.v6}, std::pair{!b.tcp, b.v6});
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
    // Only allocate match state for a filtered projection. No borrowed
    // reference or result survives a change of query or snapshot.
    const auto collect = [&](const auto& visit) {
        if (query.empty() && onlyPath.empty()) visit(AllImages{});
        else visit(ImageMatch{});
    };
    Search search(query, onlyPath);

    if (kind == ViewKind::Rows) {
        // A large filtered snapshot can have very few matches, even when
        // the first several thousand rows all belong to the same process.
        // Reuse the rank bytes as match flags, then size the index exactly.
        const bool measure = source.size() > 4096 &&
            (filter || onlyPid || !query.empty() || !onlyPath.empty());
        if (!measure) view.rows.reserve(source.size());
        // Protocol and state have many ties. Cache the default tie-breaker
        // only for these columns and the default view.
        const bool cacheRank = sort < 0 || sort == 2 || sort == 5;
        std::vector<unsigned char> ranks;
        if (cacheRank || measure) ranks.resize(source.size());
        std::size_t matches = 0;
        collect([&](auto unowned) {
            std::unordered_map<unsigned, decltype(unowned)> pids;
            for (std::size_t i = 0; i < source.size(); ++i) {
                const auto& c = source[i];
                tally(c);
                auto& image = c.pid ? pids[c.pid] : unowned;
                if ((!onlyPid || c.pid == onlyPid) && accepts(c, filter) &&
                    image.matches(c, search)) {
                    if (cacheRank || measure)
                        ranks[i] = cacheRank ? static_cast<unsigned char>(priority(c) + 1) : 1;
                    if (measure) ++matches;
                    else view.rows.push_back(i);
                }
            }
            view.processes = static_cast<unsigned>(pids.size());
        });
        if (measure && matches) {
            view.rows.reserve(matches);
            for (std::size_t i = 0; i < ranks.size(); ++i)
                if (ranks[i]) view.rows.push_back(i);
        }
        const auto ranked = [&](std::size_t lhs, std::size_t rhs) {
            if (ranks[lhs] != ranks[rhs]) return ranks[lhs] < ranks[rhs];
            return withinPriority(source[lhs], source[rhs]);
        };
        if (sort < 0) {
            std::sort(view.rows.begin(), view.rows.end(), ranked);
        } else if (sort == 3 || sort == 4) {
            sortAddresses(view.rows, source, sort == 4, descending);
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

    collect([&](auto image) {
        struct Bucket {
            Group group;
            bool matched{};
            decltype(image) match;
        };
        std::unordered_map<unsigned, Bucket> buckets;
        std::size_t matches = 0;
        for (std::size_t i = 0; i < source.size(); ++i) {
            const auto& c = source[i];
            tally(c);
            if (!c.pid) continue;
            auto& bucket = buckets[c.pid];
            // The representative and counts always cover the entire process.
            auto& g = bucket.group;
            if (!bucket.matched && bucket.match.matches(c, search)) {
                bucket.matched = true;
                ++matches;
            }
            if (!g.total || defaultOrder(c, source[g.first])) g.first = i;
            ++g.total;
            g.tcp += c.tcp;
            g.udp += !c.tcp;
            g.established += established(c);
        }
        view.processes = static_cast<unsigned>(buckets.size());
        view.groups.reserve(matches);
        for (const auto& [pid, bucket] : buckets) {
            if (bucket.matched) view.groups.push_back(bucket.group);
        }
    });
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
