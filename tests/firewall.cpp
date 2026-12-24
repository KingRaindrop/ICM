#include "../src/firewall.h"

#include <windows.h>
#include <netfw.h>
#include <wrl/client.h>
#include <cassert>
#include <cstdio>
#include <optional>

namespace icm::detail {
Microsoft::WRL::ComPtr<INetFwRule> draftRule(const Rule& r);
std::optional<Rule> parseRule(INetFwRule* rule, const std::wstring& name);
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
    if (!parsed || !parsed->enabled || parsed->port != original.port ||
        parsed->protocol != original.protocol || parsed->address != original.address ||
        _wcsicmp(parsed->path.c_str(), original.path.c_str()) != 0) {
        BSTR raw{};
        draft->get_RemoteAddresses(&raw);
        fprintf(stderr, "Unexpected normalization: %ls, parsed=%d\n", raw ? raw : L"(null)", int(bool(parsed)));
        SysFreeString(raw);
        return false;
    }
    // A renamed or modified draft must not be accepted as an ICM rule.
    if (parseRule(draft.Get(), L"ICM Block {00000000-0000-0000-0000-000000000000}")) return false;
    if (FAILED(draft->put_Direction(NET_FW_RULE_DIR_IN))) return false;
    return !parseRule(draft.Get(), name);
}

// No writes to the firewall, no elevation and no live connection required.
int main() {
    using icm::Rule;
    using icm::validateRule;
    const auto path = L"C:\\Program Files\\测试软件\\ICM.exe";
    const auto addr = L"192.0.2.17";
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
        for (const auto& original : {Rule{L"", path, addr, 443, 6},
                                     Rule{L"", path, L"2001:db8::2", 53, 17},
                                     Rule{L"", path, L""}, Rule{L"", L"", addr}}) {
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
    puts("Detached firewall draft round trips passed.");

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
        assert(validateRule(rule).empty());
    }
    printf("Read-only enumeration passed (%zu ICM rules).\n", rules.size());
}
