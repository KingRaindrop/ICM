#include "ui.h"
#include "pause.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace icm {
namespace {
struct Clip {
    decltype(Window::g)& canvas;
    Clip(decltype(Window::g)& g,Box bounds):canvas(g){canvas.clip(bounds);}
    ~Clip(){canvas.unclip();}
};
constexpr const wchar_t* pages[]={L"实时连接",L"应用进程",L"拦截规则",L"设置"};
constexpr const wchar_t* symbols[]={glyph::link,glyph::apps,glyph::shield,glyph::settings};
constexpr float outline=1.0f;
wstring fileName(const wstring& path){return path.substr(path.find_last_of(L"\\/")+1);}
}

int Window::count() const {
    if(page==Connections) return static_cast<int>(view.rows.size());
    if(page==Processes) return static_cast<int>(view.groups.size());
    if(page==Rules) return static_cast<int>(rules.size()+tasks.size());
    return 0;
}
int Window::temporary(const Connection& c) const {
    for(size_t i=0;i<tasks.size();++i) {
        const auto& j=tasks[i];
        if(j.job.op==Op::Pause && j.active && j.job.connection.sameEndpoint(c)) return int(i);
    }
    return -1;
}
int Window::hit(float px,float py) const {
    for(auto i=hits.rbegin();i!=hits.rend();++i) if(inside(i->region,px,py)) return i->id;
    return Nil;
}
void Window::region(int id,Box r){hits.push_back({r,id});}

// Filled, tonal, text and outlined variants use the same hit area.
void Window::button(int id,Box r,const wchar_t* symbol,const wstring& label,int style,bool enabled){
    const bool active=enabled && over(id);
    const float radius=height(r)*.5f;
    Color ink=style==1?t.onPrimary:style==2?t.onSelected:style==3?t.red:style==4?t.muted:t.primary;
    Color fill=style==1?t.primary:style==2?t.selected:style==3?t.redBg:t.hover;
    if(enabled) region(id,r);
    if(!enabled){fill=t.field;ink=t.muted;}
    if(style==1 || style==2 || style==3 || !enabled) g.pill(r,radius,fill,enabled?1.0f:.68f);
    if(style==5 && enabled) g.border(r,radius,t.outline,outline);
    if(active) g.pill(r,radius,ink,pressed==id?.17f:.09f);
    if(label.empty()) {g.icon(symbol,r,18,ink);return;}
    if(symbol){
        float offsetX=std::max(9.f,(width(r)-25.f-float(label.size())*14.f)/2);
        g.icon(symbol,box(r.left+offsetX,r.top,19,height(r)),16,ink);
        r.left+=offsetX+25;
        g.text(label,r,14,ink,Left,true);
    } else g.text(label,r,14,ink,Center,true);
}

void Window::navigation(){
    bool compact=rail<128;
    float logoX=compact?(rail-38)/2:24;
    g.logo(box(logoX,25,38,38),accents[accent].light);
    if(!compact) g.text(L"ICM",box(logoX+49,19,93,48),27,t.text,Left,true);
    for(int i=0;i<4;++i){
        bool active=i==page;
        const float y=i==3?h-(compact?149:122):95+i*(compact?77.f:56.f);
        Box b=compact?box(10,y,rail-20,66):box(14,y,rail-24,48);
        region(Nav+i,b);
        Box icon=compact?box((rail-58)/2,y,58,34):box(27,y,32,48);
        if(active || over(Nav+i)) g.pill(compact?icon:b,compact?17.f:24.f,active?t.selected:t.field);
        Color c=active?t.onSelected:t.muted;
        g.icon(symbols[i],icon,21,c);
        if(compact) g.text(pages[i],box(0,y+34,rail,25),12,c,Center,active);
        else g.text(pages[i],box(68,y,rail-96,48),15,c,Left,active);
        if(!compact && i==2 && !tasks.empty()) g.dot(rail-30,y+24,4,t.primary);
    }
    if(compact){
        region(ToTray,box(10,h-67,rail-20,59));
        const auto icon=box((rail-42)/2,h-67,42,42);
        if(over(ToTray))g.pill(icon,21,t.muted,pressed==ToTray?.17f:.09f);
        g.icon(glyph::tray,icon,18,t.muted);
        g.text(L"收起",box(0,h-31,rail,23),12,t.muted,Center);
    }else{
        Box r=box(14,h-66,rail-24,46);
        region(ToTray,r);
        if(over(ToTray)) g.pill(r,23,t.field);
        g.icon(glyph::tray,box(27,h-66,32,46),19,t.muted);
        g.text(L"收起到托盘",box(68,h-66,rail-80,46),14,t.muted);
    }
}
void Window::top(){
    const float y=h<630?10.f:21.f;
    g.text(pages[page],box(x+2,y,133,46),26,t.text,Left,true);
    float right=x+span;
    if(page==Connections || page==Processes){
        g.dot(x+139,y+24,4,frozen?t.warn:t.live);
        auto status=frozen?wstring(L"刷新已暂停"):L"每 "+to_wstring(periods[period])+L" 秒刷新";
        g.text(status,box(x+151,y+1,155,46),13,t.muted);
        button(Toggle,box(right-180,y+3,128,40),frozen?glyph::play:glyph::pause,
               frozen?L"继续刷新":L"暂停刷新",5);
    }
    if(page!=Settings) button(Refresh,box(right-40,y+3,40,40),glyph::refresh,L"",1);
}

