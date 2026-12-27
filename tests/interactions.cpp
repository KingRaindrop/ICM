// Exercise the real layout and UI event handlers without any desktop, settings,
// connection tables, firewall, privileged helpers, or real tray notifications.
#include "../src/draw.h"
#include <algorithm>
#include <cstdio>
#include <functional>
#include <stdexcept>

#ifdef ICM_TEST_ALLOCATIONS
#include <cstdlib>
#include <new>
// Reject only the next C++ allocation on the single-threaded UI harness.
static bool denyNext{};
void* operator new(size_t size) {
    if(denyNext){denyNext=false;throw std::bad_alloc{};}
    if(auto p=std::malloc(size?size:1))return p;
    throw std::bad_alloc{};
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p,size_t) noexcept { std::free(p); }
#endif

namespace icm {
// Keep the retained-frame branch available, including on headless test hosts.
// Pixel equivalence is tested separately by the preview renderer.
struct TestCanvas {
    enum Fault { None, Attach, Begin, End, Allocation } fault{};
    int starts{},ends{},clips{},appIcons{};
    bool projectionWarning{};
    bool retained{};
    int readOnlyBadge{};
    std::wstring countdown,avatarInitial;
    bool customRange{},allRange{},hasId{};
    bool restrictedPath{},allApps{};
    Box warning{},exact{};
    bool attach(HWND,float) { return fault!=Attach; }
    bool canPatch() const { return retained; }
    void release() { retained=false; }
    bool begin(Color) {
        projectionWarning=false;
        warning=exact={}; readOnlyBadge=0; countdown.clear();avatarInitial.clear();
        customRange=allRange=hasId=false;
        restrictedPath=allApps=false;
        return beginUpdate();
    }
    bool beginUpdate() { if(fault!=Begin){++starts;return true;} release();return false; }
    bool end() { retained=fault!=End; ++ends; return retained; }
    bool appIcon(const std::wstring&,Box) { ++appIcons;return false; }
    void clip(Box) { ++clips; }
    void unclip() { --clips; }
    void rect(Box,Color,float=1) {}
    void pill(Box,float,Color,float=1) {}
    void border(Box,float,Color,float=1) {}
    void line(float,float,float,float,Color,float=1) {}
    void dot(float,float,float,Color) {}
    void text(std::wstring_view s,Box r,int,Color,Align=Left,bool=false) {
        if(fault==Allocation)throw std::bad_alloc{};
        if(width(r)==24 && height(r)==24)avatarInitial=s;
        if(s==L"列表生成失败")projectionWarning=true;
        if(s==L"启用·只读")readOnlyBadge=1;
        if(s==L"停用·只读")readOnlyBadge=2;
        if(s==L"自定义范围")customRange=true;
        if(s.starts_with(L"未指定路径"))restrictedPath=true;
        if(s==L"所有应用" || s==L"所有程序")allApps=true;
        if(s==L"规则编号")hasId=true;
        if(s==L"所有远程地址" || s==L"全部端口" || s==L"所有地址" || s==L"所有协议和端口" ||
           s==L"所有应用" || s==L"所有程序")allRange=true;
        if(s==L"等待确认" || s==L"计时不可用" || s==L"即将解除" || (s.size()<=4 && s.ends_with(L" 秒")))countdown=s;
        if(s==L"Test read failure")warning=r;
        if(s.starts_with(L"精确路径筛选"))exact=r;
    }
    void icon(const wchar_t*,Box,int,Color) {}
    void logo(Box,Color) {}
};
}
#define Canvas TestCanvas
#include "../src/ui.h"
#undef Canvas
#include "rule-fixture.h"

namespace {
using namespace icm;
struct Failure { const char* condition; int line; };
#define CHECK(expr) do { if(!(expr)) throw Failure{#expr,__LINE__}; } while(false)
struct Fixtures {
    std::vector<Connection> rows;
    std::vector<Rule> rules;
    unsigned scans{}, requests{},ruleReads{};
    ULONGLONG now{300000},deadline{360000};
    bool shift{};
    bool noMemory{};
    bool failProjection{};
    HANDLE secondary{};
    DWORD secondaryCode{};
    DWORD exitCode{};
    unsigned refreshTimers{};
    UINT_PTR latestTimer{};
    bool denyRefreshTimer{},denyNoticeTimer{};
    bool denyPaintTimer{},denyFont{};
    bool missingEdit{},denyLength{},denyText{},denyWrite{},truncateWrite{};
    unsigned settingsReads{};
    unsigned invalidations{},fontCreates{},fontDeletes{};
    RECT client{0,0,1180,746};
    UINT dpi=96;
    HWND sendingTray{};
    unsigned receivedInspects{},pauseAlerts{};
    wstring error, editText, clipboard;
    Window* reentrant{};
    std::function<void(Window&,int)> beforeRulesReturn;
    void (*duringLaunch)(Window&){};
    bool cancelLaunch{};
    int readMode{};
    bool hideDuringRead{};
    unsigned repeatInspects{};
    Op lastOp{};
} fixture;

UINT_PTR noTimer(HWND,UINT_PTR id,UINT,TIMERPROC) {
    fixture.latestTimer=id;
    if(id==1)++fixture.refreshTimers;
    if(id==4 && fixture.denyPaintTimer)return 0;
    if(id>4 && fixture.denyNoticeTimer)return 0;
    return id==1 && fixture.denyRefreshTimer ? 0 : id;
}
BOOL noKill(HWND,UINT_PTR) { return TRUE; }
SHORT noKey(int key) { return key==VK_SHIFT && fixture.shift ? -1 : 0; }
template<class... Args> HWND testCreate(Args...){
    return fixture.missingEdit?nullptr:reinterpret_cast<HWND>(fixture.reentrant);
}
int fieldLength(){
    if(fixture.denyLength){SetLastError(ERROR_INVALID_WINDOW_HANDLE);return 0;}
    return int(fixture.editText.size());
}
int getText(HWND,wchar_t* dst,int n){
    if(fixture.denyText){SetLastError(ERROR_NOT_ENOUGH_MEMORY);return 0;}
    auto count=fixture.editText.copy(dst,n-1);
    dst[count]=0;
    return int(count);
}
BOOL changeText(HWND h,LPCWSTR text) {
    if(!h || fixture.denyWrite)return FALSE;
    fixture.editText=text;
    if(fixture.truncateWrite && *text){fixture.truncateWrite=false;fixture.editText.pop_back();}
    reinterpret_cast<Window*>(h)->onMessage(WM_COMMAND,MAKEWPARAM(0,EN_CHANGE),
                                            reinterpret_cast<LPARAM>(h));
    return TRUE;
}
}

#define SetTimer noTimer
#define pauseClockMs() fixture.now
#define KillTimer noKill
#define FindWindowW(cls,title) fixture.sendingTray
#define GetWindowThreadProcessId(h,owner) (*(owner)=100u,1u)
#define GetProcessId(h) 100u
#define SetWindowTextW changeText
#define GetWindowTextLengthW(h) fieldLength()
#define GetWindowTextW getText
#define CreateWindowExW testCreate
#define GetPrivateProfileIntW(section,key,fallback,file) ((void)(key),(void)(fallback),++fixture.settingsReads,1u)
#define ReplyMessage(result) ((void)0)
#define PostMessageW(w,m,p,l) ((void)((w)==fixture.sendingTray && (m)==pauseFailed && ++fixture.pauseAlerts))
#define SetFocus(h) ((void)0)
#define SetCapture(h) ((void)0)
#define GetCapture() nullptr
#define ReleaseCapture() ((void)0)
#define ShowWindow(h,mode) ((void)0)
#define IsIconic(h) FALSE
#define SetForegroundWindow(h) ((void)0)
#define GetKeyState noKey
#define GetExitCodeProcess(h,p) (*(p)=((h)==fixture.secondary?fixture.secondaryCode:fixture.exitCode))
#define UpdateWindow(h) reinterpret_cast<Window*>(h)->onMessage(WM_PAINT,0,0)
#define InvalidateRect(h,r,b) (++fixture.invalidations)
#define GetClientRect(h,r) (*(r)=fixture.client)
#define GetDpiForWindow(h) fixture.dpi
#define CreateFontW(...) (++fixture.fontCreates,fixture.denyFont?nullptr:reinterpret_cast<HFONT>(uintptr_t(fixture.fontCreates)))
#define DeleteObject(h) (++fixture.fontDeletes)
#define SendMessageW(...) ((void)0)
#define OpenClipboard(h) TRUE
#define EmptyClipboard() TRUE
#define SetClipboardData(format,data) captureCopy(data)
#define CloseClipboard() ((void)0)
static HANDLE captureCopy(HANDLE data){
    auto value=static_cast<const wchar_t*>(GlobalLock(data));
    CHECK(value);
    fixture.clipboard=value;
    GlobalUnlock(data);
    GlobalFree(data);
    return reinterpret_cast<HANDLE>(1);
}
#define BeginPaint(h,ps) ((void)(ps))
#define EndPaint(h,ps) ((void)(ps))
#define DestroyWindow(h) ((void)0)
#define PostQuitMessage(code) ((void)0)
#define project(...) (fixture.failProjection?throw std::bad_alloc{}:project(__VA_ARGS__))
#include "../src/ui.cpp"
#undef GetPrivateProfileIntW
#undef CreateWindowExW
#undef project
#undef SendMessageW
#undef DeleteObject
#undef CreateFontW
#undef GetDpiForWindow
#undef GetClientRect
#undef InvalidateRect
#undef UpdateWindow
#undef CloseClipboard
#undef SetClipboardData
#undef EmptyClipboard
#undef OpenClipboard
#undef PostQuitMessage
#undef DestroyWindow
#undef EndPaint
#undef BeginPaint
#undef GetExitCodeProcess
#undef GetKeyState
#undef SetForegroundWindow
#undef ShowWindow
#undef IsIconic
#undef ReleaseCapture
#undef GetCapture
#undef SetCapture
#undef SetFocus
#undef ReplyMessage
#undef PostMessageW
#undef GetWindowTextW
#undef GetWindowTextLengthW
#undef SetWindowTextW
#undef FindWindowW
#undef GetWindowThreadProcessId
#undef GetProcessId
#undef KillTimer
#undef SetTimer
#include "../src/paint.cpp"
#undef pauseClockMs

namespace icm {
ULONGLONG readPauseDeadline(const Job&) { return fixture.deadline; }
bool requestOwnedTrayExit(HANDLE) { return true; }
LRESULT receiveInspect(WPARAM,LPARAM request,wstring& path,HWND sender,bool closing) {
    if(!sender || sender!=fixture.sendingTray)return FALSE;
    if(closing)return request?openUnavailable:FALSE;
    ++fixture.receivedInspects;
    path=L"C:\\Example\\Demo.exe";
    return true;
}
std::vector<Connection> scanForDisplay(wstring& error) {
    ++fixture.scans;
    if(fixture.noMemory)throw std::bad_alloc{};
    if(fixture.reentrant && fixture.repeatInspects){
        --fixture.repeatInspects;
        fixture.reentrant->show(L"C:\\Example\\Demo.exe");
    }
    error=fixture.error;
    return fixture.rows;
}
void releaseDisplayCache() {}
std::vector<Rule> listRules(wstring& error) {
    ++fixture.ruleReads;
    if(fixture.noMemory)throw std::bad_alloc{};
    if(fixture.beforeRulesReturn) {
        auto action=fixture.beforeRulesReturn;
        fixture.beforeRulesReturn=nullptr;
        action(*fixture.reentrant,fixture.readMode);
        error.clear();
        return fixtureRules(fixture.rules);
    }
    if(fixture.reentrant){
        fixture.reentrant->show(L"C:\\Example\\Other.exe");
        fixture.reentrant->show(L"C:\\Example\\Demo.exe");
        if(fixture.hideDuringRead)fixture.reentrant->hide();
        error=L"Rules read failure";
    }else error.clear();
    return fixtureRules(fixture.rules);
}
wstring launchAction(HWND,Op op,const Connection& c,const wstring&,Job& job,bool& cancelled) {
    cancelled=false;
    ++fixture.requests;
    fixture.lastOp=op;
    if(!fixture.duringLaunch)return L"Simulated request";
    auto action=fixture.duringLaunch;
    fixture.duringLaunch=nullptr;
    job.connection=c;job.op=op;
    action(*fixture.reentrant);
    if(fixture.cancelLaunch){cancelled=true;return L"Cancelled";}
    job.process=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    CHECK(job.process);
    if(op==Op::Pause){
        job.ready=CreateEventW(nullptr,TRUE,FALSE,nullptr);
        job.stop=CreateEventW(nullptr,TRUE,FALSE,nullptr);
        CHECK(job.ready && job.stop);
    }
    return {};
}
wstring openRuleViewer(HWND,HANDLE& process,bool& cancelled) {
    Job job;
    auto why=launchAction(nullptr,Op::Remove,{},{},job,cancelled);
    process=job.process;
    return why;
}
wstring validateRule(const Rule&) { return {}; }
bool canPause(const Connection& c) { return c.tcp && c.state==5 && c.birth; }
bool canTerminate(const Connection& c) { return !c.v6 && canPause(c); }
wstring stateName(const Connection&) { return L"TEST"; }
}

