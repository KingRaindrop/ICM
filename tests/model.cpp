#include "../src/model.h"
#include <cassert>
#include <cstdio>

using namespace icm;

int main() {
    Connection local{true, false, 40, 5, 57000, 8080, 100,
        L"127.0.0.1", L"127.0.0.1", {L"Browser.exe", L"C:\\Apps\\Browser.exe"}};
    Connection web{true, false, 40, 5, 57001, 443, 100,
        L"192.0.2.2", L"203.0.113.3", local.image};
    Connection udp{false, true, 40, 0, 1024, 0, 100,
        L"::", L"", local.image};
    Connection listen{true, true, 314, 2, 6000, 0, 101,
        L"::1", L"", {L"agent.exe", L"C:\\程序\\agent.exe"}};
    Connection loop6{true, true, 314, 5, 6000, 51389, 101,
        L"::1", L"::1", listen.image};
    Connection exited{true, false, 0, 11, 57002, 443, 0,
        L"192.0.2.2", L"203.0.113.3", {L"无所属进程", L""}};
    // A selection must outlive the snapshot even if the PID is reused.
    std::vector<Connection> refresh{web};
    refresh[0].image = {web.name(), web.path()};
    assert(refresh[0] == web);
    const Connection saved = refresh[0];
    refresh[0].image = {L"renamed.exe", saved.path()};
    assert(refresh[0] != saved);
    refresh[0].image = {saved.name(), L"C:\\Other\\Browser.exe"};
    assert(refresh[0] != saved);
    assert(project(refresh, {}, 0, -1, false, saved.pid, saved.path()).rows.empty());
    refresh[0].image = saved.image;
    ++refresh[0].birth;
    assert(refresh[0] != saved);
    refresh.clear();
    assert(saved == web && saved.path() == L"C:\\Apps\\Browser.exe");
    const Connection blank{};
    assert(blank.path().empty() && blank.name().empty());
    std::puts("PASS: image value equality, selection lifetime, path change and PID reuse");
    const std::vector<Connection> data{udp, listen, local, web, exited, loop6};
    assert(localText(listen) == L"[::1]:6000" && remoteText(listen) == L"—");
    assert(remoteText(web) == L"203.0.113.3:443" && remoteText(loop6) == L"[::1]:51389");
    assert(localText(udp) == L"[::]:1024" && remoteText(udp) == L"—");
    const auto checkCounts = [](const View& v) {
        assert(v.established == 3 && v.udp == 1 && v.listen == 1 && v.processes == 2);
    };
    const auto all = project(data, L"", 0, -1, false);
    checkCounts(all);
    assert(all.groups.empty() && all.rows.size() == 6);
    assert(data[all.rows[0]] == web && data[all.rows[1]] == loop6 && data[all.rows[2]] == local);
    auto page = project(data, L"", 0, -1, false, 0, {}, ViewKind::Groups);
    checkCounts(page);
    assert(page.rows.empty() && page.groups.size() == 2);
    assert(data[page.groups[0].first] == web && data[page.groups[1].first] == loop6);
    const auto browser = page.groups[0];
    assert(browser.total == 3 && browser.established == 2 && browser.tcp == 2 && browser.udp == 1);
    page = project(data, L"", 0, -1, false, data[browser.first].pid);
    assert(page.groups.empty() && page.rows.size() == 3 && data[page.rows[0]] == web);
    checkCounts(page);

    // Port 8080 matches the local row. Its group still represents the web row
    // and includes all three connections, ignoring row-only filters.
    page = project(data, L"8080", 3, 1, true, 314, {}, ViewKind::Groups);
    assert(page.rows.empty() && page.groups.size() == 1 && page.groups[0] == browser);
    checkCounts(page);
    page = project(data, L"8080", 3, 1, true, 314);
    assert(page.rows.empty() && page.groups.empty());
    checkCounts(page);
    assert(project(data, L"", 0, 0, false, 314).rows.size() == 2);
    assert(project(data, L"", 1, 0, false).rows.size() == 3);
    assert(project(data, L"", 2, 0, false).rows.size() == 5);
    assert(data[project(data, L"", 3, 0, false).rows.front()] == udp);
    assert(data[project(data, L"", 4, 0, false).rows.front()] == listen);
    assert(project(data, L"brOWSer", 0, 0, false).rows.size() == 3);
    assert(project(data, L"c:\\aPpS", 0, 0, false).rows.size() == 3);
    assert(project(data, L"程序", 0, 0, false).rows.size() == 2);
    assert(project(data, L"314", 0, 0, false).rows.size() == 2);
    assert(project(data, L"[::1]:51389", 0, 0, false).rows.size() == 1);
    // Reusing the formatting buffer must not carry an IPv6 suffix, scope or
    // digits of a long port into a short IPv4 row (or the other way around).
    auto scoped = loop6;
    scoped.local = L"fe80::1234:5678:9abc:def0%12";
    scoped.localPort = 65535;
    scoped.remote = L"2001:db8::3";
    scoped.remotePort = 0;
    auto shortRow = web;
    shortRow.remotePort = 9;
    const std::vector<Connection> mixed{scoped, shortRow, udp, local};
    assert(localText(scoped) == L"[fe80::1234:5678:9abc:def0%12]:65535");
    assert(remoteText(scoped) == L"[2001:db8::3]:0");
    for (int col : {-1, 2, 5}) for (bool desc : {false,true}) {
        for (auto q : {L"%12]:65535", L"[FE80::1234", L"::3]:0"}) {
            const auto r = project(mixed, q, 0, col, desc);
            assert(r.rows.size() == 1 && r.rows.front() == 0);
        }
        auto r = project(mixed, L"203.0.113.3:9", 0, col, desc);
        assert(r.rows.size() == 1 && r.rows.front() == 1);
        assert(project(mixed, L"203.0.113.3:95", 0, col, desc).rows.empty());
        // Ties follow the default order in either direction, including loopback.
        const auto tied = project({local,web}, {}, 0, col, desc);
        assert(tied.rows.size() == 2 && tied.rows[0] == 1 && tied.rows[1] == 0);
    }
    assert(project(data, L"203.0.113.3", 0, 0, false).rows.size() == 2);
    assert(project(data, L"no match", 0, 0, false, 0, {}, ViewKind::Groups).groups.empty());
    assert(project(data, L"无所属进程", 0, 0, false, 0, {}, ViewKind::Groups).groups.empty());
    assert(project(data, L"ignore", 0, -1, false, 0, L"C:\\APPS\\BROWSER.exe").rows.size() == 3);
    assert(project(data, L"", 0, -1, false, 0, L"C:\\Apps\\Browser").rows.empty());
    page = project(data, L"", 0, -1, false, 0, listen.path(), ViewKind::Groups);
    assert(page.groups.size() == 1 && data[page.groups[0].first] == loop6);
    checkCounts(page);

    assert(data[project(data, L"", 0, 0, false).rows.front()].pid == 314);
    assert(data[project(data, L"", 0, 1, false).rows.front()].pid == 0);
    assert(data[project(data, L"", 0, 1, true).rows.front()].pid == 314);
    assert(data[project(data, L"", 0, 2, true).rows.front()] == udp);
    assert(data[project(data, L"", 0, 5, true).rows.front()] == exited);
    const std::vector<Connection> reversed(data.rbegin(), data.rend());
    for (bool descending : {false, true}) {
        for (int sort = -1; sort <= 5; ++sort) {
            const auto a = project(data, L"", 0, sort, descending);
            const auto b = project(reversed, L"", 0, sort, descending);
            assert(a.rows.size() == data.size() && b.rows.size() == data.size());
            for (std::size_t i = 0; i < data.size(); ++i)
                assert(data.at(a.rows[i]) == reversed.at(b.rows[i]));
        }
    }
    page = project(reversed, L"", 0, -1, false, 0, {}, ViewKind::Groups);
    assert(page.groups.size() == 2 && reversed[page.groups[0].first] == web &&
           reversed[page.groups[1].first] == loop6);

    auto other = web;
    other.pid = 41;
    const std::vector<Connection> tied{other, web, listen};
    page = project(tied, L"", 0, -1, false, 0, {}, ViewKind::Groups);
    assert(page.groups.size() == 3 && tied[page.groups[0].first] == listen &&
           tied[page.groups[1].first] == web && tied[page.groups[2].first] == other);
    // Explorer selects one executable. Cover both instances, never a different
    // executable with the same basename or a process with a hidden image path.
    auto duplicate = web;
    duplicate.pid = 42;
    duplicate.image = {web.name(), L"C:\\Other\\Browser.exe"};
    auto unknown = web;
    unknown.pid = 43;
    unknown.image = {web.name(), L""};
    const std::vector<Connection> instances{web, local, udp, other, duplicate, unknown};
    const std::wstring exact = L"c:\\APPS\\browser.EXE";
    page = project(instances, L"", 0, -1, false, 0, exact);
    assert(page.rows.size() == 4);
    for (const auto index : page.rows) assert(index < 4);
    page = project(instances, L"", 0, -1, false, 0, exact, ViewKind::Groups);
    assert(page.groups.size() == 2 && page.groups[0].total == 3 && page.groups[1].total == 1);
    assert(instances[page.groups[0].first].pid == 40 && instances[page.groups[1].first].pid == 41);
    assert(project(instances, L"", 0, -1, false, 41, exact).rows.size() == 1);
    // Exact and substring searches agree with firewall duplicate detection.
    auto accented = web, plain = other;
    accented.image = {L"Пример.exe", L"C:\\Écho\\Δelta\\Пример.exe"};
    plain.image = {L"Пример.exe", L"C:\\Echo\\Δelta\\Пример.exe"};
    const std::vector<Connection> variants{plain, accented};
    for (bool byPath : {false, true}) {
        const auto query = byPath ? L"" : L"écho\\δelta\\пример";
        const auto path = byPath ? L"c:\\écho\\δelta\\пример.EXE" : L"";
        const auto rows = project(variants, query, 0, -1, false, 0, path);
        const auto groups = project(variants, query, 0, -1, false, 0, path, ViewKind::Groups);
        assert(rows.rows.size() == 1 && rows.rows[0] == 1);
        assert(groups.groups.size() == 1 && groups.groups[0].first == 1);
    }
    // Repeated directories make a near-miss expensive. Multiple sockets can
    // share the long path, but never a PID or endpoint search result.
    std::wstring nested;
    for (int i = 0; i < 200; ++i) nested += L"node_modules\\pkg\\";
    auto deep = web, sibling = other;
    deep.image = {web.name(), L"C:\\" + nested + nested + L"alpha\\Browser.exe"};
    sibling.image = {web.name(), L"C:\\" + nested + nested + L"beta\\Browser.exe"};
    auto another = deep;
    another.localPort = 60001;
    auto shared = deep;
    shared.pid = 65002;
    auto secondSibling = sibling;
    secondSibling.localPort = 60002;
    auto thirdSibling = sibling;
    thirdSibling.localPort = 60003;
    auto third = duplicate;
    third.image = {web.name(), L"C:\\" + nested + nested + L"Δelta\\Browser.exe"};
    auto secondThird = third;
    secondThird.localPort = 60004;
    // Interleave independent paths, including a short one, then revisit both
    // positive and negative matches. A new query starts with no cached hits.
    const std::vector<Connection> longPaths{deep, listen, sibling, another, shared, third,
                                           secondSibling, secondThird, thirdSibling};
    auto checkSearch = [&](const std::wstring& query, std::vector<std::size_t> expected, std::size_t pids) {
        const auto rows = project(longPaths, query, 0, 1, false);
        const auto groups = project(longPaths, query, 0, -1, false, 0, {}, ViewKind::Groups);
        assert(rows.rows == expected && groups.groups.size() == pids);
    };
    checkSearch(nested + L"missing", {}, 0);
    checkSearch(nested + L"BeTa", {2, 6, 8}, 1);
    checkSearch(nested + L"ALPHA", {0, 3, 4}, 2);
    checkSearch(nested + L"δELTa", {5, 7}, 1);
    checkSearch(L"60001", {3}, 1);
    checkSearch(L"60002", {6}, 1);
    checkSearch(L"60003", {8}, 1);
    checkSearch(L"65002", {4}, 1);
    for (auto kind : {ViewKind::Rows, ViewKind::Groups}) {
        page = project({}, L"", 0, -1, false, 0, {}, kind);
        assert(page.rows.empty() && page.groups.empty() && !page.processes &&
               !page.established && !page.listen && !page.udp);
    }
    // A burst of connections spread across 100 instances of the same EXE.
    // Alternate page kinds, sort orders and disappearance of the entire table.
    std::vector<Connection> burst;
    burst.reserve(10000);
    for (unsigned i=0; i<10000; ++i) {
        auto c = i%3 ? web : udp;
        c.pid = 1000 + (i*17)%100;
        c.birth = 10000 + c.pid;
        c.localPort = 42000+i;
        burst.push_back(std::move(c));
    }
    for (int i=0; i<6; ++i) {
        const auto rows = project(burst, {}, 0, i, i%2!=0);
        assert(rows.rows.size()==10000 && rows.udp==3334 && rows.established==6666 && rows.processes==100);
        std::vector<bool> seen(10000);
        for (auto index : rows.rows) { assert(!seen.at(index)); seen.at(index)=true; }
        const auto groups = project(burst, {}, 0, i, false, 0, exact, ViewKind::Groups);
        assert(groups.groups.size()==100);
        for (const auto& g : groups.groups) {
            assert(g.first<burst.size() && g.total==100 && g.tcp+g.udp==g.total);
        }
        const auto one = project(burst, {}, 0, i, true, 1000+i, exact);
        assert(one.rows.size()==100);
        for(auto index : one.rows)assert(burst.at(index).pid==1000u+i);
        page = project({}, {}, 0, -1, false);
        assert(page.rows.empty() && page.groups.empty());
    }
    std::puts("PASS: 10000 rows, 100 PIDs, all sort columns, unique indices and empty-table recovery");
    std::puts("PASS: indexed rows, process views, search, counts, deterministic sorting and endpoints");
}