void Window::summaries(){
    const float gap=14, sw=(span-2*gap)/3, sh=h<680?82.f:98.f;
    const float y=h<630?67.f:84.f;
    const unsigned counts[]={view.established,view.udp,view.processes};
    const wchar_t* titles[]={L"TCP 已连接",L"UDP 端点",L"联网进程"};
    const Color fills[]={t.selected,t.liveBg,t.blueBg};
    const Color inks[]={t.onSelected,t.live,t.blue};
    for(int i=0;i<3;i++){
        float l=x+i*(sw+gap);
        g.pill(box(l,y,sw,sh),22,fills[i]);
        float topY=y+sh/2;
        g.text(titles[i],box(l+21,topY-34,sw-77,26),14,inks[i],Left,true);
        g.text(to_wstring(counts[i]),box(l+20,topY-12,sw-70,48),32,t.text,Left,true);
        // The three small vector illustrations echo the app mark.
        float a=l+sw-46,b=topY;
        Color ink=inks[i];
        g.pill(box(a-27,b-27,54,54),27,ink,.085f);
        if(i==0) {
            for(float off:{-10.f,10.f}){
                g.line(a-10,b,a+9,b+off,ink,2.2f);
                g.dot(a+9,b+off,4.8f,ink);
                g.dot(a+9,b+off,2.4f,fills[i]);
            }
            g.dot(a-10,b,5.2f,ink);
        }else if(i==1){
            for(int n=-2;n<=2;n++){
                float sz=std::array<float,5>{5,12,8,15,5}[n+2];
                g.pill(box(a+n*6-1.75f,b-sz,3.5f,sz*2),1.75f,ink);
            }
        }else{
            for(int n=0;n<4;n++){
                auto cell=box(a-13+(n%2)*15,b-13+(n/2)*15,11,11);
                if(n==1) g.dot(cell.left+5.5f,cell.top+5.5f,5.5f,ink);
                else g.border(cell,3,ink,2.3f);
            }
        }
    }
}

void Window::filters(float y){
    float fy=y+13;
    float right=x+span-16;
    float searchWidth=page==Connections?std::min(span-400.f,420.f):std::min(span-190.f,450.f);
    Box field=box(x+15,fy,searchWidth,40);
    g.pill(field,20,t.field);
    if(editing) g.border(field,20,t.primary,1.6f);
    g.icon(glyph::search,box(x+27,fy,23,40),17,t.muted);
    editBox=box(x+58,fy+8,searchWidth-81,24);
    if(query.empty()&&!editing&&!pendingEdit) {
        g.text(page==Connections?L"搜索进程、PID、IP 或端口":L"搜索进程、PID 或路径",
               box(editBox.left,fy,searchWidth-55,40),14,t.muted);
    }
    region(Search,field);
    if(!query.empty() || pendingEdit) button(Clear,box(field.right-36,fy+3,34,34),glyph::close,L"",4);
    if(page==Connections) {
        const wchar_t* labels[]={L"全部",L"已连接",L"TCP",L"UDP",L"监听"};
        const float widths[]={62,77,58,58,60};
        const auto start=hits.size();
        for(int i=4;i>=0;--i){
            float size=widths[i]+(filter==i?16:0);
            Box r=box(right-size,fy+3,size,34);
            region(Filter+i,r);
            if(filter==i){
                g.pill(r,11,t.selected);
                g.icon(glyph::check,box(r.left+7,r.top,20,34),14,t.onSelected);
                r.left+=17;
            }else{
                if(over(Filter+i)) g.pill(r,11,t.hover);
                g.border(r,11,t.outline);
            }
            g.text(labels[i],r,14,filter==i?t.onSelected:t.muted,Center,true);
            right-=size+7;
        }
        // The layout is measured from the right, keyboard traversal from the left.
        std::reverse(hits.begin()+start,hits.end());
    }else{
        g.text(L"按端点总数排序",box(right-160,fy,154,40),13,t.muted,Right);
    }
}