namespace {
using namespace icm;
Connection sample(unsigned i) {
    Connection c;
    c.tcp=true; c.pid=100+i; c.birth=c.pid; c.state=5;
    c.image={L"Demo.exe",L"C:\\Example\\Demo.exe"};
    c.local=L"192.0.2.8"; c.localPort=30000+i;
    c.remote=L"203.0.113.8"; c.remotePort=443;
    return c;
}
HANDLE event() {
    HANDLE h=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    CHECK(h);
    return h;
}
void task(Window& app,unsigned i,bool running=true) {
    // The window owns the three unnamed events. A signalled process event
    // simulates exit. No process is ever launched by this test.
    auto& t=app.tasks.emplace_back();
    t.job.op=Op::Pause;
    t.job.connection=sample(i);
    t.job.process=event(); t.job.ready=event(); t.job.stop=event();
    t.active=running;
    t.deadline=running?fixture.deadline:0;
}
void paint(Window& app) { CHECK(app.render() && app.g.end()); }
void setup(Window& app,Page page=Connections,unsigned n=32) {
    fixture={};
    for(unsigned i=0;i<n;++i)fixture.rows.push_back(sample(i));
    fixture.rules={{L"A",L"Demo.exe",L"203.0.113.8",443,6,true},
                   {L"B",L"Demo.exe",L"203.0.113.9",443,6,true}};
    app.go(page);
    paint(app);
}
LPARAM position(const Window& app,int id) {
    for(const auto& hit:app.hits)if(hit.id==id && width(hit.region)<app.w) {
        const auto& r=hit.region;
        return MAKELPARAM(int((r.left+r.right)/2),int((r.top+r.bottom)/2));
    }
    return 0;
}
void tabTo(Window& app,int id) {
    CHECK(position(app,id));
    for(size_t n=0;n<app.hits.size() && app.focus!=id;++n)app.key(VK_TAB);
    CHECK(app.focus==id);
}
void wheel(Window& app) {
    app.onMessage(WM_MOUSEWHEEL,MAKEWPARAM(0,-WHEEL_DELTA),0);
    paint(app);
}
void signalJob(Window& app,HANDLE h) {
    CHECK(SetEvent(h));
    app.checkJobs();
}
void restore(Window& app,bool minimize) {
    if(minimize)app.onMessage(WM_SYSCOMMAND,SC_MINIMIZE,0);
    else app.onMessage(WM_CLOSE,0,0);
    CHECK(app.hidden);
    app.onMessage(WM_APP+10,0,0);
    CHECK(!app.hidden);
    paint(app);
}

void inspectDuringShutdown() {
    Window app;
    setup(app);
    app.pending=event();
    app.hide();
    fixture.sendingTray=reinterpret_cast<HWND>(&fixture);
    CHECK(app.onMessage(WM_COPYDATA,0,0));
    CHECK(!app.hidden && fixture.receivedInspects==1 && fixture.scans==2);
    app.onMessage(WM_APP+11,0,0);
    CHECK(app.closing && !app.onMessage(WM_COPYDATA,0,0));
    CHECK(app.onMessage(WM_COPYDATA,0,1)==openUnavailable);
    CHECK(app.onMessage(WM_APP+10,1,0)==openUnavailable && !app.lastOpenRequest);
    CHECK(fixture.receivedInspects==1 && fixture.scans==2);
}

void replacementNotice() {
    for(bool held:{false,true}){
        Window app;
        setup(app);
        app.notice(L"First notice");
        const auto earlier=fixture.latestTimer;
        paint(app);
        const auto point=position(app,CloseToast);
        CHECK(point);
        if(held)app.onMessage(WM_LBUTTONDOWN,MK_LBUTTON,point);
        app.notice(L"Later notice");
        const auto later=fixture.latestTimer;
        paint(app);
        if(held)app.onMessage(WM_LBUTTONUP,0,point);
        else app.onMessage(WM_TIMER,earlier,0);
        CHECK(app.toast==L"Later notice");
        app.onMessage(WM_TIMER,later,0);
        CHECK(app.toast.empty());
    }
    Window app;
    setup(app);
    app.notice(wstring(80,L'W'));
    paint(app);
    const auto edge=MAKELPARAM(int(app.w/2)-240,HIWORD(position(app,CloseToast)));
    CHECK(app.hit(LOWORD(edge),HIWORD(edge))==CloseToast);
    app.notice(L"New");
    app.onMessage(WM_LBUTTONDOWN,MK_LBUTTON,edge);
    app.onMessage(WM_LBUTTONUP,0,edge);
    CHECK(app.toast==L"New" && !app.detail);
    paint(app);
    const auto point=position(app,CloseToast);
    app.onMessage(WM_LBUTTONDOWN,MK_LBUTTON,point);
    app.onMessage(WM_LBUTTONUP,0,point);
    CHECK(app.toast.empty());
}

void noticeTimerFailure() {
    for(Page page:{Connections,Processes}){
        Window app;
        setup(app,page);
        fixture.denyNoticeTimer=true;
        app.notice(L"Notice without timer");
        paint(app);
        const auto due=app.noticeDeadline;
        CHECK(due && !app.canPatch() && app.noticeWait(due-10)==10);
        CHECK(!app.toast.empty() && app.noticeWait(due)==INFINITE);
        paint(app);
        CHECK(app.toast.empty() && !app.noticeDeadline && app.canPatch());
        app.notice(L"Old");
        const auto old=app.noticeDeadline;
        fixture.denyNoticeTimer=false;
        app.notice(L"New");
        CHECK(app.noticeWait(old)==INFINITE && app.toast==L"New");
    }
}

void resumeSignalFailure() {
    for(Page page:{Connections,Rules}){
        Window app;
        setup(app,page);
        task(app,0);
        paint(app);
        app.choose(Row);
        paint(app);
        auto& stop=app.tasks.front().job.stop;
        const auto original=stop;
        HANDLE readOnly{};
        CHECK(DuplicateHandle(GetCurrentProcess(),original,GetCurrentProcess(),&readOnly,
                              SYNCHRONIZE,FALSE,0));
        // A real unnamed event, with no filtering process attached.
        stop=readOnly;
        app.choose(Resume);
        stop=original;
        CloseHandle(readOnly);
        CHECK(WaitForSingleObject(stop,0)==WAIT_TIMEOUT);
        CHECK(app.detail && !app.toast.empty() && app.jobFailures==1);
        paint(app);
        CHECK(position(app,Resume));
        app.choose(Resume);
        CHECK(!app.detail && app.toast.empty() && WaitForSingleObject(stop,0)==WAIT_OBJECT_0);
    }
}

void failedRefreshTimer() {
    for(Page page:{Connections,Processes}){
        Window app;
        setup(app,page);
        fixture.denyRefreshTimer=true;
        app.setPeriod();
        CHECK(app.frozen && !app.toast.empty());
        app.onMessage(WM_TIMER,1,0);
        CHECK(fixture.scans==1);
        app.key(VK_F5);
        CHECK(fixture.scans==2 && app.frozen);
        fixture.denyRefreshTimer=false;
        app.choose(Toggle);
        CHECK(!app.frozen && fixture.scans==3 && app.toast.empty());
        app.onMessage(WM_TIMER,1,0);
        CHECK(fixture.scans==4);
        paint(app);
        app.choose(Row);
        paint(app);
        fixture.reentrant=&app;
        fixture.duringLaunch=[](Window&){};
        fixture.denyRefreshTimer=true;
        app.choose(Program);
        CHECK(app.pending && app.frozen && app.toast==timerFailure);
    }
}

void createWithFailures(){
#if defined(ICM_TEST_ALLOCATIONS) && !defined(ICM_INSTALLED)
    // First use of the settings path fails. Its next initialization retries.
    {
        Window app;fixture={};fixture.reentrant=&app;
        denyNext=true;
        CHECK(app.onMessage(WM_CREATE,0,0)==0 && !denyNext);
        CHECK(!app.darkMode && !app.accent && app.period==1 && !fixture.settingsReads);
        CHECK(app.toast.find(L"默认设置")!=wstring::npos && app.edit);
    }
#endif
    for(int mode:{0,1,2}){
        Window app;fixture={};fixture.reentrant=&app;
        app.query=app.inspectPath=L"C:\\Example\\Demo.exe";
        fixture.missingEdit=mode==0;
        fixture.denyWrite=mode==1;
        const auto result=app.onMessage(WM_CREATE,0,0);
#ifndef ICM_INSTALLED
        CHECK(app.darkMode && app.accent==1 && fixture.settingsReads==3);
#endif
        if(mode<2)CHECK(result==-1 && !fixture.scans && !fixture.refreshTimers);
        else CHECK(!result && fixture.editText==app.query && fixture.scans==1);
    }
}
void fieldFailures(){
    for(bool length:{true,false}){
        Window app;setup(app);
        app.edit=reinterpret_cast<HWND>(&app);
        fixture.denyLength=length;fixture.denyText=!length;
        changeText(app.edit,L":30001");
        CHECK(app.pendingEdit && !app.count() && app.hits.empty());
        app.key(VK_F5);paint(app);
        CHECK(app.pendingEdit && app.g.projectionWarning && !app.hasControl(Row));
        fixture.denyLength=fixture.denyText=false;
        app.key(VK_F5);paint(app);
        CHECK(!app.pendingEdit && app.query==fixture.editText && app.count()==1);
        fixture.denyText=true;
        changeText(app.edit,L"");CHECK(app.pendingEdit && !app.count());
        fixture.denyText=false;
        app.choose(Clear);
        CHECK(!app.pendingEdit && app.query.empty() && app.count()==32);
    }
    Window app;setup(app);
    app.edit=reinterpret_cast<HWND>(&app);
    changeText(app.edit,L":30001");
    const auto old=app.query;
    const wstring path=L"C:\\Example\\Demo.exe";
    for(bool truncate:{true,false}){
        fixture.denyWrite=!truncate;fixture.truncateWrite=truncate;
        app.show(path);
        CHECK(app.query==old && app.inspectPath.empty() && !app.toast.empty() && !app.writingEdit);
        CHECK(fixture.editText==old && (app.pendingEdit?!app.count():app.count()==1));
        fixture.denyWrite=false;
        app.key(VK_F5);CHECK(app.count()==1 && app.query==fixture.editText);
    }
    app.show(path);
    CHECK(app.inspectPath==path && app.query==path && fixture.editText==path);
    fixture.denyWrite=true;
    app.choose(Clear);
    CHECK(app.query==path && app.pendingEdit && !app.count());
    fixture.denyWrite=false;
    app.choose(Clear);
    CHECK(fixture.editText.empty() && app.query.empty() && app.inspectPath.empty() && app.count()==32);
    // A hidden edit failure cannot block rule refresh or other non-search pages.
    changeText(app.edit,L":30001");
    fixture.denyText=true;
    CHECK(app.go(Rules));
    app.show(path);
    CHECK(app.page==Rules && !app.pendingEdit && app.rules.size()==2);
    fixture.rules.pop_back();
    app.key(VK_F5);CHECK(fixture.ruleReads==2 && app.rules.size()==1);
    CHECK(app.go(Settings));
    app.show(path);CHECK(app.page==Settings && !app.pendingEdit);
    fixture.denyText=false;
    CHECK(app.go(Processes) && app.query.empty() && fixture.editText.empty());
}
void pendingSearchRollback(){
    for(int mode:{0,1,2}){
        Window app;setup(app);
        app.edit=reinterpret_cast<HWND>(&app);
        changeText(app.edit,L":30001");
        fixture.denyText=true;
        changeText(app.edit,L":30002");
        CHECK(app.pendingEdit && app.query==L":30001" && !app.count());
        if(mode==2){fixture.denyText=false;fixture.truncateWrite=true;}
        if(mode==0)app.choose(Clear);
        else app.show(L"C:\\Example\\Demo.exe");
        CHECK(app.pendingEdit && fixture.editText==L":30002" && !app.count());
        fixture.denyText=false;
        app.key(VK_F5);
        CHECK(!app.pendingEdit && app.query==fixture.editText && app.count()==1);
        CHECK(app.source[app.view.rows.front()].localPort==30002);
    }
}
void editTakesFocus() {
    for(Page page:{Connections,Processes}){
        Window app;
        setup(app,page);
        app.edit=reinterpret_cast<HWND>(&app);
        changeText(app.edit,L"Demo");
        paint(app);
        app.key(VK_DOWN);
        CHECK(app.focus==Row);
        // Clicking the visible native edit sends its parent only EN_SETFOCUS.
        for(auto code:{EN_SETFOCUS,EN_KILLFOCUS})
            app.onMessage(WM_COMMAND,MAKEWPARAM(0,code),reinterpret_cast<LPARAM>(app.edit));
        paint(app);
        app.key(VK_RETURN);
        CHECK(!app.detail && !app.focus && app.query==L"Demo");
        app.key(VK_DOWN);
        app.key(VK_RETURN);
        CHECK(app.detail && app.chosen.pid==100);
    }
}

void editTabTraversal() {
    for(Page page:{Connections,Processes})for(bool filled:{false,true})for(bool reverse:{false,true}){
        Window app;
        setup(app,page);
        app.edit=reinterpret_cast<HWND>(&app);
        if(filled)changeText(app.edit,L"Demo");
        app.focus=Row+1;
        app.onMessage(WM_COMMAND,MAKEWPARAM(0,EN_SETFOCUS),reinterpret_cast<LPARAM>(app.edit));
        paint(app);
        CHECK(app.editing && app.focus==Nil);
        fixture.shift=reverse;
        app.key(VK_TAB);
        app.onMessage(WM_COMMAND,MAKEWPARAM(0,EN_KILLFOCUS),reinterpret_cast<LPARAM>(app.edit));
        paint(app);
        const int expected=reverse?Refresh:filled?Clear:page==Connections?Filter:Row;
        CHECK(app.focus==expected && !app.detail);
        fixture.shift=!reverse;
        app.key(VK_TAB);
        CHECK(app.focus==Search);
    }
}

void failedFrameInput() {
    // A failed EndDraw can leave the old pixels on screen after render()
    // has already built all controls for the next frame.
    for(auto fault:{TestCanvas::End,TestCanvas::Attach,TestCanvas::Begin,TestCanvas::Allocation})
    for(bool mouse:{true,false}) {
        Window app;
        setup(app);
        app.choose(Row);
        paint(app);
        const auto button=position(app,Program);
        CHECK(button);
        if(mouse)app.onMessage(WM_LBUTTONDOWN,MK_LBUTTON,button);
        else tabTo(app,Program);
        app.g.fault=fault;
        app.onMessage(WM_PAINT,0,0);
        if(mouse)app.onMessage(WM_LBUTTONUP,0,button);
        else app.key(VK_RETURN);
        CHECK(!fixture.requests && app.detail && app.paintFailures==1);
        CHECK(app.g.starts==app.g.ends && !app.g.clips);
        CHECK(app.hits.empty() && !app.pressed && !app.focus);
        app.g.fault=TestCanvas::None;
        app.onMessage(WM_PAINT,0,0);
        CHECK(position(app,Program)==button);
        tabTo(app,Program);
        app.key(VK_RETURN);
        CHECK(fixture.requests==1);
    }
}

void failedPatchInput() {
    for(auto fault:{TestCanvas::Begin,TestCanvas::End,TestCanvas::Allocation})for(Page page:{Connections,Processes}){
        Window app;
        setup(app,page);
        const auto point=position(app,Row);
        CHECK(point && app.canPatch(true));
        fixture.rows.erase(fixture.rows.begin());
        app.g.fault=fault;
        app.onMessage(WM_TIMER,1,0);
        CHECK(app.paintFailures==1 && app.count()==31);
        CHECK(!app.scanFailures && !app.g.retained && !app.g.clips && app.g.starts==app.g.ends);
        auto click=[&]{
            app.onMessage(WM_LBUTTONDOWN,MK_LBUTTON,point);
            app.onMessage(WM_LBUTTONUP,0,point);
        };
        click();
        CHECK(!app.detail && app.hits.empty());
        app.g.fault=TestCanvas::None;
        app.onMessage(WM_PAINT,0,0);
        CHECK(app.canPatch(true));
        click();
        CHECK(app.detail && app.chosen.pid==101);
    }
    // Also exercise a timestamp-only update. The footer owns a separate clip.
    Window app;setup(app);
    app.g.fault=TestCanvas::Allocation;
    app.refresh(true);
    CHECK(app.paintFailures==1 && !app.scanFailures && !app.g.retained && app.hits.empty());
    CHECK(!app.g.clips && app.g.starts==app.g.ends);
}

void mousePairs() {
    for(int id:{Resume,Program,Terminate})for(int mode=0;mode<4;++mode) {
        Window app;
        setup(app);
        if(id==Resume)task(app,0);
        app.choose(Row);
        paint(app);
        const auto point=position(app,id);
        CHECK(point);
        app.onMessage(WM_LBUTTONDOWN,MK_LBUTTON,point);
        CHECK(app.pressed==id);
        if(mode==0) {
            app.onMessage(WM_RBUTTONDOWN,MK_LBUTTON|MK_RBUTTON,point);
            app.onMessage(WM_RBUTTONUP,MK_LBUTTON,point);
        } else if(mode==1) {
            app.onMessage(WM_RBUTTONUP,0,point);
        } else if(mode==2) {
            app.onMessage(WM_CAPTURECHANGED,0,0);
        } else {
            app.onMessage(WM_LBUTTONUP,MK_RBUTTON,point);
        }
        app.onMessage(WM_LBUTTONUP,0,point);
        CHECK(!app.pressed && !fixture.requests && app.detail);
        if(id==Resume)CHECK(WaitForSingleObject(app.tasks.front().job.stop,0)==WAIT_TIMEOUT);
        app.onMessage(WM_LBUTTONDOWN,MK_LBUTTON,point);
        app.onMessage(WM_LBUTTONUP,0,point);
        if(id==Resume)CHECK(WaitForSingleObject(app.tasks.front().job.stop,0)==WAIT_OBJECT_0);
        else CHECK(fixture.requests==1 && fixture.lastOp==(id==Program?Op::BlockProgram:Op::Terminate));
    }
    for(bool right:{false,true}) {
        Window app;
        setup(app);
        const auto point=position(app,Row);
        app.onMessage(WM_RBUTTONDOWN,MK_RBUTTON,point);
        app.onMessage(WM_LBUTTONDOWN,MK_LBUTTON|MK_RBUTTON,point);
        app.onMessage(WM_LBUTTONUP,MK_RBUTTON,point);
        app.onMessage(WM_RBUTTONUP,0,point);
        CHECK(!app.detail);
        app.onMessage(right?WM_RBUTTONDOWN:WM_LBUTTONDOWN,right?MK_RBUTTON:MK_LBUTTON,point);
        app.onMessage(right?WM_RBUTTONUP:WM_LBUTTONUP,0,point);
        CHECK(app.detail && app.chosen.pid==100);
    }
}

void dialogTransition() {
    for(int key:{VK_RETURN,VK_SPACE})for(int id:{Terminate,Pause,Program})for(bool redraw:{false,true}) {
        Window app;
        setup(app);
        task(app,0,false);
        app.choose(Row);
        paint(app);
        tabTo(app,id);
        signalJob(app,app.tasks.front().job.ready);
        if(redraw)paint(app);
        app.key(key);
        CHECK(!fixture.requests);
        CHECK(WaitForSingleObject(app.tasks.front().job.stop,0)==WAIT_TIMEOUT);
        paint(app);
        CHECK(!position(app,id));
        if(app.detail)CHECK(position(app,Resume));
    }
    Window app;
    setup(app);
    task(app,0,false);
    app.choose(Row);
    paint(app);
    const auto point=position(app,Program);
    CHECK(point);
    app.onMessage(WM_LBUTTONDOWN,0,point);
    CHECK(app.pressed==Program);
    signalJob(app,app.tasks.front().job.ready);
    app.onMessage(WM_LBUTTONUP,0,point); // Release before the replacement frame.
    CHECK(!fixture.requests && !app.pressed);
}

void restoreHiddenKeys() {
    for(int key:{VK_RETURN,VK_SPACE})for(int id:{Resume,Program})for(bool minimize:{false,true}) {
        Window app;
        setup(app);
        task(app,id==Resume?0:1);
        app.choose(Row);
        paint(app);
        tabTo(app,id);
        const auto stop=app.tasks.front().job.stop;
        restore(app,minimize);
        CHECK(!app.detail && !position(app,id));
        app.onMessage(WM_KEYDOWN,key,0);
        CHECK(!fixture.requests && WaitForSingleObject(stop,0)==WAIT_TIMEOUT);
        // Positive control. Reopening the same row and explicitly targeting
        // the visible control must still work.
        app.choose(Row);
        paint(app);
        tabTo(app,id);
        app.key(key);
        if(id==Resume)CHECK(!fixture.requests && WaitForSingleObject(stop,0)==WAIT_OBJECT_0);
        else CHECK(fixture.requests==1 && fixture.lastOp==Op::BlockProgram);
    }
}

void staleRow() {
    for(Page page:{Connections,Processes})for(bool mouse:{false,true})for(bool redraw:{false,true}) {
        Window app;
        setup(app,page);
        const auto point=position(app,Row);
        CHECK(point);
        if(mouse)app.onMessage(WM_LBUTTONDOWN,0,point);
        else app.key(VK_DOWN);
        CHECK((mouse?app.pressed:app.focus)==Row);
        paint(app);
        fixture.rows.erase(fixture.rows.begin());
        if(mouse)app.key(VK_F5);
        else app.onMessage(WM_TIMER,1,0);
        CHECK(app.count()==31);
        if(redraw)paint(app);
        if(mouse)app.onMessage(WM_LBUTTONUP,0,point);
        else app.key(VK_RETURN);
        CHECK(!app.detail && !app.pressed);
        paint(app);
        app.key(VK_DOWN);
        paint(app);
        app.key(VK_RETURN);
        CHECK(app.detail && app.chosen.pid==101);
    }
    // A different row changing should not lose a still-valid keyboard target.
    for(Page page:{Connections,Processes}) {
        Window app;
        setup(app,page);
        app.key(VK_DOWN);
        paint(app);
        fixture.rows.back().remotePort=8443;
        app.onMessage(WM_TIMER,1,0);
        CHECK(app.focus==Row && app.source.back().remotePort==8443);
        app.key(VK_RETURN);
        CHECK(app.detail && app.chosen.pid==100);
    }
}

void trayLabelAndAvatar(){
    for(int size:{864,900,1039,1040,1180})for(int height:{520,746})for(bool icon:{false,true}){
        Window app;app.w=float(size);app.h=float(height);
        setup(app);task(app,0);
        CHECK(std::count_if(app.hits.begin(),app.hits.end(),[](const Hit& hit){return hit.id==ToTray;})==1);
        const int x=size<1040 || icon?43:103;
        const int y=height-(size<1040?(icon?46:20):43);
        CHECK(app.hit(float(x),float(y))==ToTray);
        app.onMessage(WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(x,y));
        app.onMessage(WM_LBUTTONUP,0,MAKELPARAM(x,y));
        CHECK(app.hidden);
    }
    for(auto page:{Connections,Processes})for(auto initial:{L"A",L"测",L"\U0001F680",L"\U00020000"}){
        Window app;setup(app,page,1);
        fixture.rows[0].image={wstring(initial)+L".exe",L""};
        app.key(VK_F5);paint(app);
        CHECK(app.g.avatarInitial==initial);
    }
}
void distantRows(){
    for(auto page:{Connections,Processes}){
        Window app;setup(app,page,80);
        app.h=2160;paint(app);
        CHECK(app.capacity>32 && app.capacity<=app.count());
        app.setHover(Row);
        for(int target:{Row+app.capacity-1,int(Row)}){
            const auto icons=app.g.appIcons,starts=app.g.starts;
            app.setHover(target);
            CHECK(app.g.appIcons-icons==4 && app.g.starts==starts+1 && !app.g.clips);
        }
    }
}
void unchangedProcessRows() {
    Window app;setup(app,Processes);
    app.key(VK_DOWN);
    paint(app);
    const int icons=app.g.appIcons;
    for(int i=0;i<10;++i){
        for(auto& c:fixture.rows){++c.localPort;++c.remotePort;}
        app.onMessage(WM_TIMER,1,0);
        CHECK(app.focus==Row && app.g.appIcons==icons);
    }
    app.key(VK_RETURN);
    CHECK(app.detail && app.chosen==fixture.rows.front());
    app.closeDialog();paint(app);
    app.key(VK_DOWN);paint(app);
    const int before=app.g.appIcons;
    fixture.rows.front().image={L"Changed.exe",L"C:\\Changed.exe"};
    app.onMessage(WM_TIMER,1,0);
    CHECK(app.g.appIcons>before);
    ++fixture.rows.front().birth;
    app.onMessage(WM_TIMER,1,0);
    CHECK(app.focus==Nil);
}

void boundarySelection() {
    for(Page page:{Connections,Processes,Rules})for(int kind=0;kind<4;++kind){
        Window app;setup(app,page,4);
        CHECK(!app.hasControl(Prev) && !app.hasControl(Next));
        app.key(VK_DOWN);app.key(VK_DOWN);paint(app);
        CHECK(app.focus==Row+1);
        if(kind<2)app.key(kind?VK_PRIOR:VK_NEXT);
        else{
            const int direction=kind==2?1:-1;
            app.onMessage(WM_MOUSEWHEEL,MAKEWPARAM(0,direction*(WHEEL_DELTA+30)),0);
            CHECK(app.wheel==direction*30);
        }
        CHECK(app.focus==Row+1 && !app.offset && app.hasControl(Row+1));
        app.key(VK_RETURN);
        CHECK(app.detail && (page==Rules?app.selected.id==L"B":app.chosen.pid==101));
    }
}

void scrollAndResize() {
    for(Page page:{Connections,Processes}) {
        Window app;
        setup(app,page);
        const auto point=position(app,Row);
        CHECK(point);
        app.onMessage(WM_LBUTTONDOWN,0,point);
        wheel(app);
        app.onMessage(WM_LBUTTONUP,0,point);
        CHECK(!app.detail && !app.pressed);
        if(!app.offset)wheel(app);
        CHECK(app.offset==3);
        app.key(VK_DOWN);
        CHECK(app.focus==Row);
        app.key(VK_UP);
        CHECK(app.focus>=Row && app.offset+app.focus-Row==2);
        app.go(page);
        paint(app);
        const int tall=app.capacity;
        for(int i=0;i<tall;++i)app.key(VK_DOWN);
        CHECK(app.focus==Row+tall-1);
        paint(app);
        app.h=579;
        paint(app);
        CHECK(app.capacity<tall);
        CHECK(app.focus==Nil || position(app,app.focus));
        app.key(VK_RETURN);
        CHECK(!app.detail);
    }
    Window app;
    setup(app,Connections,10);
    app.key(VK_NEXT);
    paint(app);
    const int last=app.offset;
    CHECK(last>0 && last+app.capacity>app.count());
    wheel(app);
    CHECK(app.offset==last);
}

void inspectDuringRefresh() {
    for(bool frozen:{false,true})for(bool hide:{false,true}) {
        Window app;
        setup(app);
        app.edit=reinterpret_cast<HWND>(&app);
        if(frozen)app.choose(Toggle);
        if(hide)task(app,0);
        fixture.rows={sample(3),sample(4)};
        fixture.rows[0].image={L"Other.exe",L"C:\\Example\\Other.exe"};
        fixture.reentrant=&app;
        fixture.hideDuringRead=hide;
        app.go(Rules);
        fixture.reentrant=nullptr;
        CHECK(!app.loading && app.deferredInspect.empty() && app.frozen==frozen);
        if(hide){
            CHECK(app.hidden && app.page==Rules && app.rules.empty() && fixture.scans==1);
            app.show();
            CHECK(!app.hidden && app.page==Rules && app.inspectPath.empty());
        }else{
            CHECK(!app.hidden && app.page==Connections && fixture.scans==2);
            CHECK(app.error.empty() && app.inspectPath==fixture.rows[1].path());
            CHECK(app.count()==1 && app.source[app.view.rows[0]].pid==104);
            app.key(VK_F5);
            CHECK(fixture.scans==3 && app.count()==1);
        }
    }
    // Each scan can itself receive another activation. Keep stack depth fixed.
    Window app;
    setup(app);
    fixture.reentrant=&app;
    fixture.repeatInspects=2048;
    app.go(Rules);
    fixture.reentrant=nullptr;
    CHECK(fixture.scans==2050 && !app.loading && app.count()==32);
}

void reopenDuringRefresh() {
    for(bool frozen:{false,true})for(bool pending:{false,true})for(int mode=0;mode<6;++mode){
        Window app;
        setup(app);
        if(frozen)app.choose(Toggle);
        if(mode!=5){
            if(pending)app.pending=event();
            else task(app,0);
        }
        fixture.reentrant=&app;
        fixture.beforeRulesReturn=[](Window& window,int action) {
            window.hide();
            if(action==3)window.onMessage(WM_APP+11,0,0);
            if(action==4)window.onMessage(WM_DESTROY,0,0);
            if(action!=1){
                window.show(L"C:\\Example\\Other.exe");
                window.show(L"C:\\Example\\Demo.exe");
            }
            if(action==1 || window.closing)window.onMessage(WM_APP+10,0,0);
            if(action==2)window.hide();
        };
        fixture.readMode=mode;
        app.go(Rules);
        fixture.reentrant=nullptr;
        CHECK(!app.loading && app.deferredInspect.empty() && app.frozen==frozen);
        CHECK(app.hidden==(mode>=2) && app.closing==(mode>=3));
        if(!mode){
            CHECK(app.page==Connections && app.count()==32 && fixture.scans==2);
            CHECK(app.inspectPath==fixture.rows.front().path());
        }else{
            CHECK(app.page==Rules && app.inspectPath.empty() && fixture.scans==1);
            CHECK(app.rules.empty()==(mode!=1));
        }
    }
}

void latestNavigation(){
    for(auto target:{Connections,Processes,Rules,Settings})for(bool clickLast:{false,true}){
        Window app;setup(app,Rules);
        fixture.reentrant=&app;
        fixture.sendingTray=reinterpret_cast<HWND>(123);
        fixture.beforeRulesReturn=[=](Window& w,int){
            const auto inspect=[&]{
                CHECK(w.onMessage(WM_COPYDATA,123,1)==TRUE);
                CHECK(!w.deferredInspect.empty());
            };
            if(clickLast)inspect();
            paint(w);
            const auto point=position(w,Nav+int(target));CHECK(point);
            w.onMessage(WM_LBUTTONDOWN,MK_LBUTTON,point);
            w.onMessage(WM_LBUTTONUP,0,point);
            CHECK(w.page==target);
            if(!clickLast)inspect();
        };
        app.key(VK_F5);
        CHECK(!app.loading && app.deferredInspect.empty() && !app.deferredRestore);
        CHECK(app.page==(clickLast?target:Connections) && app.inspectPath.empty()==clickLast);
    }
}
void pendingSearchDuringRulesRead(){
    for(auto target:{Connections,Processes})for(bool length:{false,true}){
        Window app;setup(app);
        app.edit=reinterpret_cast<HWND>(&app);
        fixture.reentrant=&app;
        fixture.beforeRulesReturn=[=](Window& w,int){
            paint(w);
            w.choose(Nav+int(target));
            CHECK(w.page==target && w.loading && w.count()==32);
            fixture.denyLength=length;fixture.denyText=!length;
            changeText(w.edit,L"definitely-no-such-app");
            CHECK(w.pendingEdit && !w.count());
        };
        app.go(Rules);fixture.reentrant=nullptr;
        paint(app);
        CHECK(app.pendingEdit && app.g.projectionWarning && !app.count() && !app.hasControl(Row));
        fixture.denyLength=fixture.denyText=false;
        for(int i=0;i<3;++i){
            app.onMessage(WM_TIMER,1,0);paint(app);
            CHECK(!app.pendingEdit && app.query==fixture.editText && !app.count() && !app.hasControl(Row));
        }
    }
}
void failedInspectDuringRulesRead(){
    for(bool open:{false,true})for(int mode:{0,1,2}){
        Window app;setup(app,Rules);
        app.lastUpdate=L"previous";
        app.edit=reinterpret_cast<HWND>(&app);
        fixture.reentrant=&app;
        fixture.beforeRulesReturn=[=](Window& w,int){
            if(open){paint(w);w.choose(Row);paint(w);CHECK(w.detail && !w.hasControl(DeleteRule));}
            fixture.rules.erase(fixture.rules.begin());
            w.show(L"C:\\Example\\Demo.exe");
            fixture.denyWrite=mode==0;
            fixture.denyText=mode==1;
            fixture.truncateWrite=mode==2;
        };
        app.key(VK_F5);fixture.reentrant=nullptr;
        paint(app);
        CHECK(app.page==Rules && !app.loading && !app.detail && !app.hasControl(DeleteRule));
        CHECK(app.lastUpdate.size()==8 && app.lastUpdate!=L"previous");
        CHECK(!app.toast.empty() && app.rules.size()==1 && app.rules.front().id==L"B");
        app.choose(DeleteRule);
        CHECK(!fixture.requests);
    }
}
void switchDuringRulesRead() {
    for(bool frozen:{true,false})for(auto page:{Connections,Processes,Settings}) {
        Window app;
        setup(app);
        fixture.error=L"Test read failure";
        app.key(VK_F5);
        if(frozen)app.choose(Toggle);
        const auto timestamp=app.lastUpdate;
        fixture.rows.pop_back();
        fixture.reentrant=&app;
        fixture.readMode=page;
        fixture.beforeRulesReturn=[](Window& window,int target){
            paint(window);
            CHECK(position(window,Nav+target));
            window.choose(Nav+target);
        };
        app.go(Rules);
        paint(app);
        CHECK(app.page==page && !app.loading && app.rules.empty());
        if(page==Settings) {
            CHECK(app.error.empty() && app.lastUpdate.empty());
            app.go(Connections);
        }
        CHECK(app.count()==(frozen?32:31) && fixture.scans==(frozen?2u:3u));
        CHECK(app.error==fixture.error && (!frozen || app.lastUpdate==timestamp));
    }
    // A nested paint must never expose the old page's indices, even if
    // the user pauses before the rule read and the next live scan finish.
    for(auto from:{Connections,Processes})for(auto to:{Connections,Processes}){
        Window app;
        setup(app,from);
        app.edit=reinterpret_cast<HWND>(&app);
        fixture.error=L"Test read failure";
        app.key(VK_F5);
        changeText(app.edit,L":30001");
        CHECK(app.count()==1);
        const auto timestamp=app.lastUpdate;
        fixture.reentrant=&app;
        fixture.readMode=to;
        fixture.beforeRulesReturn=[](Window& window,int target){
            paint(window);
            window.choose(Nav+target);
            paint(window);
            CHECK(window.query.empty() && window.count()==32);
            window.choose(Toggle);
        };
        app.go(Rules);
        CHECK(app.page==to && app.frozen && app.count()==32 && fixture.scans==2);
        CHECK(app.error==fixture.error && app.lastUpdate==timestamp);
    }
    // An empty snapshot has a timestamp. A controller restored after it
    // discarded its live data has no snapshot yet and needs the first read.
    for(bool discarded:{false,true})for(auto to:{Connections,Processes}){
        Window app;
        setup(app,Connections,0);
        app.go(Settings);
        if(discarded){
            task(app,0);
            restore(app,false);
        }
        fixture.rows={sample(0)};
        fixture.reentrant=&app;
        fixture.readMode=to;
        fixture.beforeRulesReturn=[](Window& window,int target){
            paint(window);
            window.choose(Nav+target);
            paint(window);
            window.choose(Toggle);
        };
        app.go(Rules);
        CHECK(app.page==to && app.frozen && !app.lastUpdate.empty());
        CHECK(app.count()==(discarded?1:0) && fixture.scans==(discarded?2u:1u));
        app.onMessage(WM_TIMER,1,0);
        CHECK(fixture.scans==(discarded?2u:1u));
    }
}

void frozenManualRefreshDuringRulesRead() {
    enum Action { NoRefresh, Button, RepeatedKey, Leave, SwitchList, OpenRow };
    for(auto page:{Connections,Processes})
    for(auto action:{NoRefresh,Button,RepeatedKey,Leave,SwitchList,OpenRow}){
        Window app;
        setup(app);
        app.choose(Toggle);
        fixture.rows.resize(3);
        fixture.error=L"Partial snapshot";
        fixture.reentrant=&app;
        const auto other=page==Connections?Processes:Connections;
        fixture.beforeRulesReturn=[=](Window& window,int){
            paint(window);
            window.choose(Nav+int(page));
            paint(window);
            CHECK(window.frozen && window.count()==32 && position(window,Refresh));
            if(action==Button)window.choose(Refresh);
            else if(action!=NoRefresh)window.key(VK_F5);
            if(action==RepeatedKey)window.key(VK_F5);
            if(action==Leave){
                window.choose(Nav+int(Settings));
                window.choose(Nav+int(page));
            }
            if(action==SwitchList)window.choose(Nav+int(other));
            if(action==OpenRow){window.choose(Row+4);paint(window);}
            CHECK(fixture.scans==1);
        };
        app.go(Rules);
        CHECK(!app.loading && app.frozen && app.page==(action==SwitchList?other:page));
        if(action==OpenRow){
            CHECK(app.detail && app.chosen.pid==104);
            app.key(VK_ESCAPE);
        }
        const bool read=action!=NoRefresh && action!=Leave;
        CHECK(app.count()==(read?3:32) && fixture.scans==(read?2u:1u));
        CHECK(app.error.empty()==!read && app.scanFailures==(read?1u:0u));
        app.onMessage(WM_TIMER,1,0);
        CHECK(fixture.scans==(read?2u:1u));
    }
}

void restoreWhileReadingRules() {
    for(bool shorter:{false,true})for(bool readingBeforeHide:{false,true})
    for(int resize:{-175,0,175})for(bool nestedPaint:{false,true}){
        Window app;
        setup(app,Rules);
        task(app,0);
        const int cap=app.capacity;
        fixture.rules.resize(2*cap+1,fixture.rules.front());
        app.key(VK_F5);
        paint(app);
        app.key(VK_NEXT);
        app.key(VK_NEXT);
        paint(app);
        CHECK(app.offset==2*cap);
        if(shorter)fixture.rules.pop_back();
        fixture.reentrant=&app;
        fixture.beforeRulesReturn=[=](Window& window,int){
            if(readingBeforeHide){
                window.hide();
                window.show();
            }
            window.h+=float(resize);
            // A paint before COM returns can see only the temporary task.
            if(nestedPaint)paint(window);
        };
        if(readingBeforeHide)app.key(VK_F5);
        else{app.hide();app.show();}
        paint(app);
        CHECK(!app.hidden && !app.loading && app.page==Rules);
        const int expected=shorter || app.capacity>cap ? app.count()-app.capacity : 2*cap;
        CHECK(app.offset==expected);
    }
}

void launchReentry() {
    for(int id:{Program,Pause,DeleteRule,FetchRules}) {
        Window app;
        setup(app,id==DeleteRule || id==FetchRules?Rules:Connections);
        if(id==FetchRules)app.error=L"Test read failure";
        else app.choose(Row);
        paint(app);
        CHECK(position(app,id));
        fixture.reentrant=&app;
        fixture.duringLaunch=[](Window& window) {
            window.show(L"C:\\Example\\Demo.exe");
            paint(window);
            window.choose(Row+1);
            paint(window);
            window.choose(Program);
        };
        app.choose(id);
        CHECK(fixture.requests==1);
        CHECK(app.page==Connections && app.detail && app.chosen.pid==101);
        if(id==Pause){
            CHECK(app.tasks.size()==1 && app.tasks[0].job.connection.pid==100);
            signalJob(app,app.tasks[0].job.process);
        }else{
            CHECK(app.pending);
            signalJob(app,app.pending);
        }
        CHECK(app.detail && app.chosen.pid==101);
        paint(app);
        app.choose(Program);
        CHECK(fixture.requests==2);
    }
}

void hideDuringLaunch() {
    for(int id:{Program,Pause,FetchRules})for(bool cancel:{false,true}) {
        Window app;
        setup(app,id==FetchRules?Rules:Connections);
        if(id==FetchRules)app.error=L"Test read failure";
        else app.choose(Row);
        paint(app);
        CHECK(position(app,id));
        fixture.reentrant=&app;
        fixture.cancelLaunch=cancel;
        fixture.duringLaunch=[](Window& window){
            window.hide();
            CHECK(window.hidden && !window.closing);
        };
        app.choose(id);
        CHECK(app.hidden && app.closing==cancel && fixture.requests==1);
        if(!cancel){
            if(id==Pause){
                CHECK(app.tasks.size()==1);
                signalJob(app,app.tasks[0].job.process);
            }else{
                CHECK(app.pending);
                signalJob(app,app.pending);
            }
        }
        CHECK(app.closing && !app.pending && app.tasks.empty());
    }
}

void ruleViewerWhileConfirming() {
    Window app;
    setup(app,Rules);
    task(app,0,false);
    app.error=L"Test read failure";
    paint(app);
    CHECK(position(app,FetchRules));
    app.choose(FetchRules);
    CHECK(!fixture.requests);
    signalJob(app,app.tasks.front().job.ready);
    app.error=L"Test read failure";
    paint(app);
    CHECK(position(app,FetchRules));
    app.choose(FetchRules);
    CHECK(fixture.requests==1);
}

void partialWheel() {
    for(int action=0;action<8;++action) {
        Window app;
        setup(app);
        app.edit=reinterpret_cast<HWND>(&app);
        if(action==7){app.key(VK_NEXT);paint(app);}
        auto scroll=[&](int delta){app.onMessage(WM_MOUSEWHEEL,MAKEWPARAM(0,delta),0);};
        scroll(-90);
        switch(action) {
        case 0:app.choose(Filter+1);break;
        case 1:app.choose(Sort+1);break;
        case 2:changeText(app.edit,L"Demo");break;
        case 3:app.choose(Row);paint(app);app.key(VK_ESCAPE);break;
        case 4:app.key(VK_NEXT);break;
        case 5:app.go(Processes);break;
        case 6:app.focus=Row+app.capacity-1;app.key(VK_DOWN);break;
        case 7:app.focus=Row;app.key(VK_UP);break;
        }
        paint(app);
        const int start=app.offset;
        scroll(-30);
        CHECK(app.offset==start);
        // Partial steps within the same list still add up across a redraw.
        paint(app);
        app.focus=Row;
        app.key(VK_DOWN);
        scroll(-90);
        CHECK(app.offset==start+3);
    }
}

void compactNotice() {
    for(float scale:{1.f,1.25f,1.5f,1.75f,2.f})for(int height:{520,525,530,540,549,550,576,746}) {
        Window app;
        app.scale=scale;
        app.w=870;
        app.h=height*1.f;
        setup(app);
        app.choose(Row);
        app.notice(L"Test notice");
        paint(app);
        auto bounds=[&](int id) {
            for(const auto& hit:app.hits)if(hit.id==id)return hit.region;
            throw Failure{"missing test control",__LINE__};
        };
        const auto message=bounds(CloseToast);
        CHECK(message.bottom<=app.h);
        if(height>=550)CHECK(message.top==app.h-69);
        for(int id:{Target,Ip,Program}) {
            const auto action=bounds(id);
            CHECK(message.top>action.bottom);
            // Hit-test the last physical pixel just above each bottom edge.
            const int px=int((action.left+action.right)*scale/2);
            const int py=int(action.bottom*scale)-1;
            CHECK(app.hit(px/scale,py/scale)==id);
        }
    }
}

void fitLastPage() {
    for(Page page:{Connections,Processes})for(bool taller:{false,true}) {
        Window app;
        setup(app,page);
        const int cap=app.capacity;
        app.key(VK_NEXT);
        paint(app);
        app.key(VK_NEXT);
        paint(app);
        CHECK(app.offset==2*cap);
        app.key(VK_DOWN);
        paint(app);
        const unsigned target=100+app.offset;
        if(taller)app.h=1900;
        else {
            fixture.rows.resize(2*cap+1);
            app.onMessage(WM_TIMER,1,0);
        }
        paint(app);
        CHECK(app.offset==std::max(0,app.count()-app.capacity));
        CHECK(app.focus>=Row && position(app,app.focus));
        app.key(VK_RETURN);
        CHECK(app.detail && app.chosen.pid==target);
    }
    Window app;
    setup(app,Rules);
    fixture.rules.resize(28,fixture.rules.front());
    app.key(VK_F5);
    paint(app);
    app.key(VK_NEXT);
    paint(app);
    CHECK(app.offset>0);
    fixture.rules.resize(2);
    app.key(VK_F5);
    paint(app);
    CHECK(app.count()==2 && !app.offset);
}

void restoreLastPage() {
    for(Page page:{Connections,Processes,Rules}) {
        Window app;
        setup(app,page,64);
        app.pending=event(); // Keep the controller alive while the window is hidden.
        const int cap=app.capacity;
        fixture.rows.resize(2*cap+2);
        fixture.rules.resize(2*cap+2,fixture.rules.front());
        app.key(VK_F5);
        paint(app);
        app.key(VK_NEXT);
        app.key(VK_NEXT);
        paint(app);
        CHECK(app.offset==2*cap && app.count()==2*cap+2);
        // Keep a deliberately short final page when the data is unchanged.
        restore(app,true);
        CHECK(app.offset==2*cap && position(app,Row+1) && !position(app,Row+2));
        app.onMessage(WM_CLOSE,0,0);
        CHECK(app.hidden && !app.count());
        // Queued wheel input must not change the saved page while hidden.
        app.onMessage(WM_MOUSEWHEEL,MAKEWPARAM(0,WHEEL_DELTA),0);
        app.onMessage(WM_MOUSEWHEEL,MAKEWPARAM(0,WHEEL_DELTA/2),0);
        CHECK(app.offset==2*cap && !app.wheel);
        fixture.rows.pop_back();
        fixture.rules.pop_back();
        app.onMessage(WM_APP+10,0,0);
        paint(app);
        CHECK(!app.hidden && app.count()==2*cap+1);
        CHECK(app.offset==app.count()-cap && position(app,Row+cap-1));
    }
}

void taskExpiration() {
    for(bool mouse:{false,true})for(int row:{0,1}) {
        Window app;
        setup(app,Rules);
        task(app,0); task(app,1);
        paint(app);
        const auto point=position(app,Row+row);
        CHECK(point);
        if(mouse)app.onMessage(WM_LBUTTONDOWN,0,point);
        else for(int i=0;i<=row;++i)app.key(VK_DOWN);
        CHECK((mouse?app.pressed:app.focus)==Row+row);
        paint(app);
        signalJob(app,app.tasks.front().job.process);
        CHECK(app.tasks.size()==1);
        paint(app);
        if(mouse)app.onMessage(WM_LBUTTONUP,0,point);
        else app.key(VK_RETURN);
        CHECK(!app.detail && !fixture.requests);
    }
    // In an open dialog, the surviving task moves from index 1 to 0.
    // The displayed Resume button must still signal its own stop event.
    {
        Window app;
        setup(app,Rules);
        task(app,0); task(app,1);
        paint(app);
        app.choose(Row+1);
        paint(app);
        const auto stop=app.tasks[1].job.stop;
        signalJob(app,app.tasks.front().job.process);
        paint(app);
        CHECK(app.detail && app.chosen.pid==101 && app.tasks.size()==1);
        CHECK(WaitForSingleObject(stop,0)==WAIT_TIMEOUT);
        tabTo(app,Resume);
        app.key(VK_RETURN);
        CHECK(WaitForSingleObject(stop,0)==WAIT_OBJECT_0);
    }
    Window app;
    setup(app,Rules);
    task(app,0);
    paint(app);
    app.choose(Row);
    paint(app);
    CHECK(app.detail);
    app.key(VK_ESCAPE);
    app.go(Settings);
    paint(app);
    app.choose(About);
    paint(app);
    CHECK(app.detail && position(app,CopyReport));
    signalJob(app,app.tasks.front().job.process);
    paint(app);
    CHECK(app.detail && position(app,CopyReport));
}

void delayedRules() {
    Window app;
    setup(app,Rules);
    CHECK(app.count()==2);
    app.pending=event();
    app.choose(Row+1);
    paint(app);
    CHECK(app.detail && app.selected.id==L"B");
    fixture.rules.erase(fixture.rules.begin());
    signalJob(app,app.pending);
    paint(app);
    CHECK(app.detail && app.selected.id==L"B");
    app.key(VK_ESCAPE);
    paint(app);
    CHECK(!app.detail && app.count()==1 && app.rules.front().id==L"B");
}

void ruleDetailDuringRead() {
    for(int change=0;change<5;++change){
        Window app;
        setup(app,Rules);
        fixture.reentrant=&app;
        fixture.beforeRulesReturn=[=](Window& w,int){
            CHECK(w.loading);
            paint(w);
            const auto point=position(w,Row+1);
            CHECK(point);
            w.onMessage(WM_LBUTTONDOWN,MK_LBUTTON,point);
            w.onMessage(WM_LBUTTONUP,0,point);
            paint(w);
            CHECK(w.detail && w.selected.id==L"B" && !position(w,DeleteRule));
            w.activate(Op::Remove);
            CHECK(!fixture.requests);
            if(change==1)fixture.rules.pop_back();
            if(change==2)fixture.rules.back().customScope=true;
            if(change==3)fixture.rules.back().port=8080;
            if(change==4)fixture.rules.front().id=L"B";
        };
        app.key(VK_F5);
        paint(app);
        CHECK(!app.loading && app.detail==(change==0));
        CHECK(app.hasControl(DeleteRule)==(change==0));
        CHECK(!change || (!app.toast.empty() && !fixture.requests));
    }
}

void temporaryRuleReads() {
    for(bool dialog:{false,true}){
        Window app;
        setup(app,Rules);
        task(app,0,false);
        paint(app);
        if(dialog)app.choose(Row+1);
        const auto initial=fixture.ruleReads;
        signalJob(app,app.tasks[0].job.ready);
        paint(app);
        CHECK(fixture.ruleReads==initial && app.detail==dialog && !app.rulesDirty);
        if(!dialog)app.choose(Row);
        signalJob(app,app.tasks[0].job.process);
        paint(app);
        CHECK(app.tasks.empty() && app.detail==dialog && fixture.ruleReads==initial);
        if(dialog)app.key(VK_ESCAPE);
        CHECK(fixture.ruleReads==initial);
        app.key(VK_F5);
        CHECK(fixture.ruleReads==initial+1);
        task(app,1);
        app.pending=event();
        fixture.rules.pop_back();
        CHECK(SetEvent(app.pending));
        signalJob(app,app.tasks[0].job.process);
        CHECK(fixture.ruleReads==initial+2 && app.count()==1);
    }
}

void snapshotMemoryRecovery() {
    {
        Window app;setup(app,Rules);
        fixture.noMemory=true;
        app.key(VK_F5);
        CHECK(!app.loading && !app.error.empty() && !app.count() && app.scanFailures==1);
        fixture.noMemory=false;
        app.key(VK_F5);
        CHECK(app.error.empty() && app.count()==2);
    }
    for(Page page:{Connections,Processes}){
        Window app;
        setup(app,page);
        const auto previous=app.source;
        const auto stamp=app.lastUpdate;
        fixture.noMemory=true;
        for(bool periodic:{true,false}){
            app.refresh(periodic);
            CHECK(!app.loading && app.source==previous && app.count()==32);
            CHECK(!app.error.empty() && app.lastUpdate==stamp);
        }
        CHECK(app.scanFailures==2);
        app.go(page==Connections?Processes:Connections);
        CHECK(app.count()==32 && !app.error.empty());
        app.show(L"C:\\Other\\Other.exe");
        CHECK(app.count()==0 && app.source==previous && !app.error.empty());
        fixture.noMemory=false;
        fixture.rows.resize(1);
        app.show(fixture.rows[0].path());
        CHECK(app.error.empty() && app.source.size()==1 && app.count()==1);
    }
}

void duplicateRuleIds() {
    for(bool custom:{false,true}){
        Window app;setup(app,Rules);
        fixture.rules[1].id=fixture.rules[0].id;
        fixture.rules[1].customScope=custom;
        app.refresh();
        for(int i=0;i<2;++i){
            paint(app);
            CHECK(app.rules[i].duplicateId && app.rules[i].readOnly());
            app.choose(Row+i);paint(app);
            CHECK(!position(app,DeleteRule) && position(app,ClipRuleName));
            app.activate(Op::Remove);
            CHECK(!fixture.requests);
            app.choose(ClipRuleName);
            CHECK(fixture.clipboard==ruleNamePrefix+app.selected.id);
            app.closeDialog();
        }
        fixture.rules.pop_back();
        app.refresh();paint(app);
        app.choose(Row);paint(app);
        CHECK(!app.selected.readOnly() && position(app,DeleteRule));
    }
}

void projectionRecovery() {
    for(Page page:{Connections,Processes})for(bool partial:{false,true}){
        Window app;setup(app,page);
        if(partial)fixture.error=L"Test read failure";
        app.refresh();
        app.frozen=true;
        const auto stamp=app.lastUpdate;
        const auto scans=fixture.scans;
        fixture.failProjection=true;
        app.query=L"Dem";app.rebuild();paint(app);
        CHECK(!app.count() && app.g.projectionWarning && !position(app,Row));
        CHECK(app.error==fixture.error && app.source.size()==32);
        fixture.failProjection=false;
        app.query=L"Demo";app.rebuild();paint(app);
        CHECK(app.count()==32 && !app.g.projectionWarning && fixture.scans==scans);
        CHECK(app.error==fixture.error && app.lastUpdate==stamp && (width(app.g.warning)>0)==partial);
        fixture.failProjection=true;
        app.rebuild();paint(app);
        fixture.failProjection=false;app.frozen=false;
        app.refresh(true);paint(app);
        CHECK(app.count()==32 && !app.g.projectionWarning && app.error==fixture.error);
    }
}

void smallerSnapshot() {
    for(Page page:{Connections,Processes}){
        Window app;setup(app,page,24);
        app.source.reserve(100000);
        app.focus=Row+2;
        const auto before=position(app,app.focus);
        const auto capacity=fixture.rows.capacity();
        for(int i=0;i<100;++i)app.refresh(true);
        CHECK(app.source.capacity()<=2*capacity && app.source==fixture.rows);
        CHECK(before && app.focus==Row+2 && position(app,app.focus)==before && app.count()==24);
        app.key(VK_RETURN);
        CHECK(app.detail && app.chosen.pid==102);
    }
}

void paintTimerRecovery() {
    for(Page page:{Connections,Processes,Rules,Settings}){
        Window app;setup(app,page);
        app.win=reinterpret_cast<HWND>(&app);app.frozen=true;
        fixture.denyPaintTimer=true;
        app.g.fault=TestCanvas::Allocation;
        app.onMessage(WM_PAINT,0,0);
        const auto due=app.paintDeadline;
        const auto before=fixture.invalidations;
        CHECK(due && app.hits.empty() && app.paintWait(due-7)==7);
        CHECK(fixture.invalidations==before && app.paintWait(due)==INFINITE);
        CHECK(!app.paintDeadline && fixture.invalidations==before+1);
        app.g.fault=TestCanvas::None;app.onMessage(WM_PAINT,0,0);
        CHECK(!app.hits.empty() && app.paintWait(due+100)==INFINITE);
        CHECK(fixture.invalidations==before+1);
        app.g.fault=TestCanvas::Begin;app.onMessage(WM_PAINT,0,0);
        CHECK(app.paintDeadline);
        app.g.fault=TestCanvas::None;app.onMessage(WM_PAINT,0,0);
        CHECK(!app.paintDeadline);
    }
}
void resizeFont() {
    Window app;setup(app);
    app.win=app.edit=reinterpret_cast<HWND>(&app);
    for(UINT dpi:{96u,144u,192u}){
        fixture.dpi=dpi;fixture.client.bottom=1600;
        const auto before=fixture.fontCreates;
        for(int i=0;i<500;++i){
            fixture.client.right=2400+i;
            app.onMessage(WM_SIZE,SIZE_RESTORED,0);
        }
        CHECK(fixture.fontCreates==before+1 && fixture.fontDeletes==before);
    }
    const auto original=app.font;
    fixture.denyFont=true;fixture.dpi=96;app.resize();
    CHECK(original && app.font==original && fixture.fontDeletes==2 && app.fontHeight==30);
    fixture.denyFont=false;app.resize();
    CHECK(app.font!=original && app.fontHeight==15 && fixture.fontDeletes==3);
}
#ifdef ICM_TEST_ALLOCATIONS
void lowMemoryNavigation() {
    for(bool deferred:{false,true}){
        Window app;setup(app,Rules);
        task(app,0);
        fixture.rules.clear();
        if(deferred){
            fixture.reentrant=&app;
            fixture.beforeRulesReturn=[](Window& w,int) {
                fixture.reentrant=nullptr;
                w.hide();w.show(L"C:\\Example\\Demo.exe");
                denyNext=true;
            };
            app.refresh();
        }else{
            app.hide();
            wstring path=L"C:\\Example\\Demo.exe";
            denyNext=true;
            app.show(std::move(path));
        }
        CHECK(!denyNext && !app.loading && !app.hidden && !app.deferredRestore);
        CHECK(app.page==Rules && !app.toast.empty() && fixture.ruleReads==(deferred?3u:2u));
        CHECK(app.count()==1 && !app.lastUpdate.empty());
    }
    {
        Window app;setup(app,Processes);
        app.choose(Row);paint(app);
        const auto groups=app.view.groups.size();
        CHECK(app.hasControl(ShowPid));
        denyNext=true;
        app.choose(ShowPid);
        CHECK(!denyNext && app.detail && app.page==Processes && !app.processFilter.pid);
        CHECK(app.view.groups.size()==groups && !app.toast.empty() && !app.loading);
        paint(app);app.choose(ShowPid);
        CHECK(!app.detail && app.page==Connections && app.count()==1 && app.processFilter.pid==100);
    }
    {
        Window app;setup(app,Rules);
        fixture.reentrant=&app;
        fixture.rules.clear();
        fixture.beforeRulesReturn=[](Window& w,int){
            w.show(L"C:\\Example\\Demo.exe");
            denyNext=true;
        };
        app.key(VK_F5);
        fixture.reentrant=nullptr;
        CHECK(!denyNext && !app.loading && app.deferredInspect.empty() && !app.toast.empty());
        CHECK(app.page==Rules && app.inspectPath.empty() && app.query.empty());
        const auto reads=fixture.ruleReads;
        app.key(VK_F5);
        CHECK(fixture.ruleReads==reads+1 && app.rules.empty());
        app.show(L"C:\\Example\\Demo.exe");
        CHECK(app.page==Connections && !app.loading && app.query==app.inspectPath && app.count()==32);
    }
}

void lowMemoryCopy() {
    for(int cmd:{CopyReport,ClipRuleName,ClipAddress}){
        Window app;
        setup(app,cmd==CopyReport?Settings:cmd==ClipRuleName?Rules:Connections);
        if(cmd==ClipRuleName)app.rules.front().duplicateId=true;
        app.choose(cmd==CopyReport?About:Row);paint(app);
        tabTo(app,cmd);
        fixture.clipboard.reserve(8192);
        fixture.clipboard=L"original";
        denyNext=true;
        app.key(VK_RETURN);
        CHECK(!denyNext && app.detail && fixture.clipboard==L"original");
        CHECK(app.toast.find(L"复制失败")!=wstring::npos);
        paint(app);tabTo(app,cmd);app.key(VK_RETURN);
        CHECK(!fixture.clipboard.empty() && fixture.clipboard!=L"original");
    }
}

void lowMemoryInput() {
    for(Page page:{Connections,Processes,Rules,Settings}){
        Window app;setup(app,page);
        const auto focus=app.focus;
        denyNext=true;
        app.key(VK_TAB);fixture.shift=true;app.key(VK_TAB);
        const bool noAllocation=denyNext;denyNext=false;
        CHECK(noAllocation && app.focus!=focus);
        if(page==Settings)continue;
        const auto point=position(app,Row);
        app.onMessage(WM_LBUTTONDOWN,MK_LBUTTON,point);
        denyNext=true;app.onMessage(WM_LBUTTONUP,0,point);
        CHECK(!denyNext && !app.detail && app.hits.empty() && !fixture.requests);
        paint(app);app.choose(Row);
        CHECK(app.detail);
    }
    for(Page page:{Connections,Processes})for(bool manual:{false,true}){
        Window app;setup(app,page);
        app.edit=reinterpret_cast<HWND>(&app);
        fixture.editText=L"this-will-never-match";
        denyNext=true;
        app.onMessage(WM_COMMAND,MAKEWPARAM(0,EN_CHANGE),reinterpret_cast<LPARAM>(app.edit));
        CHECK(!denyNext && !app.count() && app.hits.empty() && app.pendingEdit);
        paint(app);CHECK(!position(app,Row) && app.g.projectionWarning);
        if(manual)app.key(VK_F5);else app.refresh(true);
        paint(app);
        CHECK(!app.pendingEdit && !app.g.projectionWarning && app.query==fixture.editText && !app.count());
        changeText(app.edit,L"Demo");paint(app);CHECK(app.count()==32);
    }
}
void lowMemoryLaunch() {
    for(int mode:{0,1,2}){
        Window app;setup(app);app.choose(Row);paint(app);
        fixture.reentrant=&app;
        fixture.duringLaunch=[](Window&){};
        if(mode==1)app.tasks.reserve(1);
        if(mode==2)fixture.duringLaunch=[](Window&){denyNext=true;};
        else denyNext=true;
        app.choose(Pause);
        CHECK(!denyNext && !app.launching);
        if(mode!=2){
            CHECK(app.detail && !app.awaitingConfirmation() && app.tasks.empty());
            CHECK(fixture.requests==unsigned(mode==1) && app.jobFailures==1);
            fixture.duringLaunch=[](Window&){};
            app.choose(Pause);
        }
        CHECK(!app.detail && app.tasks.size()==1 && app.tasks[0].job.process);
        signalJob(app,app.tasks[0].job.process);
        CHECK(app.tasks.empty() && !app.awaitingConfirmation());
    }
}
#endif

void managementFailureCounts(){
    for(int action:{Program,Pause,FetchRules})for(bool cancel:{false,true}){
        Window app;setup(app,action==FetchRules?Rules:Connections);
        if(action==FetchRules)app.error=L"Test read failure";
        else app.choose(Row);
        paint(app);
        fixture.reentrant=&app;
        fixture.cancelLaunch=cancel;
        if(cancel)fixture.duringLaunch=[](Window&){};
        app.choose(action);
        CHECK(fixture.requests==1 && !app.awaitingConfirmation() && !app.toast.empty());
        CHECK(app.jobFailures==unsigned(!cancel));
        CHECK(app.noticeLevel==(cancel?NoticeLevel::Cancelled:NoticeLevel::Failed));
    }
    for(int mode:{0,1,2}){
        Window app;setup(app,Rules);task(app,0,mode==2);
        if(mode==1)CHECK(SetEvent(app.tasks.front().job.ready));
        fixture.exitCode=2;
        signalJob(app,app.tasks.front().job.process);
        CHECK(app.jobFailures==unsigned(mode!=0));
        CHECK(app.noticeLevel==(mode==0?NoticeLevel::Cancelled:NoticeLevel::PauseFailed));
    }
}
void managementCompletion() {
    for(int action:{Terminate,Program,FetchRules})for(DWORD code:{0ul,1ul,2ul})
    for(bool detail:{false,true}){
        Window app;setup(app,action==FetchRules?Rules:Connections);
        if(action==FetchRules)app.error=L"Test read failure";
        else app.choose(Row);
        paint(app);
        fixture.reentrant=&app;
        fixture.duringLaunch=[](Window&){};
        app.choose(action);
        fixture.reentrant=nullptr;
        CHECK(app.pending);
        if(app.page!=Rules)app.go(Rules);
        paint(app);
        if(detail){app.choose(Row);paint(app);}
        const auto reads=fixture.ruleReads;
        fixture.exitCode=code;
        signalJob(app,app.pending);
        paint(app);
        const bool changed=action==FetchRules || (action==Program && code!=2);
        CHECK(app.jobFailures==unsigned(code==1 || (code==2 && action==FetchRules)));
        CHECK(app.rulesDirty==(changed && detail));
        CHECK(fixture.ruleReads==reads+unsigned(changed&&!detail));
        if(action==FetchRules)CHECK(app.toast.find(L"查看器")!=wstring::npos);
        if(detail){
            CHECK(bool(position(app,DeleteRule))==!changed);
            app.closeDialog();
        }
        CHECK(fixture.ruleReads==reads+unsigned(changed));
    }
}

void liveManagementReads() {
    for(Page page:{Connections,Processes})for(bool frozen:{false,true})
    for(auto kind:{PendingKind::Terminate,PendingKind::Viewer,PendingKind::RuleChange})
    for(DWORD code:{0ul,1ul,2ul}){
        Window app;setup(app,page);
        app.frozen=frozen;
        app.pending=event();app.pendingKind=kind;
        fixture.exitCode=code;
        const auto scans=fixture.scans;
        const auto point=position(app,Row);
        app.onMessage(WM_LBUTTONDOWN,MK_LBUTTON,point);
        signalJob(app,app.pending);
        const bool refresh=!frozen && kind==PendingKind::Terminate && code==0;
        CHECK(fixture.scans==scans+unsigned(refresh));
        app.onMessage(WM_LBUTTONUP,0,point);
        CHECK(app.detail==!refresh && !fixture.requests);
        if(app.detail)CHECK(app.chosen.pid==100);
    }
}

void simultaneousNotices() {
    for(auto kind:{PendingKind::RuleChange,PendingKind::Viewer})for(bool together:{true,false}){
        Window w;setup(w);task(w,0);
        w.pending=event();w.pendingKind=kind;fixture.exitCode=1;
        if(together)CHECK(SetEvent(w.pending));
        signalJob(w,w.tasks.front().job.process);
        if(!together)signalJob(w,w.pending);
        CHECK(w.jobFailures==2 && w.toast.find(L"临时阻断进程异常退出")!=wstring::npos);
    }
    for(DWORD code:{0ul,1ul,2ul})for(bool active:{true,false}){
        Window app;setup(app);
        task(app,0,active);
        fixture.secondary=app.tasks.front().job.process;
        CHECK(SetEvent(active?fixture.secondary:app.tasks.front().job.ready));
        app.pending=event();fixture.exitCode=code;
        signalJob(app,app.pending);
        CHECK(app.toast==(code==0?L"操作已完成":code==1?L"操作未完成":L"操作已取消"));
        CHECK(app.jobFailures==unsigned(code==1) && (active?app.tasks.empty():app.tasks.front().active));
    }
    Window app;setup(app);
    task(app,0);task(app,1);
    fixture.secondary=app.tasks.front().job.process;
    fixture.secondaryCode=1;
    CHECK(SetEvent(fixture.secondary));
    signalJob(app,app.tasks.back().job.process);
    CHECK(app.tasks.empty() && app.jobFailures==1 && app.toast.find(L"异常退出")!=wstring::npos);
}

void stableRuleSelection() {
    for(DWORD code:{0ul,1ul,2ul})for(bool keyboard:{false,true})for(bool redraw:{false,true})
    for(auto kind:{PendingKind::Terminate,PendingKind::RuleChange}){
        if(kind==PendingKind::RuleChange && code!=2)continue;
        Window app;setup(app,Rules);
        app.pending=event();app.pendingKind=kind;fixture.exitCode=code;
        const auto reads=fixture.ruleReads;
        const auto point=position(app,Row);
        if(keyboard)app.key(VK_DOWN);else app.onMessage(WM_LBUTTONDOWN,MK_LBUTTON,point);
        signalJob(app,app.pending);
        if(redraw)paint(app);
        if(keyboard)app.key(VK_RETURN);else app.onMessage(WM_LBUTTONUP,0,point);
        CHECK(app.detail && app.selected.id==L"A" && fixture.ruleReads==reads && !fixture.requests);
    }
}
void jobNoticeLifetime() {
    for(DWORD code:{0ul,1ul}){
        Window app;setup(app);task(app,0);
        app.host=event();
        app.hide();
        fixture.sendingTray=reinterpret_cast<HWND>(&app);
        fixture.exitCode=code;
        signalJob(app,app.tasks.front().job.process);
        CHECK(app.tasks.empty() && app.closing && fixture.pauseAlerts==code);
    }
    for(bool active:{false,true})for(DWORD code:{0ul,2ul}){
        Window app;setup(app,Rules);task(app,0,active);
        if(active){paint(app);app.choose(Row);paint(app);CHECK(app.hasControl(Resume));}
        CHECK(SetEvent(app.tasks[0].job.ready));
        fixture.exitCode=1;
        signalJob(app,app.tasks[0].job.process);
        CHECK(app.tasks.empty() && !app.detail && app.toast.find(L"异常退出")!=wstring::npos);
        const auto timer=app.noticeTimer;
        app.pending=event();fixture.exitCode=code;
        signalJob(app,app.pending);
        CHECK(app.noticeTimer==timer && app.toast.find(L"异常退出")!=wstring::npos);
        paint(app);
        CHECK(!app.hasControl(Resume));
        app.onMessage(WM_TIMER,timer,0);
        app.pending=event();fixture.exitCode=2;signalJob(app,app.pending);
        CHECK(app.toast==L"操作已取消");
    }
    for(Page page:{Connections,Processes,Rules}){
        Window app;setup(app,page);
        task(app,0);task(app,1,false);
        CHECK(SetEvent(app.tasks[0].job.process));
        signalJob(app,app.tasks[1].job.ready);
        CHECK(app.tasks.size()==1 && app.tasks[0].active);
        CHECK(app.toast.find(L"已生效")!=wstring::npos && app.toast.find(L"已解除")!=wstring::npos);
    }
    for(DWORD code:{1ul,2ul})for(bool redraw:{false,true}){
        Window app;setup(app);task(app,0);
        app.pending=event();fixture.exitCode=code;fixture.secondary=app.tasks[0].job.process;
        signalJob(app,app.pending);
        const auto timer=app.noticeTimer;
        if(redraw)paint(app);
        signalJob(app,fixture.secondary);
        CHECK(app.tasks.empty() && app.toast==(code==1?L"操作未完成":L"操作已取消"));
        CHECK(timer==app.noticeTimer);
        app.onMessage(WM_TIMER,timer,0);
        task(app,1,false);signalJob(app,app.tasks[0].job.ready);
        CHECK(app.toast.find(L"已临时阻断")!=wstring::npos);
    }
}
void temporaryLiveReads() {
    for(Page page:{Connections,Processes})for(bool frozen:{false,true}){
        Window app;setup(app,page);
        app.frozen=frozen;
        app.setPeriod();
        const auto scans=fixture.scans, timers=fixture.refreshTimers;
        task(app,0,false);
        signalJob(app,app.tasks[0].job.ready);
        paint(app);
        CHECK(app.temporary(sample(0))==0 && fixture.scans==scans);
        signalJob(app,app.tasks[0].job.process);
        paint(app);
        CHECK(app.temporary(sample(0))<0 && fixture.scans==scans && fixture.refreshTimers==timers);
        app.onMessage(WM_TIMER,tick,0);
        CHECK(fixture.scans==scans+unsigned(!frozen));
        app.key(VK_F5);
        CHECK(fixture.scans==scans+unsigned(!frozen)+1);
    }
}

void confirmAcrossPages() {
    for(Page page:{Connections,Processes,Rules})for(int vk:{VK_RETURN,VK_SPACE})
    for(bool tab:{false,true})
    for(bool fail:{false,true})for(bool down:{false,true}){
        Window app;setup(app,page);
        if(page==Rules){
            for(int i=2;i<32;++i){
                auto row=fixture.rules.front();
                row.id=to_wstring(i);
                fixture.rules.push_back(row);
            }
            app.refresh();paint(app);
        }
        app.win=reinterpret_cast<HWND>(&app);
        if(!down){app.key(VK_NEXT);paint(app);}
        app.focus=Row+(down?app.capacity-1:0);
        app.key(down?VK_DOWN:VK_UP);
        CHECK(app.hits.empty() && app.focus>=Row);
        const auto pos=app.offset+app.focus-Row+(tab?(down?1:-1):0);
        if(fail)app.g.fault=TestCanvas::End;
        if(tab){fixture.shift=!down;app.key(VK_TAB);}
        app.key(vk);
        CHECK(app.detail==!fail && !fixture.requests);
        if(fail){CHECK(!app.focus && app.hits.empty());continue;}
        if(page==Rules)CHECK(app.selected.id==app.rules[pos].id);
        else CHECK(app.chosen==app.source[page==Connections?app.view.rows[pos]:app.view.groups[pos].first]);
    }
}

void staggeredCountdown(){
    for(int spacing:{0,1,39}){
        Window app;setup(app,Rules);app.h=1440;
        for(unsigned i=0;i<24;++i){task(app,i);app.tasks.back().deadline+=i*spacing;}
        paint(app);CHECK(app.capacity>=24);
        const auto end=fixture.now+10000;
        int wakes=0;
        while(fixture.now<end){
            const auto wait=app.countdownWait(fixture.now);
            DWORD first=1000;
            for(const auto& job:app.tasks)first=std::min(first,DWORD(1+(job.deadline-fixture.now-1)%1000));
            CHECK(wait>=first && wait<=first+90);
            fixture.now+=wait;
            CHECK(app.countdownWait(fixture.now)==INFINITE);
            paint(app);
            ++wakes;
        }
        CHECK(wakes<=(spacing?90:10));
        fixture.now=fixture.deadline-1;
        paint(app);CHECK(app.countdownWait(fixture.now)==1);
    }
}
void countdownDeadline() {
    for(unsigned shift:{0u,1u,510u,990u})for(bool reverse:{false,true}){
        Window w;setup(w,Rules);task(w,0);task(w,1);
        w.tasks[reverse?0:1].deadline+=shift;
        paint(w);
        const auto ms=shift?shift:1000u;
        CHECK(w.countdownWait(fixture.now)==ms);
        fixture.now+=ms;
        CHECK(w.countdownWait(fixture.now)==INFINITE && !w.nextCountdown);
        paint(w);
        CHECK(w.countdownWait(fixture.now)==1000-shift);
    }
    Window app;
    setup(app,Rules);
    task(app,0,false);
    paint(app);
    CHECK(!app.nextCountdown && app.g.countdown==L"等待确认");
    CHECK(SetEvent(app.tasks[0].job.ready));
    fixture.now+=10000; // The helper's timeout has already been running.
    app.checkJobs();
    paint(app);
    CHECK(app.g.countdown==L"50 秒" && app.countdownWait(fixture.now)==1000);
    fixture.now+=250;
    CHECK(app.countdownWait(fixture.now)==750);
    fixture.now+=750;
    CHECK(app.countdownWait(fixture.now)==INFINITE && !app.nextCountdown);
    paint(app);
    CHECK(app.g.countdown==L"49 秒");
    app.choose(Row);
    paint(app);
    CHECK(!app.nextCountdown && app.hasControl(Resume));
    app.key(VK_ESCAPE);
    fixture.rules.resize(40,fixture.rules.front());
    app.key(VK_F5);
    paint(app);
    app.key(VK_NEXT);
    paint(app);
    CHECK(app.offset>0 && !app.nextCountdown);
    app.key(VK_PRIOR);
    fixture.now=fixture.deadline-1;
    paint(app);
    CHECK(app.g.countdown==L"1 秒" && app.countdownWait(fixture.now)==1);
    fixture.now=fixture.deadline;
    paint(app);
    CHECK(app.g.countdown==L"即将解除" && !app.nextCountdown);
    signalJob(app,app.tasks.front().job.process);
    task(app,1,false);
    fixture.deadline=0; // Timing unavailable, the stop event remains usable.
    signalJob(app,app.tasks[0].job.ready);
    paint(app);
    CHECK(app.g.countdown==L"计时不可用" && !app.nextCountdown);
    app.choose(Row);
    paint(app);
    CHECK(app.hasControl(Resume));
}

void frozenSnapshot() {
    Window app;
    setup(app,Connections,3);
    task(app,1);
    app.choose(Toggle);
    CHECK(app.frozen);
    const auto snapshot=app.source;
    const auto scans=fixture.scans;
    fixture.rows.pop_back();
    restore(app,true);
    app.onMessage(WM_TIMER,1,0);
    CHECK(app.frozen && fixture.scans==scans && app.source==snapshot && app.count()==3);
    app.go(Settings);
    paint(app);
    restore(app,false);
    app.go(Processes);
    paint(app);
    CHECK(app.frozen && fixture.scans==scans && app.source==snapshot && app.count()==3);
    app.key(VK_F5);
    paint(app);
    CHECK(app.frozen && fixture.scans==scans+1 && app.count()==2);
    fixture.rows.front().image={L"Other.exe",L"C:\\Example\\Other.exe"};
    app.show(fixture.rows.front().path());
    paint(app);
    CHECK(app.frozen && fixture.scans==scans+2 && app.count()==1);
    CHECK(app.inspectPath==fixture.rows.front().path() && app.source.at(app.view.rows.at(0)).pid==100);
}

void frozenReadStatus() {
    for(unsigned count:{0u,4u}) {
        Window app;
        setup(app,Connections,count);
        fixture.error=L"Test read failure";
        app.key(VK_F5);
        paint(app);
        app.choose(Toggle);
        CHECK(!app.error.empty() && !app.lastUpdate.empty());
        const auto time=app.lastUpdate;
        const auto scans=fixture.scans;
        for(Page target:{Processes,Connections}) {
            app.go(Settings);
            app.go(Rules);
            CHECK(app.error.empty());
            app.go(target);
            paint(app);
            CHECK(app.error==fixture.error && width(app.g.warning)>0);
            CHECK(app.lastUpdate==time && fixture.scans==scans);
        }
        fixture.error.clear();
        app.key(VK_F5);
        app.go(Processes);
        CHECK(app.error.empty() && fixture.scans==scans+1);
    }
}

void filterLayout() {
    // Simulate compact clients at five DPI levels. The edit control sends an
    // EN_CHANGE synchronously when the user clears the exact-path query.
    for(int dpi:{96,120,144,168,192}) {
        Window app;
        app.scale=dpi/96.f;
        app.w=int(865*app.scale)/app.scale;
        app.h=int(513*app.scale)/app.scale;
        app.edit=reinterpret_cast<HWND>(&app);
        setup(app,Processes,3);
        fixture.error=L"Test read failure";
        fixture.rows[1].image={L"Other.exe",L"C:\\Example\\Other.exe"};
        app.choose(Row);
        paint(app);
        app.choose(ShowPid);
        paint(app);
        CHECK(app.count()==1 && position(app,ResetPid) && width(app.g.warning)>0);
        for(const auto& hit:app.hits)if(hit.id==ResetPid)CHECK(hit.region.right<app.g.warning.left);
        app.choose(ResetPid);
        CHECK(app.count()==3);
        app.show(fixture.rows[1].path());
        paint(app);
        CHECK(app.count()==1 && position(app,Clear));
        CHECK(width(app.g.exact)>0 && width(app.g.warning)>0 && app.g.exact.right<app.g.warning.left);
        app.choose(Clear);
        paint(app);
        CHECK(app.count()==3 && app.inspectPath.empty() && app.query.empty());
        for(Page page:{Connections,Processes,Settings,Rules}){
            app.go(page);
            paint(app);
            for(const auto& hit:app.hits) {
                const auto& r=hit.region;
                CHECK(r.left>=0 && r.top>=0 && r.right<=app.w && r.bottom<=app.h);
            }
        }
    }
}

void reusedPid() {
    for(bool replaceBeforeOpen:{false,true}) {
        Window app;
        setup(app,Processes);
        app.choose(Row);
        paint(app);
        CHECK(app.chosen.pid==100 && position(app,ShowPid));
        auto replace=[] {
            fixture.rows.front().birth=900;
            fixture.rows.front().image={L"Other.exe",L"C:\\Example\\Other.exe"};
        };
        if(replaceBeforeOpen)replace();
        app.choose(ShowPid);
        paint(app);
        if(!replaceBeforeOpen) {
            CHECK(app.page==Connections && app.processFilter.pid==100 && app.count()==1);
            replace();
            app.onMessage(WM_TIMER,1,0);
            paint(app);
        }
        CHECK(app.page!=Connections || app.count()==0);
    }
    for(bool nowReadable:{false,true}){
        Window app;
        setup(app,Processes,1);
        fixture.rows[0].birth=0;
        app.key(VK_F5);
        paint(app);
        app.choose(Row);
        paint(app);
        app.choose(ShowPid);
        paint(app);
        CHECK(app.count()==1);
        if(nowReadable)fixture.rows[0].birth=900;
        else fixture.rows[0].image={L"Other.exe",L"C:\\Example\\Other.exe"};
        app.onMessage(WM_TIMER,1,0);
        paint(app);
        CHECK(app.count()==0);
        app.choose(ResetPid);
        CHECK(app.count()==1);
    }
}

void externalRuleScope() {
    for(bool restricted:{false,true}){
        Window ruleWindow;setup(ruleWindow,Rules);
        fixture.rules={{L"scoped",L"",L"203.0.113.8",0,0,true,restricted}};
        ruleWindow.refresh();paint(ruleWindow);
        CHECK(ruleWindow.g.restrictedPath==restricted && ruleWindow.g.allApps!=restricted);
        ruleWindow.choose(Row);paint(ruleWindow);
        CHECK(ruleWindow.g.restrictedPath==restricted && ruleWindow.g.allApps!=restricted);
        CHECK(ruleWindow.hasControl(DeleteRule)!=restricted && !ruleWindow.hasControl(ClipPath));
    }
    Window app;
    setup(app,Rules);
    fixture.rules.front().customScope=true;
    app.key(VK_F5);
    paint(app);
    CHECK(app.count()==2 && app.g.readOnlyBadge==1);
    fixture.rules.front().enabled=false;
    app.key(VK_F5);
    paint(app);
    CHECK(app.count()==2 && app.g.readOnlyBadge==2);
    app.choose(Row);
    paint(app);
    CHECK(app.detail && app.selected.customScope && !position(app,DeleteRule) && position(app,ClipRuleName));
    app.choose(DeleteRule);
    app.activate(Op::Remove);
    CHECK(!fixture.requests);
    app.key(VK_ESCAPE);
    paint(app);
    app.choose(Row+1);
    paint(app);
    CHECK(!app.selected.customScope && position(app,DeleteRule) && !position(app,ClipRuleName));
    app.choose(DeleteRule);
    CHECK(fixture.requests==1 && fixture.lastOp==Op::Remove);
}

void unrepresentableScope() {
    for(bool custom:{false,true}){
        Window app;
        setup(app,Rules);
        fixture.rules={{L"unknown",L"",L"",0,0,true,custom,true}};
        app.key(VK_F5);
        paint(app);
        CHECK(app.count()==1 && app.g.readOnlyBadge==1 && app.g.customRange && !app.g.allRange);
        app.choose(Row);
        paint(app);
        CHECK(app.g.hasId && !app.g.allRange && !app.hasControl(DeleteRule) && !app.hasControl(ClipAddress));
        app.activate(Op::Remove);
        CHECK(!fixture.requests);
        CHECK(app.hasControl(ClipRuleName));
        app.choose(ClipRuleName);
        CHECK(fixture.clipboard==L"ICM Block unknown");
        fixture.clipboard.clear();
        app.key(VK_ESCAPE);
        app.choose(ClipRuleName);
        CHECK(fixture.clipboard.empty());
    }
}

void stateChange() {
    Window app;
    setup(app,Connections,1);
    task(app,0);
    app.choose(Row);
    paint(app);
    CHECK(position(app,Resume));
    app.key(VK_ESCAPE);
    fixture.rows.front().state=8;
    app.key(VK_F5);
    paint(app);
    app.choose(Row);
    paint(app);
    CHECK(app.chosen.state==8 && position(app,Resume));
    app.key(VK_ESCAPE);
    // Same five-tuple but a different process lifetime must not inherit Resume.
    ++fixture.rows.front().birth;
    app.key(VK_F5);
    paint(app);
    app.choose(Row);
    paint(app);
    CHECK(app.detail && !position(app,Resume));
}
}

