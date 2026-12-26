#ifdef ICM_PREVIEW
#include "ui.h"
#include <cassert>
#include <cmath>
#include <algorithm>
#include <cstdio>
#include <bit>
#include <psapi.h>
#include <share.h>

// Exercise the real renderer off-screen with documentation-only addresses.
namespace icm {
double luminance(Color c){
    auto channel=[](unsigned v){
        double s=(v & 255)/255.0;
        return s<.04045?s/12.92:std::pow((s+.055)/1.055,2.4);
    };
    return channel(c>>16)*.2126+channel(c>>8)*.7152+channel(c)*.0722;
}
double contrast(Color x,Color y){
    double a=luminance(x)+.05,b=luminance(y)+.05;
    return a>b?a/b:b/a;
}
// Compare each retained-frame update with a complete software repaint at
// the very same DPI. The RGB comparison ignores unused BGRX padding bytes.
struct FrameCheck {
    std::vector<unsigned> patched,full;
    size_t mismatch{};
    bool verify(Window& ui,UINT width,UINT height){
        patched.resize(width*height);
        full.resize(width*height);
        mismatch=full.size();
        auto pixels=[&](auto& dest){
            return SUCCEEDED(ui.g.preview->CopyPixels(nullptr,width*4,UINT(dest.size()*4),
                                                     reinterpret_cast<BYTE*>(dest.data())));
        };
        auto hits=ui.hits;
        if(!ui.canPatch(true) || !pixels(patched))return false;
        if(!ui.render() || !ui.g.end() || !pixels(full) || hits.size()!=ui.hits.size())return false;
        for(size_t i=0;i<hits.size();++i)
            if(hits[i].id!=ui.hits[i].id || memcmp(&hits[i].region,&ui.hits[i].region,sizeof(Box)))return false;
        for(size_t i=0;i<full.size();++i)if((patched[i]^full[i])&0xffffff){
            mismatch=i;
            return false;
        }
        return true;
    }
};

static bool patchTest(const std::vector<Connection>& sample,float scale,Page page,bool compact){
    Window ui;
    // Synthetic app paths have no icons. Keep both sides of every pixel
    // comparison on the same side of their retry deadline, even on slow
    // machines. The dedicated extraction tests advance this clock explicitly.
    ui.g.iconTestTime=1;
    UINT width=UINT((compact?900:1180)*scale), height=UINT((compact?555:746)*scale);
    ui.scale=scale;ui.w=width/scale;ui.h=height/scale;
    ui.page=page;ui.darkMode=compact;ui.t=palette(5,compact);
    ui.source=sample;ui.rebuild();ui.lastUpdate=L"10:24:18";
    if(!ui.g.offscreen(width,height,96*scale))return false;
    // Force the first brush allocation to fail. No draw may start, and the
    // retained target must be discarded before the retry.
    ui.g.failNextBrush=true;
    if(ui.render() || ui.g.drawStarts || ui.g.canPatch())return false;
    if(!ui.g.offscreen(width,height,96*scale))return false;
    // Text formats are created after BeginDraw. Direct2D can report success
    // even though DirectWrite skipped a label. Reject the incomplete frame.
    ui.g.failNextFormat=true;
    if(!ui.render() || ui.g.end() || ui.g.failNextFormat || ui.g.canPatch())return false;
    if(!ui.g.offscreen(width,height,96*scale))return false;
    if(!ui.render() || !ui.g.end() || !ui.canPatch())return false;
    FrameCheck frame;
    int step=0;
    auto verify=[&](){
        ++step;
        if(frame.verify(ui,width,height))return true;
        auto i=frame.mismatch;
        if(i<frame.full.size()){
            FILE* log{};
            if(!fopen_s(&log,"build/patch-error.txt","w")){
                fprintf(log,"scale %.2f page %d compact %d step %d x %u y %u expected %x found %x",
                    scale,int(page),int(compact),step,unsigned(i%width),unsigned(i/width),frame.full[i],frame.patched[i]);
                fclose(log);
            }
        }
        return false;
    };
    ui.lastUpdate=L"11:46:02";
    ui.updateSnapshot(ui.source,true);
    if(!verify())return false;
    // A focused row, page control, search field or tab must survive a timer
    // tick with the same pixels and hit areas as a full render.
    for(int id:{int(Row),int(Next),int(Search),Nav+int(page)}){
        ui.focus=id;
        if(!ui.render() || !ui.g.end() || ui.canPatch() || !ui.canPatch(true))return false;
        if(std::none_of(ui.hits.begin(),ui.hits.end(),[&](const Hit& hit){return hit.id==id;}))return false;
        ui.lastUpdate=ui.lastUpdate==L"11:46:02"?L"11:46:04":L"11:46:02";
        const auto starts=ui.g.drawStarts;
        ui.updateSnapshot(ui.source,true);
        if(ui.g.drawStarts!=starts+1 || ui.focus!=id || !verify())return false;
        // Replacing the selected process invalidates its focus. Changes in
        // neighbours or outside the viewport keep the selected identity.
        for(int pos:{0,1,ui.capacity-1,ui.count()-1}){
            if(ui.focus!=id){
                ui.focus=id;
                if(!ui.render() || !ui.g.end())return false;
            }
            auto data=ui.source;
            const auto index=page==Connections?ui.view.rows.at(pos):ui.view.groups.at(pos).first;
            data[index].localPort+=1;
            data[index].birth+=1;
            const auto draws=ui.g.drawStarts;
            ui.updateSnapshot(std::move(data),true);
            const int expected=(id==Row && pos==0)?Nil:id;
            if(ui.g.drawStarts!=draws+1 || ui.focus!=expected || !verify())return false;
        }
    }
    ui.focus=Nil;
    if(page==Connections){
        ui.processFilter=ui.source.front();
        ui.rebuild();
        for(int id:{int(Nil),int(ResetPid),int(Row)}){
            ui.focus=id;
            if(!ui.render() || !ui.g.end())return false;
            const auto starts=ui.g.drawStarts;
            ui.lastUpdate=L"11:46:06";
            ui.updateSnapshot(ui.source,true);
            if(ui.g.drawStarts!=starts || ui.focus!=id || !verify())return false;
            auto other=ui.source;
            for(auto& item:other)if(item.pid!=ui.processFilter.pid)++item.birth;
            const auto afterComparison=ui.g.drawStarts;
            ui.updateSnapshot(std::move(other),true);
            if(ui.g.drawStarts!=afterComparison || ui.focus!=id || !verify())return false;
        }
        ui.focus=Nil;ui.processFilter={};ui.rebuild();
    }
    if(!ui.render() || !ui.g.end())return false;
    for(int id:{int(Row),Row+1,Row+ui.capacity-1,int(Nil)}){
        ui.setHover(id);
        if(!verify())return false;
    }
    auto changed=ui.source;
    changed[0].state=2;
    changed[1].image={L"new name.exe",changed[1].path()};
    std::reverse(changed.begin(),changed.end());
    ui.updateSnapshot(std::move(changed),true);
    if(!verify())return false;
    // An updated connection at the same index must never leave stale details.
    auto newer=ui.source;
    auto first=page==Connections?ui.view.rows.front():ui.view.groups.front().first;
    newer[first].birth+=5;
    ui.updateSnapshot(std::move(newer),true);
    if(!verify())return false;
    ui.choose(Row);
    return ui.detail && ui.chosen==ui.source[page==Connections?ui.view.rows.front():ui.view.groups.front().first];
}

namespace {
// Exclude time asleep or hibernating from the requested duration.
ULONGLONG awakeMs(){
    ULONGLONG ticks{};
    if(!QueryUnbiasedInterruptTime(&ticks))throw "clock";
    return ticks/10000;
}

FILE* openLog(const wstring& exe){
    auto root=exe.substr(0,exe.find_last_of(L'\\')+1)+L"soak";
    if(!CreateDirectoryW(root.c_str(),nullptr) && GetLastError()!=ERROR_ALREADY_EXISTS)return nullptr;
    SYSTEMTIME now{};
    GetSystemTime(&now);
    wchar_t suffix[96]{};
    swprintf_s(suffix,L"\\%04u%02u%02uT%02u%02u%02u%03uZ-%lu",now.wYear,now.wMonth,now.wDay,
               now.wHour,now.wMinute,now.wSecond,now.wMilliseconds,GetCurrentProcessId());
    root+=suffix;
    if(!CreateDirectoryW(root.c_str(),nullptr))return nullptr;
    return _wfsopen((root+L"\\metrics.csv").c_str(),L"wb",_SH_DENYWR);
}

struct Progress {
    unsigned seconds{},period{},rounds{},checks{},targets{},pages{},disconnects{},colors{},scales{};
    ULONGLONG elapsed{};

