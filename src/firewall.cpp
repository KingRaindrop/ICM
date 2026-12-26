#include "firewall.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <netfw.h>
#include <wrl/client.h>

#include <algorithm>
#include <map>
#include <optional>
#include <string_view>
#include <utility>

namespace icm {
namespace {
using Microsoft::WRL::ComPtr;
using std::wstring;
using std::wstring_view;

constexpr wchar_t group[] = L"ICM";
constexpr wchar_t marker[] = L"ICM outbound block v1 ";
constexpr size_t idLength = 38;

int compareName(const wstring& left, const wstring& right) {
    return _wcsicmp(left.c_str(), right.c_str());
}

void check(HRESULT hr) {
    if (FAILED(hr)) throw hr;
}

wstring message(HRESULT hr) {
    if (hr == E_ACCESSDENIED)
        return L"没有权限访问防火墙规则，请检查管理员权限及系统策略。";
    wchar_t code[16]{};
    swprintf_s(code, L"0x%08lX", static_cast<unsigned long>(hr));
    return L"Windows 防火墙操作失败（" + wstring(code) + L"），请检查防火墙服务和系统策略。";
}

struct Apartment {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    Apartment() {
        // An existing MTA is also usable. Only balance successful initializations.
        if (hr != RPC_E_CHANGED_MODE) check(hr);
    }
    ~Apartment() { if (SUCCEEDED(hr)) CoUninitialize(); }
};

struct Text {
    BSTR value = nullptr;
    Text() = default;
    explicit Text(const wchar_t* s) : value(SysAllocString(s)) {
        if (!value) throw E_OUTOFMEMORY;
    }
    Text(const Text&) = delete;
    Text& operator=(const Text&) = delete;
    ~Text() { SysFreeString(value); }
    wstring str() const { return value ? wstring(value, SysStringLen(value)) : L""; }
};

struct Firewall {
    Apartment com;
    ComPtr<INetFwPolicy2> policy;
    ComPtr<INetFwRules> rules;
    Firewall() {
        check(CoCreateInstance(__uuidof(NetFwPolicy2), nullptr, CLSCTX_INPROC_SERVER,
                               IID_PPV_ARGS(&policy)));
        if (!policy) throw E_UNEXPECTED;
        check(policy->get_Rules(&rules));
        if (!rules) throw E_UNEXPECTED;
    }
};

// Never accept arbitrary firewall display names as identifiers.
bool validId(const wstring& id) {
    GUID guid{};
    wchar_t canonical[39]{};
    return id.size() == idLength && id.front() == L'{' && id.back() == L'}' &&
           SUCCEEDED(CLSIDFromString(id.c_str(), &guid)) &&
           StringFromGUID2(guid, canonical, 39) == 39 && id == canonical;
}

bool validPath(wstring_view path) {
    if (path.size() < 4 || path.size() >= 32767 ||
        !((path[0] >= L'A' && path[0] <= L'Z') || (path[0] >= L'a' && path[0] <= L'z')) ||
        path.substr(1, 2) != L":\\" || path.find_first_of(L":/*?\"<>|%", 2) != path.npos ||
        std::any_of(path.begin(), path.end(), [](wchar_t ch) { return ch < 32; }))
        return false;
    path.remove_prefix(3);
    for (;;) {
        auto pos = path.find(L'\\');
        auto part = path.substr(0, pos);
        if (part.empty() || part.back() == L'.' || part.back() == L' ') return false;
        if (pos == path.npos) return true;
        path.remove_prefix(pos + 1);
    }
}

// Parse as a single literal, never a firewall expression, range or DNS name.
wstring peer(const wstring& address) {
    if (address.empty() || address.size() >= INET6_ADDRSTRLEN ||
        address.find(L'\0') != address.npos) return {};
    IN_ADDR v4{};
    IN6_ADDR v6{};
    wchar_t result[INET6_ADDRSTRLEN]{};
    if (InetPtonW(AF_INET, address.c_str(), &v4) == 1) {
        if (v4.s_addr == INADDR_ANY || v4.S_un.S_un_b.s_b1 == 127) return {};
        if (InetNtopW(AF_INET, &v4, result, INET6_ADDRSTRLEN)) return result;
    } else if (InetPtonW(AF_INET6, address.c_str(), &v6) == 1) {
        if (IN6_IS_ADDR_UNSPECIFIED(&v6) || IN6_IS_ADDR_LOOPBACK(&v6) ||
            IN6_IS_ADDR_V4MAPPED(&v6)) return {};
        if (InetNtopW(AF_INET6, &v6, result, INET6_ADDRSTRLEN)) return result;
    }
    return {};
}

template<class Visitor>
void forEachRule(INetFwRules* rules, Visitor visit) {
    ComPtr<IUnknown> entries;
    ComPtr<IEnumVARIANT> it;
    check(rules->get__NewEnum(&entries));
    if (!entries) throw E_UNEXPECTED;
    check(entries.As(&it));
    if (!it) throw E_UNEXPECTED;
    for (;;) {
        VARIANT item{};
        ULONG fetched{};
        HRESULT hr = it->Next(1, &item, &fetched);
        if (hr == S_FALSE && !fetched && item.vt == VT_EMPTY) break;
        // A partial result can own a dispatch reference even on failure.
        // Never mistake an inconsistent count or item for a complete list.
        ComPtr<INetFwRule> rule;
        if (SUCCEEDED(hr)) {
            hr = (hr == S_OK && fetched == 1 && item.vt == VT_DISPATCH && item.pdispVal)
                ? item.pdispVal->QueryInterface(IID_PPV_ARGS(&rule)) : E_UNEXPECTED;
        }
        VariantClear(&item);
        check(hr);
        if (!rule) throw E_UNEXPECTED;
        Text name;
        check(rule->get_Name(&name.value));
        visit(rule.Get(), name.str());
    }
}

bool isOurs(INetFwRule* rule, const wstring& id) {
    if (!validId(id)) return false;
    // Stop on a definite mismatch. A failed read of a candidate, however,
    // must not look like an absent rule to the list or duplicate check.
    Text grouping, description;
    check(rule->get_Grouping(&grouping.value));
    if (grouping.str() != group) return false;
    check(rule->get_Description(&description.value));
    if (description.str() != marker + id) return false;
    NET_FW_ACTION action = NET_FW_ACTION_MAX; // Zero would imply BLOCK even without a value.
    check(rule->get_Action(&action));
    if (action != NET_FW_ACTION_BLOCK) return false;
    NET_FW_RULE_DIRECTION direction{};
    check(rule->get_Direction(&direction));
    return direction == NET_FW_RULE_DIR_OUT;
}

} // namespace

namespace detail {
// Create a detached COM object. No system policy changes until INetFwRules::Add.
ComPtr<INetFwRule> draftRule(const Rule& r) {
    GUID guid{};
    wchar_t guidText[39]{};
    check(CoCreateGuid(&guid));
    if (StringFromGUID2(guid, guidText, 39) != 39) throw E_FAIL;
    const wstring id(guidText);
    ComPtr<INetFwRule> rule;
    check(CoCreateInstance(__uuidof(NetFwRule), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&rule)));
    if (!rule) throw E_UNEXPECTED;
    check(rule->put_Name(Text((ruleNamePrefix + id).c_str()).value));
    check(rule->put_Grouping(Text(group).value));
    check(rule->put_Description(Text((marker + id).c_str()).value));
    check(rule->put_Direction(NET_FW_RULE_DIR_OUT));
    check(rule->put_Action(NET_FW_ACTION_BLOCK));
    check(rule->put_Profiles(NET_FW_PROFILE2_ALL));
    if (!r.path.empty()) check(rule->put_ApplicationName(Text(r.path.c_str()).value));
    if (!r.address.empty()) check(rule->put_RemoteAddresses(Text(r.address.c_str()).value));
    if (r.port) {
        check(rule->put_Protocol(static_cast<long>(r.protocol)));
        check(rule->put_RemotePorts(Text(std::to_wstring(r.port).c_str()).value));
    }
    check(rule->put_Enabled(VARIANT_TRUE));
    return rule;
}

// ICM writes all profiles and no local, service, interface or identity restrictions.
// Keep externally narrowed rules visible, but never treat an incomplete
// description as a matching block or as authorization to remove the rule.
bool customScope(INetFwRule* rule, long protocol) {
    long profiles{};
    constexpr long allProfiles = NET_FW_PROFILE2_DOMAIN | NET_FW_PROFILE2_PRIVATE | NET_FW_PROFILE2_PUBLIC;
    if (FAILED(rule->get_Profiles(&profiles)) ||
        (profiles != NET_FW_PROFILE2_ALL && profiles != allProfiles)) return true;
    Text addresses, ports, service, types;
    if (FAILED(rule->get_LocalAddresses(&addresses.value)) || addresses.str() != L"*") return true;
    if ((protocol == NET_FW_IP_PROTOCOL_TCP || protocol == NET_FW_IP_PROTOCOL_UDP) &&
        (FAILED(rule->get_LocalPorts(&ports.value)) || ports.str() != L"*")) return true;
    if (FAILED(rule->get_ServiceName(&service.value)) || !service.str().empty() ||
        FAILED(rule->get_InterfaceTypes(&types.value)) || SysStringLen(types.value) != 3 ||
        _wcsicmp(types.value, L"All")) return true;
    VARIANT interfaces{};
    const auto hr = rule->get_Interfaces(&interfaces);
    const bool restricted = FAILED(hr) || interfaces.vt != VT_EMPTY;
    VariantClear(&interfaces);
    if (restricted) return true;

    // Older firewall implementations lack INetFwRule3. For other failures
    // we cannot verify that the rule is unrestricted.
    ComPtr<INetFwRule3> extended;
    const auto status = rule->QueryInterface(IID_PPV_ARGS(&extended));
    if (status == E_NOINTERFACE) return false;
    if (FAILED(status) || !extended) return true;
    for (auto get : {&INetFwRule3::get_LocalAppPackageId,
                     &INetFwRule3::get_LocalUserOwner,
                     &INetFwRule3::get_LocalUserAuthorizedList,
                     &INetFwRule3::get_RemoteUserAuthorizedList,
                     &INetFwRule3::get_RemoteMachineAuthorizedList}) {
        Text value;
        if (FAILED((extended.Get()->*get)(&value.value)) || SysStringLen(value.value)) return true;
    }
    long flags{};
    return FAILED(extended->get_SecureFlags(&flags)) || flags != NET_FW_AUTHENTICATE_NONE;
}

std::optional<Rule> parseRule(INetFwRule* rule, const wstring& name) {
    if (!name.starts_with(ruleNamePrefix)) return {};
    Rule r;
    r.id = name.substr(std::size(ruleNamePrefix) - 1);
    if (!isOurs(rule, r.id)) return {};
    Text app, remote;
    long protocol{};
    VARIANT_BOOL enabled{};
    check(rule->get_ApplicationName(&app.value));
    check(rule->get_RemoteAddresses(&remote.value));
    check(rule->get_Protocol(&protocol));
    check(rule->get_Enabled(&enabled));
    r.path = app.str();
    r.enabled = enabled != VARIANT_FALSE;
    r.address = remote.str();
    // The ownership, direction and block action are known. Keep these rules
    // visible even when Windows has been used to change their target. Never
    // expose a partially parsed target as a single peer or a wildcard.
    const auto unsupported = [&]() -> Rule {
        if (!validPath(r.path)) r.path.clear();
        r.address.clear();
        r.port = r.protocol = 0;
        r.customScope = r.unsupportedScope = true;
        return std::move(r);
    };
    if (r.address.starts_with(L'/') || r.address.find(L'\0') != r.address.npos ||
        r.path.find(L'\0') != r.path.npos) return {};
    if (r.address.empty()) return unsupported();
    // The firewall may return a single address with a host mask.
    if (r.address == L"*") r.address.clear();
    // In particular, FirewallAPI serializes one IPv6 address as "ip-ip".
    if (auto dash = r.address.find(L'-'); dash != r.address.npos) {
        const auto first = peer(r.address.substr(0, dash));
        if (first.empty() || first != peer(r.address.substr(dash + 1))) return unsupported();
        r.address = first;
    }
    for (wstring_view mask : {L"/255.255.255.255", L"/32", L"/128"}) {
        if (r.address.ends_with(mask)) {
            if ((r.address.find(L':') != r.address.npos) != (mask == L"/128")) return unsupported();
            r.address.resize(r.address.size() - mask.size());
            break;
        }
    }
    if (protocol != NET_FW_IP_PROTOCOL_ANY) {
        // Do not query TCP/UDP port properties for other protocols.
        if (protocol != IPPROTO_TCP && protocol != IPPROTO_UDP) return unsupported();
        Text ports;
        check(rule->get_RemotePorts(&ports.value));
        const auto port = ports.str();
        if (port.find(L'\0') != port.npos) return {};
        if (port.empty() || port.size() > 5 || port.find_first_not_of(L"0123456789") != port.npos)
            return unsupported();
        r.port = wcstoul(port.c_str(), nullptr, 10);
        r.protocol = static_cast<unsigned>(protocol);
    }
    if (!validateRule(r).empty()) return unsupported();
    r.customScope = customScope(rule, protocol);
    return r;
}

bool matchesBlock(const Rule& existing, const Rule& requested) {
    // Match the process view's Windows ordinal comparison, including paths
    // whose case differs outside the C runtime's default ASCII character set.
    // A name collision prevents removal but does not weaken an existing block.
    return existing.enabled && !existing.customScope && !existing.unsupportedScope &&
           !requested.readOnly() && existing.port == requested.port &&
           existing.protocol == requested.protocol && peer(existing.address) == peer(requested.address) &&
           CompareStringOrdinal(existing.path.c_str(), -1, requested.path.c_str(), -1, TRUE) == CSTR_EQUAL;
}
std::vector<Rule> readRules(INetFwRules* rules) {
    std::vector<Rule> result;
    const auto less = [](const wstring& a, const wstring& b) { return compareName(a, b) < 0; };
    std::map<wstring, size_t, decltype(less)> counts;
    forEachRule(rules, [&](INetFwRule* rule, const wstring& name) {
        // Remove takes a name, including rules filtered out below. Count the
        // same case-insensitive, NUL-terminated names in this one enumeration.
        // Ignore unrelated names without storing the entire firewall table.
        constexpr size_t prefix = std::size(ruleNamePrefix) - 1;
        constexpr size_t length = prefix + idLength;
        if (name.size() >= length && !name[length] && !_wcsnicmp(name.c_str(), ruleNamePrefix, prefix))
            ++counts[name.c_str() + prefix];
        if (auto item = detail::parseRule(rule, name))
            result.push_back(std::move(*item));
    });
    for (auto& item : result) item.duplicateId = counts.at(item.id) > 1;
    return result;
}
} // namespace detail

