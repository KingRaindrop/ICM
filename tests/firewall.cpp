#include "../src/firewall.h"

#include <windows.h>
#include <netfw.h>
#include <wrl/client.h>
#include <cassert>
#include <cstdio>
#include <optional>
#include <string_view>

namespace icm::detail {
Microsoft::WRL::ComPtr<INetFwRule> draftRule(const Rule& r);
std::optional<Rule> parseRule(INetFwRule* rule, const std::wstring& name);
bool matchesBlock(const Rule& existing, const Rule& requested);
std::vector<Rule> readRules(INetFwRules* rules);
}

// Forward reads to a detached draft except for the property under test.
// This stack wrapper is only borrowed by parseRule, never added to a policy.
struct ReadProbe final : INetFwRule {
    INetFwRule* draft;
    std::string_view denied, substitute;
    std::wstring_view text;
    explicit ReadProbe(INetFwRule* rule) : draft(rule) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        return draft->QueryInterface(iid, out);
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return draft->AddRef(); }
    ULONG STDMETHODCALLTYPE Release() override { return draft->Release(); }
    HRESULT STDMETHODCALLTYPE GetTypeInfoCount(UINT*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetTypeInfo(UINT, LCID, ITypeInfo**) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetIDsOfNames(REFIID, LPOLESTR*, UINT, LCID, DISPID*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Invoke(DISPID, REFIID, LCID, WORD, DISPPARAMS*, VARIANT*, EXCEPINFO*, UINT*) override {
        return E_NOTIMPL;
    }
    HRESULT inject(BSTR* value) const {
        *value = SysAllocStringLen(text.data(), static_cast<UINT>(text.size()));
        return *value ? S_OK : E_OUTOFMEMORY;
    }
    template<class T> HRESULT inject(T*) const { return S_FALSE; }
#define PROBE_PROPERTY(type, key) \
    HRESULT STDMETHODCALLTYPE get_##key(type* value) override { \
        if (substitute == #key) return inject(value); \
        return denied == #key ? E_ACCESSDENIED : draft->get_##key(value); \
    } \
    HRESULT STDMETHODCALLTYPE put_##key(type) override { return E_NOTIMPL; }
    PROBE_PROPERTY(BSTR, Name)
    PROBE_PROPERTY(BSTR, Description)
    PROBE_PROPERTY(BSTR, ApplicationName)
    PROBE_PROPERTY(BSTR, ServiceName)
    PROBE_PROPERTY(long, Protocol)
    PROBE_PROPERTY(BSTR, LocalPorts)
    PROBE_PROPERTY(BSTR, RemotePorts)
    PROBE_PROPERTY(BSTR, LocalAddresses)
    PROBE_PROPERTY(BSTR, RemoteAddresses)
    PROBE_PROPERTY(BSTR, IcmpTypesAndCodes)
    PROBE_PROPERTY(NET_FW_RULE_DIRECTION, Direction)
    PROBE_PROPERTY(VARIANT, Interfaces)
    PROBE_PROPERTY(BSTR, InterfaceTypes)
    PROBE_PROPERTY(VARIANT_BOOL, Enabled)
    PROBE_PROPERTY(BSTR, Grouping)
    PROBE_PROPERTY(long, Profiles)
    PROBE_PROPERTY(VARIANT_BOOL, EdgeTraversal)
    PROBE_PROPERTY(NET_FW_ACTION, Action)
#undef PROBE_PROPERTY
};

// Simulate an incomplete second row after a valid row. Each call to
// get__NewEnum starts a fresh read, including after an injected failure.
struct EnumProbe final : INetFwRules, IEnumVARIANT {
    enum Fault { None, NoEntries, NoIterator, NoRule, Denied, PartialEnd, WrongCount } fault{};
    INetFwRule* first;
    INetFwRule* second{};
    ULONG refs{1}, calls{};
    explicit EnumProbe(INetFwRule* rule) : first(rule) {}
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
    ULONG STDMETHODCALLTYPE Release() override { return --refs; }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        *out = nullptr;
        if (iid == __uuidof(INetFwRule) && fault == NoRule) return S_OK;
        if (iid != __uuidof(IEnumVARIANT)) return E_NOINTERFACE;
        if (fault != NoIterator) {
            *out = static_cast<IEnumVARIANT*>(this);
            AddRef();
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get__NewEnum(IUnknown** out) override {
        calls = 0;
        *out = nullptr;
        if (fault != NoEntries) {
            *out = static_cast<IEnumVARIANT*>(this);
            AddRef();
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Next(ULONG count, VARIANT* item, ULONG* fetched) override {
        assert(count == 1 && fetched);
        *fetched = 0;
        if (++calls == 1 || (calls == 2 && second)) {
            item->vt = VT_DISPATCH;
            item->pdispVal = calls == 1 ? first : second;
            item->pdispVal->AddRef();
            *fetched = 1;
            return S_OK;
        }
        if (fault == None || calls > 2) return S_FALSE;
        item->vt = VT_DISPATCH;
        item->pdispVal = this;
        AddRef();
        if (fault == Denied) return E_ACCESSDENIED;
        if (fault == PartialEnd) return S_FALSE;
        if (fault != WrongCount) *fetched = 1;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Skip(ULONG) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Reset() override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Clone(IEnumVARIANT**) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetTypeInfoCount(UINT*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetTypeInfo(UINT, LCID, ITypeInfo**) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetIDsOfNames(REFIID, LPOLESTR*, UINT, LCID, DISPID*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Invoke(DISPID, REFIID, LCID, WORD, DISPPARAMS*, VARIANT*, EXCEPINFO*, UINT*) override {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE get_Count(long*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Add(INetFwRule*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Remove(BSTR) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Item(BSTR, INetFwRule**) override { return E_NOTIMPL; }
};

static void nameCollisions(const icm::Rule& requested) {
    using namespace icm::detail;
    auto owned = draftRule(requested);
    EnumProbe single(owned.Get());
    const auto original = readRules(&single).at(0);
    assert(!original.readOnly());
    const auto name = icm::ruleNamePrefix + original.id;
    BSTR raw{};
    assert(SUCCEEDED(owned->get_Description(&raw)) && raw);
    const std::wstring description(raw);
    SysFreeString(raw);
    enum Kind { Copy, Inbound, Allow, Group, Description, NameCase, Distinct, Suffix };
    for (auto kind : {Copy, Inbound, Allow, Group, Description, NameCase, Distinct, Suffix}) {
        auto other = draftRule(requested);
        auto set = [&](auto property, const std::wstring& text) {
            BSTR value = SysAllocString(text.c_str());
            assert(value && SUCCEEDED((other.Get()->*property)(value)));
            SysFreeString(value);
        };
        set(&INetFwRule::put_Name, name);
        set(&INetFwRule::put_Description, description);
        switch (kind) {
        case Copy: break;
        case Inbound: assert(SUCCEEDED(other->put_Direction(NET_FW_RULE_DIR_IN))); break;
        case Allow: assert(SUCCEEDED(other->put_Action(NET_FW_ACTION_ALLOW))); break;
        case Group: set(&INetFwRule::put_Grouping, L"Other"); break;
        case Description: set(&INetFwRule::put_Description, L"Changed"); break;
        case NameCase: set(&INetFwRule::put_Name, L"icm BLOCK " + original.id); break;
        case Distinct: set(&INetFwRule::put_Name, L"Other"); break;
        case Suffix: set(&INetFwRule::put_Name, name + L"2"); break;
        }
        for (bool reverse : {false, true}) {
            EnumProbe entries(reverse ? other.Get() : owned.Get());
            entries.second = reverse ? owned.Get() : other.Get();
            auto rows = readRules(&entries);
            assert(entries.refs == 1 && entries.calls == 3);
            assert(rows.size() == (kind == Copy ? 2u : 1u));
            for (const auto& row : rows) {
                const bool duplicate = kind != Distinct && kind != Suffix;
                assert(row.id == original.id && row.duplicateId == duplicate && row.readOnly() == duplicate);
                assert(matchesBlock(row, requested));
            }
        }
        assert(readRules(&single).at(0) == original);
    }
    puts("PASS: raw rule name collisions, hidden rules and recovery in both enumeration orders");
}

static void incompleteRules(INetFwRule* program, const icm::Rule& requested) {
    using namespace icm::detail;
    EnumProbe entries(program);
    for (auto fault : {EnumProbe::NoEntries, EnumProbe::NoIterator, EnumProbe::NoRule,
                       EnumProbe::Denied, EnumProbe::PartialEnd, EnumProbe::WrongCount}) {
        entries.fault = fault;
        try {
            (void)readRules(&entries);
            assert(false && "Incomplete enumeration silently accepted");
        } catch (HRESULT hr) {
            assert(hr == (fault == EnumProbe::Denied ? E_ACCESSDENIED : E_UNEXPECTED));
        }
        assert(entries.refs == 1);
        entries.fault = EnumProbe::None;
        auto rows = readRules(&entries);
        assert(rows.size() == 1 && matchesBlock(rows.front(), requested) && entries.refs == 1);
    }
    const auto name = L"ICM Block " + readRules(&entries).front().id;
    ReadProbe probe(program);
    probe.substitute = "Action";
    assert(!parseRule(&probe, name));
    probe.substitute = "RemoteAddresses";
    for (auto text : {L"/32", L"/255.255.255.255", L"/128"}) {
        probe.text = text;
        assert(!parseRule(&probe, name));
    }
    probe.text = std::wstring_view(L"*\0bad", 5);
    assert(!parseRule(&probe, name));
    probe.text = L"";
    auto unknown = parseRule(&probe, name);
    assert(unknown && unknown->unsupportedScope && unknown->readOnly() && !matchesBlock(*unknown, requested));
    probe.substitute = "InterfaceTypes";
    probe.text = std::wstring_view(L"All\0Lan", 7);
    auto parsed = parseRule(&probe, name);
    assert(parsed && parsed->customScope && !matchesBlock(*parsed, requested));
    probe.text = L"aLL";
    parsed = parseRule(&probe, name);
    assert(parsed && !parsed->customScope && matchesBlock(*parsed, requested));
}

static void readFailures(const icm::Rule& requested) {
    using namespace icm::detail;
    auto draft = draftRule(requested);
    BSTR value{};
    assert(SUCCEEDED(draft->get_Name(&value)) && value);
    const std::wstring name(value);
    SysFreeString(value);
    ReadProbe probe(draft.Get());
    for (auto property : {"Grouping", "Description", "Action", "Direction", "ApplicationName",
                          "RemoteAddresses", "Protocol", "Enabled", "RemotePorts"}) {
        probe.denied = property;
        try {
            (void)parseRule(&probe, name);
            assert(false && "Incomplete read silently accepted");
        } catch (HRESULT hr) {
            assert(hr == E_ACCESSDENIED);
        }
    }
    for (auto property : {"Profiles", "LocalAddresses", "LocalPorts", "ServiceName", "InterfaceTypes", "Interfaces"}) {
        probe.denied = property;
        const auto parsed = parseRule(&probe, name);
        assert(parsed && parsed->customScope && !matchesBlock(*parsed, requested));
    }
    // Ordinary names, malformed IDs and definite mismatches must still skip
    // the rule without probing any later property.
    probe.denied = "Grouping";
    assert(!parseRule(&probe, L"Another program"));
    assert(!parseRule(&probe, L"ICM Block invalid"));
    probe.denied = "Description";
    BSTR other = SysAllocString(L"Other group");
    assert(other && SUCCEEDED(draft->put_Grouping(other)));
    SysFreeString(other);
    assert(!parseRule(&probe, name));
}

// These objects are never added to the policy collection.
static bool roundTrip(const icm::Rule& original) {
    using namespace icm::detail;
    auto draft = draftRule(original);
    BSTR value{};
    if (FAILED(draft->get_Name(&value)) || !value) return false;
    const std::wstring name(value);
    SysFreeString(value);
    auto parsed = parseRule(draft.Get(), name);
    if (!parsed || parsed->customScope || !matchesBlock(*parsed, original) ||
        !parsed->enabled || parsed->port != original.port ||
        parsed->protocol != original.protocol || parsed->address != original.address ||
        CompareStringOrdinal(parsed->path.c_str(), -1, original.path.c_str(), -1, TRUE) != CSTR_EQUAL) {
        BSTR raw{};
        draft->get_RemoteAddresses(&raw);
        fprintf(stderr, "Unexpected normalization: %ls, parsed=%d\n", raw ? raw : L"(null)", int(bool(parsed)));
        SysFreeString(raw);
        return false;
    }
    // A renamed draft loses ownership. A change to ICMP keeps ownership but
    // has no supported port property and must be visible as read-only.
    if (parseRule(draft.Get(), L"ICM Block {00000000-0000-0000-0000-000000000000}")) return false;
    if (!original.protocol) {
        auto icmp = draftRule(original);
        BSTR id{};
        if (FAILED(icmp->get_Name(&id)) || !id) return false;
        const std::wstring icmpName(id);
        SysFreeString(id);
        if (FAILED(icmp->put_Protocol(1))) return false;
        ReadProbe probe(icmp.Get());
        probe.denied = "RemotePorts";
        auto changed = parseRule(&probe, icmpName);
        if (!changed || !changed->unsupportedScope || !changed->readOnly() ||
            matchesBlock(*changed, original)) return false;
    }
    if (FAILED(draft->put_Direction(NET_FW_RULE_DIR_IN))) return false;
    return !parseRule(draft.Get(), name);
}

static void unsupportedTargets(const icm::Rule& requested) {
    using namespace icm::detail;
    auto draft = draftRule(requested);
    EnumProbe entries(draft.Get());
    const auto original = readRules(&entries).at(0);
    assert(!original.readOnly() && matchesBlock(original, requested));
    auto check = [&](bool enabled) {
        auto rows = readRules(&entries);
        assert(rows.size() == 1 && entries.refs == 1);
        const auto& row = rows.front();
        assert(row.id == original.id && row.enabled == enabled && row.path == original.path);
        assert(row.readOnly() && row.customScope && row.unsupportedScope);
        assert(row.address.empty() && !row.protocol && !row.port && !icm::validateRule(row).empty());
        assert(!matchesBlock(row, requested) && !matchesBlock(row, {L"", row.path, L""}));
    };
    auto set = [&](auto property, const wchar_t* value) {
        BSTR b = SysAllocString(value);
        assert(b);
        HRESULT hr = (draft.Get()->*property)(b);
        SysFreeString(b);
        assert(SUCCEEDED(hr));
    };
    set(&INetFwRule::put_RemotePorts, L"80,443");
    check(true);
    assert(SUCCEEDED(draft->put_Enabled(VARIANT_FALSE)));
    check(false);
    assert(SUCCEEDED(draft->put_Enabled(VARIANT_TRUE)));
    set(&INetFwRule::put_RemotePorts, L"443");
    assert(readRules(&entries).at(0) == original);
    set(&INetFwRule::put_RemoteAddresses, L"192.0.2.17-192.0.2.22");
    check(true);
    set(&INetFwRule::put_RemoteAddresses, requested.address.c_str());
    assert(readRules(&entries).at(0) == original);

    const auto name = L"ICM Block " + original.id;
    ReadProbe probe(draft.Get());
    probe.substitute = "RemoteAddresses";
    for (auto value : {L"192.0.2.0/24", L"192.0.2.17,192.0.2.18", L"2001:db8::1-2001:db8::2",
                       L"2001:db8::/64", L"LocalSubnet"}) {
        probe.text = value;
        auto row = parseRule(&probe, name);
        assert(row && row->readOnly() && row->unsupportedScope && !matchesBlock(*row, requested));
    }
    probe.substitute = "RemotePorts";
    for (auto value : {L"80-90", L"80,81", L"*", L"RPC"}) {
        probe.text = value;
        auto row = parseRule(&probe, name);
        assert(row && row->readOnly() && row->unsupportedScope && !matchesBlock(*row, requested));
    }
    probe.text = std::wstring_view(L"443\0,80", 7);
    assert(!parseRule(&probe, name));
    auto unsupportedOnly = original;
    unsupportedOnly.unsupportedScope = true;
    assert(unsupportedOnly.readOnly() && !matchesBlock(unsupportedOnly, requested));
    assert(!matchesBlock(original, unsupportedOnly));
}

// Alter the scope of a detached draft, leaving the ICM id, marker, target
// and remote port identical. No INetFwRules collection is opened or mutated.
static void scopeChanges(const icm::Rule& requested) {
    using namespace icm::detail;
    auto draft = draftRule(requested);
    BSTR value{};
    assert(SUCCEEDED(draft->get_Name(&value)) && value);
    std::wstring name(value);
    SysFreeString(value);
    auto check = [&](bool custom) {
        auto parsed = parseRule(draft.Get(), name);
        assert(parsed && parsed->customScope == custom && !parsed->unsupportedScope);
        assert(parsed->allPrograms() == (requested.path.empty() && !custom));
        assert(parsed->readOnly() == custom);
        assert(matchesBlock(*parsed, requested) == !custom);
    };
    auto set = [&](auto property, const wchar_t* text) {
        BSTR b = SysAllocString(text);
        assert(b);
        HRESULT hr = (draft.Get()->*property)(b);
        SysFreeString(b);
        assert(SUCCEEDED(hr));
    };
    check(false);
    if (requested.path.empty()) {
        set(&INetFwRule::put_ServiceName, L"Dnscache");
        check(true);
        set(&INetFwRule::put_ServiceName, L"");
        check(false);
    }
    assert(SUCCEEDED(draft->put_Profiles(NET_FW_PROFILE2_PRIVATE)));
    check(true);
    assert(SUCCEEDED(draft->put_Profiles(NET_FW_PROFILE2_ALL)));
    check(false);
    set(&INetFwRule::put_LocalAddresses, L"192.0.2.45");
    check(true);
    set(&INetFwRule::put_LocalAddresses, L"*");
    check(false);
    if (requested.port) {
        set(&INetFwRule::put_LocalPorts, L"45678");
        check(true);
        set(&INetFwRule::put_LocalPorts, L"*");
        check(false);
    }
    set(&INetFwRule::put_InterfaceTypes, L"Lan");
    check(true);
}

// Change one extended property per fresh draft so that an earlier restriction
// cannot mask a missing check on a later property.
static void extendedScopeChanges(const icm::Rule& requested) {
    using namespace icm::detail;
    auto check = [&](auto change) {
        auto draft = draftRule(requested);
        Microsoft::WRL::ComPtr<INetFwRule3> extended;
        const auto hr = draft.As(&extended);
        if (hr == E_NOINTERFACE) return false;
        assert(SUCCEEDED(hr) && extended);
        BSTR value{};
        assert(SUCCEEDED(draft->get_Name(&value)) && value);
        const std::wstring name(value);
        SysFreeString(value);
        auto original = parseRule(draft.Get(), name);
        assert(original && !original->customScope && matchesBlock(*original, requested));
        assert(original->allPrograms() == requested.path.empty());
        change(extended.Get());
        auto modified = parseRule(draft.Get(), name);
        assert(modified && modified->customScope && !matchesBlock(*modified, requested));
        assert(modified->readOnly() && !modified->allPrograms());
        return true;
    };
    if (!check([](INetFwRule3* rule) {
        assert(SUCCEEDED(rule->put_SecureFlags(NET_FW_AUTHENTICATE_WITH_INTEGRITY)));
    })) {
        puts("SKIP: INetFwRule3 is unavailable.");
        return;
    }
    auto set = [&](auto property, const wchar_t* text) {
        check([&](INetFwRule3* rule) {
            BSTR b = SysAllocString(text);
            assert(b);
            const auto hr = (rule->*property)(b);
            SysFreeString(b);
            assert(SUCCEEDED(hr));
        });
    };
    set(&INetFwRule3::put_LocalAppPackageId, L"S-1-15-2-100-200-300-400-500-600-700");
    set(&INetFwRule3::put_LocalUserOwner, L"S-1-5-18");
    set(&INetFwRule3::put_LocalUserAuthorizedList, L"D:(A;;CC;;;BA)");
    set(&INetFwRule3::put_RemoteUserAuthorizedList, L"D:(A;;CC;;;BA)");
    set(&INetFwRule3::put_RemoteMachineAuthorizedList, L"D:(A;;CC;;;BA)");
}

// No writes to the firewall, no elevation and no live connection required.
int main(int argc, char** argv) {
    using icm::Rule;
    using icm::validateRule;
    const auto path = L"C:\\Program Files\\测试软件\\ICM.exe";
    const auto addr = L"192.0.2.17";
    // Non-ASCII case pairs identify one Windows path. Accents are significant.
    for (bool target : {false, true}) {
        Rule existing{L"", L"C:\\Écho\\Δelta\\Пример.exe", L"", 0, 0, true};
        if (target) {
            existing.address = L"2001:db8::2";
            existing.protocol = 6;
            existing.port = 443;
        }
        auto requested = existing;
        requested.path = L"c:\\écho\\δelta\\пример.EXE";
        assert(validateRule(requested).empty() && icm::detail::matchesBlock(existing, requested));
        requested.path = L"c:\\echo\\δelta\\пример.EXE";
        assert(!icm::detail::matchesBlock(existing, requested));
    }
    assert(validateRule(Rule{L"", path, addr, 443, 6}).empty());
    assert(validateRule(Rule{L"", path, L"2001:db8::2", 65535, 17}).empty());
    assert(validateRule(Rule{L"", path, L""}).empty());
    assert(validateRule(Rule{L"", L"", addr}).empty());

    for (auto input : { L"", L"*", L"127.0.0.1", L"0.0.0.0", L"::", L"::1",
                        L"fe80::1%12", L"::ffff:127.0.0.1", L"LocalSubnet",
                        L"192.0.2.0/24", L"192.0.2.17,192.0.2.18", L"example.org",
                        L"192.0.2.17-192.0.2.255", L"192.0.2.17\r\n" })
        assert(!validateRule(Rule{L"", L"", input}).empty());
    for (auto input : { L"", L"file.exe", L"C:/bad", L"C:\\a\\..\\b", L"D:\\*",
                        L"%TEMP%\\a", L"C:\\%TEMP%\\a", L"C:\\a|bad", L"C:\\a:b",
                        L"C:\\a\\", L"C:\\a\n", L"\\\\share\\path\\app.exe" })
        assert(!validateRule(Rule{L"", input, L""}).empty());
    assert(!validateRule(Rule{L"", std::wstring(L"C:\\x\0*", 6), L""}).empty());
    assert(!validateRule(Rule{L"", L"", std::wstring(L"192.0.2.17\0*", 12)}).empty());
    assert(!validateRule(Rule{L"", L"", addr, 80, 6}).empty());
    assert(!validateRule(Rule{L"", path, addr, 0, 6}).empty());
    assert(!validateRule(Rule{L"", path, addr, 65536, 6}).empty());
    assert(!validateRule(Rule{L"", path, addr, 443, 0}).empty());
    assert(!validateRule(Rule{L"", path, addr, 443, 1}).empty());
    puts("Firewall rule validation passed.");

    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 1;
    try {
        const Rule program{L"", path, L""};
        nameCollisions(program);
        incompleteRules(icm::detail::draftRule(program).Get(), program);
        readFailures(Rule{L"", path, addr, 443, 6});
        unsupportedTargets(Rule{L"", path, addr, 443, 6});
        puts("Read-only multi-port, address range and unsupported rule checks passed.");
        extendedScopeChanges(Rule{L"", L"", addr});
        for (const auto& original : {Rule{L"", path, addr, 443, 6},
                                     Rule{L"", path, L"2001:db8::2", 53, 17},
                                     Rule{L"", path, L""}, Rule{L"", L"", addr}}) {
            scopeChanges(original);
            if (!roundTrip(original)) {
                fprintf(stderr, "Detached firewall draft failed (protocol %u).\n", original.protocol);
                return 1;
            }
        }
    } catch (HRESULT hr) {
        fprintf(stderr, "Detached firewall draft error: 0x%08lx.\n", hr);
        return 1;
    }
    CoUninitialize();
    puts("Detached firewall drafts, custom scope detection and duplicate checks passed.");
    if (argc == 2 && std::string_view(argv[1]) == "--drafts-only") return 0;

    std::wstring error;
    auto rules = icm::listRules(error);
    if (!error.empty()) {
        if (error.starts_with(L"没有权限访问防火墙规则")) {
            puts("SKIP: this account cannot enumerate Windows firewall rules (access denied).");
            return 0;
        }
        char msg[1024]{};
        WideCharToMultiByte(CP_UTF8, 0, error.c_str(), -1, msg, sizeof(msg), nullptr, nullptr);
        fprintf(stderr, "%s\n", msg);
        return 1;
    }
    for (auto& rule : rules) {
        assert(rule.id.size() == 38);
        if (rule.unsupportedScope) assert(rule.readOnly() && rule.customScope && !validateRule(rule).empty());
        else assert(validateRule(rule).empty());
    }
    printf("Read-only enumeration passed (%zu ICM rules).\n", rules.size());
}
