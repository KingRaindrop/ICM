#include "ui.h"
#include "ruleviewer.h"
#include <windowsx.h>
#include <dwmapi.h>
#include <algorithm>
#include <cmath>

namespace icm {
namespace {
constexpr int tick=1,dismiss=2,clockTick=3;
#ifndef ICM_INSTALLED
const wstring& settingsPath(){
    static const wstring path=[]{
        wstring file(32768,L'\0');
        auto n=GetModuleFileNameW(nullptr,file.data(),static_cast<DWORD>(file.size()));
        if(!n || n>=file.size())return wstring{};
        auto pos=file.find_last_of(L'\\',n);
        return pos==file.npos?wstring{}:file.substr(0,pos+1)+L"ICM.settings.ini";
    }();
    return path;
}
#endif
COLORREF rgb(Color c){return RGB(c>>16,(c>>8)&255,c&255);}
DWORD setting(const wchar_t* key,DWORD fallback){
#ifdef ICM_INSTALLED
    DWORD v{},size=sizeof(v);
    return RegGetValueW(HKEY_CURRENT_USER,ICM_PREFS,key,RRF_RT_REG_DWORD,nullptr,&v,&size)==ERROR_SUCCESS?v:fallback;
#else
    const auto& file=settingsPath();
    return file.empty()?fallback:GetPrivateProfileIntW(L"Preferences",key,fallback,file.c_str());
#endif
}
void store(Window& app,const wchar_t* key,DWORD val){
    if(!app.win)return;
#ifdef ICM_INSTALLED
    if(RegSetKeyValueW(HKEY_CURRENT_USER,ICM_PREFS,key,REG_DWORD,&val,sizeof(val))!=ERROR_SUCCESS)
        app.notice(L"当前设置已生效，但无法保存到此账户");
#else
    const auto& file=settingsPath();
    if(file.empty() || !WritePrivateProfileStringW(L"Preferences",key,to_wstring(val).c_str(),file.c_str()))
        app.notice(L"设置已生效，但无法写入同目录的 ICM.settings.ini");
#endif
}
bool signaled(HANDLE h) { return h && WaitForSingleObject(h,0)==WAIT_OBJECT_0; }
void releaseJob(Job& j){
    if(j.stop){ SetEvent(j.stop); CloseHandle(j.stop); }
    if(j.ready) CloseHandle(j.ready);
    if(j.process) CloseHandle(j.process);
    j={};
}
LRESULT CALLBACK proc(HWND win,UINT msg,WPARAM wp,LPARAM lp){
    auto self=reinterpret_cast<Window*>(GetWindowLongPtrW(win,GWLP_USERDATA));
    if(msg==WM_NCCREATE){
        self=static_cast<Window*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        self->win=win;
        SetWindowLongPtrW(win,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(self));
    }
    return self?self->onMessage(msg,wp,lp):DefWindowProcW(win,msg,wp,lp);
}
}

Window::~Window(){
    if(font) DeleteObject(font);
    if(editBrush) DeleteObject(editBrush);
    for(auto& task:tasks)releaseJob(task.job);
    if(pending) CloseHandle(pending);
    if(host) CloseHandle(host);
}
void Window::theme(){
    t=palette(accent,darkMode);
    if(!win)return;
    BOOL isDark=darkMode;
    COLORREF bar=rgb(t.bg);
    DwmSetWindowAttribute(win,DWMWA_USE_IMMERSIVE_DARK_MODE,&isDark,sizeof(isDark));
    DwmSetWindowAttribute(win,DWMWA_CAPTION_COLOR,&bar,sizeof(bar));
    if(editBrush) DeleteObject(editBrush);
    editBrush=CreateSolidBrush(rgb(t.field));
    invalidate();
}
void Window::invalidate(){
    if(win && !hidden)InvalidateRect(win,nullptr,FALSE);
}
void Window::notice(wstring text){
    if(hidden)return;
    toast=std::move(text);
    SetTimer(win,dismiss,3800,nullptr);
    invalidate();
}
// Opt-in, local diagnostics. Never concatenate arbitrary OS error messages,
// connection fields, paths or the current query into a feedback report.
wstring Window::report() const {
    return wstring(L"ICM ")+version+L" Beta · Windows x64 · "+edition+
        L"\r\n界面缩放 "+to_wstring(int(std::round(scale*100)))+L"% · "+
        (darkMode?L"深色":L"浅色")+L" · 刷新间隔 "+to_wstring(periods[period])+L" 秒"+
        L"\r\n本次窗口异常计数（读取 / 绘图 / 管理）  "+to_wstring(scanFailures)+L" / "+
        to_wstring(paintFailures)+L" / "+to_wstring(jobFailures)+
        L"\r\n\r\n复现步骤\r\n\r\n预期结果\r\n\r\n实际结果\r\n";
}
void Window::copy(const wstring& s){
    if(s.empty())return;
    const auto bytes=(s.size()+1)*sizeof(wchar_t);
    auto data=GlobalAlloc(GMEM_MOVEABLE,bytes);
    auto p=data?GlobalLock(data):nullptr;
    if(p){
        memcpy(p,s.c_str(),bytes);
        GlobalUnlock(data);
        if(OpenClipboard(win)){
            bool ok=EmptyClipboard() && SetClipboardData(CF_UNICODETEXT,data);
            CloseClipboard();
            if(ok){notice(L"已复制到剪贴板");return;}
        }
    }
    if(data)GlobalFree(data);
    notice(L"剪贴板暂时不可用");
}
void Window::resize(){
    RECT r{}; GetClientRect(win,&r);
    scale=GetDpiForWindow(win)/96.f;
    w=r.right/scale; h=r.bottom/scale;
    if(edit){
        auto fresh=CreateFontW(-int(std::round(15*scale)),0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,
            DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,
            DEFAULT_PITCH,L"Microsoft YaHei UI");
        SendMessageW(edit,WM_SETFONT,reinterpret_cast<WPARAM>(fresh),FALSE);
        if(font)DeleteObject(font);
        font=fresh;
    }
    invalidate();
}
void Window::syncEdit(){
    if(!edit)return;
    bool visible=(page==Connections||page==Processes) && !detail && !hidden && (editing||!query.empty());
    if(!visible){
        if(IsWindowVisible(edit)) ShowWindow(edit,SW_HIDE);
        return;
    }
    auto px=[&](float f){return int(std::round(f*scale));};
    SetWindowPos(edit,nullptr,px(editBox.left),px(editBox.top+2),px(width(editBox)),px(22),
                 SWP_NOZORDER|SWP_NOACTIVATE|SWP_SHOWWINDOW);
}
void Window::find(){
    if(detail || (page!=Connections && page!=Processes))return;
    editing=true; focus=Nil;
    syncEdit();SetFocus(edit);
    SendMessageW(edit,EM_SETSEL,0,-1);
    invalidate();
}
void Window::setPeriod(){
    KillTimer(win,tick);
    KillTimer(win,clockTick);
    if(hidden || detail)return;
    if(!frozen && (page==Connections || page==Processes))
        SetTimer(win,tick,periods[period]*1000,nullptr);
    if(page==Rules && !tasks.empty()) SetTimer(win,clockTick,1000,nullptr);
}
View Window::makeView(const std::vector<Connection>& data) const {
    return project(data,query,filter,sort,descending,pid,inspectPath,
                   page==Processes?ViewKind::Groups:ViewKind::Rows);
}
void Window::rebuild(){
    view=makeView(source);
    if(offset>=count())offset=count()?((count()-1)/capacity)*capacity:0;
    if(focus>=Row && focus-Row+offset>=count())focus=Nil;
    invalidate();
}
bool Window::canPatch() const {
    return (page==Connections || page==Processes) && !hidden && !detail && !pressed &&
           !focus && toast.empty() && error.empty() && g.canPatch() &&
           (!win || !GetUpdateRect(win,nullptr,FALSE));
}

void Window::setHover(int id){
    if(id==hover)return;
    const int before=hover;
    hover=id;
    if((id==Nil || id>=Row) && (before==Nil || before>=Row) && canPatch()){
        const int n=std::min(capacity,count()-offset);
        std::vector<int> changed;
        for(int row:{before-Row,id-Row}) if(row>=0 && row<n)changed.push_back(row);
        if(!changed.empty())patchTable(changed,false,false);
    }else invalidate();
}

void Window::updateSnapshot(std::vector<Connection> next,bool periodic){
    // A navigation/search/manual refresh always projects the current page.
    // Only a timer tick can reuse the existing view and existing hit regions.
    const bool patch=periodic && canPatch();
    if(periodic && next==source){
        if(patch)patchTable({},false,true);
        else invalidate();
        return;
    }
    if(!patch){
        source=std::move(next);
        rebuild();
        return;
    }
    auto fresh=makeView(next);
    const int total=static_cast<int>(page==Connections?fresh.rows.size():fresh.groups.size());
    const int n=std::min(capacity,count()-offset);
    const bool structureChanged=n!=std::min(capacity,total-offset) ||
        (offset+capacity<count())!=(offset+capacity<total);
    const bool cards=page==Connections && (view.established!=fresh.established ||
        view.udp!=fresh.udp || view.processes!=fresh.processes);
    std::vector<int> changed;
    if(!structureChanged){
        for(int i=0;i<n;++i){
            const auto pos=offset+i;
            if(page==Connections){
                if(source[view.rows[pos]]!=next[fresh.rows[pos]])changed.push_back(i);
            }else{
                const auto& a=view.groups[pos];
                const auto& b=fresh.groups[pos];
                if(a.tcp!=b.tcp || a.udp!=b.udp || a.established!=b.established ||
                   a.total!=b.total || source[a.first]!=next[b.first]) changed.push_back(i);
            }
        }
    }
    // Keep invisible rows and action identities current, even on a cache hit.
    source=std::move(next);
    view=std::move(fresh);
    if(structureChanged){
        if(offset>=total)offset=total?((total-1)/capacity)*capacity:0;
        invalidate();
    }else patchTable(changed,cards,true);
}

void Window::refresh(bool periodic){
    if(detail || hidden || page==Settings || loading)return;
    loading=true;
    bool normal=error.empty();
    std::vector<Connection> next;
    if(page==Rules) rules=listRules(error);
    else next=scanForDisplay(error);
    if(!error.empty())++scanFailures;
    SYSTEMTIME now{};GetLocalTime(&now);
    wchar_t buffer[32]{};
    swprintf_s(buffer,L"%02u:%02u:%02u",now.wHour,now.wMinute,now.wSecond);
    lastUpdate=buffer;
    if(page==Rules)invalidate();
    else updateSnapshot(std::move(next),periodic && normal && error.empty());
    loading=false;
}
void Window::show(){
    if(hidden){
        hidden=false;
        refresh();
        setPeriod();
    }
    ShowWindow(win,IsIconic(win)?SW_RESTORE:SW_SHOW);
    SetForegroundWindow(win);
}
void Window::hide(){
    if(hidden)return;
    hidden=true;
    ShowWindow(win,SW_HIDE);
    setPeriod();
    if(tasks.empty()&&!pending){DestroyWindow(win);return;}
    // An outstanding confirmation or 60 s filter keeps its controller alive.
    // No redraws or table polling while hidden. The wait set observes its exit.
    detail=false;
    source.clear();view={};rules.clear();g.release();
}
void Window::go(Page target,unsigned onlyPid){
    detail=false; focus=hover=Nil;
    page=target; pid=onlyPid;
    offset=0;query.clear();inspectPath.clear();
    filter=0;
    SetWindowTextW(edit,L"");
    SetFocus(win);
    error.clear();toast.clear();lastUpdate.clear();
    if(page==Rules || !frozen)refresh();
    else rebuild();
    setPeriod();invalidate();
}
void Window::closeDialog(){
    detail=false;
    hover=focus=Nil;
    setPeriod();
    invalidate();
}
void Window::activate(Op op){
    if(pending || std::any_of(tasks.begin(),tasks.end(),[](const Task& task){return !task.since;})){
        notice(L"请先处理上一次操作的确认窗口");return;
    }
    if(tasks.size()>=24 && op==Op::Pause){
        notice(L"请先解除部分临时阻断");return;
    }
    Job job;
    if(auto why=launchAction(win,op,chosen,selected.id,job);!why.empty()){
        notice(why);return;
    }
    if(op==Op::Pause) tasks.push_back({std::move(job),0});
    else pending=job.process;
    closeDialog();
    notice(L"请在确认窗口核对操作范围");
}
void Window::checkJobs(){
    bool changed=false;
    if(signaled(pending)){
        DWORD exitCode=1;
        GetExitCodeProcess(pending,&exitCode);
        CloseHandle(pending);pending=nullptr;
        if(exitCode!=0 && exitCode!=2)++jobFailures;
        notice(exitCode==0?L"操作已完成":exitCode==2?L"操作已取消":L"操作未完成");
        changed=true;
    }
    for(auto i=tasks.begin();i!=tasks.end();){
        if(signaled(i->job.process)){
            DWORD exitCode=1;GetExitCodeProcess(i->job.process,&exitCode);
            if(detail && (page!=Rules || selectedTask>=0) && chosen==i->job.connection)closeDialog();
            if(exitCode!=0 && exitCode!=2)++jobFailures;
            notice(i->since && exitCode!=0?L"临时阻断进程异常退出，请检查连接状态":
                   i->since?L"临时阻断已解除":exitCode==2?L"操作已取消":
                   exitCode==0?L"临时阻断已结束":L"未能阻断该连接");
            releaseJob(i->job); i=tasks.erase(i);
            changed=true;
        }else{
            if(!i->since && signaled(i->job.ready)){
                i->since=GetTickCount64();
                notice(L"已临时阻断 60 秒，可在拦截规则中提前恢复");
                changed=true;
            }
            ++i;
        }
    }
    if(hidden && tasks.empty() && !pending){DestroyWindow(win);return;}
    if(changed){if(!frozen || page==Rules)refresh();setPeriod();invalidate();}
}
void Window::choose(int id){
    focus=Nil;
    if(id>=Row){
        int pos=offset+id-Row;
        if(pos<0 || pos>=count())return;
        selectedTask=-1;
        if(page==Connections) chosen=source[view.rows[pos]];
        if(page==Processes) chosen=source[view.groups[pos].first];
        if(page==Rules){
            if(pos<int(tasks.size())){
                if(!tasks[pos].since){notice(L"请先在管理员窗口确认操作");return;}
                selectedTask=pos;chosen=tasks[pos].job.connection;
            }else selected=rules[pos-tasks.size()];
        }
        detail=true;toast.clear();setPeriod();invalidate();return;
    }
    if(id>=Nav&&id<Nav+4){go(Page(id-Nav));return;}
    if(id>=Filter&&id<Filter+5){filter=id-Filter;offset=0;rebuild();return;}
    if(id>=Sort&&id<Sort+6){
        if(sort!=id-Sort){sort=id-Sort;descending=false;}
        else if(!descending)descending=true;
        else{sort=-1;descending=false;}
        offset=0;rebuild();return;
    }
    if(id>=Swatch&&id<Swatch+int(accents.size())){
        accent=id-Swatch;
        store(*this,L"Accent",DWORD(accent));theme();return;
    }
    if(id>=Interval&&id<Interval+4){
        period=id-Interval;
        store(*this,L"Period",period);setPeriod();invalidate();return;
    }
    switch(id){
    case Quit:
        if(auto tray=FindWindowW(trayClass,nullptr))PostMessageW(tray,WM_CLOSE,0,0);
        DestroyWindow(win);return;
    case ToTray:hide();return;
    case ThemeLight:case ThemeDark:darkMode=id==ThemeDark;store(*this,L"Dark",darkMode);theme();break;
    case Toggle:frozen=!frozen;if(!frozen)refresh();setPeriod();break;
    case Refresh:refresh();break;
    case Search:find();return;
    case Clear:SetWindowTextW(edit,L"");break;
    case ResetPid:pid=0;offset=0;rebuild();break;
    case Prev:offset=std::max(0,offset-capacity);break;
    case Next:if(offset+capacity<count())offset+=capacity;break;
    case About:
        if(page==Settings){detail=true;toast.clear();hover=Nil;}
        break;
    case CopyReport:if(detail && page==Settings)copy(report());break;
    case DetailClose:closeDialog();break;
    case ClipAddress:copy(page==Rules && selectedTask<0?selected.address:remoteText(chosen));break;
    case ClipPath:copy(page==Rules && selectedTask<0?selected.path:chosen.path());break;
    case Terminate:activate(Op::Terminate);break;
    case Pause:activate(Op::Pause);break;
    case Target:activate(Op::BlockTarget);break;
    case Program:activate(Op::BlockProgram);break;
    case Ip:activate(Op::BlockIp);break;
    case ShowPid:go(Connections,chosen.pid);break;
    case DeleteRule:activate(Op::Remove);break;
    case Resume:
        if(int idx=temporary(chosen);idx>=0)SetEvent(tasks[idx].job.stop);
        closeDialog();break;
    case CloseToast:toast.clear();break;
    case FetchRules:
        if(pending)notice(L"请先关闭已打开的管理员窗口");
        else if(auto why=openRuleViewer(win,pending);!why.empty())notice(why);
        break;
    }
    invalidate();
}

void Window::key(int vk){
    if(vk==VK_ESCAPE){
        if(detail)closeDialog();
        else if(!query.empty())choose(Clear);
        else{focus=Nil;SetFocus(win);invalidate();}
    }else if(vk==VK_TAB){
        std::vector<int> ids;
        for(const auto& item:hits)if(item.id && width(item.region)<w)ids.push_back(item.id);
        if(ids.empty())return;
        auto it=std::find(ids.begin(),ids.end(),focus);
        if(GetKeyState(VK_SHIFT)&0x8000)focus=it==ids.begin()?ids.back():*(it-1);
        else focus=it==ids.end()||it+1==ids.end()?ids.front():*(it+1);
        SetFocus(win);invalidate();
    }else if((vk==VK_RETURN||vk==VK_SPACE)&&focus)choose(focus);
    else if(!detail){
        if(vk==VK_F5)refresh();
        if(vk==VK_NEXT)choose(Next);
        if(vk==VK_PRIOR)choose(Prev);
        if(vk=='F' && GetKeyState(VK_CONTROL)<0)find();
        if(vk==VK_DOWN || vk==VK_UP){
            if(!count())return;
            if(offset>=count())offset=((count()-1)/capacity)*capacity;
            int row=focus>=Row?focus-Row+(vk==VK_DOWN?1:-1):0;
            if(row<0 && offset){offset=std::max(0,offset-capacity);row=capacity-1;}
            else if(row>=capacity && offset+capacity<count()){offset+=capacity;row=0;}
            focus=Row+std::clamp(row,0,std::min(capacity,count()-offset)-1);
            invalidate();
        }
    }
}

LRESULT Window::onMessage(UINT msg,WPARAM wp,LPARAM lp){
    switch(msg){
    case WM_CREATE:{
        darkMode=setting(L"Dark",0)!=0;
        const DWORD saved=setting(L"Accent",0);
        accent=saved<accents.size()?int(saved):0;
        period=int(std::min(setting(L"Period",1),3ul));
        theme();
        edit=CreateWindowExW(0,L"EDIT",L"",WS_CHILD|ES_AUTOHSCROLL,0,0,0,0,win,
                             nullptr,GetModuleHandleW(nullptr),nullptr);
        SendMessageW(edit,EM_SETLIMITTEXT,30000,0);
        if(!inspectPath.empty())SetWindowTextW(edit,inspectPath.c_str());
        resize();refresh();setPeriod();return 0;
    }
    case WM_CTLCOLOREDIT:{
        auto dc=reinterpret_cast<HDC>(wp);
        SetTextColor(dc,rgb(t.text));SetBkColor(dc,rgb(t.field));
        return reinterpret_cast<LRESULT>(editBrush);
    }
    case WM_COMMAND:
        if(edit && reinterpret_cast<HWND>(lp)==edit){
            if(HIWORD(wp)==EN_CHANGE){
                wstring value(size_t(GetWindowTextLengthW(edit))+1,L'\0');
                auto n=GetWindowTextW(edit,value.data(),static_cast<int>(value.size()));
                value.resize(n);
                if(value!=inspectPath)inspectPath.clear();
                query=value;offset=0;rebuild();
            }else if(HIWORD(wp)==EN_SETFOCUS || HIWORD(wp)==EN_KILLFOCUS){
                editing=HIWORD(wp)==EN_SETFOCUS;
                invalidate();
            }
        }
        return 0;
    case WM_GETMINMAXINFO:{
        float s=GetDpiForWindow(win)/96.f;
        auto info=reinterpret_cast<MINMAXINFO*>(lp);
        info->ptMinTrackSize={LONG(885*s),LONG(565*s)};
        return 0;
    }
    case WM_DPICHANGED:{
        auto r=reinterpret_cast<RECT*>(lp);
        SetWindowPos(win,nullptr,r->left,r->top,r->right-r->left,r->bottom-r->top,SWP_NOZORDER|SWP_NOACTIVATE);
        resize();return 0;
    }
    case WM_SIZE:
        if(wp==SIZE_MINIMIZED)hide();
        else resize();
        return 0;
    case WM_ERASEBKGND:return 1;
    case WM_PAINT:{
        PAINTSTRUCT ps{};
        BeginPaint(win,&ps);
        bool ok=hidden;
        if(!hidden && g.attach(win,scale*96)){
            render();ok=g.end();
        }
        EndPaint(win,&ps);
        if(!hidden && ok)syncEdit();
        // Transient render-target loss should not turn into a busy paint loop.
        if(!ok && !hidden){++paintFailures;SetTimer(win,4,500,nullptr);}
        return 0;
    }
    case WM_TIMER:
        if(wp==tick && !pressed && !frozen && !detail && !hidden && (page==Connections || page==Processes))refresh(true);
        if(wp==dismiss){toast.clear();KillTimer(win,dismiss);invalidate();}
        if(wp==clockTick)invalidate();
        if(wp==4){KillTimer(win,4);invalidate();}
        return 0;
    case WM_MOUSEMOVE:{
        TRACKMOUSEEVENT track{sizeof(track),TME_LEAVE,win,0};
        TrackMouseEvent(&track);
        auto id=hit(GET_X_LPARAM(lp)/scale,GET_Y_LPARAM(lp)/scale);
        setHover(id);
        return 0;
    }
    case WM_MOUSELEAVE:setHover(Nil);return 0;
    case WM_SETCURSOR:
        if(LOWORD(lp)==HTCLIENT){
            SetCursor(LoadCursorW(nullptr,hover==Search?IDC_IBEAM:hover?IDC_HAND:IDC_ARROW));
            return TRUE;
        }
        break;
    case WM_LBUTTONDOWN:case WM_RBUTTONDOWN:{
        int id=hit(GET_X_LPARAM(lp)/scale,GET_Y_LPARAM(lp)/scale);
        if(msg==WM_RBUTTONDOWN && id<Row)return 0;
        SetFocus(win);
        pressed=id;focus=Nil;
        if(pressed)SetCapture(win);
        invalidate();return 0;
    }
    case WM_CAPTURECHANGED:pressed=Nil;invalidate();return 0;
    case WM_LBUTTONUP:case WM_RBUTTONUP:{
        int id=pressed;pressed=Nil;
        if(GetCapture()==win)ReleaseCapture();
        if(id && id==hit(GET_X_LPARAM(lp)/scale,GET_Y_LPARAM(lp)/scale))choose(id);
        else invalidate();
        return 0;
    }
    case WM_MOUSEWHEEL:
        if(!detail && page!=Settings){
            wheel+=GET_WHEEL_DELTA_WPARAM(wp);
            if(std::abs(wheel)>=WHEEL_DELTA){
                offset=std::clamp(offset-3*(wheel/WHEEL_DELTA),0,std::max(0,count()-capacity));
                wheel%=WHEEL_DELTA;focus=Nil;invalidate();
            }
        }
        return 0;
    case WM_KEYDOWN:key(int(wp));return 0;
    case WM_SYSCOMMAND:if((wp&0xFFF0)==SC_MINIMIZE){hide();return 0;}break;
    case WM_CLOSE:hide();return 0;
    case WM_COPYDATA:{
        auto tray=FindWindowW(trayClass,nullptr);
        DWORD owner{};
        wstring path;
        if(!tray || !GetWindowThreadProcessId(tray,&owner) || owner!=GetProcessId(host) ||
           !receiveInspect(wp,lp,path,tray))return FALSE;
        show();
        go(Connections);
        inspectPath=std::move(path);
        SetWindowTextW(edit,inspectPath.c_str());
        if(frozen)refresh();
        invalidate();
        return TRUE;
    }
    case WM_APP+10:show();return 0;
    case WM_APP+11:DestroyWindow(win);return 0;
    case WM_DESTROY:PostQuitMessage(0);return 0;
    }
    return DefWindowProcW(win,msg,wp,lp);
}

int runWindow(DWORD hostPid,const wstring& inspect){
    Window app;
    app.inspectPath=inspect;
    app.host=OpenProcess(SYNCHRONIZE|PROCESS_QUERY_LIMITED_INFORMATION,FALSE,hostPid);
    if(!app.host)return 1;
    WNDCLASSW wc{};
    wc.hInstance=GetModuleHandleW(nullptr);
    wc.lpszClassName=appClass;
    wc.lpfnWndProc=proc;
    wc.hIcon=LoadIconW(wc.hInstance,MAKEINTRESOURCEW(101));
    wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);
    if(!RegisterClassW(&wc))return 1;
    RECT area{}; SystemParametersInfoW(SPI_GETWORKAREA,0,&area,0);
    const float dpi=GetDpiForSystem()/96.f;
    LONG aw=area.right-area.left,ah=area.bottom-area.top;
    LONG ww=std::min(aw,LONG(1210*dpi)),wh=std::min(ah,LONG(819*dpi));
    auto win=CreateWindowExW(0,appClass,L"ICM  ·  网络连接管理器",
        WS_OVERLAPPEDWINDOW|WS_CLIPCHILDREN,area.left+(aw-ww)/2,area.top+(ah-wh)/2,ww,wh,
        nullptr,nullptr,wc.hInstance,&app);
    if(!win)return 1;
    app.show();
    // Process and event notifications share the message pump. Hidden windows
    // awaiting a temporary rule have no refresh timer and no busy loop.
    MSG msg{};
    for(;;){
        while(PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)){
            if(msg.message==WM_QUIT)return int(msg.wParam);
            if(msg.hwnd==app.edit && msg.message==WM_KEYDOWN){
                auto key=int(msg.wParam);
                if(key==VK_RETURN || key==VK_ESCAPE || key==VK_F5 || key==VK_TAB ||
                   (key=='F' && GetKeyState(VK_CONTROL)<0)){
                    if(key==VK_RETURN)SetFocus(win);
                    else app.key(key);
                    continue;
                }
            }
            TranslateMessage(&msg);DispatchMessageW(&msg);
        }
        HANDLE handles[MAXIMUM_WAIT_OBJECTS]{app.host};
        DWORD n=1;
        if(app.pending)handles[n++]=app.pending;
        for(auto& task:app.tasks){
            handles[n++]=task.job.process;
            if(!task.since)handles[n++]=task.job.ready;
        }
        DWORD status=MsgWaitForMultipleObjectsEx(n,handles,INFINITE,QS_ALLINPUT,MWMO_INPUTAVAILABLE);
        if(status==WAIT_FAILED || status==WAIT_OBJECT_0){DestroyWindow(win);return 0;}
        if(status<WAIT_OBJECT_0+n)app.checkJobs();
    }
}
} // namespace icm
