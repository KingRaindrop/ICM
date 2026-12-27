#include "../src/model.h"
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <string_view>

using namespace icm;

static void addressOrder() {
    struct Endpoint { const wchar_t* text; unsigned port; };
    const Endpoint ordered[]{
        {L"", 0}, {L"0.0.0.0", 0},
        {L"10.0.0.2", 9}, {L"10.0.0.2", 81}, {L"10.0.0.10", 9},
        {L"10.0.2.1", 65535}, {L"10.0.10.1", 1}, {L"255.255.255.255", 0},
        {L"::", 0}, {L"::1", 443}, {L"::ffff:192.0.2.2", 100}, {L"::ffff:192.0.2.10", 9},
        {L"2001:db8::2", 81}, {L"2001:db8::10", 2}, {L"2001:db8:1::", 0},
        {L"fe80::a", 99}, {L"fe80::a%2", 99}, {L"fe80::a%2", 100}, {L"fe80::a%10", 1},
        {L"fe80::a%4294967295", 5}, {L"ffff::", 9},
        // Unexpected text is a separate, deterministic fallback after valid addresses.
        {L"bad", 1}, {L"fe80::a%", 1}, {L"fe80::a%4294967296", 2}
    };
    for (int column : {3, 4}) {
        std::vector<Connection> rows;
        for (const auto& e : ordered) {
            auto& c = rows.emplace_back();
            c.pid = 100 + static_cast<unsigned>(rows.size() * 13 % std::size(ordered));
            c.tcp = true;
            c.v6 = std::wstring_view(e.text).find(L':') != std::wstring_view::npos;
            (column == 3 ? c.local : c.remote) = e.text;
            (column == 3 ? c.localPort : c.remotePort) = e.port;
        }
        // The input and PID order cannot serve as a substitute for the address key.
        std::reverse(rows.begin(), rows.end());
        std::rotate(rows.begin(), rows.begin() + 5, rows.end());
        for (bool desc : {false, true}) {
            auto view = project(rows, {}, 0, column, desc);
            assert(view.rows.size() == rows.size());
            for (std::size_t i = 0; i < rows.size(); ++i) {
                const auto& c = rows.at(view.rows[i]);
                const auto& expected = ordered[desc ? rows.size() - i - 1 : i];
                assert((column == 3 ? c.local : c.remote) == expected.text);
                assert((column == 3 ? c.localPort : c.remotePort) == expected.port);
            }
            view = project(rows, L"10.0.0.", 0, column, desc);
            assert(view.rows.size() == 3);
            const auto& first = rows[view.rows.front()];
            assert((column == 3 ? first.local : first.remote) == (desc ? L"10.0.0.10" : L"10.0.0.2"));
        }
    }
    // Equivalent spellings sort by port, then use the usual stable process tie-breaker.
    Connection a{true, true, 50, 5, 40, 10, 1, L"::", L"2001:db8::1", {}};
    auto b = a, c = a;
    b.remote = L"2001:0DB8:0:0:0:0:0:1";
    b.pid = 49;
    c.remotePort = 9;
    const std::vector<Connection> spellings{a, b, c};
    assert((project(spellings, {}, 0, 4, false).rows == std::vector<std::size_t>{2,1,0}));
    assert((project(spellings, {}, 0, 4, true).rows == std::vector<std::size_t>{1,0,2}));
    std::puts("PASS: numeric local and remote IP, mapped IPv4, scope, port, empty and equivalent addresses");
}

static void repeatedLocalAddresses() {
    // Interleave families and ports. A changed scope or a hidden suffix
    // after NUL must not reuse the previous valid address key.
    std::vector<Connection> rows;
    auto add = [&](std::wstring local, unsigned port) {
        auto& c = rows.emplace_back();
        c.v6 = local.find(L':') != std::wstring::npos;
        c.local = std::move(local);
        c.localPort = port;
    };
    add(L"fe80::1%10", 500);
    add(L"192.0.2.2", 40);
    add(L"fe80::1%10", 50);
    add(L"192.0.2.2", 20);
    add(L"fe80::1%2", 600);
    add(std::wstring(L"192.0.2.2\0x", 11), 1);
    add(L"fe80::1%4294967296", 1);
    add(L"192.0.2.10", 10);
    add(L"fe80::1%4294967296", 2);
    add(L"192.0.2.2", 30);
    add(L"fe80::1%10", 200);
    std::vector<std::size_t> expected{3,9,1,7,4,2,10,0,5,6,8};
    assert(project(rows, {}, 0, 3, false).rows == expected);
    std::reverse(expected.begin(), expected.end());
    assert(project(rows, {}, 0, 3, true).rows == expected);
    std::puts("PASS: interleaved local adapters, port ordering, IPv6 scope changes and invalid address suffixes");
}

