#pragma once
#include "palette.h"
#include "actions.h"
#include "firewall.h"
#include "model.h"
#include "tray.h"
#include <vector>

namespace icm {
using std::wstring;
using std::to_wstring;
constexpr int periods[]={1,2,5,10};
enum Page { Connections, Processes, Rules, Settings };
enum Id {
    Nil=0, Nav=10, ToTray=20, Quit, Toggle, Refresh, Clear, Search, Prev, Next,
    DetailClose, ClipAddress, ClipPath, Terminate, Pause, Target, Program, Ip, ShowPid,
    DeleteRule, Resume, ResetPid, ThemeLight, ThemeDark, CloseToast, FetchRules, About, CopyReport,
    Interval=60, Filter=70, Sort=80, Swatch=90, Row=110
};
static_assert(CopyReport<Interval && Sort+6<=Swatch && Swatch+accents.size()<=Row);
struct Hit { Box region; int id; };
struct Task { Job job; ULONGLONG since{}; };

struct Window {
    HWND win{},edit{};
    HFONT font{};
    HBRUSH editBrush{};
    HANDLE host{},pending{};
    Canvas g;
    Theme t=palette(0,false);
    float w=1180,h=746,scale=1,rail{},x{},span{};
    bool darkMode{},frozen{},hidden{},detail{},editing{},descending{},loading{};
    int accent=0,period=1,filter=0,sort=-1,offset{},capacity=1,hover{},pressed{},focus{},wheel{};
    unsigned pid{};
    Page page=Connections;
    Box editBox{};
    std::vector<Hit> hits;
    std::vector<Connection> source;
    std::vector<Rule> rules;
    std::vector<Task> tasks;
    View view;
    Connection chosen;
    Rule selected;
    wstring query,toast,error,lastUpdate,inspectPath;
    unsigned scanFailures{},paintFailures{},jobFailures{};
    wstring report() const;
    void aboutPanel();
    int selectedTask=-1;
    ~Window();
    int count() const;
    int temporary(const Connection& c) const;
    int hit(float xPos,float yPos) const;
    bool over(int id) const {return hover==id || focus==id;}
    void button(int id,Box r,const wchar_t* symbol,const wstring& label,int style=0,bool enabled=true);
    void region(int id, Box r);
    void render();
    // Eligible only for an already painted live table with unchanged geometry.
    bool canPatch() const;
    void patchTable(const std::vector<int>& changed, bool cards, bool footer);
    void paintTotals(float foot,int n);
    void setHover(int id);
    void navigation();
    void top();
    void summaries();
    void filters(float y);
    void table(float y);
    void row(int pos,Box r,bool recordHit=true);
    void dialog();
    void options();
    void badge(Box r,const wstring& title,Color text,Color bg);
    void avatar(const Connection& c,float left,float y,float size);
    void notice(wstring text);
    void copy(const wstring& s);
    void invalidate();
    void syncEdit();
    void find();
    void theme();
    void refresh(bool periodic=false);
    void rebuild();
    void updateSnapshot(std::vector<Connection> next,bool periodic);
    View makeView(const std::vector<Connection>& data) const;
    void setPeriod();
    void show();
    void hide();
    void resize();
    void choose(int id);
    void go(Page newPage,unsigned onlyPid=0);
    void activate(Op op);
    void closeDialog();
    void checkJobs();
    void key(int vk);
    LRESULT onMessage(UINT msg, WPARAM wp, LPARAM lp);
};
int runWindow(DWORD hostPid, const wstring& inspect);
#ifdef ICM_PREVIEW
int preview();
#endif
}
