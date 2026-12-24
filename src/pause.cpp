#include "pause.h"
#include "network.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <initguid.h>
#include <fwpmu.h>

#include <cstring>
#include <cwchar>
#include <memory>

namespace icm {
namespace {

struct Address {
    UINT32 v4{};
    FWP_BYTE_ARRAY16 v6{};

    bool parse(const std::wstring& text, bool ipv6) {
        if (text.find(L'\0') != std::wstring::npos) return false;
        if (!ipv6) {
            IN_ADDR ip{};
            if (InetPtonW(AF_INET, text.c_str(), &ip) != 1) return false;
            v4 = ntohl(ip.s_addr); // Numeric WFP condition values are in host order.
            const auto high = v4 >> 24;
            return high > 0 && high != 127 && high < 224 && (v4 >> 16) != 0xa9fe;
        }

        IN6_ADDR ip{};
        if (InetPtonW(AF_INET6, text.c_str(), &ip) != 1 ||
            IN6_IS_ADDR_UNSPECIFIED(&ip) || IN6_IS_ADDR_LOOPBACK(&ip) ||
            IN6_IS_ADDR_V4MAPPED(&ip) || IN6_IS_ADDR_V4COMPAT(&ip) ||
            IN6_IS_ADDR_MULTICAST(&ip) || IN6_IS_ADDR_LINKLOCAL(&ip) ||
            IN6_IS_ADDR_SITELOCAL(&ip)) return false;
        std::memcpy(v6.byteArray16, ip.u.Byte, sizeof v6.byteArray16);
        return true;
    }

    void fill(FWP_CONDITION_VALUE0& value, bool ipv6) {
        value.type = ipv6 ? FWP_BYTE_ARRAY16_TYPE : FWP_UINT32;
        if (ipv6) value.byteArray16 = &v6;
        else value.uint32 = v4;
    }
};

bool validate(const Connection& c, Address& local, Address& remote) {
    if (!c.tcp || c.state != MIB_TCP_STATE_ESTAB || c.pid <= 4 || !c.birth ||
        !c.localPort || c.localPort > 65535 || !c.remotePort || c.remotePort > 65535 ||
        !local.parse(c.local, c.v6) || !remote.parse(c.remote, c.v6)) return false;
    return c.v6 ? std::memcmp(&local.v6, &remote.v6, sizeof local.v6) != 0
                : local.v4 != remote.v4;
}

std::wstring failure(DWORD status) {
    if (status == ERROR_ACCESS_DENIED || status == E_ACCESSDENIED)
        return L"临时阻断需要管理员权限。";
    wchar_t code[16]{};
    swprintf_s(code, L"0x%08lX", status);
    return std::wstring(L"无法创建临时阻断，请检查 Windows 筛选平台服务。错误码 ") + code;
}

} // namespace

bool canPause(const Connection& c) {
    Address local, remote;
    return validate(c, local, remote);
}

std::wstring PauseFilter::start(const Connection& c) {
    if (engine_) return L"临时阻断已生效。";
    Address local, remote;
    if (!validate(c, local, remote)) return L"请选择已建立且可识别的非本机 TCP 连接。";
    const auto compartment = GetCurrentThreadCompartmentId();
    if (!compartment) return L"无法确定当前网络隔离区。";

    // Transport layers do not expose the owning PID. Check ownership just before
    // installing the two filters. Never fall back to a less specific match.
    FWPM_FILTER_CONDITION0 conditions[7]{};
    conditions[0].fieldKey = FWPM_CONDITION_IP_PROTOCOL;
    conditions[0].conditionValue.type = FWP_UINT8;
    conditions[0].conditionValue.uint8 = IPPROTO_TCP;
    conditions[1].fieldKey = FWPM_CONDITION_IP_LOCAL_ADDRESS;
    local.fill(conditions[1].conditionValue, c.v6);
    conditions[2].fieldKey = FWPM_CONDITION_IP_REMOTE_ADDRESS;
    remote.fill(conditions[2].conditionValue, c.v6);
    conditions[3].fieldKey = FWPM_CONDITION_IP_LOCAL_PORT;
    conditions[3].conditionValue.type = FWP_UINT16;
    conditions[3].conditionValue.uint16 = static_cast<UINT16>(c.localPort);
    conditions[4].fieldKey = FWPM_CONDITION_IP_REMOTE_PORT;
    conditions[4].conditionValue.type = FWP_UINT16;
    conditions[4].conditionValue.uint16 = static_cast<UINT16>(c.remotePort);
    conditions[5].fieldKey = FWPM_CONDITION_COMPARTMENT_ID;
    conditions[5].conditionValue.type = FWP_UINT32;
    conditions[5].conditionValue.uint32 = compartment;
    conditions[6].fieldKey = FWPM_CONDITION_FLAGS;
    conditions[6].conditionValue.type = FWP_UINT32;
    conditions[6].conditionValue.uint32 = FWP_CONDITION_FLAG_IS_LOOPBACK;
    for (auto& condition : conditions) condition.matchType = FWP_MATCH_EQUAL;
    conditions[6].matchType = FWP_MATCH_FLAGS_NONE_SET;

    wchar_t name[] = L"ICM · 临时阻断单条 TCP 连接";
    FWPM_FILTER0 filter{};
    filter.displayData.name = name;
    filter.subLayerKey = FWPM_SUBLAYER_UNIVERSAL;
    filter.action.type = FWP_ACTION_BLOCK;
    filter.weight.type = FWP_EMPTY;
    filter.filterCondition = conditions;
    filter.numFilterConditions = ARRAYSIZE(conditions);

    FWPM_SESSION0 session{};
    session.displayData.name = name;
    session.flags = FWPM_SESSION_FLAG_DYNAMIC;
    session.txnWaitTimeoutInMSec = 1000;
    HANDLE handle{};
    DWORD result = FwpmEngineOpen0(nullptr, RPC_C_AUTHN_WINNT, nullptr, &session, &handle);
    if (result) return failure(result);
    std::unique_ptr<void, decltype(&FwpmEngineClose0)> pending(handle, FwpmEngineClose0);
    result = FwpmTransactionBegin0(handle, 0);
    if (result) return failure(result);
    // The connection may have disappeared while waiting for the transaction lock.
    if (!isCurrent(c)) {
        FwpmTransactionAbort0(handle);
        return L"连接或所属进程已变化，请刷新列表。";
    }
    filter.layerKey = c.v6 ? FWPM_LAYER_INBOUND_TRANSPORT_V6 : FWPM_LAYER_INBOUND_TRANSPORT_V4;
    result = FwpmFilterAdd0(handle, &filter, nullptr, &inbound_);
    filter.layerKey = c.v6 ? FWPM_LAYER_OUTBOUND_TRANSPORT_V6 : FWPM_LAYER_OUTBOUND_TRANSPORT_V4;
    if (!result) result = FwpmFilterAdd0(handle, &filter, nullptr, &outbound_);
    if (!result) result = FwpmTransactionCommit0(handle);
    if (result) {
        FwpmTransactionAbort0(handle);
        return failure(result);
    }
    engine_ = pending.release();
    return {};
}

PauseFilter::~PauseFilter() {
    if (!engine_) return;
    if (FwpmTransactionBegin0(engine_, 0) == ERROR_SUCCESS) {
        if (FwpmFilterDeleteById0(engine_, inbound_) ||
            FwpmFilterDeleteById0(engine_, outbound_) ||
            FwpmTransactionCommit0(engine_)) FwpmTransactionAbort0(engine_);
    }
    // A dynamic session is the safety net if explicit removal failed.
    FwpmEngineClose0(engine_);
}

} // namespace icm
