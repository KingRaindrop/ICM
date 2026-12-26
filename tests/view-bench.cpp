// The baseline model is compiled with /Dicm=baseline and its include path first.
#define icm baseline
#include <model.h>
#undef icm
#include "../src/model.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <stdexcept>
#include <tuple>
#include <type_traits>

namespace {
constexpr unsigned processes = 100;
constexpr unsigned warmups = 6;
constexpr unsigned samples = 101;

template<class Row>
std::vector<Row> snapshot(unsigned count) {
    std::vector<Row> rows;
    rows.reserve(count);
    // When the baseline also supports shared process strings, use its own
    // namespace's image type. Older versions store the two strings directly.
    const auto makeImages = []<class T>() {
        if constexpr (requires(T row) { row.image; })
            return std::array<decltype(T{}.image), processes>{};
        else return std::array<icm::ProcessImage, processes>{};
    };
    auto images = makeImages.template operator()<Row>();
    for (unsigned id = 0; id < processes; ++id) {
        const auto name = L"Browser-" + std::to_wstring(id) + L".exe";
        images[id] = {name, L"C:\\Program Files\\Sample Apps\\" + name};
    }
    for (unsigned n = 0; n < count; ++n) {
        // Permute both test sizes without a random generator or a sorted input.
        unsigned i = (7919 * n + 7) % count;
        unsigned id = i % processes;
        unsigned kind = (id + i / processes) % 10;
        auto& c = rows.emplace_back();
        c.pid = 2000 + id * 4;
        c.birth = 100000 + id;
        if constexpr (requires { c.image; }) c.image = images[id];
        else {
            c.name = images[id].name();
            c.path = images[id].path();
        }
        c.tcp = kind < 8;
        c.v6 = i % 4 == 0;
        c.state = !c.tcp ? 0 : kind ? 5 : 2;
        c.local = c.v6 ? L"2001:db8::1" : L"192.0.2.1";
        c.localPort = 40000 + i;
        if (c.state == 5) {
            c.remote = (c.v6 ? L"2001:db8:1::" : L"203.0.113.") + std::to_wstring(i % 200 + 1);
            c.remotePort = 443;
        }
    }
    return rows;
}

auto fields(const auto& c) {
    auto endpoints = std::tie(c.tcp, c.v6, c.pid, c.state, c.localPort, c.remotePort,
                              c.birth, c.local, c.remote);
    if constexpr (requires { c.image; })
        return std::tuple_cat(endpoints, std::tie(c.name(), c.path()));
    else
        return std::tuple_cat(endpoints, std::tie(c.name, c.path));
}

auto counts(const auto& v) {
    return std::tie(v.established, v.udp, v.listen, v.processes);
}

// 1.0.1 projected both pages and returned row copies. The indexed model in
// 1.0.4 instead accepts ViewKind as its last argument and builds one page.
template<class... Args>
auto previous(baseline::View (*fn)(Args...), const std::vector<baseline::Connection>& rows, bool grouped,
              const std::wstring& query, int sort) {
    if constexpr (sizeof...(Args) == 8) {
        using Kind = std::tuple_element_t<7, std::tuple<Args...>>;
        return fn(rows, query, 0, sort, false, 0, {}, grouped ? Kind::Groups : Kind::Rows);
    } else {
        return baseline::project(rows, query, 0, sort, false);
    }
}

void verify(const baseline::View& old, const std::vector<baseline::Connection>& before, const icm::View& now,
            const std::vector<icm::Connection>& source, bool grouped) {
    constexpr bool indexed = std::is_same_v<decltype(old.rows)::value_type, std::size_t>;
    const auto lookup = [&](const auto& item) -> const baseline::Connection& {
        if constexpr (indexed) return before.at(item);
        else return item;
    };
    if (counts(old) != counts(now) || (!grouped && old.rows.size() != now.rows.size()) ||
        (grouped && old.groups.size() != now.groups.size()) ||
        (grouped ? !now.rows.empty() : !now.groups.empty()) ||
        (indexed && (grouped ? !old.rows.empty() : !old.groups.empty())))
        throw std::runtime_error("View counts differ");
    for (std::size_t i = 0; i < now.rows.size(); ++i)
        if (fields(lookup(old.rows[i])) != fields(source.at(now.rows[i])))
            throw std::runtime_error("Sorted rows differ");
    for (std::size_t i = 0; i < now.groups.size(); ++i) {
        const auto& a = old.groups[i];
        const auto& b = now.groups[i];
        if (fields(lookup(a.first)) != fields(source.at(b.first)) ||
            std::tie(a.tcp, a.udp, a.established, a.total) != std::tie(b.tcp, b.udp, b.established, b.total))
            throw std::runtime_error("Process groups differ");
    }
}

// Time the public projection call, excluding generation, verification and destruction.
double elapsed(const auto& project) {
    using Clock = std::chrono::steady_clock;
    const auto start = Clock::now();
    const auto view = project();
    const auto end = Clock::now();
    if (view.processes != processes) throw std::runtime_error("Unexpected process count");
    return std::chrono::duration<double, std::micro>(end - start).count();
}

// Older releases sorted IP text lexically. Keep their existing benchmark
// cases comparable and run the new cases only against numeric baselines.
bool numericBaseline() {
    std::vector<baseline::Connection> rows(2);
    rows[0].local = L"192.0.2.10";
    rows[1].local = L"192.0.2.2";
    const auto view = previous(&baseline::project, rows, false, {}, 3);
    return [](const auto& item) {
        if constexpr (std::is_integral_v<std::decay_t<decltype(item)>>) return item == 1;
        else return item.local == L"192.0.2.2";
    }(view.rows.at(0));
}

enum class Local { Shared, Adapters, Unique };

void localAddresses(auto& rows, Local pattern) {
    constexpr unsigned scopes[]{2, 10, 22, 100};
    for (std::size_t n = 0; n < rows.size(); ++n) {
        auto& row = rows[n];
        if (pattern == Local::Adapters) {
            const auto id = std::to_wstring(scopes[(n / 32) % std::size(scopes)]);
            row.local = row.v6 ? L"fe80::1%" + id : L"192.0.2." + id;
        } else {
            const auto i = row.localPort - 40000;
            row.local = row.v6 ? L"2001:db8::" + std::to_wstring(i)
                               : L"10.1." + std::to_wstring(i / 250) + L"." + std::to_wstring(i % 250 + 1);
        }
    }
}

void measure(unsigned count, bool numeric) {
    auto before = snapshot<baseline::Connection>(count);
    auto after = snapshot<icm::Connection>(count);
    struct Scenario { const char* name; bool groups; int sort; const wchar_t* search; Local pattern{Local::Shared}; };
    const Scenario cases[] = {
        {"Connections", false, -1, L""}, {"Processes", true, -1, L""},
        {"Protocol", false, 2, L""}, {"State", false, 5, L""},
        {"Port", false, -1, L":443"}, {"Address", false, -1, L"203.0.113."},
        {"NoMatch", false, -1, L"no-such-exe"}, {"Name", false, -1, L"Browser-20"},
        {"PID", false, -1, L"2040"}, {"IPv6", false, -1, L"db8:1::"},
        {"GroupMiss", true, -1, L"example"},
        {"Local", false, 3, L""}, {"Remote", false, 4, L""},
        {"Adapters", false, 3, L"", Local::Adapters}, {"Unique", false, 3, L"", Local::Unique}
    };
    for (const auto& s : cases) {
        if (!numeric && (s.sort == 3 || s.sort == 4)) continue;
        if (s.pattern != Local::Shared) {
            localAddresses(before, s.pattern);
            localAddresses(after, s.pattern);
        }
        const std::wstring query = s.search;
        const auto old = [&] { return previous(&baseline::project, before, s.groups, query, s.sort); };
        const auto kind = s.groups ? icm::ViewKind::Groups : icm::ViewKind::Rows;
        const auto current = [&] { return icm::project(after, query, 0, s.sort, false, 0, {}, kind); };
        const auto expected = current();
        if (query.empty() && (s.groups ? expected.groups.size()!=processes : expected.rows.size()!=after.size()))
            throw std::runtime_error("Incomplete unfiltered projection");
        verify(old(), before, expected, after, s.groups);
        std::array<double, samples> a{}, b{};
        for (unsigned i = 0; i < warmups + samples; ++i) {
            double x, y;
            if (i % 2) { x = elapsed(old); y = elapsed(current); }
            else { y = elapsed(current); x = elapsed(old); }
            if (i >= warmups) {
                a[i - warmups] = x;
                b[i - warmups] = y;
            }
        }
        std::sort(a.begin(), a.end());
        std::sort(b.begin(), b.end());
        constexpr unsigned median = samples / 2;
        constexpr unsigned p95 = (samples * 95 + 99) / 100 - 1;
        std::printf("%5u %-11s %10.2f %10.2f %10.2f %10.2f %8.2fx\n",
                    count, s.name, a[median], b[median],
                    a[p95], b[p95], a[median] / b[median]);
    }
}
} // namespace

int main() try {
    std::printf("MSVC %d x64 /O2, %u PIDs, %u warmups, %u alternating pairs per case\n",
                _MSC_VER, processes, warmups, samples);
    std::puts("project() only, microseconds. Ratio = old/new median.");
    std::puts(" Rows Page           Old p50    New p50    Old p95    New p95    Ratio");
    const bool numeric = numericBaseline();
    if (!numeric) std::puts("SKIP: baseline does not use numeric address sorting.");
    measure(1000, numeric);
    measure(10000, numeric);
    std::puts("PASS: ordered rows, process groups and counts match the baseline.");
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "Benchmark failed: %s\n", e.what());
    return 1;
}