void Window::badge(Box r,const wstring& title,Color ink,Color fill){
    g.pill(r,height(r)/2,fill);
    g.dot(r.left+13,r.top+height(r)/2,3.1f,ink);
    r.left+=11;
    g.text(title,r,12,ink,Center,true);
}
void Window::avatar(const Connection& c,float l,float y,float size) {
    const auto r=box(l,y-size/2,size,size);
    if(!g.appIcon(c.path(),r)){
        auto hue=c.name().size()%3;
        g.pill(r,size*.31f,hue==1?t.liveBg:hue==2?t.blueBg:t.selected);
        if(!c.pid || c.pid==4) g.icon(glyph::pc,r,15,t.muted);
        else{
            const std::wstring_view name=c.name();
            const auto units=name.size()>=2 && IS_SURROGATE_PAIR(name[0],name[1])?2u:1u;
            g.text(name.substr(0,units),r,int(size*.55f),hue==1?t.live:hue==2?t.blue:t.onSelected,Center,true);
        }
    }
}

namespace {
// Leave a full device pixel for the clipped redraw at either table edge.
// Compact layouts can have fewer than one physical pixel per DIP.
Box rowBounds(float x,float y,float span,float height,float scale) {
    const float gap=scale<1.f ? 1.f/scale : 1.f;
    return box(x+7,y+gap,span-14,height-2*gap);
}
std::array<float,8> columns(Page page,float s) {
    if(page==Connections){
        float app=s*.235f, rest=(s-app-285)*.5f;
        return {0,app,app+76,app+145,app+145+rest,s-140,s-44,s};
    }
    if(page==Processes)return {0,s*.32f,s*.46f,s*.60f,s*.73f,s*.85f,s-44,s};
    return {0,s*.29f,s*.54f,s-155,s-44,s,s,s};
}
}
void Window::row(int pos,Box r,bool recordHit,ULONGLONG now){
    int id=Row+pos-offset;
    if(recordHit) region(id,r);
    if(over(id))g.pill(r,10,t.hover);
    float mid=(r.top+r.bottom)/2;
    auto cols=columns(page,span);
    auto cell=[&](int i){return box(x+cols[i]+10,r.top,cols[i+1]-cols[i]-13,height(r));};
    auto app=[&](const Connection& c){
        avatar(c,x+21,mid,24);
        g.text(c.name(),box(x+55,r.top,cols[1]-52,height(r)),14,t.text,Left,true);
        g.text(to_wstring(c.pid),cell(1),14,t.muted);
    };
    if(page==Connections){
        const auto& c=source[view.rows[pos]];
        app(c);
        g.text(c.tcp?L"TCP":L"UDP",cell(2),13,c.tcp?t.primary:t.live,Left,true);
        g.text(localText(c),cell(3),14,t.text);
        g.text(remoteText(c),cell(4),14,c.remote.empty()?t.muted:t.text);
        bool paused=temporary(c)>=0;
        auto name=paused?L"已暂停":stateName(c);
        if(!c.tcp) name=L"端点";
        Color ink=paused?t.warn:c.state==5?t.live:c.state==2?t.blue:t.muted;
        Color fill=paused?t.warnBg:c.state==5?t.liveBg:c.state==2?t.blueBg:t.field;
        badge(box(cell(5).left,mid-12,79,24),name,ink,fill);
    }else if(page==Processes){
        const auto& group=view.groups[pos];
        app(source[group.first]);
        g.text(to_wstring(group.tcp),cell(2),14,t.text);
        g.text(to_wstring(group.udp),cell(3),14,t.text);
        g.text(to_wstring(group.established),cell(4),14,t.live,Left,true);
        g.text(to_wstring(group.total),cell(5),14,t.text,Left,true);
    }else{
        bool temp=pos<int(tasks.size());
        auto rr=box(cell(3).left,mid-12,86,24);
        if(temp){
            const auto& job=tasks[pos];
            const auto& c=job.job.connection;
            g.text(c.name(),box(x+21,r.top,cols[1]-13,height(r)),14,t.text,Left,true);
            g.text(remoteText(c),cell(1),14,t.text);
            g.text(L"临时阻断",cell(2),14,t.muted);
            wstring status=job.active?L"计时不可用":L"等待确认";
            if(job.active && job.deadline){
                if(now && job.deadline>now){
                    const auto seconds=(job.deadline-now+999)/1000;
                    status=to_wstring(seconds)+L" 秒";
                }else if(now)status=L"即将解除";
            }
            badge(rr,status,t.warn,t.warnBg);
        }else{
            const auto& rule=rules[pos-tasks.size()];
            g.text(rule.path.empty()?(rule.unsupportedScope?L"自定义规则":
                   rule.allPrograms()?L"所有应用":L"未指定路径"):fileName(rule.path),
                   box(x+21,r.top,cols[1]-15,height(r)),14,t.text,Left,true);
            g.text(rule.unsupportedScope?L"请在防火墙中查看":rule.address.empty()?L"所有远程地址":rule.address,cell(1),14,t.text);
            g.text(rule.unsupportedScope?L"自定义范围":rule.port?(rule.protocol==6?L"TCP ":L"UDP ")+to_wstring(rule.port):L"全部端口",cell(2),14,t.muted);
            if(rule.readOnly())badge(rr,rule.enabled?L"启用·只读":L"停用·只读",t.warn,t.warnBg);
            else badge(rr,rule.enabled?L"已启用":L"已停用",rule.enabled?t.red:t.muted,rule.enabled?t.redBg:t.field);
        }
    }
    g.icon(page==Connections?glyph::more:glyph::next,box(x+span-49,r.top,39,height(r)),page==Connections?18:14,t.muted);
}

