// Link only src/pause.cpp, ws2_32.lib and iphlpapi.lib. These local stubs
// replace all WFP calls so the tests do not modify any filtering policy.
#include "../src/network.h"
#include "../src/pause.h"
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <fwpmu.h>
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdio>

static struct {
    bool current{true}, v6{}, failOpen{}, failBegin{}, failCommit{}, open{}, transaction{};
    int failAdd{}, failDelete{}, adds{}, deletes{}, commits{}, aborts{}, closes{};
} mock;

bool icm::isCurrent(const Connection&) {
    assert(mock.transaction && mock.adds == 0);
    return mock.current;
}

DWORD WINAPI FwpmEngineOpen0(const wchar_t* server, UINT32, SEC_WINNT_AUTH_IDENTITY_W*,
                             const FWPM_SESSION0* session, HANDLE* handle) {
    assert(!server && !mock.open && session && session->flags == FWPM_SESSION_FLAG_DYNAMIC);
    if (mock.failOpen) return ERROR_ACCESS_DENIED;
    mock.open = true;
    *handle = &mock;
    return 0;
}
DWORD WINAPI FwpmEngineClose0(HANDLE handle) {
    assert(handle == &mock && mock.open && !mock.transaction);
    mock.open = false;
    ++mock.closes;
    return 0;
}
DWORD WINAPI FwpmTransactionBegin0(HANDLE handle, UINT32 flags) {
    assert(handle == &mock && mock.open && !mock.transaction && !flags);
    if (mock.failBegin) return ERROR_ACCESS_DENIED;
    mock.transaction = true;
    return 0;
}
DWORD WINAPI FwpmTransactionCommit0(HANDLE handle) {
    assert(handle == &mock && mock.transaction);
    if (mock.failCommit) return ERROR_ACCESS_DENIED;
    assert(mock.adds == 2 && mock.deletes == 2 * mock.commits);
    ++mock.commits;
    mock.transaction = false;
    return 0;
}
DWORD WINAPI FwpmTransactionAbort0(HANDLE handle) {
    assert(handle == &mock && mock.transaction);
    ++mock.aborts;
    mock.transaction = false;
    return 0;
}
DWORD WINAPI FwpmFilterAdd0(HANDLE handle, const FWPM_FILTER0* f, PSECURITY_DESCRIPTOR, UINT64* id) {
    assert(handle == &mock && mock.transaction);
    const GUID in = mock.v6 ? FWPM_LAYER_INBOUND_TRANSPORT_V6 : FWPM_LAYER_INBOUND_TRANSPORT_V4;
    const GUID out = mock.v6 ? FWPM_LAYER_OUTBOUND_TRANSPORT_V6 : FWPM_LAYER_OUTBOUND_TRANSPORT_V4;
    assert(f->layerKey == (mock.adds ? out : in));
    assert(f->subLayerKey == FWPM_SUBLAYER_UNIVERSAL);
    assert(f->flags == 0 && f->action.type == FWP_ACTION_BLOCK && f->numFilterConditions == 7);
    const auto* c = f->filterCondition;
    for (int i = 0; i < 6; ++i) assert(c[i].matchType == FWP_MATCH_EQUAL);
    assert(c[0].fieldKey == FWPM_CONDITION_IP_PROTOCOL && c[0].conditionValue.type == FWP_UINT8 &&
           c[0].conditionValue.uint8 == IPPROTO_TCP);
    assert(c[1].fieldKey == FWPM_CONDITION_IP_LOCAL_ADDRESS);
    assert(c[2].fieldKey == FWPM_CONDITION_IP_REMOTE_ADDRESS);
    if (mock.v6) {
        for (int i = 1; i <= 2; ++i) {
            const auto& value = c[i].conditionValue;
            assert(value.type == FWP_BYTE_ARRAY16_TYPE);
            const UINT8 expected[16]{0x20, 1, 0x0d, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, UINT8(i)};
            assert(!memcmp(value.byteArray16->byteArray16, expected, sizeof expected));
        }
    } else {
        assert(c[1].conditionValue.type == FWP_UINT32 && c[1].conditionValue.uint32 == 0xc0000201);
        assert(c[2].conditionValue.type == FWP_UINT32 && c[2].conditionValue.uint32 == 0xc6336402);
    }
    assert(c[3].fieldKey == FWPM_CONDITION_IP_LOCAL_PORT && c[3].conditionValue.type == FWP_UINT16 &&
           c[3].conditionValue.uint16 == 52525);
    assert(c[4].fieldKey == FWPM_CONDITION_IP_REMOTE_PORT && c[4].conditionValue.type == FWP_UINT16 &&
           c[4].conditionValue.uint16 == 443);
    assert(c[5].fieldKey == FWPM_CONDITION_COMPARTMENT_ID && c[5].conditionValue.type == FWP_UINT32 &&
           c[5].conditionValue.uint32 == GetCurrentThreadCompartmentId());
    assert(c[6].fieldKey == FWPM_CONDITION_FLAGS && c[6].matchType == FWP_MATCH_FLAGS_NONE_SET &&
           c[6].conditionValue.uint32 == FWP_CONDITION_FLAG_IS_LOOPBACK);
    *id = 200 + ++mock.adds;
    return mock.adds == mock.failAdd ? ERROR_ACCESS_DENIED : ERROR_SUCCESS;
}
DWORD WINAPI FwpmFilterDeleteById0(HANDLE handle, UINT64 id) {
    assert(handle == &mock && mock.transaction && mock.commits == 1);
    ++mock.deletes;
    assert(id == UINT64(200 + mock.deletes));
    return mock.deletes == mock.failDelete ? ERROR_ACCESS_DENIED : ERROR_SUCCESS;
}