static void sharedImages() {
    Connection a{true, false, 72, 5, 5000, 80, 1, L"192.0.2.2", L"192.0.2.3",
                 {L"Demo.exe", L"C:\\Apps\\Demo.exe"}};
    auto b = a, other = a, moved = a;
    b.pid = 80;
    b.image = {a.name(), L"D:\\Other\\Demo.exe"};
    other.pid = 6754;
    moved.image = {L"New.exe", L"C:\\New.exe"};
    std::vector<Connection> data{a, b, a, b, other, b, a, moved, a};
    for (unsigned i = 0; i < data.size(); ++i) data[i].localPort += i;
    data[3].remote = L"203.0.113.27";
    for (bool exact : {false, true}) {
        const auto path = exact ? L"c:\\APPS\\demo.EXE" : L"";
        const auto query = exact ? L"other" : L"APPS";
        const auto v = project(data, query, 0, 1, false, 0, path);
        assert((v.rows == std::vector<std::size_t>{0,2,6,8,4}));
        const auto groups = project(data, query, 0, 1, false, 0, path, ViewKind::Groups);
        assert(groups.groups.size() == 2 && groups.groups[0].total == 5 && groups.groups[1].total == 1);
    }
    const auto only = [&](const wchar_t* query, std::size_t index) {
        assert(project(data, query, 0, -1, false).rows == std::vector<std::size_t>{index});
    };
    only(L"6754", 4);
    only(L"5006", 6);
    only(L"203.0.113.27", 3);
    only(L"New.exe", 7);
    assert((project(data, {}, 0, 1, false, 0, b.path()).rows == std::vector<std::size_t>{1,3,5}));
    assert(project(data, {}, 0, 1, false, 0, moved.path()).rows == std::vector<std::size_t>{7});
    std::puts("PASS: shared short images, interleaved path matches, PID, port and address isolation");
}

static void searchFields() {
    Connection base{true, true, 4294967295u, 5, 50100, 443, 1, L"fe80::5%14", L"2001:db8::face",
                    {L"Git.exe", L"C:\\Projects\\Git.exe"}};
    auto second = base, shared = base, changed = base;
    second.remote = L"::ffff:192.0.2.1";
    shared.pid = 7;
    changed.image = {L"新程序.exe", L"D:\\新程序.exe"};
    const std::vector<Connection> data{base, shared, second, changed};
    const auto check = [&](const wchar_t* text, std::vector<std::size_t> expected, size_t groups) {
        auto view = project(data, text, 0, -1, false);
        std::sort(view.rows.begin(), view.rows.end());
        assert(view.rows == expected);
        const auto byPid = project(data, text, 0, -1, false, 0, {}, ViewKind::Groups);
        assert(byPid.groups.size() == groups);
    };
    check(L"4294967295", {0,2,3}, 1);
    check(L"7295", {0,2,3}, 1);
    check(L"GiT", {0,1,2}, 2);
    check(L"新程序", {3}, 1);
    check(L"absent.exe", {}, 0);
    check(L"FACE", {0,1,3}, 2);
    check(L"%14]:50100", {0,1,2,3}, 2);
    check(L"FFFF:192.0.2.1", {2}, 1);
    assert(project(data, L"4294967295", 0, -1, false, 0, changed.path()).rows ==
           std::vector<std::size_t>{3});
    std::puts("PASS: PID cache, name-only misses, mixed paths, IPv6 hex and numeric scopes");
}

int main() {
    addressOrder();
    repeatedLocalAddresses();
    sharedImages();
    searchFields();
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
        assert(one.rows.size()==100 && one.rows.capacity()<200);
        for(auto index : one.rows)assert(burst.at(index).pid==1000u+i);
        page = project({}, {}, 0, -1, false);
        assert(page.rows.empty() && page.groups.empty());
    }
    std::puts("PASS: 10000 rows, 100 PIDs, all sort columns, unique indices and empty-table recovery");
    // Dense prefixes must not cause a full-size allocation on sparse queries.
    for (size_t i=0;i<burst.size();++i)burst[i].pid=i<1600?100:200;
    for (int column=-1;column<6;++column) {
        const auto none=project(burst,L"absent-name-xyz",0,column,false);
        assert(none.rows.empty() && !none.rows.capacity() && none.processes==2);
        const auto prefix=project(burst,{},0,column,false,100);
        assert(prefix.rows.size()==1600 && prefix.rows.capacity()<2000);
        for (auto i:prefix.rows)assert(i<1600);
        const auto unfiltered=project(burst,{},0,column,false);
        const auto tcp=project(burst,{},2,column,false);
        auto expected=unfiltered.rows;
        std::erase_if(expected,[&](size_t i){return !burst[i].tcp;});
        assert(expected==tcp.rows);
    }
    std::puts("PASS: filtered index sizing and order for empty, clustered and broad matches");
    // Match the second endpoint of just one PID. Both rows still contribute
    // to the group, but other PIDs must not inflate the returned capacity.
    for (unsigned i=0;i<burst.size();++i)burst[i].pid=10000+i%5000;
    const auto groupsFor = [&](const wchar_t* term) {
        return project(burst,term,0,-1,false,0,{},ViewKind::Groups);
    };
    const auto none=groupsFor(L"absent-name-xyz");
    assert(none.processes==5000 && !none.groups.capacity());
    const auto hit=groupsFor(L":51999");
    assert(hit.processes==5000 && hit.groups.size()==1 && hit.groups.capacity()==1);
    assert(hit.groups.front().total==2 && burst[hit.groups.front().first].pid==14999);
    const auto everyGroup=groupsFor(L"");
    assert(everyGroup.groups.size()==5000 && everyGroup.groups.capacity()==5000);
    assert(std::find(everyGroup.groups.begin(),everyGroup.groups.end(),hit.groups.front())!=everyGroup.groups.end());
    std::puts("PASS: group capacity follows matching PIDs, including a later endpoint match");
    std::puts("PASS: indexed rows, process views, search, counts, deterministic sorting and endpoints");
}
