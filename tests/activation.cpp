// Compile this test translation unit separately. No desktop windows, real
// tray icons, preferences, privileged helpers or connection tables are used.
#include "../src/ui.h"
#include <shellapi.h>
#include <cassert>
#include <cstdio>
#include <cstdlib>

namespace {
using namespace icm;
struct Simulated {
    unsigned adds{}, versions{}, scans{}, releases{}, timers{};
    unsigned dpi{96};
    RECT work{},client{},position{};
    bool explorer{}, registered{};
    Window* app{};
    wstring text;
    bool reopen{}, inspect{}, cancel{};
    HANDLE exitHandle{};
    bool allowExit{};
    unsigned shows{}, receipts{};
    DWORD trayPID{100};
    HWND foundTray{};
    WPARAM lastRequest{};
    HWND tray() { return reinterpret_cast<HWND>(this); }
} sim;

BOOL iconCall(DWORD op, NOTIFYICONDATAW* data) {
    if (op == NIM_ADD) {
        ++sim.adds;
        if (!sim.explorer || sim.registered) return FALSE;
        sim.registered = true;
        return TRUE;
    }
    if (op == NIM_MODIFY) return sim.explorer && sim.registered;
    assert(op == NIM_SETVERSION && data->uVersion == NOTIFYICON_VERSION_4);
    ++sim.versions;
    return TRUE;
}
UINT_PTR testTimer(HWND, UINT_PTR id, UINT, TIMERPROC) { ++sim.timers; return id; }
BOOL testKill(HWND, UINT_PTR) { return TRUE; }
BOOL testPosition(HWND,HWND,int x,int y,int w,int h,UINT) {
    sim.position={x,y,x+w,y+h};
    return TRUE;
}
BOOL editText(HWND, LPCWSTR value) {
    sim.text = value;
    sim.app->onMessage(WM_COMMAND, MAKEWPARAM(0, EN_CHANGE),
                        reinterpret_cast<LPARAM>(sim.app->edit));
    return TRUE;
}
int readEditText(HWND edit, LPWSTR text, int capacity) {
    assert(edit && edit==sim.app->edit && capacity>0);
    const auto n=sim.text.copy(text,static_cast<size_t>(capacity-1));
    text[n]=L'\0';
    return static_cast<int>(n);
}
void showDuringHide(int mode) {
    if(mode!=SW_HIDE)++sim.shows;
    if(mode!=SW_HIDE || !sim.reopen)return;
    sim.reopen=false;
    sim.app->show(sim.inspect?L"C:\\Other\\app.exe":L"");
    if(sim.cancel)sim.app->hide();
}
BOOL captureReceipt(HWND window,UINT message,WPARAM request,LPARAM pid) {
    assert(window==sim.tray() && message==openAccepted && pid==GetCurrentProcessId());
    ++sim.receipts;
    sim.lastRequest=request;
    return TRUE;
}
}

#define SetTimer testTimer
#define KillTimer testKill
#define Shell_NotifyIconW iconCall
#define RegisterWindowMessageW(s) 0xc001
#include "../src/tray.cpp"
#undef RegisterWindowMessageW
#undef Shell_NotifyIconW
#define SetWindowTextW editText
#define GetWindowTextLengthW(h) int(sim.text.size())
#define GetWindowTextW readEditText
#define FindWindowW(cls,title) sim.foundTray
#define requestOwnedTrayExit(h) (sim.exitHandle=(h),sim.allowExit)
#define GetWindowThreadProcessId(h,p) (*(p)=sim.trayPID,1u)
#define GetProcessId(h) 100u
#define PostMessageW captureReceipt
#define ReplyMessage(result) ((void)0)
#define ShowWindow(how,mode) showDuringHide(mode)
#define IsIconic(h) FALSE
#define DestroyWindow(h) ((void)0)
#define SetForegroundWindow(h) ((void)0)
#define SetFocus(h) ((void)0)
#define GetDpiForWindow(h) sim.dpi
#define GetClientRect(h,p) (*(p)=sim.client, TRUE)
#define MonitorFromWindow(h,f) reinterpret_cast<HMONITOR>(1)
#define MonitorFromRect(r,f) reinterpret_cast<HMONITOR>(1)
#define GetMonitorInfoW(m,p) ((p)->rcWork=sim.work, TRUE)
#define SetWindowPos testPosition
#define IsZoomed(h) FALSE
#include "../src/ui.cpp"
#undef IsZoomed
#undef SetWindowPos
#undef GetMonitorInfoW
#undef MonitorFromRect
#undef MonitorFromWindow
#undef GetClientRect
#undef GetDpiForWindow
#undef SetFocus
#undef SetForegroundWindow
#undef IsIconic
#undef ShowWindow
#undef ReplyMessage
#undef PostMessageW
#undef GetProcessId
#undef GetWindowThreadProcessId
#undef requestOwnedTrayExit
#undef DestroyWindow
#undef FindWindowW
#undef GetWindowTextW
#undef GetWindowTextLengthW
#undef SetWindowTextW
#undef KillTimer
#undef SetTimer