#ifdef ICM_INTERACTIONS_STRESS
#include "interactions-stress.h"
#endif

int main(int argc,char** argv) {
    SetErrorMode(SEM_FAILCRITICALERRORS|SEM_NOGPFAULTERRORBOX|SEM_NOOPENFILEERRORBOX);
#ifdef ICM_INTERACTIONS_STRESS
    if(argc==2 && std::string_view(argv[1])=="--stress")return runInteractionStress();
#else
    (void)argv;
#endif
    if(argc!=1)return 2;
    const struct { const char* name; void (*test)(); } cases[]={
        {"settings allocation failure, missing edit and initial text failure",createWithFailures},
        {"verified search reads, writes and recovery",fieldFailures},
        {"preserve uncommitted text on failed clear or inspection",pendingSearchRollback},
        {"search read failure during rule enumeration and timer recovery",pendingSearchDuringRulesRead},
        {"failed inspection still revalidates the latest rules",failedInspectDuringRulesRead},
        {"tray label hit area and UTF-16 avatar fallback",trayLabelAndAvatar},
        {"count launch failures and distinguish cancellation before readiness",managementFailureCounts},
        {"latest click or inspect during rule enumeration",latestNavigation},
        {"distant hover repaints only adjacent rows",distantRows},
        {"bounded coalescing of dense countdowns",staggeredCountdown},
        {"matching mouse buttons and capture loss",mousePairs},
        {"inspect during shutdown",inspectDuringShutdown},
        {"replacement notice survives stale timers and held clicks",replacementNotice},
        {"failed notice timer falls back to the event wait",noticeTimerFailure},
        {"resume signal failure and retry",resumeSignalFailure},
        {"refresh timer failure and retry",failedRefreshTimer},
        {"native search focus clears prior selection",editTakesFocus},
        {"Tab and Shift+Tab from native search",editTabTraversal},
        {"failed frame cancels pending input",failedFrameInput},
        {"failed paint timer recovery without unrelated input",paintTimerRecovery},
        {"reuse search font and retain it on failure",resizeFont},
        {"process socket churn skips unchanged rows and retains action identity",unchangedProcessRows},
        {"no-op paging and wheel preserve keyboard target",boundarySelection},
#ifdef ICM_TEST_ALLOCATIONS
        {"low memory during deferred inspection and process navigation",lowMemoryNavigation},
        {"clipboard text allocation failure and retry",lowMemoryCopy},
        {"allocation failure during search or selection and allocation-free tab",lowMemoryInput},
        {"pause allocation failure before and after launch",lowMemoryLaunch},
#endif
        {"failed incremental repaint after row replacement",failedPatchInput},
        {"pending to active dialog",dialogTransition},
        {"hidden controls and explicit reactivation",restoreHiddenKeys},
        {"row identity across refresh",staleRow},
        {"wheel, arrows and resize",scrollAndResize},
        {"partial wheel input across view changes",partialWheel},
        {"latest path during reentrant refresh",inspectDuringRefresh},
        {"activation after hide or shutdown during refresh",reopenDuringRefresh},
        {"page changes inside rule enumeration",switchDuringRulesRead},
        {"manual refresh on a frozen page during rule enumeration",frozenManualRefreshDuringRulesRead},
        {"restore last rule page during a read",restoreWhileReadingRules},
        {"single launch and replacement dialog during elevation",launchReentry},
        {"hide during successful or cancelled launch",hideDuringLaunch},
        {"rule viewer while awaiting confirmation",ruleViewerWhileConfirming},
        {"compact notices leave action buttons clear",compactNotice},
        {"last page after growth or row loss",fitLastPage},
        {"last page after restoring an unchanged or shorter list",restoreLastPage},
        {"task expiration and About",taskExpiration},
        {"deferred rules refresh",delayedRules},
        {"revalidate rule dialogs opened during enumeration",ruleDetailDuringRead},
        {"temporary jobs do not enumerate persistent rules",temporaryRuleReads},
        {"snapshot memory pressure, navigation and recovery",snapshotMemoryRecovery},
        {"projection recovery preserves frozen read status",projectionRecovery},
        {"unchanged snapshots shed oversized buffers",smallerSnapshot},
        {"duplicate rule identities and conflict resolution",duplicateRuleIds},
        {"management completion, cancellation and viewer notices",managementCompletion},
        {"management completion keeps unrelated live clicks",liveManagementReads},
        {"simultaneous management and temporary notices",simultaneousNotices},
        {"unrelated job completions preserve rule selection",stableRuleSelection},
        {"mixed task results and notice lifetime across event turns",jobNoticeLifetime},
        {"temporary jobs preserve live refresh cadence",temporaryLiveReads},
        {"cross-page confirmation, reverse traversal and failed paint",confirmAcrossPages},
        {"late ready signal, countdown scheduling and clock loss",countdownDeadline},
        {"externally scoped rules stay visible and read-only",externalRuleScope},
        {"unsupported scope stays visible without unrestricted labels",unrepresentableScope},
        {"frozen snapshot, F5 and exact activation",frozenSnapshot},
        {"frozen read status across pages",frozenReadStatus},
        {"partial reads, removable filters and compact layout",filterLayout},
        {"PID reuse",reusedPid},
        {"TCP state and temporary block identity",stateChange}
    };
    unsigned failed=0;
    for(const auto& c:cases)try {
        c.test();
        std::printf("PASS  %s\n",c.name);
    } catch(const Failure& e) {
        ++failed;
        std::fprintf(stderr,"FAIL  %s at line %d (%s)\n",c.name,e.line,e.condition);
    } catch(const std::exception& e) {
        ++failed;
        std::fprintf(stderr,"FAIL  %s (%s)\n",c.name,e.what());
    }
    return failed?1:0;
}
