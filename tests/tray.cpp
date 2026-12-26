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
    bool explorer{true}, extended{}, differentImage{}, uiClosing{};
    bool imageDenied{};
    DWORD imageLength{};
    unsigned shortQueries{}, longQueries{}, inspectAdvice{};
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

// Keep discovery, the startup mutex and tray process lifetime local to this
// test. An event doubles as a process handle, with no desktop or real tray.
struct Lifecycle {
    HANDLE gate{}, process{};
    bool held{}, timeout{}, abandoned{}, registering{}, staleOwner{}, denied{}, hung{}, queued{};
    DWORD now{}, waitForRegistration{}, waited{};
    unsigned created{}, closes{}, ownerChecks{};
    void* host{};
    HWND tray() { return reinterpret_cast<HWND>(this); }
} life;

HANDLE mockMutex(LPCWSTR name) {
    HANDLE event=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    assert(event);
    if (!wcscmp(name,icm::trayMutex)) {
        assert(!life.gate && !life.held);
        life.gate=event;
    }
    return event;
}
DWORD mockWait(HANDLE object,DWORD timeout) {
    if (life.gate && object==life.gate) {
        assert(!life.held && timeout<=5000);
        if (life.timeout) {life.gate=nullptr;return WAIT_TIMEOUT;}
        life.held=true;
        if (life.registering) {
            assert(!sim.existing && life.waitForRegistration<=timeout);
            life.now+=life.waitForRegistration;
            life.registering=false;
            sim.existing=true;
        }
        return life.abandoned?WAIT_ABANDONED:WAIT_OBJECT_0;
    }
    if (life.process && object==life.process) {
        assert(life.held && life.queued && timeout<=4000);
        life.waited=timeout;
        if (life.hung) return WAIT_TIMEOUT;
        life.queued=false;
        sim.existing=false;
        return WAIT_OBJECT_0;
    }
    return WaitForSingleObject(object,timeout);
}
BOOL mockRelease(HANDLE gate) {
    assert(life.gate==gate && life.held);
    life.gate=life.process=nullptr;
    life.held=false;
    return TRUE;
}
HANDLE mockOpenProcess(DWORD access,BOOL inherit,DWORD pid) {
    if (access!=SYNCHRONIZE) return OpenProcess(access,inherit,pid);
    assert(life.held && pid==GetCurrentProcessId()+1);
    if (life.denied) return nullptr;
    life.process=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    assert(life.process);
    return life.process;
}
HWND createHost(LPCWSTR cls,LPVOID state);
BOOL finishHost();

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
    if (wcsstr(data->szInfo,L"右键")) ++sim.inspectAdvice;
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
DWORD testOwner(HWND hwnd, DWORD* pid) {
    *pid=GetCurrentProcessId();
    if (hwnd==life.tray()) {
        ++life.ownerChecks;
        *pid+=life.staleOwner && life.process ? 2 : 1;
    }
    return 1;
}
DWORD testModule(HMODULE module, LPWSTR text, DWORD size) {
    if (sim.imageLength) {
        if (sim.imageLength>=size) return size;
        wmemset(text,L'a',sim.imageLength);
        text[sim.imageLength]=0;
        return sim.imageLength;
    }
    if (!sim.extended) return GetModuleFileNameW(module,text,size);
    wcscpy_s(text,size,L"\\\\?\\C:\\Demo\\ICM.exe");
    return static_cast<DWORD>(wcslen(text));
}
BOOL testImage(HANDLE process, DWORD flags, LPWSTR text, PDWORD size) {
    if (process!=GetCurrentProcess()) {
        if (*size==MAX_PATH) ++sim.shortQueries;
        else { assert(*size==32768); ++sim.longQueries; }
    }
    if (sim.imageDenied) {SetLastError(ERROR_ACCESS_DENIED);return FALSE;}
    if (sim.imageLength) {
        if (sim.imageLength>=*size) {SetLastError(ERROR_INSUFFICIENT_BUFFER);return FALSE;}
        *size=sim.imageLength;
        wmemset(text,L'a',*size);
        text[*size]=0;
        if (sim.differentImage && process!=GetCurrentProcess()) text[*size-1]=L'b';
        return TRUE;
    }
    if (!sim.extended) return QueryFullProcessImageNameW(process,flags,text,size);
    wcscpy_s(text,*size,sim.differentImage && process!=GetCurrentProcess() ?
             L"C:\\Other\\ICM.exe" : L"C:\\Demo\\ICM.exe");
    *size=static_cast<DWORD>(wcslen(text));
    return TRUE;
}
BOOL post(HWND dest, UINT msg, WPARAM wp, LPARAM lp) {
    if (!sim.postOk) {SetLastError(ERROR_INVALID_WINDOW_HANDLE);return FALSE;}
    if (dest==life.tray()) {
        assert(life.held);
        if (msg==WM_CLOSE) {
            assert(life.process);
            life.queued=true;
            ++life.closes;
        }
    }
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
        *reply=icm::receiveInspect(wp,arg,accepted,reinterpret_cast<HWND>(wp),sim.uiClosing);
        if (*reply==icm::openUnavailable) {
            assert(sim.uiClosing && accepted.empty());
            return 1;
        }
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
#define FindWindowW(cls,title) (sim.existing ? life.tray() : nullptr)
#define OpenProcess mockOpenProcess
#define CreateMutexW(a,b,c) mockMutex(c)
#define WaitForSingleObject mockWait
#define ReleaseMutex mockRelease
#define GetTickCount64() ULONGLONG(life.now)
#define RegisterClassW(wc) ((void)(wc),1)
#define CreateWindowExW(ex,cls,n,s,x,y,w,h,p,m,i,obj) createHost(cls,obj)
#define DestroyWindow(h) ((void)(h))
#define IsWindow(h) ((h)!=nullptr)
#define GetMessageW(...) finishHost()
#define TranslateMessage(...) ((void)0)
#define DispatchMessageW(...) ((void)0)
#define PostQuitMessage(code) ((void)0)
#define GetFileAttributesW(path) (sim.available ? FILE_ATTRIBUTE_NORMAL : INVALID_FILE_ATTRIBUTES)
#define CreateProcessW spawn
#define MessageBoxW(...) (++sim.dialogs)
#define GetExitCodeProcess processCode
#define PostMessageW post
#define MessageBeep(style) (++sim.beeps)
#include "../src/tray.cpp"

namespace {
HWND createHost(LPCWSTR cls,LPVOID state) {
    if (!wcscmp(cls,L"STATIC")) return sim.ui();
    assert(!wcscmp(cls,icm::trayClass) && state && life.held && !sim.existing);
    life.host=state;
    auto host=static_cast<icm::Host*>(state);
    host->window=reinterpret_cast<HWND>(host);
    ++life.created;
    sim.existing=true;
    return host->window;
}
BOOL finishHost() {
    assert(!life.held && life.host);
    static_cast<icm::Host*>(life.host)->close();
    life.host=nullptr;
    return FALSE;
}
} // namespace

static LRESULT inspectFromLauncher(HWND dest) {
    COPYDATASTRUCT data{icm::inspectMessage,sizeof(target),const_cast<wchar_t*>(target)};
    return icm::trayProc(dest,WM_COPYDATA,reinterpret_cast<WPARAM>(sim.ui()),reinterpret_cast<LPARAM>(&data));
}

static void testTrayLifetime() {
    using namespace icm;
    // The simulated tray consumes WM_CLOSE only when the caller waits for
    // exit. A second launch must not enqueue work on that same tray.
    for (bool hidden:{false,true}) {
        sim={};life={};
        assert(requestTrayExit()==0 && life.closes==1 && life.waited==4000);
        assert(!sim.existing && !life.held && !life.gate && !life.queued);
        assert(runTray(hidden)==0 && life.created==1 && sim.existing && !life.held);
        assert(sim.spawned==(hidden?0u:1u));
    }
    // Discovery at the start of --exit misses the new host unless we
    // synchronize with the launching process before looking for its HWND.
    sim={};life={};
    sim.existing=false;
    life.registering=true;
    life.waitForRegistration=2300;
    assert(requestTrayExit()==0 && life.closes==1 && life.waited==1700);
    assert(!sim.existing && !life.held && !life.gate);
    for (int mode=0;mode<5;++mode) {
        sim={};life={};
        life.timeout=mode==0;
        life.staleOwner=mode==1;
        life.denied=mode==2;
        life.hung=mode==3;
        sim.postOk=mode!=4;
        assert(requestTrayExit()==1 && sim.existing && !life.held && !life.gate);
        assert(life.closes==unsigned(life.hung) && life.waited==(life.hung?4000u:0u));
        if (life.timeout) assert(!life.ownerChecks && runTray(false)==1 && !life.created);
        if (life.staleOwner) assert(life.ownerChecks==2);
    }
    sim={};life={};
    life.abandoned=true;
    assert(requestTrayExit()==0 && !life.held && !sim.existing);
    assert(requestTrayExit()==0 && !life.held && life.closes==1);
    sim={};life={};
    std::puts("PASS: immediate restart, exit during registration, stale owner and bounded shutdown");
}

static void testInspectStartup() {
    using namespace icm;
    Host host;
    host.window=reinterpret_cast<HWND>(&host);
    host.installIcon();
    for (bool inspect:{true,false}) {
        const auto warnings=sim.warnings, advice=sim.inspectAdvice;
        if (inspect)host.show(target);else host.show();
        assert(host.checkingStartup && host.startupInspect==inspect && host.inspect.empty());
        sim.done=1;
        assert(SetEvent(host.child));
        trayProc(host.window,WM_TIMER,host.openTimer,0);
        assert(!host.child && !host.checkingStartup && !host.startupInspect);
        assert(sim.warnings==warnings+1 && sim.inspectAdvice==advice+unsigned(inspect));
    }
    // If confirmation times out, the user still needs the original action.
    sim.timerOk=false;
    host.show(target);
    assert(host.child && host.inspect.empty() && !host.startupInspect && sim.inspectAdvice==2);
    host.close();
    sim={};
    std::puts("PASS: cold inspection hints survive startup failures without retaining a selected path");
}

static void testImageBuffers() {
    using namespace icm;
    for (DWORD length:{MAX_PATH-1ul,MAX_PATH+0ul,32767ul,32768ul}) {
        sim={};
        sim.imageLength=length;
        assert(sameImage(sim.ui())==(length<32768));
        assert(sim.shortQueries==1 && sim.longQueries==unsigned(length>=MAX_PATH));
        sim.differentImage=true;
        assert(!sameImage(sim.ui()));
    }
    sim={};
    sim.imageDenied=true;
    assert(!sameImage(sim.ui()) && sim.shortQueries==1 && !sim.longQueries);
    sim={};
    sim.imageLength=80;
    for (int i=0;i<2000;++i) assert(sameImage(sim.ui()));
    assert(sim.shortQueries==2000 && !sim.longQueries);
    sim={};
    std::puts("PASS: 2000 short image checks without growth, length boundaries and full-path mismatch");
}

int main() {
    using namespace icm;
    testTrayLifetime();
    testInspectStartup();
    testImageBuffers();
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

    // Shutdown is not a blanket retry. Unnumbered requests keep the old
    // FALSE response, and invalid paths or senders must still be rejected.
    sim.uiClosing=true;
    sim.posted=0;
    COPYDATASTRUCT data{inspectMessage,sizeof(target),const_cast<wchar_t*>(target)};
    const auto sender=reinterpret_cast<WPARAM>(host.window);
    const auto payload=reinterpret_cast<LPARAM>(&data);
    std::wstring received;
    assert(receiveInspect(sender,payload,received,host.window,true)==FALSE);
    data.dwData|=ULONG_PTR(host.request+1)<<32;
    assert(receiveInspect(sender,payload,received,sim.ui(),true)==FALSE);
    assert(receiveInspect(sender,payload,received)==FALSE);
    sim.available=false;
    host.show(target);
    assert(!host.openTimer && host.inspect.empty() && sim.warnings==warnings+1 && !sim.posted);
    sim.available=true;

    // An inspection delivered before shutdown must not cause another launch
    // even if its synchronous result and first receipt were both lost.
    sim.uiClosing=false;
    sim.delayed=true;
    sim.postOk=false;
    const auto inspected=sim.inspections;
    host.show(target);
    assert(host.openTimer && host.uncertain && sim.inspections==inspected+1);
    sim.uiClosing=sim.postOk=true;
    sim.delayed=false;
    tick();
    assert(!host.openTimer && sim.inspections==inspected+1 && sim.posted==inspectAccepted);

    for (bool timeoutFirst : {false,true}) {
        const auto initialLaunches=sim.spawned;
        sim.responsive=!timeoutFirst;
        sim.posted=0;
        assert(inspectFromLauncher(host.window));
        assert(host.openTimer && host.uncertain==timeoutFirst && host.inspect==target);
        sim.responsive=true;
        tick();
        assert(host.openTimer && !host.uncertain && !sim.posted && host.inspect==target);
        assert(sim.spawned==initialLaunches && sim.inspections==inspected+1);
        const auto old=host.openTimer;
        assert(SetEvent(host.child));
        tick();
        trayProc(host.window,WM_TIMER,old,0);
        assert(host.checkingStartup && sim.spawned==initialLaunches+1);
        assert(sim.command.ends_with(std::wstring(L" \"")+target+L"\""));
        tick();
        assert(!host.openTimer && host.inspect.empty() && sim.spawned==initialLaunches+1);
        assert(sim.warnings==warnings+1 && sim.inspections==inspected+1);
    }
    const auto beforeStall=sim.spawned;
    host.show(target);
    elapsed=0;
    for(int i=0;i<24 && host.openTimer;++i) {elapsed+=sim.delay;tick();}
    assert(elapsed==15000 && !host.openTimer && host.inspect.empty());
    assert(sim.spawned==beforeStall && sim.warnings==warnings+2);
    sim.uiClosing=false;
    std::puts("PASS: closing UI defers fresh inspections once, preserves rejection and bounds retries");

    // Closing while the original shell call is on the stack must not launch
    // a replacement child or arm another startup timer when it unwinds.
    host.iconReady=false;
    sim.duringAdd=[](HWND hwnd){ reinterpret_cast<Host*>(hwnd)->close(); };
    sim.duringDelete=[](HWND hwnd){ assert(!inspectFromLauncher(hwnd)); };
    const auto launches=sim.spawned;
    reopen();
    reopen();
    assert(!host.child && sim.spawned==launches && sim.timers.empty() && sim.replies==3);
    std::puts("PASS: duplicate inspection receipts and reentrant shell registration");
    std::puts("PASS: stale icon retries, process image checks, path validation and shutdown rejection");
    std::puts("PASS: legacy open replies and one deferred launch after a closing UI exits");
}