std::wstring validateRule(const Rule& r) {
    if (r.unsupportedScope) return L"请在 Windows 防火墙中查看和管理此规则的范围。";
    if (!r.path.empty() && !validPath(r.path))
        return L"需要程序的完整本地路径，不能使用通配符或环境变量。";
    if (!r.address.empty() && peer(r.address).empty())
        return L"请指定单个远程 IPv4 或 IPv6 地址，不支持回环地址或带区域编号的地址。";
    if (r.path.empty() && r.address.empty())
        return L"必须指定程序或远程 IP，不能阻止全部网络流量。";
    if (r.path.empty() || r.address.empty()) {
        if (r.protocol || r.port) return L"指定协议和端口时还需提供程序路径与远程 IP。";
    } else if ((r.protocol != IPPROTO_TCP && r.protocol != IPPROTO_UDP) ||
               !r.port || r.port > 65535) {
        return L"请指定 TCP 或 UDP 协议及有效的远程端口（1–65535）。";
    }
    return {};
}

std::vector<Rule> listRules(std::wstring& error) {
    error.clear();
    try {
        Firewall fw;
        return detail::readRules(fw.rules.Get());
    } catch (HRESULT hr) {
        error = message(hr);
        return {};
    }
}

std::wstring addRule(const Rule& r) {
    return addRule(r, nullptr);
}