    bool record(FILE* log,const char* status,const char* error="none") const {
        HANDLE process=GetCurrentProcess();
        PROCESS_MEMORY_COUNTERS_EX memory{};
        DWORD handles{};
        FILETIME created{},ended{},kernel{},user{};
        auto gui=[&](DWORD kind){
            SetLastError(ERROR_SUCCESS);
            DWORD n=GetGuiResources(process,kind);
            if(!n && GetLastError()!=ERROR_SUCCESS)throw "gui_stats";
            return n;
        };
        DWORD gdi=gui(GR_GDIOBJECTS), windows=gui(GR_USEROBJECTS);
        if(!GetProcessMemoryInfo(process,reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory),sizeof(memory)) ||
           !GetProcessHandleCount(process,&handles) || !GetProcessTimes(process,&created,&ended,&kernel,&user))
            throw "process_stats";
        auto ticks=[](FILETIME t){return (ULONGLONG(t.dwHighDateTime)<<32)|t.dwLowDateTime;};
        return fprintf(log,"%s,%s,%u,%u,%llu,%llu,%zu,%lu,%lu,%lu,%u,%u,%u,%u,%u,%d,%d\n",
            status,error,seconds,period,elapsed,(ticks(kernel)+ticks(user))/10000,memory.PrivateUsage,
            handles,gdi,windows,rounds,checks,targets,pages,disconnects,std::popcount(colors),
            std::popcount(scales))>0 && !fflush(log);
    }
};

// Deterministic endpoints only. The sole icon source is this preview binary.
std::vector<Connection> sampleRows(unsigned phase,const wstring& exe){
    std::vector<Connection> rows(120+phase%48);
    for(unsigned i=0;i<rows.size();++i){
        auto& c=rows[i];
        unsigned id=i%30;
        c.pid=1100+4*id;c.birth=100+id;
        c.image={L"Demo "+to_wstring(id)+L".exe",id%3==0?exe:wstring{}};
        c.tcp=(i+phase)%5!=0;c.v6=(i+phase)%4==0;
        c.local=c.v6?L"2001:db8::1":L"192.0.2.1";
        c.localPort=54000+i;
        c.state=!c.tcp?0:(i+phase)%7?5:2;
        if(c.state==5){
            c.remote=(c.v6?L"2001:db8:1::":L"203.0.113.")+to_wstring(1+(phase+i)%200);
            c.remotePort=i%3?443:993;
        }
    }
    return rows;
}

void exercise(Progress& p,Window& ui,FrameCheck& frame,const wstring& exe){
    const auto n=p.rounds;
    const auto step=n/4;
    const unsigned level=step%5;
    const bool compact=(step/5)%2!=0;
    const float scale=1.f+level*.25f;
    UINT width=UINT((compact?900:1180)*scale),height=UINT((compact?555:746)*scale);
    if(n%4==0){
        ui.g.release();ui.g.preview.Reset();
        ui.scale=scale;ui.w=width/scale;ui.h=height/scale;
        if(!ui.g.offscreen(width,height,scale*96))throw "target";
        ++p.targets;p.scales|=1u<<level;
    }
    auto paint=[&](){
        if(!ui.render() || !ui.g.end())throw "render";
    };

    const int accent=int(n/2%accents.size());
    const bool night=(n%2)!=0;
    ui.page=Settings;ui.hover=Nil;ui.offset=0;
    ui.choose(night?ThemeDark:ThemeLight);
    ui.choose(Swatch+accent);
    if(ui.accent!=accent || ui.darkMode!=night)throw "theme";
    paint();
    p.colors|=1u<<(accent*2+unsigned(night));

    // Keep the real pagination and incremental paint paths, with no scan or timers.
    ui.page=(n+n/32)%2?Processes:Connections;
    ui.lastUpdate=L"10:00:00";
    ui.updateSnapshot(sampleRows(n,exe),false);
    paint();
    if(ui.count()<=ui.capacity*2 || !ui.canPatch())throw "table";
    ui.choose(Next);
    if(ui.offset!=ui.capacity)throw "next";
    paint();++p.pages;
    if(n%3==0){
        ui.choose(Prev);
        if(ui.offset)throw "prev";
        paint();++p.pages;
    }
    auto check=[&](){
        if(!frame.verify(ui,width,height))throw frame.mismatch<frame.full.size()?"pixels":"patch";
        ++p.checks;
    };
    auto next=ui.source;
    ui.lastUpdate=L"10:00:02";
    if(n%3){
        // A new endpoint changes counts and group ranking. The original
        // selection can also change identity without changing its position.
        auto first=ui.page==Processes?ui.view.groups.at(ui.offset).first:ui.view.rows.at(ui.offset);
        ++next.at(first).birth;
        auto extra=next.at(first);
        extra.localPort=60000;extra.tcp=false;extra.state=0;extra.remote.clear();extra.remotePort=0;
        next.push_back(std::move(extra));
        std::reverse(next.begin(),next.end());
    }
    ui.updateSnapshot(std::move(next),true);
    check();
    ui.setHover(Row+int(n%ui.capacity));
    check();
    if(n%7==0){
        ui.updateSnapshot({},true);
        if(ui.offset || ui.count())throw "empty";
        paint();++p.disconnects;
    }
    ++p.rounds;
}

void drive(Progress& p,FILE* log,const wstring& exe){
    Window ui;
    FrameCheck frame;
    const unsigned heartbeat=p.seconds<=300?5000:60000;
    const auto start=awakeMs(),end=start+1000ull*p.seconds;
    auto report=start+heartbeat;
    for(auto now=start;now<end;now=awakeMs()){
        exercise(p,ui,frame,exe);
        const auto done=awakeMs();
        p.elapsed=done-start;
        if(done>=report || p.rounds==1){
            if(!p.record(log,"RUN"))throw "log";
            report=done+heartbeat;
        }
        const auto due=std::min(end,std::max(now+p.period,done+16));
        if(due>done)Sleep(DWORD(due-done));
    }
    p.elapsed=awakeMs()-start;
    if(p.seconds>=60 && (std::popcount(p.colors)!=32 || std::popcount(p.scales)!=5 ||
                         !p.pages || !p.disconnects || p.checks!=2*p.rounds))throw "coverage";
    if(!p.record(log,"FINISH"))throw "log";
}
} // namespace

