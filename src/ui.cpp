#include "ui.h"
#include "ruleviewer.h"
#include <windowsx.h>
#include <dwmapi.h>
#include <algorithm>
#include <cmath>
#include <new>

namespace icm {
namespace {
constexpr UINT_PTR tick=1,retryPaint=4;
constexpr auto timerFailure=L"无法启动自动刷新，已暂停。点击继续刷新可重试。";
constexpr auto resumeFailure=L"未能发送恢复请求，请重试。";
// The validated launcher input can be an 8.3 alias. Expand it only for
// viewing, after IPC acknowledgement. Never change a management target.
wstring inspectionFilter(wstring path){
    if(path.empty())return path;
    const DWORD size=GetLongPathNameW(path.c_str(),nullptr,0);
    if(!size || size>30001)return path;
    wstring expanded(size,L'\0');
    const DWORD length=GetLongPathNameW(path.c_str(),expanded.data(),size);
    if(!length || length>=size)return path;
    expanded.resize(length);
    return expanded;
}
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
        wchar_t local[MAX_PATH];
        auto n=GetModuleFileNameW(nullptr,local,MAX_PATH);
        wstring file;
        if(n>=MAX_PATH){
            file.resize(32768);
            n=GetModuleFileNameW(nullptr,file.data(),static_cast<DWORD>(file.size()));
            if(!n || n>=file.size())return wstring{};
            file.resize(n);
        }else file.assign(local,n);
        auto pos=file.find_last_of(L'\\');
        if(pos==file.npos)return wstring{};
        file.replace(pos+1,file.npos,L"ICM.settings.ini");
        return file;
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
void store(Window& app,const wchar_t* key,DWORD val) try{
    if(!app.win)return;
#ifdef ICM_INSTALLED
    if(RegSetKeyValueW(HKEY_CURRENT_USER,ICM_PREFS,key,REG_DWORD,&val,sizeof(val))!=ERROR_SUCCESS)
        app.notice(L"当前设置已生效，但无法保存到此账户");
#else
    const auto& file=settingsPath();
    if(file.empty() || !WritePrivateProfileStringW(L"Preferences",key,to_wstring(val).c_str(),file.c_str()))
        app.notice(L"设置已生效，但无法写入同目录的 ICM.settings.ini");
#endif
}catch(const std::bad_alloc&){
    app.notice(L"内存不足，设置已生效但未保存",NoticeLevel::Failed);
}
bool fieldText(HWND edit,wstring& value){
    SetLastError(ERROR_SUCCESS);
    const int length=GetWindowTextLengthW(edit);
    if(length<0 || (!length && GetLastError()!=ERROR_SUCCESS))return false;
    // Leave room for one extra character so growth (even from zero)
    // cannot be mistaken for a successful, truncated read.
    value.resize(size_t(length)+2);
    SetLastError(ERROR_SUCCESS);
    const int n=GetWindowTextW(edit,value.data(),static_cast<int>(value.size()));
    if(n!=length || (!n && GetLastError()!=ERROR_SUCCESS))return false;
    value.resize(n);
    return true;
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
void Window::notice(std::wstring_view text,NoticeLevel level){
    if(hidden)return;
    // Replacing a timer cannot recall a WM_TIMER already in the queue.
    // A held click or keyboard focus also belongs to the old notice.
    if(noticeTimer)KillTimer(win,noticeTimer);
    if(++noticeTimer<=retryPaint)noticeTimer=retryPaint+1;
    if(pressed==CloseToast)cancelPress();
    if(focus==CloseToast)focus=Nil;
    // Keep the old overlay blocking the controls underneath until repaint.
    if(!hits.empty() && hits.back().id==CloseToast)hits.back().id=Nil;
    noticeLevel=level;
    try{toast.assign(text);}
    catch(const std::bad_alloc&){toast=L"内存不足";}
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
// Only a visible countdown schedules a wakeup. Use the message wait so a
// failed Windows timer allocation cannot leave a stale seconds badge.
DWORD Window::countdownWait(ULONGLONG now){
    if(!nextCountdown || hidden || detail || page!=Rules)return INFINITE;
    if(now && now<nextCountdown)return static_cast<DWORD>(nextCountdown-now);
    nextCountdown=0;
    invalidate();
    return INFINITE;
}
DWORD Window::paintWait(ULONGLONG now){
    if(hidden)paintDeadline=0;
    if(!paintDeadline)return INFINITE;
    if(now<paintDeadline)return static_cast<DWORD>(paintDeadline-now);
    paintDeadline=0;
    invalidate();
    return INFINITE;
}
// Opt-in, local diagnostics. Never concatenate arbitrary OS error messages,
// connection fields, paths or the current query into a feedback report.
wstring Window::report() const {
    return wstring(L"ICM ")+version+L" · Windows x64 · "+edition+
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
    const int pixels=std::max(1,int(std::round(15*scale)));
    if(edit && (!font || fontHeight!=pixels)){
        auto fresh=CreateFontW(-pixels,0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,
            DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,
            DEFAULT_PITCH,L"Microsoft YaHei UI");
        if(fresh){
            SendMessageW(edit,WM_SETFONT,reinterpret_cast<WPARAM>(fresh),FALSE);
            if(font)DeleteObject(font);
            font=fresh;
            fontHeight=pixels;
        }
    }
    invalidate();
}
void Window::syncEdit(){
    if(!edit)return;
    bool visible=(page==Connections||page==Processes) && !detail && !hidden && (editing||!query.empty()||pendingEdit);
    if(!visible){
        if(IsWindowVisible(edit)) ShowWindow(edit,SW_HIDE);
        return;
    }
    auto px=[&](float f){return int(std::round(f*scale));};
    SetWindowPos(edit,nullptr,px(editBox.left),px(editBox.top+2),px(width(editBox)),px(22),
                 SWP_NOZORDER|SWP_NOACTIVATE|SWP_SHOWWINDOW);
}
// Never leave stale row actions available while the field is unreadable.
void Window::deferEdit(){
    pendingEdit=projectionFailed=true;
    view={};offset=wheel=0;
    resetInput();invalidate();
}
bool Window::writeEdit(const wstring& text){
    if(!edit)return true;
    // EN_CHANGE may have left uncommitted input in the native field. Never
    // overwrite it unless we have the actual text available for rollback.
    wstring unread;
    if(pendingEdit){
        bool saved=false;
        try{saved=fieldText(edit,unread);}
        catch(const std::bad_alloc&){}
        if(!saved){
            notice(L"暂时无法读取搜索文字，请重试",NoticeLevel::Failed);
            return false;
        }
    }
    // WM_SETTEXT can send EN_CHANGE synchronously, before go() commits
    // the new page. Verify the field first, then project exactly once.
    writingEdit=true;
    auto write=[&](const wstring& target){
        try{
            wstring actual;
            return SetWindowTextW(edit,target.c_str()) && fieldText(edit,actual) && actual==target;
        }catch(const std::bad_alloc&){return false;}
    };
    const bool ok=write(text);
    const bool restored=ok || write(pendingEdit?unread:query);
    writingEdit=false;
    if(!ok){
        if(!restored && (page==Connections || page==Processes))deferEdit();
        notice(L"搜索框更新失败，请重试",NoticeLevel::Failed);
    }
    return ok;
}
bool Window::readEdit(){
    try{
        wstring value;
        if(fieldText(edit,value)){
            if(value==query && !pendingEdit)return false;
            if(value!=inspectPath)inspectPath.clear();
            query=std::move(value);
            pendingEdit=false;
            offset=0;
            return true;
        }
    }catch(const std::bad_alloc&){
        // Treat a short read and a failed allocation alike.
    }
    deferEdit();
    return false;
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
    if(hidden || detail)return;
    if(!frozen && (page==Connections || page==Processes)){
        if(!SetTimer(win,tick,periods[period]*1000,nullptr)){
            frozen=true;
            if(toast.empty() || noticeLevel==NoticeLevel::Normal)notice(timerFailure);
        }else if(toast==timerFailure)toast.clear();
    }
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
    if(pendingEdit && !readEdit())return;
    resetInput();
    wheel=0; // A partial high-resolution scroll belongs to the previous view.
    try{
        view=makeView(source);
        projectionFailed=false;
    }catch(const std::bad_alloc&){
        // Never present indices for the previous page or filter. Keep the
        // snapshot available for a smaller projection or a manual retry.
        view={};offset=0;
        projectionFailed=true;
        ++scanFailures;
    }
    if(offset>=count())fitPage();
    invalidate();
}
bool Window::canPatch(bool periodic) const {
    // Timed updates restore the focused row inside the clipped band. Keep
    // the full redraw for mouse transitions involving keyboard focus.
    return (page==Connections || page==Processes) && !hidden && !detail && !pressed && !hits.empty() &&
           (!focus || periodic) && toast.empty() && error.empty() && !projectionFailed && g.canPatch() &&
           (!win || !GetUpdateRect(win,nullptr,FALSE));
}

void Window::setHover(int id){
    if(id==hover)return;
    const int before=hover;
    hover=id;
    if((id==Nil || id>=Row) && (before==Nil || before>=Row) && canPatch()){
        const int n=std::min(capacity,count()-offset);
        int changed[2],used=0;
        for(int row:{before-Row,id-Row}) if(row>=0 && row<n)changed[used++]=row;
        if(used==2 && changed[0]>changed[1])std::swap(changed[0],changed[1]);
        if(used)patchTable(std::span(changed,used),false,false);
    }else invalidate();
}

void Window::updateSnapshot(std::vector<Connection> next,bool periodic){
    // A navigation/search/manual refresh always projects the current page.
    // Only a timer tick can reuse the existing view and existing hit regions.
    if(periodic && !projectionFailed && next==source){
        // The view stores indices. Take the scanner's smaller buffer after
        // a large peak without disturbing focus or reallocating on each tick.
        if(source.capacity()>next.capacity()*2)source=std::move(next);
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
                const auto& before=source[a.first];
                const auto& after=next[b.first];
                // Process rows show identity and totals, not the particular
                // socket chosen to represent the group in this snapshot.
                if(a.tcp!=b.tcp || a.udp!=b.udp || a.established!=b.established ||
                   a.total!=b.total || before.pid!=after.pid || before.birth!=after.birth ||
                   before.image!=after.image) changed.push_back(i);
            }
        }
    }
    // Keep invisible rows and action identities current, even on a cache hit.
    source=std::move(next);
    view=std::move(fresh);
    projectionFailed=false;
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
    bool activate=false,restore=false;
    {
        loading=true;
        struct FinishRead {
            Window& app;
            ~FinishRead(){app.refreshFrozen=app.loading=false;}
        } finish{*this};
        refreshView(periodic);
        // COM may dispatch tray messages. Drain the latest requested path
        // without nesting another scan, even after an interrupted activation.
        while(!hidden && !deferredInspect.empty()){
            wstring path;
            path.swap(deferredInspect);
            activate=true;
            restore=deferredRestore;
            deferredRestore=false;
            if(!go(Connections,nullptr,std::move(path)))break;
            restore=false;
            if(hidden)break;
            refreshView(false);
        }
    }
    if(activate && !hidden){
        // A failed deferred navigation still has to restore a released list.
        hidden=restore;
        show();
    }
}
void Window::refreshView(bool periodic){
    if(pendingEdit){
        if(!readEdit())return;
        periodic=false; // Same sockets, different query: always project again.
    }
    bool normal=error.empty();
    const bool sameView=page!=Rules && !lastUpdate.empty();
    std::vector<Connection> next;
    if(page==Rules){
        resetInput();
        const int previous=count();
        wstring readError;
        std::vector<Rule> nextRules;
        try{nextRules=listRules(readError);}
        catch(const std::bad_alloc&){readError=L"内存不足";}
        // A queued inspection can still fail. If this is still the rules
        // page, apply the returned rules and revalidate any open selection.
        if(hidden || (page!=Rules && !deferredInspect.empty()))return;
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
            // A nested paint and click may have opened a detail from the old
            // list. Retain it only for an unchanged, unambiguous rule.
            if(detail && selectedTask<0){
                const auto sameId=[&](const Rule& r){return r.id==selected.id;};
                if(!error.empty() || std::count_if(rules.begin(),rules.end(),sameId)!=1 ||
                   std::find(rules.begin(),rules.end(),selected)==rules.end()){
                    closeDialog();
                    if(error.empty())notice(L"规则已变化或无法核实，请重新选择");
                }
            }
        }else if(page==Settings || (!refreshFrozen && (detail || (frozen && !lastUpdate.empty()))))return;
    }
    wstring previousUpdate;
    bool stamped=false;
    try{
        // Enumeration can dispatch a page change followed by a failed edit.
        // Keep rows inaccessible until the native text can be read again.
        if(pendingEdit)return;
        if(page!=Rules){
            next=scanForDisplay(error);
            if(hidden || pendingEdit || !deferredInspect.empty())return;
        }
        SYSTEMTIME now{};GetLocalTime(&now);
        wchar_t buffer[32]{};
        swprintf_s(buffer,L"%02u:%02u:%02u",now.wHour,now.wMinute,now.wSecond);
        if(page==Rules){
            // The rule list is already committed, even if a queued
            // inspection later fails to change pages.
            lastUpdate.assign(buffer);
            invalidate();
        }else{
            previousUpdate=buffer;
            lastUpdate.swap(previousUpdate);
            stamped=true;
            updateSnapshot(std::move(next),periodic && normal && error.empty());
        }
        if(!error.empty())++scanFailures;
    }catch(const std::bad_alloc&){
        if(stamped)lastUpdate.swap(previousUpdate);
        error=L"内存不足未更新";
        ++scanFailures;
        // Navigation may already have changed page, PID or exact path.
        // Keep the existing indices if we were refreshing that same list.
        if(!sameView && page!=Rules)rebuild();
        else invalidate();
    }
}
void Window::show(wstring path){
    if(closing)return;
    if(hiding){
        // SW_HIDE can synchronously dispatch a tray activation. Finish the
        // hide first so it cannot release or destroy a newly restored view.
        reopen=true;
        reopenPath=std::move(path);
        return;
    }
    if(!path.empty()){
        if(loading){
            // A new activation after hiding a live controller supersedes
            // that hide. Another hide before the read finishes cancels it.
            deferredRestore=deferredRestore || hidden;
            hidden=false;
            deferredInspect=std::move(path);
            return;
        }
        // Select the requested page before scanning, even when a running job
        // kept a different page alive in the background.
        const bool restoring=hidden;
        hidden=false;
        if(!go(Connections,nullptr,std::move(path)) && restoring){
            // hide() may already have released the previous list.
            hidden=true;
            show();
            return;
        }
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
    if(hiding){reopen=false;reopenPath.clear();return;}
    if(hidden)return;
    hiding=true;
    hidden=true;
    paintDeadline=0;
    refreshFrozen=false;
    detail=false;
    selectedTask=-1;
    deferredInspect.clear();
    deferredRestore=false;
    resetInput();
    wheel=0;
    ShowWindow(win,SW_HIDE);
    hiding=false;
    if(closing)return;
    if(reopen){
        reopen=false;
        wstring path;
        path.swap(reopenPath);
        show(std::move(path));
        return;
    }
    setPeriod();
    if(auto tray=FindWindowW(trayClass,nullptr))PostMessageW(tray,checkTrayIcon,0,0);
    if(tasks.empty() && !pending && !launching){destroy();return;}
    // An outstanding confirmation or 60 s filter keeps its controller alive.
    // No redraws or table polling while hidden. The wait set observes its exit.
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
bool Window::go(Page target,const Connection* process,wstring path){
    // Prepare every owning copy before invalidating the old page or dialog.
    Connection nextProcess;
    wstring nextQuery;
    try{
        if(process)nextProcess=*process;
        path=inspectionFilter(std::move(path));
        nextQuery=path;
    }catch(const std::bad_alloc&){
        ++scanFailures;
        notice(L"内存不足，无法切换页面，请重试",NoticeLevel::Failed);
        return false;
    }
    // The hidden edit must not prevent a rule read or a settings change.
    // Both data pages always synchronize it again on entry.
    if((target==Connections || target==Processes) && !writeEdit(nextQuery))return false;
    // An explicit navigation during a rule read supersedes earlier tray
    // requests. A subsequent request can still queue its own activation.
    deferredInspect.clear();
    deferredRestore=false;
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
    pendingEdit=false;
    page=target;processFilter=std::move(nextProcess);
    offset=0;inspectPath=std::move(path);query=std::move(nextQuery);
    filter=0;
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
    return true;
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
        std::any_of(tasks.begin(),tasks.end(),[](const Task& task){return !task.active;});
}
bool Window::finishLaunch(std::wstring_view why,bool cancelled){
    launching=false;
    if(why.empty())return true;
    if(!cancelled)++jobFailures;
    if(hidden && tasks.empty() && !pending)destroy();
    else notice(why,cancelled?NoticeLevel::Cancelled:NoticeLevel::Failed);
    return false;
}
void Window::activate(Op op){
    // Validate the active dialog again, independently of the last drawn frame.
    if(!detail || hidden)return;
    if(op==Op::Remove){
        if(page!=Rules || loading || rulesDirty || selectedTask>=0 || selected.id.empty() || selected.readOnly())return;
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
    try{
        // Reserve storage before handing control to the shell. A successful
        // launch must be trackable even if the very next allocation fails.
        if(op==Op::Pause && tasks.size()==tasks.capacity())
            tasks.reserve(std::min<size_t>(24,2*tasks.size()+1));
        bool cancelled{};
        const auto reason=launchAction(win,op,chosen,selected.id,job,cancelled);
        if(!finishLaunch(reason,cancelled)){
            releaseJob(job);return;
        }
        if(closing){releaseJob(job);return;}
        if(op==Op::Pause)tasks.push_back({std::move(job)});
        else{
            pending=job.process;
            pendingKind=op==Op::Terminate?PendingKind::Terminate:PendingKind::RuleChange;
        }
    }catch(const std::bad_alloc&){
        releaseJob(job);
        finishLaunch(L"内存不足，未能启动管理操作");
        return;
    }
    if(op==Op::Pause && page==Rules && !detail){resetInput();setPeriod();}
    notice(L"请在确认窗口核对操作范围");
    if(detail && dialogSerial==submitted)closeDialog();
}
void Window::checkJobs(){
    bool tasksChanged=false,closeSelected=false;
    bool started=false,ended=false,pauseError=false;
    const auto previousTasks=tasks.size();
    const bool pendingDone=signaled(pending);
    bool rulesChanged=false,connectionsChanged=false;
    enum Priority { None, Routine, Completed, Cancelled, Failed, PauseFailed };
    Priority priority=None;
    const wchar_t* message=nullptr;
    auto reportJob=[&](Priority level,const wchar_t* text){
        if(level>priority){priority=level;message=text;}
    };
    if(pendingDone){
        DWORD exitCode=1;
        GetExitCodeProcess(pending,&exitCode);
        CloseHandle(pending);pending=nullptr;
        const bool viewer=pendingKind==PendingKind::Viewer;
        if(exitCode!=0 && (viewer || exitCode!=2))++jobFailures;
        // A viewer can make several changes before it closes. A cancelled
        // confirmation or a TCP termination cannot change persistent rules.
        rulesChanged=viewer || (pendingKind==PendingKind::RuleChange && exitCode!=2);
        connectionsChanged=pendingKind==PendingKind::Terminate && exitCode==0;
        pendingKind=PendingKind::RuleChange;
        if(viewer)reportJob(exitCode==0?Routine:Failed,exitCode==0?L"规则查看器已关闭":L"规则查看器异常退出");
        else reportJob(exitCode==0?Completed:exitCode==2?Cancelled:Failed,
                       exitCode==0?L"操作已完成":exitCode==2?L"操作已取消":L"操作未完成");
    }
    for(auto i=tasks.begin();i!=tasks.end();){
        if(signaled(i->job.process)){
            DWORD exitCode=1;GetExitCodeProcess(i->job.process,&exitCode);
            if(detail && page==Connections && i->active && chosen.sameEndpoint(i->job.connection))
                closeSelected=true;
            if(detail && page==Rules && selectedTask>=0){
                const int pos=static_cast<int>(i-tasks.begin());
                if(selectedTask==pos)closeSelected=true;
                else if(selectedTask>pos)--selectedTask;
            }
            if(exitCode==0)ended=true;
            // A wait failure can signal both ready and process before our first poll.
            const bool wasReady=i->active || (exitCode!=0 && signaled(i->job.ready));
            if(exitCode!=0 && (wasReady || exitCode!=2))++jobFailures;
            if(wasReady && exitCode!=0)pauseError=true;
            reportJob(exitCode==0?Routine:wasReady?PauseFailed:exitCode==2?Cancelled:Failed,
                   wasReady && exitCode!=0?L"临时阻断进程异常退出，请检查连接状态":
                   i->active?L"临时阻断已解除":exitCode==2?L"操作已取消":
                   exitCode==0?L"临时阻断已结束":L"未能阻断该连接");
            releaseJob(i->job); i=tasks.erase(i);
            tasksChanged=true;
        }else{
            if(!i->active && signaled(i->job.ready)){
                i->deadline=readPauseDeadline(i->job);
                i->active=true;
                if(detail && page==Connections && chosen.sameEndpoint(i->job.connection))
                    resetInput();
                reportJob(i->deadline?Routine:Failed,i->deadline?L"已临时阻断，可在拦截规则中提前恢复":
                       L"倒计时不可用，请在拦截规则中检查任务");
                started=tasksChanged=true;
            }
            ++i;
        }
    }
    if(hidden && pauseError && host){
        const auto tray=FindWindowW(trayClass,nullptr);
        DWORD owner{};
        // A hidden window can finish several independent jobs before it exits.
        static DWORD notice{};
        if(tray && GetWindowThreadProcessId(tray,&owner) && owner && owner==GetProcessId(host)){
            ++notice;
            PostMessageW(tray,pauseFailed,GetCurrentProcessId(),notice);
        }
    }
    if(hidden && tasks.empty() && !pending && !launching){destroy();return;}
    if((!pendingDone && !tasksChanged) || hidden)return;
    // A normal expiry can arrive on the next wait iteration, before the
    // first notice has even been painted. Keep errors and cancellations.
    if(priority==Routine && started && ended)message=L"新的临时阻断已生效，另有临时阻断已解除";
    const auto level=priority==PauseFailed?NoticeLevel::PauseFailed:priority==Failed?NoticeLevel::Failed:
                     priority==Cancelled?NoticeLevel::Cancelled:NoticeLevel::Normal;
    if(message && (toast.empty() || level>=noticeLevel))notice(message,level);
    // Temporary WFP jobs are local rows. Only a completed management window
    // can have changed the persistent collection. Discard shifted hit targets
    // even when no new enumeration is needed.
    if(page==Rules){
        if(!detail && (tasksChanged || rulesChanged))resetInput();
        if(tasks.size()<previousTasks)fitPage();
        if(detail && rulesChanged)rulesDirty=true;
    }
    if(closeSelected)closeDialog();
    // A pause changes only local badges and controls. Do not restart the
    // live timer here, or frequent task events can postpone the next scan.
    if(!detail && (page==Rules ? rulesChanged && !closeSelected : connectionsChanged && !frozen))refresh();
    invalidate();
}
void Window::choose(int id){
    if(hidden)return;
    if(id>=DetailClose && id<=Resume && (!detail || !hasControl(id)))return;
    if(id==Prev || id==Next){
        if(detail || (id==Prev ? !offset : offset+capacity>=count()))return;
        offset=id==Prev?std::max(0,offset-capacity):offset+capacity;
        resetInput();wheel=0;invalidate();return;
    }
    focus=Nil;
    if(id>=Row){
        if(detail || id-Row>=capacity)return;
        int pos=offset+id-Row;
        if(pos<0 || pos>=count())return;
        selectedTask=-1;
        try{
            // Commit only a complete copy, so a failed string allocation
            // cannot leave a partially changed action identity.
            if(page==Connections)chosen=Connection(source[view.rows[pos]]);
            if(page==Processes)chosen=Connection(source[view.groups[pos].first]);
            if(page==Rules){
                if(pos<int(tasks.size())){
                    if(!tasks[pos].active){notice(L"请先在管理员窗口确认操作");return;}
                    chosen=Connection(tasks[pos].job.connection);selectedTask=pos;
                }else selected=Rule(rules[pos-tasks.size()]);
            }
        }catch(const std::bad_alloc&){
            resetInput();
            notice(L"内存不足，无法打开详情");
            return;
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
        if(!requestOwnedTrayExit(host)){
            notice(L"未能通知托盘退出，请稍后重试");
            return;
        }
        destroy();return;
    case ToTray:hide();return;
    case ThemeLight:case ThemeDark:darkMode=id==ThemeDark;store(*this,L"Dark",darkMode);theme();break;
    case Toggle:frozen=!frozen;if(!frozen)refresh();setPeriod();break;
    case Refresh:refresh();break;
    case Search:find();return;
    case Clear:
        if(writeEdit(L"")){
            query.clear();inspectPath.clear();pendingEdit=false;offset=0;
            rebuild();
        }
        break;
    case ResetPid:processFilter={};offset=0;rebuild();break;
    case About:
        if(page==Settings){resetInput();++dialogSerial;detail=true;toast.clear();}
        break;
    case DetailClose:closeDialog();break;
    case CopyReport:case ClipAddress:case ClipPath:case ClipRuleName:
        // Construct the text before opening or clearing the clipboard.
        try{
            if(id==CopyReport){if(detail && page==Settings)copy(report());}
            else if(id==ClipAddress)copy(page==Rules && selectedTask<0?selected.address:remoteText(chosen));
            else if(id==ClipPath)copy(page==Rules && selectedTask<0?selected.path:chosen.path());
            else if(page==Rules && selectedTask<0 && selected.readOnly() && !selected.id.empty())
                copy(ruleNamePrefix+selected.id);
        }catch(const std::bad_alloc&){
            notice(L"内存不足，复制失败，请重试");
        }
        break;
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
            try{
                bool cancelled{};
                const auto reason=openRuleViewer(win,pending,cancelled);
                if(finishLaunch(reason,cancelled))pendingKind=PendingKind::Viewer;
            }catch(const std::bad_alloc&){
                finishLaunch(L"内存不足，无法启动规则查看器");
            }
        }
        break;
    }
    invalidate();
}

void Window::key(int vk){
    if(hidden)return;
    if(vk==VK_ESCAPE){
        if(detail)closeDialog();
        else if(!query.empty() || pendingEdit)choose(Clear);
        else{focus=Nil;SetFocus(win);invalidate();}
    }else if(vk==VK_TAB){
        // A page crossing invalidates the old traversal order immediately.
        if(hits.empty() && win)UpdateWindow(win);
        if(hidden || hits.empty())return;
        // Native edit focus deliberately clears the previous row selection.
        // Start traversal at the field, including for Shift+Tab.
        const int anchor=editing && !detail?Search:focus;
        int first=Nil,last=Nil,previous=Nil,next=Nil;
        for(const auto& item:hits){
            if(!item.id || width(item.region)>=w)continue;
            if(!first)first=item.id;
            if(last==anchor && !next)next=item.id;
            if(item.id==anchor && !previous)previous=last;
            last=item.id;
        }
        if(!first)return;
        focus=(GetKeyState(VK_SHIFT)&0x8000)?(previous?previous:last):(next?next:first);
        SetFocus(win);invalidate();
    }else if(vk==VK_RETURN||vk==VK_SPACE){
        // Consecutive keydowns can outrun WM_PAINT after crossing a page.
        // Present the new row before accepting it. Failed paints clear focus.
        const int target=focus,first=offset;
        if(target>=Row && hits.empty() && win)UpdateWindow(win);
        if(target==focus && first==offset && hasControl(target))choose(target);
    }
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
        bool defaults=false;
        try{
            const bool savedDark=setting(L"Dark",0)!=0;
            const DWORD saved=setting(L"Accent",0);
            const auto interval=std::min(setting(L"Period",1),3ul);
            darkMode=savedDark;
            accent=saved<accents.size()?int(saved):0;
            period=int(interval);
        }catch(const std::bad_alloc&){defaults=true;}
        theme();
        edit=CreateWindowExW(0,L"EDIT",L"",WS_CHILD|ES_AUTOHSCROLL,0,0,0,0,win,
                             nullptr,GetModuleHandleW(nullptr),nullptr);
        if(!edit)return -1;
        SendMessageW(edit,EM_SETLIMITTEXT,30000,0);
        if(!query.empty() && !writeEdit(query))return -1;
        resize();refresh();setPeriod();
        if(defaults && toast.empty())notice(L"内存不足，已使用默认设置",NoticeLevel::Failed);
        return 0;
    }
    case WM_CTLCOLOREDIT:{
        auto dc=reinterpret_cast<HDC>(wp);
        SetTextColor(dc,rgb(t.text));SetBkColor(dc,rgb(t.field));
        return reinterpret_cast<LRESULT>(editBrush);
    }
    case WM_COMMAND:
        if(edit && reinterpret_cast<HWND>(lp)==edit){
            if(writingEdit || (page!=Connections && page!=Processes))return 0;
            if(HIWORD(wp)==EN_CHANGE){
                if(readEdit())rebuild();
            }else if(HIWORD(wp)==EN_MAXTEXT || HIWORD(wp)==EN_ERRSPACE){
                notice(L"未能完整输入搜索文字，请缩短后重试",NoticeLevel::Failed);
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
        paintDeadline=0;
        if(!hidden && ok)syncEdit();
        if(!ok && !hidden){
            // Never dispatch input against controls from an unpresented
            // frame. Retry later to avoid a loop on persistent target loss.
            ++paintFailures;
            resetInput();
            if(!SetTimer(win,retryPaint,500,nullptr))paintDeadline=GetTickCount64()+500;
        }
        return 0;
    }
    case WM_TIMER:
        if(wp==tick && !pressed && !frozen && !detail && !hidden && (page==Connections || page==Processes))refresh(true);
        if(wp && wp==noticeTimer){toast.clear();KillTimer(win,noticeTimer);invalidate();}
        if(wp==retryPaint){KillTimer(win,retryPaint);paintDeadline=0;invalidate();}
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
                const int next=delta>0?std::max(0,offset-delta):
                               std::min(offset-delta,std::max(offset,count()-capacity));
                wheel%=WHEEL_DELTA;
                if(next!=offset){resetInput();offset=next;invalidate();}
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
        if(!tray || !GetWindowThreadProcessId(tray,&owner) || owner!=GetProcessId(host))return FALSE;
        const auto result=receiveInspect(wp,lp,path,tray,closing);
        if(result!=TRUE)return result;
        // The path was validated and copied. Do not keep the tray waiting for
        // table acquisition and projection.
        ReplyMessage(TRUE);
        if(!path.empty())show(std::move(path)); // An acknowledged retry has no new work.
        return TRUE;
    }
    case WM_APP+10:{
        // A previous activation may have succeeded but lost both replies.
        // Acknowledge that retry even on shutdown, without showing it again.
        if(closing && (!wp || wp!=lastOpenRequest))return openUnavailable;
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
    app.inspectPath=inspectionFilter(inspect);
    // Prepare both owning strings before entering the native window callback.
    app.query=app.inspectPath;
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
    // The HWND is discoverable during WM_CREATE, which can still fail.
    auto tray=FindWindowW(trayClass,nullptr);
    DWORD owner{};
    if(tray && GetWindowThreadProcessId(tray,&owner) && owner==hostPid)
        PostMessageW(tray,windowReady,GetCurrentProcessId(),reinterpret_cast<LPARAM>(win));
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
            if(!task.active)handles[n++]=task.job.ready;
        }
        DWORD wait=app.noticeDeadline?app.noticeWait(GetTickCount64()):INFINITE;
        if(app.paintDeadline)wait=std::min(wait,app.paintWait(GetTickCount64()));
        if(app.nextCountdown)wait=std::min(wait,app.countdownWait(pauseClockMs()));
        DWORD status=MsgWaitForMultipleObjectsEx(n,handles,wait,QS_ALLINPUT,MWMO_INPUTAVAILABLE);
        if(status==WAIT_FAILED || status==WAIT_OBJECT_0){app.destroy();return 0;}
        if(status<WAIT_OBJECT_0+n)app.checkJobs();
    }
}
} // namespace icm
