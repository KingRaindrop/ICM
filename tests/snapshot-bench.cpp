// Same-process comparison with a v1.0.4 checkout. No network access or GUI.
#define icm baseline
#include <model.h>
#undef icm
#include "../src/model.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <stdexcept>
#include <tuple>
#include <type_traits>
#include <utility>

#ifdef COUNT_ALLOCATIONS
// Only the untimed run replaces new. These are cumulative requested bytes,
// excluding allocator overhead, not live process memory or working set.
struct Totals { size_t bytes{}, calls{}; };
static Totals totals;
void* operator new(size_t n) {
    void* p = std::malloc(n ? n : 1);
    if (!p) throw std::bad_alloc{};
    ++totals.calls;
    totals.bytes += n;
    return p;
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, size_t) noexcept { std::free(p); }
#endif

namespace {
using Old = baseline::Connection;
using New = icm::Connection;
struct OldImage { std::wstring name, path; };

template<class Image>
auto images(unsigned processes) {
    std::vector<Image> cache;
    cache.reserve(processes);
    for (unsigned i = 0; i < processes; ++i) {
        auto name = L"Application-" + std::to_wstring(i) + L".exe";
        auto path = LR"(C:\Program Files\Example Applications\bin\x64\)" + name;
        cache.push_back(Image{std::move(name), std::move(path)});
    }
    return cache;
}

template<class Row>
__declspec(noinline) auto snapshot(unsigned n, const auto& cache) {
    std::vector<Row> rows;
    rows.reserve(n);
    for (unsigned k = 0; k < n; ++k) {
        const unsigned i = (7919 * k + 7) % n;
        const unsigned id = i % static_cast<unsigned>(cache.size());
        Row c;
        c.pid = 2000 + 4 * id;
        c.birth = 100000 + id;
        c.tcp = i % 5 != 0;
        c.v6 = i % 4 == 0;
        c.state = !c.tcp ? 0 : i % 7 ? 5 : 2;
        c.local = c.v6 ? L"2001:db8::1" : L"192.0.2.1";
        c.localPort = 40000 + i;
        if (c.state == 5) {
            c.remote = c.v6 ? L"2001:db8:1::2" : L"203.0.113.2";
            c.remotePort = 443;
        }
        if constexpr (std::is_same_v<Row, Old>) {
            c.name = cache[id].name;
            c.path = cache[id].path;
        } else c.image = cache[id];
        rows.push_back(std::move(c));
    }
    return rows;
}

auto endpoint(const auto& c) {
    return std::tie(c.pid,c.birth,c.state,c.tcp,c.v6,c.local,c.localPort,c.remote,c.remotePort);
}
auto counts(const auto& v) { return std::tie(v.processes,v.established,v.udp,v.listen); }
void require(bool ok) { if (!ok) throw std::runtime_error("Different results"); }

// Exercise the Windows name comparison, priority ties, filters and both
// projections with the same inputs as the previous implementation.
void verifyOrdering() {
    const std::array names{L"", L"应用.exe", L"App.exe", L"APP.exe",
                           L"app-long.exe", L"工具.exe", L"ä.exe", L"Ä.exe"};
    auto old = snapshot<Old>(256, images<OldImage>(8));
    auto current = snapshot<New>(256, images<icm::ProcessImage>(8));
    const std::array remote{L"127.0.0.1", L"::1", L"::ffff:127.0.0.1", L"203.0.113.3"};
    for (size_t i = 0; i < old.size(); ++i) {
        auto& a = old[i];
        auto& b = current[i];
        a.name = names[(a.pid - 2000) / 4];
        a.path = a.name.empty() ? L"" : L"C:\\测试\\" + a.name;
        b.image = {a.name, a.path};
        if (a.state == 5) a.remote = b.remote = remote[(i / 3) % remote.size()];
    }
    for (int sort = -1; sort <= 5; ++sort)
    for (bool desc : {false, true})
    for (int filter = 0; filter <= 4; ++filter)
    for (const auto* query : {L"", L"APP", L"工具", L"127."})
    for (bool groups : {false, true}) {
        auto a = baseline::project(old, query, filter, sort, desc, 0, {},
            groups ? baseline::ViewKind::Groups : baseline::ViewKind::Rows);
        auto b = icm::project(current, query, filter, sort, desc, 0, {},
            groups ? icm::ViewKind::Groups : icm::ViewKind::Rows);
        require(counts(a) == counts(b) && a.rows == b.rows && a.groups.size() == b.groups.size());
        auto group = [](const auto& g) { return std::tie(g.first, g.tcp, g.udp, g.established, g.total); };
        for (size_t i = 0; i < a.groups.size(); ++i)
            require(group(a.groups[i]) == group(b.groups[i]));
    }
    std::puts("PASS: 560 differential projection cases including Unicode, name ties and loopback.");
}

#ifndef COUNT_ALLOCATIONS
constexpr unsigned samples = 61;
volatile size_t sink;
double elapsed(const auto& operation) {
    using Clock = std::chrono::steady_clock;
    const auto start = Clock::now();
    sink = operation(); // Includes destruction of temporary snapshots and views.
    return std::chrono::duration<double, std::micro>(Clock::now() - start).count();
}

void timing(const char* stage, const auto& old, const auto& current) {
    std::array<double, samples> a{}, b{};
    for (unsigned i = 0; i < samples + 6; ++i) {
        const unsigned slot = i < 6 ? 0 : i - 6;
        if (i % 2) { a[slot] = elapsed(old); b[slot] = elapsed(current); }
        else { b[slot] = elapsed(current); a[slot] = elapsed(old); }
    }
    std::sort(a.begin(),a.end());
    std::sort(b.begin(),b.end());
    constexpr auto m = samples/2, p = (samples*95+99)/100-1;
    std::printf(" %-10s %9.2f %9.2f %9.2f %9.2f %6.2fx\n",stage,a[m],b[m],a[p],b[p],a[m]/b[m]);
}
#endif

void measure(unsigned n, unsigned pids) {
    std::printf("%u rows, %u PIDs\n",n,pids);
#ifdef COUNT_ALLOCATIONS
    totals = {};
#endif
    const auto old = images<OldImage>(pids);
#ifdef COUNT_ALLOCATIONS
    const auto oldCache = std::exchange(totals,Totals{});
#endif
    const auto current = images<icm::ProcessImage>(pids);
#ifdef COUNT_ALLOCATIONS
    const auto newCache = std::exchange(totals,Totals{});
#endif
    const auto a = snapshot<Old>(n,old);
#ifdef COUNT_ALLOCATIONS
    const auto before = std::exchange(totals,Totals{});
#endif
    const auto b = snapshot<New>(n,current);
#ifdef COUNT_ALLOCATIONS
    const auto after = totals;
    std::printf("  warm rows %zu -> %zu calls, %zu -> %zu bytes; cache setup %zu -> %zu bytes\n",
        before.calls,after.calls,before.bytes,after.bytes,oldCache.bytes,newCache.bytes);
#endif
    require(a.size() == n && b.size() == n);
    for (unsigned i = 0; i < n; ++i)
        require(endpoint(a[i]) == endpoint(b[i]) && a[i].name == b[i].name() && a[i].path == b[i].path());
    const auto projectA = [&]{return baseline::project(a,L"",0,-1,false);};
    const auto projectB = [&]{return icm::project(b,L"",0,-1,false);};
    const auto va = projectA();
    const auto vb = projectB();
    require(va.processes == pids && counts(va) == counts(vb) && va.rows == vb.rows && va.rows.size() == n);
    const auto a2 = snapshot<Old>(n,old);
    const auto b2 = snapshot<New>(n,current);
    require(a == a2 && b == b2);
#ifndef COUNT_ALLOCATIONS
    timing("snapshot",[&]{return snapshot<Old>(n,old).size();},[&]{return snapshot<New>(n,current).size();});
    timing("equal",[&]{return a == a2;},[&]{return b == b2;});
    timing("project",[&]{return projectA().rows.size();},[&]{return projectB().rows.size();});
#endif
}
} // namespace

int main() try {
#ifdef COUNT_ALLOCATIONS
    std::puts("Untimed allocation requests. Per-PID cache setup reported separately.");
#else
    verifyOrdering();
    std::printf("MSVC %d x64 /O2, cached metadata, 6 warmups, %u alternating pairs, microseconds\n",_MSC_VER,samples);
    std::puts(" Stage        old p50   new p50   old p95   new p95   speedup");
#endif
    measure(256,64);
    measure(10000,1);
    measure(10000,100);
    measure(10000,10000);
    std::puts("PASS: rows, names, paths, sorted indices, counts and equality match.");
} catch (const std::exception& e) {
    std::fprintf(stderr,"Benchmark failed: %s\n",e.what());
    return 1;
}