std::wstring addRule(const Rule& r, std::wstring* createdId) {
    if (!r.id.empty()) return L"新增规则不能指定已有的编号。";
    if (r.readOnly()) return L"无法使用自定义范围创建规则。";
    if (auto error = validateRule(r); !error.empty()) return error;
    try {
        Firewall fw;
        auto& rules = fw.rules;
        for (const auto& existing : detail::readRules(rules.Get())) {
            if (detail::matchesBlock(existing, r))
                return L"相同的拦截规则已生效。";
        }
        auto rule = detail::draftRule(r);
        // Obtain the generated ID before mutation. Returning it after Add()
        // must not require another COM query, enumeration or allocation.
        wstring id;
        if (createdId) {
            Text name;
            check(rule->get_Name(&name.value));
            const auto text = name.str();
            if (!text.starts_with(ruleNamePrefix)) throw E_UNEXPECTED;
            id = text.substr(std::size(ruleNamePrefix) - 1);
            if (!validId(id)) throw E_UNEXPECTED;
        }
        check(rules->Add(rule.Get()));
        if (createdId) createdId->swap(id);
        return {};
    } catch (HRESULT hr) {
        return message(hr);
    }
}

std::wstring removeRule(const std::wstring& id, const Rule* confirmed) {
    if (!validId(id)) return L"规则编号无效。";
    try {
        Firewall fw;
        auto& rules = fw.rules;
        const auto target = ruleNamePrefix + id;
        // Remove() takes a display name. Do not proceed if the name is ambiguous.
        unsigned matches = 0;
        bool owned = false;
        forEachRule(rules.Get(), [&](INetFwRule* rule, const wstring& name) {
            if (compareName(target, name) != 0) return;
            ++matches;
            const auto current = detail::parseRule(rule, name);
            owned = name == target && current && !current->readOnly() &&
                    (!confirmed || *current == *confirmed);
        });
        if (matches != 1 || !owned) return L"未找到唯一匹配的 ICM 拦截规则，请刷新后重试。";
        check(rules->Remove(Text(target.c_str()).value));
        return {};
    } catch (HRESULT hr) {
        return message(hr);
    }
}
} // namespace icm
