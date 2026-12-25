#include "ui.h"
#include "ruleviewer.h"
#include <windowsx.h>
#include <dwmapi.h>
#include <algorithm>
#include <cmath>

namespace icm {
namespace {
constexpr UINT_PTR tick=1,clockTick=3,retryPaint=4;
constexpr auto timerFailure=L"无法启动自动刷新，已暂停。点击继续刷新可重试。";
constexpr auto resumeFailure=L"未能发送恢复请求，请重试。";
// A display's usable space can be smaller than the normal minimum window
// at the requested DPI. Until there is room again, fit the entire layout,
// edit control and pointer coordinates using the same effective scale.
float contentScale(UINT dpi, const RECT& client) {
    const float normal=dpi?dpi/96.f:1.f;
    if(client.right<=0 || client.bottom<=0)return normal;
    return std::min({normal,client.right/864.f,client.bottom/520.f});
}
bool monitorWork(HMONITOR monitor, RECT& work) {
    MONITORINFO info{sizeof(info)};
    if(!monitor || !GetMonitorInfoW(monitor,&info))return false;
    work=info.rcWork;
    return work.right>work.left && work.bottom>work.top;
}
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
    // Replacing a timer cannot recall a WM_TIMER already in the queue.
    // A held click or keyboard focus also belongs to the old notice.
    if(noticeTimer)KillTimer(win,noticeTimer);
    if(++noticeTimer<=retryPaint)noticeTimer=retryPaint+1;
    if(pressed==CloseToast)cancelPress();
    if(focus==CloseToast)focus=Nil;
    // Keep the old overlay blocking the controls underneath until repaint.
    if(!hits.empty() && hits.back().id==CloseToast)hits.back().id=Nil;
    toast=std::move(text);
    constexpr UINT duration=3800;
    noticeDeadline=SetTimer(win,noticeTimer,duration,nullptr) ? 0 : GetTickCount64()+duration;
    invalidate();
}
// Use the existing event wait only if Windows could not allocate a timer.
// Leaving the notice up forever would also disable incremental repainting.
DWORD Window::noticeWait(ULONGLONG now){
    if(toast.empty())noticeDeadline=0;
    if(!noticeDeadline)return INFINITE;
    if(now<noticeDeadline)return static_cast<DWORD>(noticeDeadline-now);
    noticeDeadline=0;
    toast.clear();
    invalidate();
    return INFINITE;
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
    resetInput();
    RECT r{}; GetClientRect(win,&r);
    scale=contentScale(GetDpiForWindow(win),r);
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
    if(!frozen && (page==Connections || page==Processes)){
        if(!SetTimer(win,tick,periods[period]*1000,nullptr)){
            frozen=true;
            notice(timerFailure);
        }else if(toast==timerFailure)toast.clear();
    }
    if(page==Rules && !tasks.empty()) SetTimer(win,clockTick,1000,nullptr);
}
View Window::makeView(const std::vector<Connection>& data) const {
    auto result=project(data,query,filter,sort,descending,processFilter.pid,inspectPath,
                        page==Processes?ViewKind::Groups:ViewKind::Rows);
    // PID is only a prefilter. Recheck the instance even if the original
    // snapshot lacked a creation time. Totals still describe the whole table.
    if(processFilter.pid)std::erase_if(result.rows,[&](size_t i){
        return !data[i].sameProcess(processFilter);
    });
    return result;
}
bool Window::hasControl(int id) const {
    return !hidden && id && std::any_of(hits.begin(),hits.end(),[=](const Hit& h){return h.id==id;});
}
void Window::cancelPress(){
    pressed=Nil;
    pressButton=0;
    if(win && GetCapture()==win)ReleaseCapture();
}
void Window::resetInput(){
    // Discard the old hit map immediately. Input may precede the next paint.
    hits.clear();
    focus=hover=Nil;
    cancelPress();
}
void Window::fitPage(){
    // Fill space freed by a taller window or a shrinking table. A deliberate
    // Page Down can still open a short final page at its normal boundary.
    const int first=std::min(offset,std::max(0,count()-capacity));
    if(first==offset)return;
    if(focus>=Row){
        const int position=offset+focus-Row;
        focus=position<count() && position-first<capacity?Row+position-first:Nil;
    }
    offset=first;
}
void Window::rebuild(){
    resetInput();
    wheel=0; // A partial high-resolution scroll belongs to the previous view.
    view=makeView(source);
    if(offset>=count())fitPage();
    invalidate();
}
bool Window::canPatch(bool periodic) const {
    // Timed updates restore the focused row inside the clipped band. Keep
    // the full redraw for mouse transitions involving keyboard focus.
    return (page==Connections || page==Processes) && !hidden && !detail && !pressed && !hits.empty() &&
           (!focus || periodic) && toast.empty() && error.empty() && g.canPatch() &&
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
    if(periodic && next==source){
        if(!canPatch(true))invalidate();
        // A PID chip replaces the timestamp, so even the footer is unchanged.
        else if(page!=Connections || !processFilter.pid)patchTable({},false,true);
        return;
    }
    const bool patch=periodic && canPatch(true);
    auto fresh=makeView(next);
    const int total=static_cast<int>(page==Connections?fresh.rows.size():fresh.groups.size());
    const int n=std::min(capacity,count()-offset);
    if(focus>=Row){
        const int pos=offset+focus-Row;
        // A keyboard selection belongs to an endpoint or process, not a slot.
        if(focus-Row>=n || pos>=total ||
           (page==Connections ? !source[view.rows[pos]].sameEndpoint(next[fresh.rows[pos]]) :
                                !source[view.groups[pos].first].sameProcess(next[fresh.groups[pos].first])))
            focus=Nil;
    }
    const bool reflow=total<count() && offset>std::max(0,total-capacity);
    const bool structureChanged=!patch || reflow || n!=std::min(capacity,total-offset) ||
        (offset+capacity<count())!=(offset+capacity<total);
    const bool footer=page!=Connections || !processFilter.pid || total!=count();
    const bool cards=page==Connections && h>=576 && (view.established!=fresh.established ||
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
        // Cancel held clicks and stale hit areas, retaining a verified focus.
        const int keep=focus;
        resetInput();
        focus=keep;
        if(reflow || offset>=total)fitPage();
        invalidate();
    }else if(footer || cards || !changed.empty())patchTable(changed,cards,footer);
}

void Window::refresh(bool periodic){
    if(detail || hidden || page==Settings)return;
    if(loading){
        // A rule enumeration may pump F5 or a click on Refresh after the
        // user switched to a frozen data page. Coalesce explicit reads.
        if(!periodic && frozen && page!=Rules)refreshFrozen=true;
        return;
    }
    loading=true;
    bool activate=false;
    refreshView(periodic);
    // A synchronous COM call can dispatch incoming tray messages. Drain the
    // latest requested path at a safe point, without nesting another scan.
    while(!hidden && !deferredInspect.empty()){
        wstring path;
        path.swap(deferredInspect);
        go(Connections,nullptr,std::move(path));
        if(hidden)break;
        refreshView(false);
        activate=true;
    }
    refreshFrozen=false;
    loading=false;
    if(activate && !hidden)show();
}
void Window::refreshView(bool periodic){
    bool normal=error.empty();
    std::vector<Connection> next;
    if(page==Rules){
        resetInput();
        const int previous=count();
        wstring readError;
        auto nextRules=listRules(readError);
        if(hidden || !deferredInspect.empty())return;
        // Enumeration can pump navigation messages. Keep a frozen snapshot,
        // including a valid empty one. A restored controller may have none.
        if(page==Rules){
            resetInput(); // A nested paint may have restored the old hit map.
            rules=std::move(nextRules);
            error=std::move(readError);
            // A nested paint may have fitted the page to temporary tasks
            // alone. Keep a valid index until the next paint measures the
            // actual capacity, including a resize during enumeration.
            if(savedRuleOffset){
                offset=std::min(savedRuleOffset,std::max(0,count()-1));
                fitRestoredRules=count()<countBeforeHide || capacity>savedRuleCapacity;
                savedRuleOffset=0;
            }else if(count()<previous)fitPage();
            rulesDirty=false;
        }else if(page==Settings || (!refreshFrozen && (detail || (frozen && !lastUpdate.empty()))))return;
    }
    if(page!=Rules)next=scanForDisplay(error);
    if(hidden || !deferredInspect.empty())return;
    if(!error.empty())++scanFailures;
    SYSTEMTIME now{};GetLocalTime(&now);
    wchar_t buffer[32]{};
    swprintf_s(buffer,L"%02u:%02u:%02u",now.wHour,now.wMinute,now.wSecond);
    lastUpdate=buffer;
    if(page==Rules)invalidate();
    else updateSnapshot(std::move(next),periodic && normal && error.empty());
}
void Window::show(wstring path){
    if(closing)return;
    if(!path.empty()){
        if(loading){
            // A new activation after hiding a live controller supersedes
            // that hide. Another hide before the read finishes cancels it.
            hidden=false;
            deferredInspect=std::move(path);
            return;
        }
        // Select the requested page before scanning, even when a running job
        // kept a different page alive in the background.
        hidden=false;
        go(Connections,nullptr,std::move(path));
    }else if(hidden){
        hidden=false;
        if(frozen && (page==Connections || page==Processes))rebuild();
        else refresh();
        if(page!=Rules && count()<countBeforeHide)fitPage();
        setPeriod();
        invalidate();
    }
    if(hidden)return;
    ShowWindow(win,IsIconic(win)?SW_RESTORE:SW_SHOW);
    SetForegroundWindow(win);
}
void Window::destroy(){
    if(closing)return;
    closing=hidden=true;
    deferredInspect.clear();
    DestroyWindow(win);
}
void Window::hide(){
    if(hidden)return;
    hidden=true;
    refreshFrozen=false;
    deferredInspect.clear();
    resetInput();
    wheel=0;
    ShowWindow(win,SW_HIDE);
    setPeriod();
    if(auto tray=FindWindowW(trayClass,nullptr))PostMessageW(tray,checkTrayIcon,0,0);
    if(tasks.empty() && !pending && !launching){destroy();return;}
    // An outstanding confirmation or 60 s filter keeps its controller alive.
    // No redraws or table polling while hidden. The wait set observes its exit.
    detail=false;
    selectedTask=-1;
    // Remember the visible list's size before releasing its rows. A restore
    // should fill a shrinking last page but leave a deliberate Page Down alone.
    if(!savedRuleOffset){
        countBeforeHide=count();
        if(page==Rules){
            savedRuleOffset=offset;
            savedRuleCapacity=capacity;
        }
    }
    // The user explicitly froze this snapshot. Its backing data must survive
    // even when a different page is visible while a job keeps us alive.
    if(!frozen || source.empty())std::vector<Connection>{}.swap(source);
    if(!frozen){snapshotError.clear();snapshotUpdate.clear();}
    std::vector<Rule>{}.swap(rules);
    view={};g.release();
    releaseDisplayCache();
}
void Window::go(Page target,const Connection* process,wstring path){
    resetInput();
    savedRuleOffset=0;
    fitRestoredRules=false;
    // Connections and Processes share one snapshot, including a pending F5.
    if(target==Rules || target==Settings || !path.empty())refreshFrozen=false;
    // Keep read status with the connection data while other pages are open.
    if(page==Connections || page==Processes){
        snapshotError=std::move(error);
        snapshotUpdate=std::move(lastUpdate);
    }
    detail=false; selectedTask=-1; rulesDirty=false; wheel=0;
    page=target; processFilter=process?*process:Connection{};
    offset=0;inspectPath=std::move(path);query=inspectPath;
    filter=0;
    SetWindowTextW(edit,query.c_str());
    SetFocus(win);
    error.clear();toast.clear();lastUpdate.clear();
    if((page==Connections || page==Processes) && inspectPath.empty() && (frozen || loading)){
        // During a rule read the user can interact with this page before
        // the next scan. Project the saved data with this page's filters.
        error=std::move(snapshotError);
        lastUpdate=std::move(snapshotUpdate);
        rebuild();
    }else refresh();
    setPeriod();invalidate();
}
void Window::closeDialog(){
    detail=false;
    selectedTask=-1;
    resetInput();
    if(page==Rules && rulesDirty)refresh();
    setPeriod();
    invalidate();
}
bool Window::awaitingConfirmation() const {
    return launching || pending ||
        std::any_of(tasks.begin(),tasks.end(),[](const Task& task){return !task.since;});
}
bool Window::finishLaunch(const wstring& why){
    launching=false;
    if(why.empty())return true;
    if(hidden && tasks.empty() && !pending)destroy();
    else notice(why);
    return false;
}
void Window::activate(Op op){
    // Validate the active dialog again, independently of the last drawn frame.
    if(!detail || hidden)return;
    if(op==Op::Remove){
        if(page!=Rules || selectedTask>=0 || selected.id.empty() || selected.customScope)return;
    }else if(page==Processes){
        if(op!=Op::BlockProgram)return;
    }else if(page!=Connections || temporary(chosen)>=0)return;
    if(awaitingConfirmation()){
        notice(L"请先处理上一次操作的确认窗口");return;
    }
    if(tasks.size()>=24 && op==Op::Pause){
        notice(L"请先解除部分临时阻断");return;
    }
    // ShellExecuteEx can dispatch more input before it returns a handle.
    // Reserve the slot now and never dismiss a newly opened detail dialog.
    const auto submitted=dialogSerial;
    Job job;
    launching=true;
    if(!finishLaunch(launchAction(win,op,chosen,selected.id,job)))return;
    if(closing){releaseJob(job);return;}
    if(op==Op::Pause){
        tasks.push_back({std::move(job),0});
        if(page==Rules && !detail){resetInput();setPeriod();}
    }else pending=job.process;
    notice(L"请在确认窗口核对操作范围");
    if(detail && dialogSerial==submitted)closeDialog();
}
void Window::checkJobs(){
    bool changed=false,closeSelected=false;
    const auto previousTasks=tasks.size();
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
            if(detail && page==Connections && i->since && chosen.sameEndpoint(i->job.connection))
                closeSelected=true;
            if(detail && page==Rules && selectedTask>=0){
                const int pos=static_cast<int>(i-tasks.begin());
                if(selectedTask==pos)closeSelected=true;
                else if(selectedTask>pos)--selectedTask;
            }
            if(exitCode!=0 && exitCode!=2)++jobFailures;
            notice(i->since && exitCode!=0?L"临时阻断进程异常退出，请检查连接状态":
                   i->since?L"临时阻断已解除":exitCode==2?L"操作已取消":
                   exitCode==0?L"临时阻断已结束":L"未能阻断该连接");
            releaseJob(i->job); i=tasks.erase(i);
            changed=true;
        }else{
            if(!i->since && signaled(i->job.ready)){
                i->since=GetTickCount64();
                if(detail && page==Connections && chosen.sameEndpoint(i->job.connection))
                    resetInput();
                notice(L"已临时阻断 60 秒，可在拦截规则中提前恢复");
                changed=true;
            }
            ++i;
        }
    }
    if(hidden && tasks.empty() && !pending && !launching){destroy();return;}
    if(!changed || hidden)return;
    if(page==Rules && tasks.size()<previousTasks)fitPage();
    if(page==Rules && detail)rulesDirty=true;
    if(closeSelected)closeDialog();
    if(!detail && (page==Rules ? !closeSelected : !frozen))refresh();
    setPeriod();
    invalidate();
}
void Window::choose(int id){
    if(hidden)return;
    if(id>=DetailClose && id<=Resume && (!detail || !hasControl(id)))return;
    focus=Nil;
    if(id>=Row){
        if(detail || id-Row>=capacity)return;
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
        resetInput();
        wheel=0;
        ++dialogSerial;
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
        destroy();return;
    case ToTray:hide();return;
    case ThemeLight:case ThemeDark:darkMode=id==ThemeDark;store(*this,L"Dark",darkMode);theme();break;
    case Toggle:frozen=!frozen;if(!frozen)refresh();setPeriod();break;
    case Refresh:refresh();break;
    case Search:find();return;
    case Clear:SetWindowTextW(edit,L"");break;
    case ResetPid:processFilter={};offset=0;rebuild();break;
    case Prev:resetInput();wheel=0;offset=std::max(0,offset-capacity);break;
    case Next:resetInput();wheel=0;if(offset+capacity<count())offset+=capacity;break;
    case About:
        if(page==Settings){resetInput();++dialogSerial;detail=true;toast.clear();}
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
    case ShowPid:if(page==Processes)go(Connections,&chosen);break;
    case DeleteRule:activate(Op::Remove);break;
    case Resume:
        if(int idx=temporary(chosen);idx>=0 &&
           (page==Connections || (page==Rules && selectedTask==idx))){
            if(!SetEvent(tasks[idx].job.stop)){
                ++jobFailures;
                notice(resumeFailure);
                return;
            }
            if(toast==resumeFailure)toast.clear();
        }
        closeDialog();break;
    case CloseToast:toast.clear();break;
    case FetchRules:
        if(awaitingConfirmation())notice(L"请先关闭已打开的管理员窗口");
        else{
            launching=true;
            finishLaunch(openRuleViewer(win,pending));
        }
        break;
    }
    invalidate();
}

