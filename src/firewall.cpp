#include "firewall.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <netfw.h>
#include <wrl/client.h>

#include <algorithm>
#include <optional>
#include <string_view>

namespace icm {
namespace {
using Microsoft::WRL::ComPtr;
using std::wstring;
using std::wstring_view;

constexpr wchar_t prefix[] = L"ICM Block ";
constexpr wchar_t group[] = L"ICM";
constexpr wchar_t marker[] = L"ICM outbound block v1 ";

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
        check(policy->get_Rules(&rules));
    }
};

// Never accept arbitrary firewall display names as identifiers.
bool validId(const wstring& id) {
    GUID guid{};
    wchar_t canonical[39]{};
    return id.size() == 38 && id.front() == L'{' && id.back() == L'}' &&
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
    check(entries.As(&it));
    for (;;) {
        VARIANT item{};
        HRESULT hr = it->Next(1, &item, nullptr);
        if (hr == S_FALSE) break;
        check(hr);
        ComPtr<INetFwRule> rule;
        hr = (item.vt == VT_DISPATCH && item.pdispVal)
            ? item.pdispVal->QueryInterface(IID_PPV_ARGS(&rule)) : E_UNEXPECTED;
        VariantClear(&item);
        check(hr);
        Text name;
        check(rule->get_Name(&name.value));
        visit(rule.Get(), name.str());
    }
}

bool isOurs(INetFwRule* rule, const wstring& id) {
    Text grouping, description;
    NET_FW_ACTION action{};
    NET_FW_RULE_DIRECTION direction{};
    return validId(id) &&
           SUCCEEDED(rule->get_Grouping(&grouping.value)) && grouping.str() == group &&
           SUCCEEDED(rule->get_Description(&description.value)) && description.str() == marker + id &&
           SUCCEEDED(rule->get_Action(&action)) && action == NET_FW_ACTION_BLOCK &&
           SUCCEEDED(rule->get_Direction(&direction)) && direction == NET_FW_RULE_DIR_OUT;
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
    check(rule->put_Name(Text((prefix + id).c_str()).value));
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

std::optional<Rule> parseRule(INetFwRule* rule, const wstring& name) {
    if (!name.starts_with(prefix)) return {};
    Rule r;
    r.id = name.substr(std::size(prefix) - 1);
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
    // The firewall may return a single address with a host mask.
    if (r.address == L"*") r.address.clear();
    // In particular, FirewallAPI serializes one IPv6 address as "ip-ip".
    if (auto dash = r.address.find(L'-'); dash != r.address.npos) {
        const auto first = peer(r.address.substr(0, dash));
        if (first.empty() || first != peer(r.address.substr(dash + 1))) return {};
        r.address = first;
    }
    for (wstring_view mask : {L"/255.255.255.255", L"/32", L"/128"}) {
        if (r.address.ends_with(mask)) {
            if ((r.address.find(L':') != r.address.npos) != (mask == L"/128")) return {};
            r.address.resize(r.address.size() - mask.size());
            break;
        }
    }
    if (protocol != NET_FW_IP_PROTOCOL_ANY) {
        Text ports;
        check(rule->get_RemotePorts(&ports.value));
        const auto port = ports.str();
        if (port.empty() || port.size() > 5 || port.find_first_not_of(L"0123456789") != port.npos)
            return {};
        r.port = wcstoul(port.c_str(), nullptr, 10);
        r.protocol = static_cast<unsigned>(protocol);
    }
    if (!validateRule(r).empty()) return {};
    return r;
}
} // namespace detail

namespace {
std::vector<Rule> readRules(INetFwRules* rules) {
    std::vector<Rule> result;
    forEachRule(rules, [&](INetFwRule* rule, const wstring& name) {
        if (auto item = detail::parseRule(rule, name))
            result.push_back(std::move(*item));
    });
    return result;
}
} // namespace

std::wstring validateRule(const Rule& r) {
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
        return readRules(fw.rules.Get());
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
    if (auto error = validateRule(r); !error.empty()) return error;
    try {
        Firewall fw;
        auto& rules = fw.rules;
        const auto address = peer(r.address);
        for (const auto& existing : readRules(rules.Get())) {
            if (existing.enabled && existing.port == r.port && existing.protocol == r.protocol &&
                peer(existing.address) == address && !_wcsicmp(existing.path.c_str(), r.path.c_str()))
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
            if (!text.starts_with(prefix)) throw E_UNEXPECTED;
            id = text.substr(std::size(prefix) - 1);
            if (!validId(id)) throw E_UNEXPECTED;
        }
        check(rules->Add(rule.Get()));
        if (createdId) createdId->swap(id);
        return {};
    } catch (HRESULT hr) {
        return message(hr);
    }
}

std::wstring removeRule(const std::wstring& id) {
    if (!validId(id)) return L"规则编号无效。";
    try {
        Firewall fw;
        auto& rules = fw.rules;
        const auto target = prefix + id;
        // Remove() takes a display name. Do not proceed if the name is ambiguous.
        unsigned matches = 0;
        bool owned = false;
        forEachRule(rules.Get(), [&](INetFwRule* rule, const wstring& name) {
            if (_wcsicmp(target.c_str(), name.c_str()) != 0) return;
            ++matches;
            owned = name == target && isOurs(rule, id);
        });
        if (matches != 1 || !owned) return L"未找到唯一匹配的 ICM 拦截规则，请刷新后重试。";
        check(rules->Remove(Text(target.c_str()).value));
        return {};
    } catch (HRESULT hr) {
        return message(hr);
    }
}
} // namespace icm