int soak(const wchar_t* seconds){
    Progress p;
    for(auto c=seconds;*c;++c){
        if(*c<L'0' || *c>L'9')return 60;
        p.seconds=p.seconds*10+(*c-L'0');
        if(p.seconds>86400)return 60;
    }
    if(!p.seconds)return 60;
    p.period=p.seconds<=300?250:2000;
    SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_BELOW_NORMAL);
    SetErrorMode(SEM_FAILCRITICALERRORS|SEM_NOGPFAULTERRORBOX|SEM_NOOPENFILEERRORBOX);
    wstring exe(32768,L'\0');
    DWORD count=GetModuleFileNameW(nullptr,exe.data(),DWORD(exe.size()));
    if(!count || count>=exe.size())return 61;
    exe.resize(count);
    FILE* log=openLog(exe);
    if(!log)return 61;
    const char* failure=nullptr;
    try{
        if(fputs("status,error,target_s,period_ms,awake_ms,cpu_ms,private_bytes,handles,gdi,user,"
                 "rounds,comparisons,targets,page_turns,empty_snapshots,themes,dpis\n",log)<0 ||
           !p.record(log,"START"))throw "log";
        drive(p,log,exe);
        if(!p.record(log,"PASS"))throw "log";
    }catch(const char* error){failure=error;}
    catch(...){failure="exception";}
    if(failure){
        try{p.record(log,"FAIL",failure);}
        catch(...){fprintf(log,"FAIL,%s\n",failure);}
    }
    if(fclose(log))return 62;
    return failure?63:0;
}