// Only group close display changes. Never move an expiry or the underlying
// job deadline. A single pair keeps its exact, independent wake times.
static ULONGLONG countdownWake(std::span<const Task> visible,ULONGLONG now){
    auto boundary=[now](ULONGLONG deadline){return now+1+(deadline-now-1)%1000;};
    ULONGLONG first=0,expires=0;
    int running=0;
    for(const auto& task:visible)if(task.active && task.deadline>now){
        const auto at=boundary(task.deadline);
        if(!first || at<first)first=at;
        if(!expires || task.deadline<expires)expires=task.deadline;
        ++running;
    }
    if(running<3)return first;
    const auto limit=std::min(first+90,expires);
    ULONGLONG wake=first;
    for(const auto& task:visible)if(task.active && task.deadline>now){
        const auto at=boundary(task.deadline);
        if(at<=limit)wake=std::max(wake,at);
    }
    return wake;
}
void Window::table(float y){
    float bottom=h-20;
    g.pill(box(x,y,span,bottom-y),22,t.surface);
    if(page!=Rules) {filters(y);y+=66;}
    else y+=6;
    auto cols=columns(page,span);
    g.rect(box(x+8,y,span-16,38),t.bg);
    const wchar_t* headings[3][6]={{L"进程名称",L"PID",L"协议",L"本地地址",L"远程地址",L"状态"},
        {L"进程名称",L"PID",L"TCP",L"UDP",L"已连接",L"总计"},
        {L"应用",L"远程地址",L"范围",L"规则状态"}};
    for(int i=0;i<(page==Rules?4:6);++i){
        const wchar_t* label=headings[page][i];
        float px=x+cols[i]+(i==0?21:10.f);
        bool highlight=page==Connections && (sort==i || over(Sort+i));
        g.text(label,box(px,y,cols[i+1]-cols[i]-9,38),13,highlight?t.primary:t.muted,Left,true);
        if(page==Connections){
            region(Sort+i,box(px-6,y,cols[i+1]-cols[i]-1,38));
            if(highlight)g.icon(sort==i&&descending?glyph::down:glyph::up,box(px+float(wcslen(label))*13+3,y,14,38),11,t.primary);
        }
    }
    y+=38;
    float avail=bottom-y-52;
    const int oldCapacity=capacity;
    capacity=std::max(1,int(avail/(h<700?41:45)));
    if(capacity>oldCapacity || offset>=count() || fitRestoredRules)fitPage();
    fitRestoredRules=false;
    float rh=avail/capacity;
    int n=std::min(capacity,count()-offset);
    const auto now=page==Rules && offset<int(tasks.size())?pauseClockMs():0;
    if(now && !detail && !hidden){
        const auto visible=std::span(tasks).subspan(offset,std::min(n,int(tasks.size())-offset));
        nextCountdown=countdownWake(visible,now);
    }
    for(int i=0;i<n;i++){
        float topY=y+i*rh;
        if(i) g.line(x+20,std::floor(topY)+.5f,x+span-20,std::floor(topY)+.5f,t.divider);
        row(offset+i,rowBounds(x,topY,span,rh,scale),true,now);
    }
    if(page==Rules && !error.empty()) button(FetchRules,box(x+span-236,h<630?53.f:64.f,228,36),glyph::shield,L"以管理员身份查看规则",2);
    if(!count()){
        auto center=y+avail/2;
        const bool retry=projectionFailed && page!=Rules;
        const bool failed=!error.empty();
        const auto name=retry?L"列表生成失败":failed?(page==Rules?L"规则读取失败":L"连接读取失败"):
            page==Rules?L"暂无拦截规则":L"没有匹配的结果";
        auto description=retry && pendingEdit?L"暂时无法读取搜索文字，请重新输入或按 F5 重试。":
                    retry?L"内存不足，请更换筛选条件或按 F5 重试。":
                    failed?error:page==Rules?wstring(L"打开一条连接的详情，选择要阻止的目标或程序。"):
                    wstring(L"请更换搜索内容或筛选条件。");
        g.icon(page==Rules?glyph::shield:glyph::search,box(x,center-60,span,40),31,t.primary);
        g.text(name,box(x,center-11,span,27),17,t.text,Center,true);
        g.text(description,box(x+10,center+19,span-20,28),14,t.muted,Center);
    }
    float foot=bottom-52;
    g.line(x+18,foot+.5f,x+span-18,foot+.5f,t.divider);
    float statusLeft=x+20;
    if(processFilter.pid && page==Connections){
        button(ResetPid,box(x+16,foot+9,170,34),glyph::close,L"PID "+to_wstring(processFilter.pid),2);
        statusLeft=x+198;
    }
    if(!error.empty() && count()){
        if(!inspectPath.empty()){
            g.text(L"精确路径筛选",box(statusLeft,foot,96,52),13,t.muted);
            statusLeft+=102;
        }
        g.text(error,box(statusLeft,foot,x+span-252-statusLeft,52),13,t.red);
    }
    paintTotals(foot,n);
    float right=x+span;
    button(Prev,box(right-96,foot+8,36,36),glyph::previous,L"",4,offset>0);
    button(Next,box(right-52,foot+8,36,36),glyph::next,L"",4,offset+capacity<count());
}

