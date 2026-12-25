// Exercise the production tray handlers with a synthetic Explorer and UI.
// A nonsignaled event stands in for a running UI process.
#include "../src/tray.h"
#include <windowsx.h>
#include <shellapi.h>
#include <cassert>
#include <cstdio>
#include <set>

namespace {
constexpr wchar_t target[] = L"C:\\Demo\\sample.exe";
struct Shell {
    bool v4{}, ready{true}, responsive{true}, timerOk{true}, notifyOk{true};
    bool postOk{true}, available{true}, delayed{}, spawnFail{}, existing{true};
    bool explorer{true}, extended{}, differentImage{};
    unsigned opens{}, inspections{}, menus{}, warnings{}, beeps{}, delay{}, sends{};
    unsigned dialogs{}, spawned{}, done{}, unconfirmed{}, adds{}, replies{};
    UINT posted{};
    DWORD_PTR openReply{};
    WPARAM lastWP{}, lastOpenRequest{};
    LPARAM lastLP{};
    std::wstring command;
    POINT point{};
    std::set<UINT_PTR> timers;
    void (*duringAdd)(HWND){};
    void (*duringDelete)(HWND){};
    HWND ui() { return reinterpret_cast<HWND>(this); }
} sim;

BOOL notify(DWORD op, NOTIFYICONDATAW* data) {
    if (op == NIM_ADD) {
        ++sim.adds;
        if (!sim.explorer) return FALSE;
        auto nested=sim.duringAdd;
        sim.duringAdd=nullptr;
        if (nested) nested(data->hWnd);
        return TRUE;
    }
    if (op == NIM_DELETE) {
        if (sim.duringDelete) sim.duringDelete(data->hWnd);
        return TRUE;
    }
    if (op == NIM_SETVERSION) return sim.v4;
    if (op == NIM_MODIFY && data->uFlags!=NIF_INFO) return sim.explorer;
    assert(op == NIM_MODIFY && data->uFlags == NIF_INFO && data->szInfo[0]);
    assert(!wcsstr(data->szInfo,L"sample") && !wcsstr(data->szInfoTitle,L"sample"));
    ++sim.warnings;
    if (wcsstr(data->szInfoTitle,L"未收到窗口确认")) ++sim.unconfirmed;
    return sim.notifyOk;
}
UINT_PTR arm(HWND, UINT_PTR id, UINT delay, TIMERPROC) {
    if (!sim.timerOk) return 0;
    sim.timers.insert(id);
    sim.delay = delay;
    return id;
}
BOOL disarm(HWND, UINT_PTR id) {
    sim.timers.erase(id);
    if (sim.timers.empty()) sim.delay=0;
    return TRUE;
}
DWORD testOwner(HWND, DWORD* pid) { *pid=GetCurrentProcessId(); return 1; }
DWORD testModule(HMODULE module, LPWSTR text, DWORD size) {
    if (!sim.extended) return GetModuleFileNameW(module,text,size);
    wcscpy_s(text,size,L"\\\\?\\C:\\Demo\\ICM.exe");
    return static_cast<DWORD>(wcslen(text));
}
BOOL testImage(HANDLE process, DWORD flags, LPWSTR text, PDWORD size) {
    if (!sim.extended) return QueryFullProcessImageNameW(process,flags,text,size);
    wcscpy_s(text,*size,sim.differentImage && process!=GetCurrentProcess() ?
             L"C:\\Other\\ICM.exe" : L"C:\\Demo\\ICM.exe");
    *size=static_cast<DWORD>(wcslen(text));
    return TRUE;
}
BOOL post(HWND, UINT msg, WPARAM wp, LPARAM lp) {
    if (!sim.postOk) {SetLastError(ERROR_INVALID_WINDOW_HANDLE);return FALSE;}
    sim.posted=msg;
    sim.lastWP=wp;
    sim.lastLP=lp;
    return TRUE;
}
BOOL spawn(LPCWSTR, LPWSTR command, LPSECURITY_ATTRIBUTES, LPSECURITY_ATTRIBUTES, BOOL, DWORD,
           LPVOID, LPCWSTR, LPSTARTUPINFOW, LPPROCESS_INFORMATION info) {
    ++sim.spawned;
    sim.command=command;
    if (sim.spawnFail) return FALSE;
    info->hProcess=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    info->hThread=CreateEventW(nullptr,TRUE,TRUE,nullptr);
    info->dwProcessId=GetCurrentProcessId();
    return TRUE;
}
BOOL processCode(HANDLE, DWORD* code) { *code=sim.done; return TRUE; }
LRESULT send(HWND dest, UINT msg, WPARAM wp, LPARAM arg, UINT flags, UINT wait, PDWORD_PTR reply) {
    assert(dest == sim.ui() && wait <= 50 && (flags & SMTO_ABORTIFHUNG));
    ++sim.sends;
    if (!sim.responsive) return 0;
    if (msg == WM_COPYDATA) {
        const auto data = reinterpret_cast<const COPYDATASTRUCT*>(arg);
        assert(data->cbData == sizeof(target) && !wcscmp(static_cast<LPCWSTR>(data->lpData),target));
        std::wstring accepted;
        *reply=icm::receiveInspect(wp,arg,accepted,reinterpret_cast<HWND>(wp));
        if (*reply && !accepted.empty()) {
            assert(accepted==target);
            ++sim.inspections;
        }
    } else {
        assert(msg == WM_APP+10);
        *reply=sim.openReply;
        if (*reply==icm::openUnavailable) return 1;
        if (wp && arg) post(reinterpret_cast<HWND>(arg),icm::openAccepted,wp,GetCurrentProcessId());
        if (icm::acceptWindowOpen(wp,sim.lastOpenRequest)) ++sim.opens;
    }
    if (sim.delayed) {SetLastError(ERROR_TIMEOUT);return 0;}
    return 1;
}
UINT testPopup(int x, int y) { ++sim.menus; sim.point={x,y}; return 0; }
}