void Window::key(int vk){
    if(hidden)return;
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
    }else if((vk==VK_RETURN||vk==VK_SPACE)&&hasControl(focus))choose(focus);
    else if(!detail){
        if(vk==VK_F5)refresh();
        if(vk==VK_NEXT)choose(Next);
        if(vk==VK_PRIOR)choose(Prev);
        if(vk=='F' && GetKeyState(VK_CONTROL)<0)find();
        if(vk==VK_DOWN || vk==VK_UP){
            if(!count())return;
            if(offset>=count())offset=((count()-1)/capacity)*capacity;
            int pos=offset;
            if(focus>=Row)pos=std::clamp(offset+focus-Row+(vk==VK_DOWN?1:-1),0,count()-1);
            if(pos<offset || pos>=offset+capacity){
                resetInput();
                wheel=0;
                offset=pos<offset?std::max(0,offset-capacity):pos;
            }
            focus=Row+pos-offset;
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
        if(!inspectPath.empty()){query=inspectPath;SetWindowTextW(edit,query.c_str());}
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
                if(value==query)return 0; // Programmatic navigation refreshes once below.
                if(value!=inspectPath)inspectPath.clear();
                query=value;offset=0;rebuild();
            }else if(HIWORD(wp)==EN_SETFOCUS || HIWORD(wp)==EN_KILLFOCUS){
                editing=HIWORD(wp)==EN_SETFOCUS;
                if(editing)focus=Nil;
                invalidate();
            }
        }
        return 0;
    case WM_GETMINMAXINFO:{
        float s=GetDpiForWindow(win)/96.f;
        auto info=reinterpret_cast<MINMAXINFO*>(lp);
        info->ptMinTrackSize={LONG(885*s),LONG(565*s)};
        RECT work{};
        if(monitorWork(MonitorFromWindow(win,MONITOR_DEFAULTTONEAREST),work)){
            auto& size=info->ptMinTrackSize;
            size.x=std::min(size.x,work.right-work.left);
            size.y=std::min(size.y,work.bottom-work.top);
        }
        return 0;
    }
    case WM_DPICHANGED:{
        RECT r=*reinterpret_cast<const RECT*>(lp),work{};
        if(!IsZoomed(win) && monitorWork(MonitorFromRect(&r,MONITOR_DEFAULTTONEAREST),work)){
            if(r.right-r.left>work.right-work.left){r.left=work.left;r.right=work.right;}
            if(r.bottom-r.top>work.bottom-work.top){r.top=work.top;r.bottom=work.bottom;}
        }
        SetWindowPos(win,nullptr,r.left,r.top,r.right-r.left,r.bottom-r.top,SWP_NOZORDER|SWP_NOACTIVATE);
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
            ok=render() && g.end();
        }
        EndPaint(win,&ps);
        if(!hidden && ok)syncEdit();
        if(!ok && !hidden){
            // Never dispatch input against controls from an unpresented
            // frame. Retry later to avoid a loop on persistent target loss.
            ++paintFailures;
            resetInput();
            SetTimer(win,retryPaint,500,nullptr);
        }
        return 0;
    }
    case WM_TIMER:
        if(wp==tick && !pressed && !frozen && !detail && !hidden && (page==Connections || page==Processes))refresh(true);
        if(wp && wp==noticeTimer){toast.clear();KillTimer(win,noticeTimer);invalidate();}
        if(wp==clockTick)invalidate();
        if(wp==retryPaint){KillTimer(win,retryPaint);invalidate();}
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
        const UINT button=msg==WM_LBUTTONDOWN?MK_LBUTTON:MK_RBUTTON;
        if(pressed || (wp & (button==MK_LBUTTON?MK_RBUTTON:MK_LBUTTON))){
            cancelPress();invalidate();return 0;
        }
        int id=hit(GET_X_LPARAM(lp)/scale,GET_Y_LPARAM(lp)/scale);
        if(msg==WM_RBUTTONDOWN && id<Row)return 0;
        SetFocus(win);
        pressed=id;focus=Nil;
        if(pressed){pressButton=button;SetCapture(win);}
        invalidate();return 0;
    }
    case WM_CAPTURECHANGED:pressed=Nil;pressButton=0;invalidate();return 0;
    case WM_LBUTTONUP:case WM_RBUTTONUP:{
        const UINT button=msg==WM_LBUTTONUP?MK_LBUTTON:MK_RBUTTON;
        const int id=pressButton==button && !(wp & (MK_LBUTTON|MK_RBUTTON)) &&
                     (!win || GetCapture()==win)?pressed:Nil;
        cancelPress();
        if(id && id==hit(GET_X_LPARAM(lp)/scale,GET_Y_LPARAM(lp)/scale))choose(id);
        else invalidate();
        return 0;
    }
    case WM_MOUSEWHEEL:
        if(!hidden && !detail && page!=Settings){
            wheel+=GET_WHEEL_DELTA_WPARAM(wp);
            if(std::abs(wheel)>=WHEEL_DELTA){
                // A short last page may start beyond the last full viewport.
                // Scrolling down there must never move backwards.
                const int delta=3*(wheel/WHEEL_DELTA);
                resetInput();
                offset=delta>0?std::max(0,offset-delta):
                       std::min(offset-delta,std::max(offset,count()-capacity));
                wheel%=WHEEL_DELTA;invalidate();
            }
        }
        return 0;
    case WM_KEYDOWN:key(int(wp));return 0;
    case WM_SYSCOMMAND:if((wp&0xFFF0)==SC_MINIMIZE){hide();return 0;}break;
    case WM_CLOSE:hide();return 0;
    case WM_COPYDATA:{
        if(closing)return FALSE;
        auto tray=FindWindowW(trayClass,nullptr);
        DWORD owner{};
        wstring path;
        if(!tray || !GetWindowThreadProcessId(tray,&owner) || owner!=GetProcessId(host) ||
           !receiveInspect(wp,lp,path,tray))return FALSE;
        // The path was validated and copied. Do not keep the tray waiting for
        // table acquisition and projection.
        ReplyMessage(TRUE);
        if(!path.empty())show(std::move(path)); // An acknowledged retry has no new work.
        return TRUE;
    }
    case WM_APP+10:{
        if(closing)return openUnavailable;
        ReplyMessage(TRUE);
        // A late reply can miss the tray's synchronous timeout. Acknowledge
        // even a duplicate to the owning host, without opening twice.
        if(wp && lp){
            auto tray=reinterpret_cast<HWND>(lp);
            DWORD owner{};
            if(GetWindowThreadProcessId(tray,&owner) && owner==GetProcessId(host))
                PostMessageW(tray,openAccepted,wp,GetCurrentProcessId());
        }
        if(acceptWindowOpen(wp,lastOpenRequest)) show();
        return TRUE;
    }
    case WM_APP+11:destroy();return 0;
    case WM_DESTROY:closing=hidden=true;deferredInspect.clear();PostQuitMessage(0);return 0;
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
        const DWORD wait=app.noticeDeadline?app.noticeWait(GetTickCount64()):INFINITE;
        DWORD status=MsgWaitForMultipleObjectsEx(n,handles,wait,QS_ALLINPUT,MWMO_INPUTAVAILABLE);
        if(status==WAIT_FAILED || status==WAIT_OBJECT_0){app.destroy();return 0;}
        if(status<WAIT_OBJECT_0+n)app.checkJobs();
    }
}
} // namespace icm
