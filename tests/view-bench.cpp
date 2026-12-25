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
    std::array<icm::ProcessImage, processes> images;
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
auto previous(baseline::View (*fn)(Args...), const std::vector<baseline::Connection>& rows, bool grouped) {
    if constexpr (sizeof...(Args) == 8) {
        using Kind = std::tuple_element_t<7, std::tuple<Args...>>;
        return fn(rows, {}, 0, -1, false, 0, {}, grouped ? Kind::Groups : Kind::Rows);
    } else {
        return baseline::project(rows, L"", 0, -1, false);
    }
}

void verify(const baseline::View& old, const std::vector<baseline::Connection>& before, const icm::View& now,
            const std::vector<icm::Connection>& source, bool grouped) {
    constexpr bool indexed = std::is_same_v<decltype(old.rows)::value_type, std::size_t>;
    const auto lookup = [&](const auto& item) -> const baseline::Connection& {
        if constexpr (indexed) return before.at(item);
        else return item;
    };
    if (counts(old) != counts(now) || old.rows.size() != (indexed && grouped ? 0 : source.size()) ||
        old.groups.size() != (indexed && !grouped ? 0 : processes) || now.rows.size() != (grouped ? 0 : source.size()) ||
        now.groups.size() != (grouped ? processes : 0))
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

void measure(unsigned count) {
    const auto before = snapshot<baseline::Connection>(count);
    const auto after = snapshot<icm::Connection>(count);
    for (bool grouped : {false, true}) {
        const auto old = [&] { return previous(&baseline::project, before, grouped); };
        const auto kind = grouped ? icm::ViewKind::Groups : icm::ViewKind::Rows;
        const auto current = [&] { return icm::project(after, L"", 0, -1, false, 0, {}, kind); };
        verify(old(), before, current(), after, grouped);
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
                    count, grouped ? "Processes" : "Connections", a[median], b[median],
                    a[p95], b[p95], a[median] / b[median]);
    }
}
} // namespace

int main() try {
    std::printf("MSVC %d x64 /O2, %u PIDs, %u warmups, %u alternating pairs per case\n",
                _MSC_VER, processes, warmups, samples);
    std::puts("Default sort, no filter. project() only, microseconds. Ratio = old/new median.");
    std::puts(" Rows Page           Old p50    New p50    Old p95    New p95    Ratio");
    measure(1000);
    measure(10000);
    std::puts("PASS: ordered rows, process groups and counts match the baseline.");
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "Benchmark failed: %s\n", e.what());
    return 1;
}