int preview(){
    Window ui;
    auto draw=[&](const wchar_t* filename){
        if(!ui.g.offscreen(UINT(ui.w),UINT(ui.h)))return false;
        return ui.render() && ui.g.end() && ui.g.save(filename);
    };
    const wchar_t* names[]={L"browser.exe",L"calendar.exe",L"cloudsync.exe",L"devtools.exe",L"editor.exe",
                            L"meeting.exe",L"notes.exe",L"office.exe",L"player.exe",L"terminal.exe"};
    for(unsigned i=0;i<146;++i){
        Connection c;
        c.tcp=i<49;
        c.state=c.tcp?(i<34?5:2):0;
        c.pid=1136+248*(i%25);
        c.image={names[i%10],wstring(L"C:\\Apps\\ICM Sample\\")+names[i%10]};
        c.birth=1;
        c.local=L"192.168.1.26";c.localPort=54320+i;
        if(c.state==5){
            c.remote=L"203.0.113."+to_wstring(23+i);
            c.remotePort=i%6?443:993;
        }
        ui.source.push_back(c);
    }
    ui.rebuild();ui.lastUpdate=L"10:24:18";
    if(!draw(L"build\\connections.png"))return 1;
    ui.page=Settings;
    if(!draw(L"build\\palette.png"))return 1;
    ui.choose(About);
    if(!ui.detail || !draw(L"build\\about.png"))return 43;
    for(int buttonId:{int(DetailClose),int(CopyReport)}){
        auto it=std::find_if(ui.hits.begin(),ui.hits.end(),[&](const Hit& hit){
            return hit.id==buttonId && icm::width(hit.region)<ui.w;
        });
        if(it==ui.hits.end())return 44;
        auto r=it->region;
        if(ui.hit((r.left+r.right)/2,(r.top+r.bottom)/2)!=buttonId)return 45;
    }
    ui.query=ui.inspectPath=ui.error=L"DO_NOT_INCLUDE";
    if(ui.report().find(L"DO_NOT_INCLUDE")!=wstring::npos ||
       ui.report().find(L"203.0.113.")!=wstring::npos)return 46;
    ui.query.clear();ui.inspectPath.clear();ui.error.clear();ui.key(VK_ESCAPE);
    if(ui.detail)return 47;
    // All preset combinations go through the actual settings renderer.
    for(bool night:{false,true}){
        for(int i=0;i<int(accents.size());++i){
            ui.choose(night?ThemeDark:ThemeLight);
            ui.choose(Swatch+i);
            if(ui.accent!=i || ui.darkMode!=night)return 8;
            auto t=ui.t;
            if(contrast(t.onPrimary,t.primary)<4.5 || contrast(t.onSelected,t.selected)<4.5 ||
                contrast(t.primary,t.surface)<4.5 || contrast(t.muted,t.bg)<4.5)return 10+i;
            if(!ui.render() || !ui.g.end())return 2;
            bool found[16]{};
            for(const auto& hit:ui.hits) if(hit.id>=Swatch && hit.id<Swatch+16){
                auto r=hit.region;
                if(ui.hit((r.left+r.right)/2,(r.top+r.bottom)/2)!=hit.id || r.bottom>ui.h)return 3;
                found[hit.id-Swatch]=true;
            }
            for(bool ok:found)if(!ok)return 4;
            ui.choose(night?ThemeLight:ThemeDark);
            if(ui.accent!=i || ui.darkMode==night)return 9;
        }
    }
    if(!ui.g.offscreen(64,64))return 5;
    if(!ui.g.begin(0xffffff))return 7;
    wchar_t exe[MAX_PATH]{};
    GetModuleFileNameW(nullptr,exe,MAX_PATH);
    // A transient allocation failure uses the same fallback for the whole
    // frame, then retries on the next full redraw without losing the target.
    ui.g.failNextIcon=true;
    if(ui.g.appIcon(exe,box(0,0,32,32)) || ui.g.failNextIcon ||
       ui.g.appIcon(exe,box(32,0,32,32)) || !ui.g.end())return 48;
    if(!ui.g.beginUpdate() || ui.g.appIcon(exe,box(0,0,32,32)) || !ui.g.end())return 49;
    if(!ui.g.begin(0xffffff))return 7;
    if(!ui.g.appIcon(exe,box(0,0,32,32)))return 6;
    if(!ui.g.end())return 7;
    if(!ui.g.offscreen(64,64))return 5;
    for(int attempt=0;attempt<3;++attempt){
        ui.g.failNextIcon=true;
        if(!ui.g.begin(0xffffff) || ui.g.appIcon(exe,box(0,0,32,32)) ||
           !ui.g.end() || ui.g.failNextIcon!=(attempt==2))return 50;
    }
    ui.g.failNextIcon=false;
    // Advance a test clock across extraction deadlines without sleeping.
    // A locked file may recover. A permanently missing icon must stop probing.
    for(bool recover:{true,false}){
        if(!ui.g.offscreen(64,64))return 5;
        ui.g.iconTestTime=100;
        ui.g.extractions=0;
        ui.g.failExtraction=true;
        const auto icon=box(0,0,32,32);
        if(!ui.g.begin(0xffffff) || ui.g.appIcon(exe,icon) || ui.g.appIcon(exe,icon) ||
           !ui.g.end() || !ui.g.canPatch() || ui.g.extractions!=1)return 51;
        ui.g.failExtraction=!recover;
        ui.g.iconTestTime=1099;
        if(!ui.g.begin(0xffffff) || ui.g.appIcon(exe,icon) || !ui.g.end() ||
           !ui.g.canPatch() || ui.g.extractions!=1)return 52;
        ui.g.iconTestTime=1100;
        if(ui.g.canPatch() || !ui.g.beginUpdate() || ui.g.appIcon(exe,icon) ||
           !ui.g.end() || ui.g.extractions!=1)return 53;
        for(auto time:{1100,6099,6100,100000}){
            ui.g.iconTestTime=time;
            if(!ui.g.begin(0xffffff) || ui.g.appIcon(exe,icon)!=recover || !ui.g.end() ||
               !ui.g.canPatch() || ui.g.extractions!=(!recover && time>=6100?3u:2u))return 54;
        }
    }
    ui.g.failExtraction=false;
    ui.g.iconTestTime=0;
    ui.page=Connections;
    ui.darkMode=false;ui.accent=3;ui.t=palette(ui.accent,ui.darkMode);
    ui.chosen=ui.source[ui.view.rows[0]];ui.detail=true;
    if(!draw(L"build\\detail.png"))return 1;
    ui.detail=false;ui.w=900;ui.h=555;ui.accent=5;ui.darkMode=true;ui.t=palette(ui.accent,true);
    if(!draw(L"build\\compact.png"))return 1;
    ui.page=Processes;ui.rebuild();
    if(!draw(L"build\\processes.png"))return 1;
    ui.page=Settings;
    if(!draw(L"build\\settings.png"))return 1;
    ui.page=Rules;
    ui.error=L"没有权限访问防火墙规则，请检查管理员权限及系统策略。";
    if(!draw(L"build\\rules.png"))return 1;
    // Render a real-width identifier and a scoped rule on the compact layout.
    ui.error.clear();
    ui.rules={{L"{31415926-5358-9793-2384-626433832795}",L"",L"",0,0,true,true,true},
              {L"B",L"C:\\Apps\\browser.exe",L"203.0.113.23",443,6,true}};
    if(!draw(L"build\\rules-custom.png"))return 51;
    ui.choose(Row);
    if(!ui.detail || !draw(L"build\\rule-readonly.png") || !ui.hasControl(ClipRuleName) || ui.hasControl(DeleteRule) ||
       ui.hasControl(ClipAddress) || ui.hasControl(ClipPath))return 52;
    ui.closeDialog();
    // Include the constrained 410-pixel client height where a one-DIP gap
    // formerly left a clipped hover highlight on the first table row.
    for(float s:{410.f/520.f,1.f,1.25f,1.5f,1.75f,2.f})
        for(auto p:{Connections,Processes})
            for(bool compactMode:{false,true})
                if(!patchTest(ui.source,s,p,compactMode))return 42;
    return 0;
}
}
#endif