#define RegisterWindowMessageW(s) 0xc001
#define Shell_NotifyIconW notify
#define SetTimer arm
#define KillTimer disarm
#define GetWindowLongPtrW(h,i) reinterpret_cast<LONG_PTR>(h)
#define FindWindowExW(p,prev,cls,title) (sim.ready && !prev ? sim.ui() : nullptr)
#define GetWindowThreadProcessId testOwner
#define GetModuleFileNameW testModule
#define QueryFullProcessImageNameW testImage
#define ReplyMessage(result) (++sim.replies)
#define AllowSetForegroundWindow(pid) ((void)0)
#define SendMessageTimeoutW send
#define GetCursorPos(p) (*(p)=POINT{123,456})
#define CreatePopupMenu() reinterpret_cast<HMENU>(&sim)
#define AppendMenuW(...) ((void)0)
#define SetMenuDefaultItem(...) ((void)0)
#define SetForegroundWindow(h) ((void)0)
#define TrackPopupMenu(m,f,x,y,...) testPopup(x,y)
#define DestroyMenu(m) ((void)0)
#define FindWindowW(cls,title) (sim.existing ? sim.ui() : nullptr)
#define GetFileAttributesW(path) (sim.available ? FILE_ATTRIBUTE_NORMAL : INVALID_FILE_ATTRIBUTES)
#define CreateProcessW spawn
#define MessageBoxW(...) (++sim.dialogs)
#define GetExitCodeProcess processCode
#define PostMessageW post
#define MessageBeep(style) (++sim.beeps)
#include "../src/tray.cpp"

static LRESULT inspectFromLauncher(HWND dest) {
    COPYDATASTRUCT data{icm::inspectMessage,sizeof(target),const_cast<wchar_t*>(target)};
    return icm::trayProc(dest,WM_COPYDATA,reinterpret_cast<WPARAM>(sim.ui()),reinterpret_cast<LPARAM>(&data));
}

