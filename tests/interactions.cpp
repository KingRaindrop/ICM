// Exercise the real layout and UI event handlers without any desktop, settings,
// connection tables, firewall, privileged helpers, or real tray notifications.
#include "../src/draw.h"
#include <algorithm>
#include <cstdio>
#include <functional>
#include <stdexcept>

namespace icm {
// Keep the retained-frame branch available, including on headless test hosts.
// Pixel equivalence is tested separately by the preview renderer.
struct TestCanvas {
    enum Fault { None, Attach, Begin, End } fault{};
    bool retained{};
    int readOnlyBadge{};
    Box warning{},exact{};
    bool attach(HWND,float) { return fault!=Attach; }
    bool canPatch() const { return retained; }
    void release() { retained=false; }
    bool begin(Color) { warning=exact={}; readOnlyBadge=0; return beginUpdate(); }
    bool beginUpdate() { if(fault!=Begin)return true; release();return false; }
    bool end() { retained=fault!=End; return retained; }
    bool appIcon(const std::wstring&,Box) { return false; }
    void clip(Box) {}
    void unclip() {}
    void rect(Box,Color,float=1) {}
    void pill(Box,float,Color,float=1) {}
    void border(Box,float,Color,float=1) {}
    void line(float,float,float,float,Color,float=1) {}
    void dot(float,float,float,Color) {}
    void text(std::wstring_view s,Box r,int,Color,Align=Left,bool=false) {
        if(s==L"启用·只读")readOnlyBadge=1;
        if(s==L"停用·只读")readOnlyBadge=2;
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

namespace {
using namespace icm;
struct Failure { const char* condition; int line; };
#define CHECK(expr) do { if(!(expr)) throw Failure{#expr,__LINE__}; } while(false)
struct Fixtures {
    std::vector<Connection> rows;
    std::vector<Rule> rules;
    unsigned scans{}, requests{};
    UINT_PTR latestTimer{};
    bool denyRefreshTimer{},denyNoticeTimer{};
    HWND sendingTray{};
    unsigned receivedInspects{};
    wstring error, editText;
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
    if(id>4 && fixture.denyNoticeTimer)return 0;
    return id==1 && fixture.denyRefreshTimer ? 0 : id;
}
BOOL noKill(HWND,UINT_PTR) { return TRUE; }
SHORT noKey(int) { return 0; }
void changeText(HWND h,LPCWSTR text) {
    if(!h)return;
    fixture.editText=text;
    reinterpret_cast<Window*>(h)->onMessage(WM_COMMAND,MAKEWPARAM(0,EN_CHANGE),
                                            reinterpret_cast<LPARAM>(h));
}
}

#define SetTimer noTimer
#define KillTimer noKill
#define FindWindowW(cls,title) fixture.sendingTray
#define GetWindowThreadProcessId(h,owner) (*(owner)=100u,1u)
#define GetProcessId(h) 100u
#define SetWindowTextW changeText
#define GetWindowTextLengthW(h) int(fixture.editText.size())
#define GetWindowTextW(h,buf,n) int(fixture.editText.copy(buf,n))
#define ReplyMessage(result) ((void)0)
#define SetFocus(h) ((void)0)
#define SetCapture(h) ((void)0)
#define GetCapture() nullptr
#define ReleaseCapture() ((void)0)
#define ShowWindow(h,mode) ((void)0)
#define IsIconic(h) FALSE
#define SetForegroundWindow(h) ((void)0)
#define GetKeyState noKey
#define GetExitCodeProcess(h,p) (*(p)=0)
#define BeginPaint(h,ps) ((void)(ps))
#define EndPaint(h,ps) ((void)(ps))
#define DestroyWindow(h) ((void)0)
#define PostQuitMessage(code) ((void)0)
#include "../src/ui.cpp"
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
#undef GetWindowTextW
#undef GetWindowTextLengthW
#undef SetWindowTextW
#undef FindWindowW
#undef GetWindowThreadProcessId
#undef GetProcessId
#undef KillTimer
#undef SetTimer
#include "../src/paint.cpp"

namespace icm {
bool receiveInspect(WPARAM,LPARAM,wstring& path,HWND sender) {
    if(!sender || sender!=fixture.sendingTray)return false;
    ++fixture.receivedInspects;
    path=L"C:\\Example\\Demo.exe";
    return true;
}
std::vector<Connection> scanForDisplay(wstring& error) {
    ++fixture.scans;
    if(fixture.reentrant && fixture.repeatInspects){
        --fixture.repeatInspects;
        fixture.reentrant->show(L"C:\\Example\\Demo.exe");
    }
    error=fixture.error;
    return fixture.rows;
}
void releaseDisplayCache() {}
std::vector<Rule> listRules(wstring& error) {
    if(fixture.beforeRulesReturn) {
        auto action=fixture.beforeRulesReturn;
        fixture.beforeRulesReturn=nullptr;
        action(*fixture.reentrant,fixture.readMode);
        error.clear();
        return fixture.rules;
    }
    if(fixture.reentrant){
        fixture.reentrant->show(L"C:\\Example\\Other.exe");
        fixture.reentrant->show(L"C:\\Example\\Demo.exe");
        if(fixture.hideDuringRead)fixture.reentrant->hide();
        error=L"Rules read failure";
    }else error.clear();
    return fixture.rules;
}
wstring launchAction(HWND,Op op,const Connection& c,const wstring&,Job& job) {
    ++fixture.requests;
    fixture.lastOp=op;
    if(!fixture.duringLaunch)return L"Simulated request";
    auto action=fixture.duringLaunch;
    fixture.duringLaunch=nullptr;
    job.connection=c;job.op=op;
    action(*fixture.reentrant);
    if(fixture.cancelLaunch)return L"Cancelled";
    job.process=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    CHECK(job.process);
    if(op==Op::Pause){
        job.ready=CreateEventW(nullptr,TRUE,FALSE,nullptr);
        job.stop=CreateEventW(nullptr,TRUE,FALSE,nullptr);
        CHECK(job.ready && job.stop);
    }
    return {};
}
wstring openRuleViewer(HWND,HANDLE& process) {
    Job job;
    auto why=launchAction(nullptr,Op::Remove,{},{},job);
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
    t.since=running?GetTickCount64():0;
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

void failedFrameInput() {
    // A failed EndDraw can leave the old pixels on screen after render()
    // has already built all controls for the next frame.
    for(auto fault:{TestCanvas::End,TestCanvas::Attach,TestCanvas::Begin})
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
    for(auto fault:{TestCanvas::Begin,TestCanvas::End})for(Page page:{Connections,Processes}){
        Window app;
        setup(app,page);
        const auto point=position(app,Row);
        CHECK(point && app.canPatch(true));
        fixture.rows.erase(fixture.rows.begin());
        app.g.fault=fault;
        app.onMessage(WM_TIMER,1,0);
        CHECK(app.paintFailures==1 && app.count()==31);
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
    CHECK(app.detail && app.selected.customScope && !position(app,DeleteRule));
    app.choose(DeleteRule);
    app.activate(Op::Remove);
    CHECK(!fixture.requests);
    app.key(VK_ESCAPE);
    paint(app);
    app.choose(Row+1);
    paint(app);
    CHECK(!app.selected.customScope && position(app,DeleteRule));
    app.choose(DeleteRule);
    CHECK(fixture.requests==1 && fixture.lastOp==Op::Remove);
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
        {"matching mouse buttons and capture loss",mousePairs},
        {"inspect during shutdown",inspectDuringShutdown},
        {"replacement notice survives stale timers and held clicks",replacementNotice},
        {"failed notice timer falls back to the event wait",noticeTimerFailure},
        {"resume signal failure and retry",resumeSignalFailure},
        {"refresh timer failure and retry",failedRefreshTimer},
        {"native search focus clears prior selection",editTakesFocus},
        {"failed frame cancels pending input",failedFrameInput},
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
        {"externally scoped rules stay visible and read-only",externalRuleScope},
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