namespace icm {
std::vector<Connection> scanForDisplay(wstring& error) {
    ++sim.scans;
    error.clear();
    Connection a, b;
    a.pid=100; a.image={L"app.exe",L"C:\\Sample\\app.exe"};
    b.pid=200; b.image={L"app.exe",L"C:\\Other\\app.exe"};
    return {a,b};
}
void releaseDisplayCache() { ++sim.releases; }
ULONGLONG readPauseDeadline(const Job&) { std::abort(); }
std::vector<Rule> listRules(wstring&) { std::abort(); }
wstring launchAction(HWND, Op, const Connection&, const wstring&, Job&, bool&) { std::abort(); }
wstring openRuleViewer(HWND, HANDLE&, bool&) { std::abort(); }
wstring validateRule(const Rule&) { std::abort(); }
bool canPause(const Connection&) { std::abort(); }
bool canTerminate(const Connection&) { std::abort(); }
wstring stateName(const Connection&) { std::abort(); }
}

static void checkSmallWorkAreas() {
    Window app;
    for(unsigned dpi : {96u,120u,144u,168u,192u,240u,288u}) {
        for(auto size : {SIZE{1280,680}, SIZE{1366,728}, SIZE{1920,1032}, SIZE{3840,2100}}) {
            sim.dpi=dpi;
            sim.work={-size.cx,32,0,32+size.cy};
            const float normal=dpi/96.f;
            sim.client={0,0,size.cx-LONG(16*normal),size.cy-LONG(40*normal)};
            MINMAXINFO limits{};
            app.onMessage(WM_GETMINMAXINFO,0,reinterpret_cast<LPARAM>(&limits));
            assert(limits.ptMinTrackSize.x==std::min(size.cx,LONG(885*normal)));
            assert(limits.ptMinTrackSize.y==std::min(size.cy,LONG(565*normal)));
            RECT proposed{-size.cx,32,50,100+size.cy};
            app.onMessage(WM_DPICHANGED,0,reinterpret_cast<LPARAM>(&proposed));
            assert(EqualRect(&sim.position,&sim.work));
            assert(app.w>=863.9f && app.h>=519.9f && app.scale>0 && app.scale<=normal);
            if(sim.client.right>=864*normal && sim.client.bottom>=520*normal)
                assert(app.scale==normal);
        }
    }
    std::puts("PASS: 28 work area and DPI combinations, including negative monitor origins");
}
static void checkReactivation() {
    for(bool job:{false,true})for(bool frozen:{false,true})
    for(bool inspect:{false,true})for(bool cancel:{false,true})for(bool detail:{false,true}){
        Window app;
        sim.app=&app;
        app.edit=reinterpret_cast<HWND>(&app);
        app.go(Connections);
        assert(app.count()==2);
        if(detail)app.choose(Row);
        assert(app.detail==detail);
        app.frozen=frozen;
        if(job){
            app.pending=CreateEventW(nullptr,TRUE,FALSE,nullptr);
            assert(app.pending);
        }
        sim.reopen=true;
        sim.inspect=inspect;
        sim.cancel=cancel;
        app.hide();
        assert(!sim.reopen && !app.hiding && !app.reopen && app.reopenPath.empty());
        assert(app.hidden==cancel && app.closing==(cancel&&!job));
        assert(!app.detail && app.selectedTask<0);
        if(cancel)continue;
        assert(app.source.size()==2 && app.count()==(inspect?1:2) && app.frozen==frozen);
        if(inspect)assert(app.source.at(app.view.rows.front()).pid==200);
    }
    std::puts("PASS: tray activation and cancellation during hide, pending job and frozen view");
}
static void checkInspectionAlias() {
    wchar_t full[32768]{},alias[32768]{},image[32768]{};
    DWORD size=32768;
    assert(GetModuleFileNameW(nullptr,full,32768));
    assert(QueryFullProcessImageNameW(GetCurrentProcess(),0,image,&size));
    if(!GetShortPathNameW(full,alias,32768) || !_wcsicmp(full,alias)){
        std::puts("SKIP: this volume did not supply a distinct short name");
        return;
    }
    assert(validInspectPath(alias));
    std::vector<Connection> rows(1);
    rows[0].pid=100;
    rows[0].image={L"activation.exe",image};
    for(auto name:{full,alias}){
        Window app;
        sim.app=&app;
        app.edit=reinterpret_cast<HWND>(&app);
        app.show(name);
        assert(app.inspectPath==sim.text && app.query==app.inspectPath);
        assert(app.makeView(rows).rows.size()==1);
    }
    std::puts("PASS: long and short executable aliases match the same exact process path");
}
static void checkShutdownRequests() {
    Window app;
    app.host=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    assert(app.host);
    app.page=Settings;
    app.choose(Quit);
    assert(sim.exitHandle==app.host && !app.closing && !app.hidden && !app.toast.empty());
    const auto sender=reinterpret_cast<LPARAM>(sim.tray());
    const auto before=sim.shows;
    assert(app.onMessage(WM_APP+10,41,sender)==TRUE);
    assert(app.lastOpenRequest==41 && sim.shows==before+1 && sim.receipts==1 && sim.lastRequest==41);
    sim.allowExit=true;
    app.choose(Quit);
    assert(app.closing && app.hidden);
    assert(app.onMessage(WM_APP+10,41,sender)==TRUE);
    assert(sim.receipts==2 && sim.lastRequest==41 && sim.shows==before+1);
    assert(app.onMessage(WM_APP+10,42,sender)==openUnavailable);
    assert(app.onMessage(WM_APP+10,0,0)==openUnavailable);
    sim.trayPID=101; // A replacement tray must not receive the stale receipt.
    app.onMessage(WM_APP+10,41,sender);
    assert(sim.receipts==2 && app.lastOpenRequest==41 && sim.shows==before+1);
    std::puts("PASS: Settings exit failure and retry, late open receipts and shutdown deduplication");
}
int main() {
    using namespace icm;
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    checkSmallWorkAreas();
    Host host;
    host.installIcon();
    for (unsigned i=0; i<3; ++i) {
        host.ensureIcon();
        assert(host.iconTimer && sim.adds==i+1);
        host.installIcon();
    }
    assert(!host.iconReady && !host.iconTimer && sim.timers==3);
    sim.explorer=true;
    host.ensureIcon();
    host.ensureIcon();
    assert(host.iconReady && sim.adds==5 && sim.versions==1 && sim.timers==3);
    host.installIcon(); // A duplicate shell broadcast with an existing icon.
    assert(host.iconReady && !host.iconTimer && sim.versions==2);

    for (bool frozen : {false,true}) {
        Window app;
        sim.app=&app;
        app.edit=reinterpret_cast<HWND>(&app);
        app.pending=CreateEventW(nullptr, TRUE, FALSE, nullptr);
        assert(app.pending);
        app.tasks.emplace_back();
        app.page=Rules;
        app.source.reserve(10000);
        app.rules.reserve(100);
        app.frozen=frozen;
        const auto releases=sim.releases, scans=sim.scans;
        app.hide();
        assert(app.hidden && app.pending && app.tasks.size()==1 && sim.releases==releases+1);
        assert(!app.source.capacity() && !app.rules.capacity());
        app.show(L"C:\\Sample\\app.exe");
        assert(!app.hidden && app.frozen==frozen && app.page==Connections);
        assert(sim.scans==scans+1 && app.inspectPath==sim.text && app.query==sim.text);
        assert(app.count()==1 && app.source.at(app.view.rows.at(0)).pid==100);
        app.show(L"C:\\Other\\app.exe");
        assert(sim.scans==scans+2 && app.count()==1 && app.source.at(app.view.rows.at(0)).pid==200);
        editText(app.edit,L"app.exe");
        assert(app.inspectPath.empty() && app.count()==2 && app.query==L"app.exe");
        app.go(Processes);
        assert(app.query.empty() && sim.scans==scans+(frozen?2:3));
    }
    std::puts("PASS: bounded tray recovery, hidden controller cleanup and single-scan exact activation");
    checkReactivation();
    checkInspectionAlias();
    checkShutdownRequests();
}