void Window::paintTotals(float foot,int n){
    if((error.empty() || !count()) && !(processFilter.pid && page==Connections)){
        auto total=(inspectPath.empty()?wstring{}:L"精确路径筛选    ·    ")+L"共 "+to_wstring(count())+(page==Processes?L" 个进程":L" 条记录");
        if(!lastUpdate.empty()) total+=L"     ·     更新于 "+lastUpdate;
        g.text(total,box(x+22,foot,span-256,52),13,t.muted);
    }
    g.text(to_wstring(n?offset+1:0)+L" – "+to_wstring(offset+n)+L"  /  "+to_wstring(count()),
           box(x+span-244,foot,132,52),13,t.muted,Right);
}

// The live table's geometry and interactivity are identical to the last full
// frame. Redraw a small band, including its dividers, on the retained target.
// Ordinary WM_PAINT (including resize, DPI and target loss) always paints all.
void Window::patchTable(std::span<const int> changed,bool cards,bool footer){
    // The model may already point at different rows than the visible frame.
    if(g.beginUpdate()){
        try{
            drawPatch(changed,cards,footer);
            if(g.end())return;
        }catch(const std::bad_alloc&){
            // Scoped clips have unwound. Finish the draw but never reuse it.
            g.end();
            g.release();
        }
    }
    ++paintFailures;
    resetInput();
    invalidate();
}

void Window::drawPatch(std::span<const int> changed,bool cards,bool footer){
    const int n=std::min(capacity,count()-offset);
    const float foot=h-72;
    if(cards && page==Connections && h>=576){
        const float sy=h<630?67.f:84.f,sh=h<680?82.f:98.f;
        g.rect(box(x-2,sy-2,span+4,sh+4),t.bg);
        summaries();
    }
    if(!changed.empty()){
        const float top=page==Processes?(h<630?70.f:86.f):
            (h<576?66.f:h<630?163.f:h<680?181.f:198.f);
        const float y=top+66+38;
        const float rh=(foot-y)/capacity;
        // Both callers supply sorted row indices. Share a clip for nearby
        // changes, but skip untouched rows between distant changes.
        while(!changed.empty()){
            size_t used=1;
            while(used<changed.size() && changed[used]-changed[used-1]<=3)++used;
            const int first=changed.front(),last=changed[used-1];
            changed=changed.subspan(used);
            // Restore fractional edges without touching the header/footer.
            const float start=std::max(std::ceil(y*scale)/scale,y+first*rh-2);
            const float end=std::min(std::floor(foot*scale)/scale,y+(last+1)*rh+2);
            Clip rows(g,{x+4,start,x+span-4,end});
            g.rect(box(x,y-5,span,foot-y+10),t.surface);
            const int from=std::max(0,first-1),until=std::min(n,last+2);
            for(int i=from;i<until;++i){
                const float topY=y+i*rh;
                if(i)g.line(x+20,std::floor(topY)+.5f,x+span-20,std::floor(topY)+.5f,t.divider);
                row(offset+i,rowBounds(x,topY,span,rh,scale),false);
            }
            // Match render(): the separator and focus ring can share pixels.
            const int selectedRow=focus-Row;
            if(selectedRow>=from && selectedRow<until)
                g.border(rowBounds(x,y+selectedRow*rh,span,rh,scale),9,t.primary,2);
        }
    }
    if(footer){
        // The PID chip and paging controls are outside the two text areas.
        const float left=processFilter.pid && page==Connections?x+span-245:x+20;
        Clip totals(g,{left,foot+7,x+span-110,foot+45});
        g.rect(box(x,foot,span,52),t.surface);
        paintTotals(foot,n);
    }
}