int main() {
    using namespace icm;
    Host host;
    host.window=reinterpret_cast<HWND>(&host);
    host.child=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    assert(host.child);
    host.pid=GetCurrentProcessId();
    host.icon.uID=1;
    host.installIcon();
    auto event=[&](WPARAM wp, LPARAM lp){ trayProc(host.window,trayEvent,wp,lp); };
    auto tick=[&]{ trayProc(host.window,WM_TIMER,host.openTimer,0); };
    auto reopen=[&]{ trayProc(host.window,openWindow,0,0); };
    auto ack=[&]{ trayProc(host.window,sim.posted,sim.lastWP,sim.lastLP); };

    // Legacy clicks work even if the shell declines version 4.
    event(1,WM_LBUTTONUP);
    event(1,WM_RBUTTONUP);
    assert(sim.opens==1 && sim.menus==1 && sim.point.x==123 && sim.point.y==456);
    sim.v4=true;
    trayProc(host.window,host.taskbarCreated,0,0);
    event(1,WM_LBUTTONUP);
    event(1,WM_RBUTTONUP);
    event(0,MAKELPARAM(WM_LBUTTONUP,1));
    event(0,MAKELPARAM(NIN_SELECT,1));
    event(MAKEWPARAM(87,91),MAKELPARAM(WM_CONTEXTMENU,1));
    assert(sim.opens==2 && sim.menus==2 && sim.point.x==87 && sim.point.y==91);
    event(0,MAKELPARAM(NIN_KEYSELECT,1));
    assert(sim.opens==3);

    // Slow UI startup used to lose the request after eight timer ticks.
    sim.ready=false;
    host.show(target);
    for(int i=0;i<8;++i)tick();
    assert(host.inspect==target && sim.delay && !sim.warnings);
    sim.ready=true;
    const auto staleTimer=host.openTimer;
    tick();
    trayProc(host.window,WM_TIMER,staleTimer,0);
    assert(host.inspect.empty() && !sim.delay && sim.inspections==1 && sim.opens==3);

    sim.responsive=false;
    host.show(target);
    unsigned elapsed=0;
    for(int i=0; i<24 && sim.delay; ++i) { elapsed+=sim.delay; tick(); }
    assert(elapsed==15000 && !sim.delay && host.inspect.empty() && sim.warnings==1);
    auto attempts=sim.sends;
    tick();
    assert(sim.sends==attempts && sim.warnings==1);
    sim.responsive=true;
    host.show();
    assert(sim.opens==4 && sim.inspections==1);

    sim.timerOk=false;
    sim.ready=false;
    sim.notifyOk=false;
    host.show();
    assert(sim.warnings==2 && sim.beeps==1 && !sim.delay && !host.openRetries);

    sim.timerOk=sim.ready=sim.notifyOk=true;
    sim.available=false;
    host.show(target);
    assert(sim.warnings==3 && host.inspect.empty() && !sim.delay);
    reopen();
    assert(sim.opens==5);
    sim.available=true;

    // A missing acknowledgement can follow successful delivery. A delayed
    // reply or a repeat delivery must not activate the same selection twice.
    sim.delayed=true;
    host.show(target);
    assert(sim.inspections==2 && sim.posted==inspectAccepted && sim.delay);
    ack();
    assert(!host.openTimer && host.inspect.empty());
    host.show(target);
    sim.delayed=false;
    tick();
    assert(sim.inspections==3 && host.inspect.empty() && !host.openTimer);

    // A late receipt and queued timer from an older click cannot cancel or
    // accelerate another activation. Ordinary open supersedes a stale path.
    sim.delayed=true;
    host.show(target);
    auto obsolete=host.openTimer;
    sim.ready=false;
    host.show(target);
    const auto pending=host.openTimer;
    ack();
    trayProc(host.window,WM_TIMER,obsolete,0);
    assert(host.openTimer==pending && host.inspect==target && host.openRetries==1);
    sim.delayed=false;
    sim.ready=true;
    reopen();
    assert(sim.opens==6 && host.inspect.empty() && !host.openTimer);

    // The UI accepted a slow open and the user closed it before the retry.
    sim.delayed=true;
    reopen();
    assert(host.openTimer && SetEvent(host.child));
    assert(sim.posted==openAccepted && sim.lastWP==host.request);
    ack();
    assert(!host.openTimer && !host.uncertain);
    tick();
    assert(!host.openTimer && !sim.spawned && sim.warnings==3);
    sim.delayed=false;
    sim.spawnFail=true;
    host.show(target);
    assert(sim.dialogs==1 && !host.child && host.inspect.empty());
    sim.spawnFail=false;
    reopen();
    assert(sim.command.find(target)==std::wstring::npos && host.child && host.openTimer);
    sim.done=1;
    assert(SetEvent(host.child));
    tick();
    assert(!host.child && !host.openTimer && sim.warnings==4 && sim.spawned==2);
    reopen();
    tick();
    assert(host.child && !host.openTimer);

    sim.postOk=false;
    assert(runTray(false)==1 && runTray(true)==1 && requestTrayExit()==1);
    sim.existing=false;
    assert(requestTrayExit()==0);
    sim.existing=sim.postOk=true;
    assert(runTray(false)==0 && runTray(true)==0 && requestTrayExit()==0);

    // Ten thousand independent clicks, alternating lost and late ACKs.
    const unsigned before=sim.inspections;
    for (int i=0;i<10000;++i) {
        sim.delayed=true;
        host.show(target);
        assert(host.openTimer);
        sim.delayed=false;
        if (i%2) tick(); else ack();
        assert(!host.openTimer && host.inspect.empty() && !sim.delay);
    }
    assert(sim.inspections-before==10000 && sim.warnings==4);

    // The UI may stay alive, hidden, while a controller is pending. A lost
    // acknowledgement must not show it again after the user minimized it.
    const auto opens=sim.opens;
    sim.delayed=true;
    reopen();
    assert(host.openTimer && sim.opens==opens+1);
    sim.delayed=false;
    tick();
    assert(!host.openTimer && sim.opens==opens+1);
    // An undelivered first attempt must still reach the UI on retry.
    sim.responsive=false;
    reopen();
    assert(host.openTimer && sim.opens==opens+1);
    sim.responsive=true;
    tick();
    assert(!host.openTimer && sim.opens==opens+2);
    reopen();
    assert(sim.opens==opens+3);
    assert(acceptWindowOpen(0,sim.lastOpenRequest) && acceptWindowOpen(0,sim.lastOpenRequest));

    // Process creation succeeded but the startup watcher could not be armed.
    assert(SetEvent(host.child));
    sim.timerOk=false;
    host.show(target);
    assert(host.child && !host.openTimer && !host.checkingStartup && sim.warnings==5);
    assert(SetEvent(host.child));
    sim.timerOk=true;
    reopen();
    tick();
    assert(host.child && !host.openTimer && sim.warnings==5);
    // Delivered requests have a receipt even if SendMessageTimeout fails.
    // Old, mismatched and unrelated receipts cannot cancel a later request.
    for(bool path : {false,true}) {
        const auto launches=sim.spawned;
        sim.delayed=true;
        if(path)host.show(target);else reopen();
        assert(host.uncertain && host.openTimer && sim.lastWP==host.request);
        const auto correct=path?inspectAccepted:openAccepted;
        assert(sim.posted==correct);
        trayProc(host.window,correct,host.request-1,host.pid);
        trayProc(host.window,correct,host.request,host.pid+1);
        trayProc(host.window,path?openAccepted:inspectAccepted,host.request,host.pid);
        if(!path)trayProc(host.window,inspectRejected,host.request,host.pid);
        assert(host.uncertain && host.openTimer && host.inspect.empty()!=path);
        ack();
        assert(!host.uncertain && !host.openTimer && sim.spawned==launches);
        sim.delayed=false;
    }
    // Timeout before dispatch, then a clean UI exit: no receipt, no
    // automatic re-open and only one "not confirmed" notification.
    sim.done=0;
    for(bool path : {false,true}) {
        if(!host.child) {
            reopen();
            assert(host.checkingStartup && host.child && SetEvent(host.child));
            tick();
            assert(!host.child && !host.openTimer && sim.unconfirmed==1);
            reopen();tick();
        }
        const auto launches=sim.spawned, alerts=sim.warnings;
        const auto applied=sim.inspections+sim.opens;
        sim.responsive=false;
        if(path)host.show(target);else reopen();
        assert(host.openTimer && host.uncertain && SetEvent(host.child));
        const auto stale=host.openTimer;
        tick();
        trayProc(host.window,WM_TIMER,stale,0);
        ack();
        assert(!host.child && !host.openTimer && !host.uncertain && host.inspect.empty());
        assert(sim.spawned==launches && sim.inspections+sim.opens==applied);
        assert(sim.warnings==alerts+1 && sim.unconfirmed==(path?2u:1u));
        sim.responsive=true;
    }
    std::puts("PASS: open and inspect receipts, stale ACKs, unconfirmed clean exit and intentional startup close");
    std::puts("PASS: tray clicks, delayed delivery, rejection, startup, exit and 10000 exactly-once selections");

    // The first receipt could not be queued. If the synchronous retry also
    // times out, a duplicate must repeat the receipt, never the UI action.
    reopen();tick();
    for (bool accepted : {true,false}) {
        const auto alerts=sim.warnings, applied=sim.inspections;
        sim.available=accepted;
        sim.delayed=true;
        sim.postOk=false;
        host.show(target);
        assert(host.uncertain && host.openTimer);
        sim.postOk=true;
        sim.available=!accepted; // A retry must return the original decision.
        tick();
        assert(sim.lastWP==host.request && sim.posted==(accepted?inspectAccepted:inspectRejected));
        ack();
        assert(!host.openTimer && sim.timers.empty() && !host.uncertain);
        assert(sim.inspections==applied+accepted && sim.warnings==alerts+!accepted);
    }
    sim.available=true;
    sim.delayed=false;

    // Explorer registration may dispatch another activation before returning.
    // Only the latest request owns a timer, including when the UI is not ready.
    host.icon.hWnd=host.window;
    host.iconReady=false;
    sim.ready=false;
    sim.duringAdd=[](HWND hwnd){ reinterpret_cast<Host*>(hwnd)->show(target); };
    const auto applied=sim.inspections;
    reopen();
    assert(host.inspect==target && host.openRetries==1 && sim.timers.size()==1);
    sim.ready=true;
    tick();
    assert(sim.inspections==applied+1 && !host.openTimer && sim.timers.empty());

    // A second Explorer restart during registration invalidates that result.
    // Repeated broadcasts within the shell call must not recurse or poll.
    auto restart=[](HWND hwnd){ trayProc(hwnd,reinterpret_cast<Host*>(hwnd)->taskbarCreated,0,0); };
    for (int i=0;i<4;++i) {
        sim.duringAdd=restart;
        if (!i) restart(host.window);
        else trayProc(host.window,WM_TIMER,host.iconTimer,0);
        assert(!host.iconReady && bool(host.iconTimer)==(i<3));
        assert(sim.timers.size()==(i<3?1u:0u));
    }
    host.ensureIcon();
    assert(host.iconReady && !host.iconTimer && sim.timers.empty());

    // A queued icon retry must not consume a new registration's budget or
    // accelerate an unrelated slow activation.
    sim.explorer=false;
    restart(host.window);
    const auto oldIcon=host.iconTimer;
    restart(host.window);
    sim.ready=false;
    host.show(target);
    const auto currentIcon=host.iconTimer, currentOpen=host.openTimer;
    const auto adds=sim.adds;
    assert(oldIcon && currentIcon && currentOpen && sim.timers.size()==2);
    trayProc(host.window,WM_TIMER,oldIcon,0);
    assert(sim.adds==adds && host.iconTimer==currentIcon && host.retries==1);
    assert(host.openTimer==currentOpen && host.openRetries==1);
    sim.explorer=sim.ready=true;
    trayProc(host.window,WM_TIMER,currentIcon,0);
    assert(host.iconReady && !host.iconTimer && host.openTimer==currentOpen);
    tick();
    assert(sim.timers.empty() && sim.inspections==applied+2);

    // An extended launch spelling can differ from the process image name.
    // Both images must still have the same full path, not just the same leaf.
    sim.extended=sim.differentImage=true;
    assert(!inspectFromLauncher(host.window) && !sim.replies);
    sim.differentImage=false;
    assert(inspectFromLauncher(host.window) && sim.replies==1 && sim.inspections==applied+3);
    sim.extended=false;
    assert(validInspectPath(L"C:\\A.EXE") && validInspectPath(L"C:\\工具 目录\\演示.exe"));
    for (auto bad : {L"x.exe",L"C:\\Demo\\test.exe:alt.exe",L"C:\\Demo\\..\\x.exe",
                     L"C:\\Demo\\x.exe\"",L"C:\\Demo\\x.exe ",L"C:\\Demo\\a\tb.exe"})
        assert(!validInspectPath(bad));
    std::wstring embedded(target);
    embedded.insert(4,1,L'\0');
    assert(!validInspectPath(embedded));

    // Ordinary opens previously returned both 0 and TRUE. Only an explicit
    // closing reply can defer an open until the old UI has exited.
    const auto previousOpens=sim.opens, spawned=sim.spawned, warnings=sim.warnings;
    reopen();
    sim.openReply=TRUE;
    reopen();
    assert(sim.opens==previousOpens+2 && !host.openTimer);
    sim.openReply=openUnavailable;
    sim.posted=0;
    reopen();
    assert(host.openTimer && !host.uncertain && !sim.posted);
    tick();
    assert(host.openTimer && sim.spawned==spawned && sim.opens==previousOpens+2);
    assert(SetEvent(host.child));
    tick();
    assert(host.checkingStartup && sim.spawned==spawned+1);
    sim.openReply=TRUE;
    tick();
    assert(!host.openTimer && sim.warnings==warnings && sim.spawned==spawned+1);

    // Closing while the original shell call is on the stack must not launch
    // a replacement child or arm another startup timer when it unwinds.
    host.iconReady=false;
    sim.duringAdd=[](HWND hwnd){ reinterpret_cast<Host*>(hwnd)->close(); };
    sim.duringDelete=[](HWND hwnd){ assert(!inspectFromLauncher(hwnd)); };
    const auto launches=sim.spawned;
    reopen();
    reopen();
    assert(!host.child && sim.spawned==launches && sim.timers.empty() && sim.replies==1);
    std::puts("PASS: duplicate inspection receipts and reentrant shell registration");
    std::puts("PASS: stale icon retries, process image checks, path validation and shutdown rejection");
    std::puts("PASS: legacy open replies and one deferred launch after a closing UI exits");
}