int main() {
    const icm::Connection v4{true, false, 300, 5, 52525, 443, 1,
                             L"192.0.2.1", L"198.51.100.2", {L"test.exe", L"C:\\test.exe"}};
    auto v6 = v4;
    v6.v6 = true;
    v6.local = L"2001:db8::1";
    v6.remote = L"2001:db8::2";
    for (auto c : {v4, v6}) {
        mock = {};
        mock.v6 = c.v6;
        assert(icm::canPause(c));
        {
            icm::PauseFilter filter;
            assert(filter.start(c).empty() && mock.commits == 1 && mock.open);
            assert(!filter.start(c).empty() && mock.adds == 2);
        }
        assert(mock.closes == 1 && !mock.open && mock.commits == 2 && !mock.aborts);
    }

    auto c = v4;
    for (const auto* address : {L"127.0.0.1", L"127.20.0.3", L"192.0.2.1", L"0.0.0.0",
                                 L"224.0.0.1", L"169.254.1.2", L"", L"*", L"192.0.2.0/24"}) {
        c.remote = address;
        assert(!icm::canPause(c));
    }
    c = v6;
    for (const auto* address : {L"::1", L"::ffff:127.0.0.1", L"::", L"fe80::1%8", L"fe80::1",
                                 L"2001:db8::1", L"ff02::1", L"2001:db8::2%3"}) {
        c.remote = address;
        assert(!icm::canPause(c));
    }
    c = v4; c.pid = 4; assert(!icm::canPause(c));
    c = v4; c.birth = 0; assert(!icm::canPause(c));
    c = v4; c.tcp = false; assert(!icm::canPause(c));
    c = v4; c.state = 2; assert(!icm::canPause(c));
    c = v4; c.localPort = 0; assert(!icm::canPause(c));
    c = v4; c.remotePort = 65536; assert(!icm::canPause(c));

    mock = {};
    mock.failOpen = true;
    assert(!icm::PauseFilter{}.start(v4).empty() && !mock.open && !mock.closes && !mock.adds);
    mock = {};
    mock.failBegin = true;
    assert(!icm::PauseFilter{}.start(v4).empty() && !mock.open && !mock.aborts && !mock.adds);
    mock = {};
    mock.current = false;
    assert(!icm::PauseFilter{}.start(v4).empty() && !mock.open && mock.adds == 0);
    assert(mock.aborts == 1 && !mock.commits);
    for (int index : {1, 2}) {
        mock = {};
        mock.failAdd = index;
        assert(!icm::PauseFilter{}.start(v4).empty());
        assert(!mock.open && mock.aborts == 1 && !mock.commits && mock.closes == 1 && mock.adds == index);
        mock = {};
        mock.failDelete = index;
        assert(icm::PauseFilter{}.start(v4).empty());
        assert(!mock.open && mock.aborts == 1 && mock.commits == 1 && mock.closes == 1 && mock.deletes == index);
    }
    mock = {};
    mock.failCommit = true;
    assert(!icm::PauseFilter{}.start(v4).empty());
    assert(!mock.open && mock.aborts == 1 && !mock.commits);
    // Teardown must close the dynamic session even if its explicit cleanup
    // transaction cannot begin or commit.
    for (bool begin : {true, false}) {
        mock = {};
        {
            icm::PauseFilter filter;
            assert(filter.start(v4).empty());
            mock.failBegin = begin;
            mock.failCommit = !begin;
        }
        assert(!mock.open && mock.closes == 1 && mock.commits == 1);
        assert(mock.aborts == !begin && mock.deletes == (begin ? 0 : 2));
    }
    std::puts("PASS: simulated WFP transactions, exact endpoints and error cleanup");
}