void Window::options(){
    const bool compact=h<644;
    float y=compact?63.f:82.f;
    float right=x+span;
    float header=compact?61.f:82.f;
    float stride=compact?59.f:77.f;
    float cardH=header+stride*2+(compact?42:58);
    g.pill(box(x,y,span,cardH),22,t.surface);
    g.icon(glyph::sun,box(x+17,y,37,header),22,t.primary);
    g.text(L"外观",box(x+66,y,90,header),17,t.text,Left,true);
    button(ThemeLight,box(right-242,y+header/2-20,104,40),glyph::sun,L"浅色",darkMode?5:2);
    button(ThemeDark,box(right-127,y+header/2-20,104,40),glyph::moon,L"深色",darkMode?2:5);
    g.line(x+24,y+header+.5f,right-24,y+header+.5f,t.divider);
    float topY=y+header+(compact?4:10);
    g.text(L"主题色",box(x+26,topY,90,30),14,t.text,Left,true);
    g.text(accents[accent].name,box(right-180,topY,154,30),14,t.primary,Right,true);
    float step=(span-38)/8;
    for(int i=0;i<int(accents.size());++i){
        const auto& a=accents[i];
        float cx=x+19+step*(float(i%8)+.5f);
        float cy=topY+(compact?51.f:58.f)+(i/8)*stride;
        float radius=compact?15.f:19.f;
        bool active=i==accent;
        bool hot=over(Swatch+i);
        auto sample=darkMode?a.dark:a.light;
        region(Swatch+i,box(cx-step/2+3,cy-radius-6,step-6,stride-2));
        if(hot)g.pill(box(cx-radius-7,cy-radius-7,2*radius+14,2*radius+14),radius+7,sample,.17f);
        if(active){
            g.dot(cx,cy,radius+5,sample);
            g.dot(cx,cy,radius+3,t.surface);
        }
        g.dot(cx,cy,radius,sample);
        if(active)g.icon(glyph::check,box(cx-radius,cy-radius,radius*2,radius*2),17,darkMode?0x181721:0xffffff);
        g.text(a.name,box(cx-step/2,cy+radius+4,step,22),13,active?sample:t.muted,Center,active);
    }
    y+=cardH+12;
    const float sh=compact?66.f:82.f;
    auto setting=[&](const wchar_t* icon,const wchar_t* label,const wchar_t* caption){
        g.pill(box(x,y,span,sh),20,t.surface);
        g.icon(icon,box(x+18,y,36,sh),21,t.primary);
        g.text(label,box(x+66,y+sh/2-28,355,30),16,t.text,Left,true);
        g.text(caption,box(x+66,y+sh/2+1,span-416,25),13,t.muted);
    };
    setting(glyph::clock,L"刷新间隔",L"仅在连接或进程列表可见时自动刷新");
    for(int i=0;i<4;i++)button(Interval+i,box(right-329+i*78,y+sh/2-20,70,40),nullptr,to_wstring(periods[i])+L" 秒",i==period?2:5);
    y+=sh+12;
    setting(glyph::tray,L"最小化和关闭",L"收起到系统托盘，停止刷新网络列表");
    button(Quit,box(right-153,y+sh/2-20,130,40),glyph::power,L"退出 ICM",5);
    y+=sh+(compact?10.f:19.f);
    g.text(wstring(L"ICM    ")+version+L"    ·    Windows 原生"+edition,box(x+10,y,span-185,28),15,t.text,Left,true);
    button(About,box(right-153,y-3,130,36),glyph::info,L"关于与反馈",5);
    g.text(L"点击托盘图标或再次打开程序即可返回主窗口。退出 ICM 会解除临时阻断，保留防火墙规则。",
           box(x+10,y+29,span-20,23),13,t.muted);
    if(y+84<h)g.text(L"Ctrl + F 搜索     /     F5 刷新     /     Page Up 和 Page Down 翻页     /     Esc 关闭详情",
           box(x+10,y+57,span-20,23),13,t.muted);
}
void Window::aboutPanel(){
    const float dw=std::min(540.f,w-32),dh=394.f;
    const float left=(w-dw)/2,top=(h-dh)/2,x0=left+28,r=left+dw-28;
    region(DetailClose,box(0,0,w,h));
    auto panel=box(left,top,dw,dh);
    region(Nil,panel);
    g.pill(panel,27,t.surface);
    g.logo(box(x0,top+28,52,52),accents[accent].light);
    g.text(L"ICM 网络连接管理器",box(x0+70,top+21,dw-164,36),21,t.text,Left,true);
    g.text(wstring(version)+L"    ·    Windows x64    ·    "+edition,
           box(x0+70,top+56,dw-164,24),14,t.muted);
    button(DetailClose,box(r-28,top+18,36,36),glyph::close,L"",4);
    g.line(x0,top+101,r,top+101,t.divider);
    g.text(L"本次窗口的异常记录",box(x0,top+115,dw-56,26),15,t.text,Left,true);
    const wchar_t* labels[]={L"读取失败",L"绘图失败",L"管理失败"};
    const unsigned counts[]={scanFailures,paintFailures,jobFailures};
    const float step=(dw-46)/3;
    for(int i=0;i<3;++i){
        const float x1=x0+step*i;
        g.pill(box(x1,top+154,step-10,66),16,t.field);
        g.text(labels[i],box(x1+15,top+154,step-40,66),14,t.muted);
        g.text(to_wstring(counts[i]),box(x1+12,top+154,step-39,66),21,
               counts[i]?t.warn:t.primary,Right,true);
    }
    g.text(L"反馈问题",box(x0,top+238,dw-56,26),15,t.text,Left,true);
    g.text(L"复制模板后，可补充复现步骤和实际结果，再发给软件提供者。",
           box(x0,top+267,dw-56,24),14,t.muted);
    g.text(L"模板仅含版本、显示及刷新设置和异常次数。不会自动上传。",
           box(x0,top+291,dw-56,24),14,t.muted);
    button(CopyReport,box(r-158,top+332,158,40),glyph::copy,L"复制反馈模板",1);
}
void Window::dialog(){
    hits.clear();
    g.rect(box(0,0,w,h),0x110e22,.38f);
    if(page==Settings){aboutPanel();return;}
    bool rule=page==Rules && selectedTask<0;
    bool app=page==Processes;
    const auto& c=chosen;
    int temp=temporary(c);
    float dh=rule?330.f:app?352.f:temp>=0?390.f:484.f;
    dh=std::min(h-20,dh);
    float dw=574, l=(w-dw)/2, y=(h-dh)/2;
    region(DetailClose,box(0,0,w,h));
    auto panel=box(l,y,dw,dh);
    region(Nil,panel);
    g.pill(panel,27,t.surface);
    float left=l+27,right=l+dw-27;
    if(rule) g.icon(glyph::shield,box(left,y+20,36,38),28,t.primary);
    else avatar(c,left,y+40,36);
    g.text(rule?L"出站拦截规则":c.name(),box(left+50,y+15,390,46),21,t.text,Left,true);
    button(DetailClose,box(right-30,y+19,36,36),glyph::close,L"",4);
    auto info=[&](float dy,const wchar_t* label,const wstring& s,int copyId=0){
        g.text(label,box(left,y+dy,90,34),14,t.muted);
        g.text(s,box(left+102,y+dy,copyId?381.f:416.f,34),14,t.text);
        if(copyId && !s.empty())button(copyId,box(right-32,y+dy+1,32,32),glyph::copy,L"",4);
    };
    g.line(left,y+69,right,y+69,t.divider);
    if(rule){
        info(80,L"程序路径",selected.path.empty()?(selected.unsupportedScope?L"无法确认":
             selected.allPrograms()?L"所有程序":L"未指定路径，规则含其他限制"):selected.path,selected.path.empty()?0:ClipPath);
        if(selected.unsupportedScope){
            info(115,L"规则范围",L"自定义范围，ICM 无法完整显示");
            info(150,L"规则编号",selected.id);
        }else{
            info(115,L"远程地址",selected.address.empty()?L"所有地址":selected.address,selected.address.empty()?0:ClipAddress);
            info(150,L"协议端口",selected.port?(selected.protocol==6?L"TCP ":L"UDP ")+to_wstring(selected.port):L"所有协议和端口");
        }
        info(185,L"规则状态",selected.enabled?L"已启用":L"已停用");
        g.text(selected.duplicateId?L"多条规则使用同一编号。此项只读，请在 Windows 防火墙中核对。":
               selected.readOnly()?L"此规则为只读，请在 Windows 防火墙中按名称查找并管理。":
               loading || rulesDirty?L"正在更新规则，请关闭详情后重新核对。":
               L"持久规则保存在 Windows 防火墙中，退出 ICM 后依然保留。",box(left,y+220,520,35),13,t.muted);
        if(selected.readOnly())
            button(ClipRuleName,box(right-163,y+267,163,40),glyph::copy,L"复制规则名称",2,!selected.id.empty());
        else button(DeleteRule,box(right-142,y+267,142,40),glyph::remove,L"解除拦截",3,!loading && !rulesDirty);
        return;
    }
    info(77,L"程序路径",c.path().empty()?L"无法读取路径":c.path(),c.path().empty()?0:ClipPath);
    info(111,L"进程 ID",to_wstring(c.pid));
    bool program=c.pid>4 && c.birth && !c.path().empty() && validateRule({{},c.path(),{}}).empty();
    if(app){
        info(145,L"管理范围",L"同一路径下运行的所有程序实例");
        g.text(L"按进程查看时只显示当前 PID 的连接。禁止程序联网会影响其他实例。",
               box(left,y+198,520,38),13,t.muted);
        button(Program,box(left,y+270,176,43),glyph::block,L"禁止程序联网",3,program);
        button(ShowPid,box(right-172,y+270,172,43),glyph::list,L"查看该进程连接",1);
        return;
    }
    info(145,L"协议 / 状态",wstring(c.tcp?L"TCP":L"UDP")+(c.v6?L"  ·  IPv6":L"  ·  IPv4")+L"  ·  "+stateName(c));
    info(179,L"本地地址",localText(c));
    info(213,L"远程地址",remoteText(c),c.remote.empty()?0:ClipAddress);
    g.line(left,y+258,right,y+258,t.divider);
    if(temp>=0){
        g.text(L"此连接已临时阻断。恢复收发后，程序可能需要重新建立连接。",box(left,y+270,520,33),14,t.muted);
        button(Resume,box(right-140,y+322,140,42),glyph::play,L"立即恢复",1);
        return;
    }
    auto direct=c.tcp&&c.state==5 && c.pid>4 && c.birth && !c.remote.empty() &&
                  validateRule({{},{},c.remote}).empty();
    g.text(L"当前连接",box(left,y+267,100,32),15,t.text,Left,true);
    g.text(canPause(c)?L"临时阻断可能导致超时，恢复后应用可能会重连。":
           canTerminate(c)?L"本机或特殊地址连接仅支持终止。":
           c.tcp?L"仅支持可核验的已建立会话，终止仅限 IPv4。":L"UDP 只提供本地端点，无法识别单条远程会话。",
           box(left+90,y+267,430,32),13,t.muted,Right);
    button(Terminate,box(left,y+304,143,40),glyph::disconnect,L"终止连接",3,canTerminate(c));
    button(Pause,box(left+154,y+304,180,40),glyph::pause,L"临时阻断 60 秒",2,canPause(c));
    g.text(L"持久出站规则",box(left,y+358,150,35),15,t.text,Left,true);
    g.text(L"规则会保留到手动解除，可能影响其他连接。",box(left+142,y+358,378,35),13,t.muted,Right);
    button(Target,box(left,y+402,196,42),nullptr,L"禁止该程序连接此 IP 和端口",1,direct&&program);
    button(Ip,box(left+206,y+402,147,42),nullptr,L"全局禁止该 IP",5,direct);
    button(Program,box(left+363,y+402,157,42),nullptr,L"禁止程序联网",5,program);
}

bool Window::render(){
    hits.clear();
    nextCountdown=0;
    bool compact=w<1040;
    rail=compact?86.f:180.f;
    x=rail+(compact?7.f:17.f);
    span=w-x-(compact?14.f:24.f);
    if(!g.begin(t.bg))return false;
    try{
        drawFrame();
        return true;
    }catch(const std::bad_alloc&){
        g.end();
        g.release();
        hits.clear();
        return false;
    }
}
void Window::drawFrame(){
    navigation();
    top();
    if(page==Settings) options();
    else if(page==Connections){
        if(h>=576){
            summaries();
            table(h<630?163.f:h<680?181.f:198.f);
        }else table(66);
    }else if(page==Rules){
        g.text(L"临时阻断到期自动解除。这里只管理 ICM 创建的出站规则。",box(x+3,h<630?53.f:64.f,span-255,36),14,t.muted);
        if(!error.empty() && tasks.empty()){
            float sy=h<630?101.f:115.f;
            float cy=(sy+h-20)/2,cx=x+span/2;
            g.pill(box(x,sy,span,h-sy-20),22,t.surface);
            g.dot(cx,cy-78,33,t.selected);
            g.icon(glyph::shield,box(cx-23,cy-101,46,46),30,t.onSelected);
            g.text(L"查看持久拦截规则",box(x,cy-31,span,36),20,t.text,Center,true);
            g.text(error,box(x+8,cy+10,span-16,26),14,t.muted,Center);
            button(FetchRules,box(cx-108,cy+58,216,42),glyph::shield,L"以管理员身份查看规则",1);
        }else table(h<630?101.f:115.f);
    }else table(h<630?70.f:86.f);
    if(detail) dialog();
    if(!toast.empty()){
        float tw=std::min(550.f,std::max(290.f,float(toast.size())*14+78));
        // At minimum height the full connection dialog extends into the
        // usual notice area. Move only the notice, keeping buttons stationary.
        const bool tight=h<550 && detail && page==Connections && temporary(chosen)<0;
        auto r=box((w-tw)/2,h-(tight?54.f:69.f),tw,48);
        g.pill(r,14,t.text);
        g.text(toast,box(r.left+18,r.top,tw-63,48),14,t.surface);
        region(CloseToast,r);
        g.icon(glyph::close,box(r.right-44,r.top,40,48),14,t.surface);
    }
    if(focus && !hasControl(focus))focus=Nil;
    if(focus){
        for(const auto& item:hits)if(item.id==focus && width(item.region)<w)g.border(item.region,9,t.primary,2);
    }
}
} // namespace icm
