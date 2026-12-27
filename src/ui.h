#pragma once
#include "palette.h"
#include "actions.h"
#include "firewall.h"
#include "model.h"
#include "tray.h"
#include <span>
#include <string_view>
#include <vector>

namespace icm {
using std::wstring;
using std::to_wstring;
constexpr int periods[]={1,2,5,10};
enum Page { Connections, Processes, Rules, Settings };
enum class PendingKind { RuleChange, Terminate, Viewer };
enum class NoticeLevel { Normal, Cancelled, Failed, PauseFailed };
enum Id {
    Nil=0, Nav=10, ToTray=20, Quit, Toggle, Refresh, Clear, Search, Prev, Next,
    DetailClose, ClipAddress, ClipPath, ClipRuleName, Terminate, Pause, Target, Program, Ip, ShowPid,
    DeleteRule, Resume, ResetPid, ThemeLight, ThemeDark, CloseToast, FetchRules, About, CopyReport,
    Interval=60, Filter=70, Sort=80, Swatch=90, Row=110
};
static_assert(CopyReport<Interval && Sort+6<=Swatch && Swatch+accents.size()<=Row);
struct Hit { Box region; int id; };
struct Task {
    Job job;
    bool active{};
    ULONGLONG deadline{};
};

struct Window {
    HWND win{},edit{};
    WPARAM lastOpenRequest{};
    UINT_PTR noticeTimer{};
    ULONGLONG noticeDeadline{}, nextCountdown{},paintDeadline{};
    NoticeLevel noticeLevel{};
    bool pendingEdit{},writingEdit{};
    HFONT font{};
    int fontHeight{};
    HBRUSH editBrush{};
    HANDLE host{},pending{};
    PendingKind pendingKind=PendingKind::RuleChange;
    Canvas g;
    Theme t=palette(0,false);
    float w=1180,h=746,scale=1,rail{},x{},span{};
    bool darkMode{},frozen{},hidden{},closing{},detail{},editing{},descending{},loading{},rulesDirty{};
    bool launching{},refreshFrozen{},fitRestoredRules{},projectionFailed{};
    bool hiding{},reopen{},deferredRestore{};
    wstring reopenPath;
    unsigned dialogSerial{};
    int accent=0,period=1,filter=0,sort=-1,offset{},capacity=1,hover{},pressed{},focus{},wheel{};
    int countBeforeHide{},savedRuleOffset{},savedRuleCapacity{};
    UINT pressButton{};
    Connection processFilter;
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
    wstring deferredInspect;
    wstring snapshotError,snapshotUpdate;
    unsigned scanFailures{},paintFailures{},jobFailures{};
    wstring report() const;
    void aboutPanel();
    int selectedTask=-1;
    ~Window();
    int count() const;
    int temporary(const Connection& c) const;
    int hit(float xPos,float yPos) const;
    bool hasControl(int id) const;
    void cancelPress();
    void resetInput();
    void fitPage();
    bool over(int id) const {return hover==id || focus==id;}
    void button(int id,Box r,const wchar_t* symbol,const wstring& label,int style=0,bool enabled=true);
    void region(int id, Box r);
    [[nodiscard]] bool render();
    void drawFrame();
    // Eligible only for an already painted live table with unchanged geometry.
    bool canPatch(bool periodic=false) const;
    void patchTable(std::span<const int> changed, bool cards, bool footer);
    void drawPatch(std::span<const int> changed, bool cards, bool footer);
    void paintTotals(float foot,int n);
    void setHover(int id);
    void navigation();
    void top();
    void summaries();
    void filters(float y);
    void table(float y);
    void row(int pos,Box r,bool recordHit=true,ULONGLONG now=0);
    void dialog();
    void options();
    void badge(Box r,const wstring& title,Color text,Color bg);
    void avatar(const Connection& c,float left,float y,float size);
    void notice(std::wstring_view text,NoticeLevel level=NoticeLevel::Normal);
    DWORD noticeWait(ULONGLONG now);
    DWORD paintWait(ULONGLONG now);
    DWORD countdownWait(ULONGLONG now);
    void copy(const wstring& s);
    void invalidate();
    void syncEdit();
    void deferEdit();
    bool writeEdit(const wstring& text);
    bool readEdit();
    void find();
    void theme();
    void refresh(bool periodic=false);
    void refreshView(bool periodic);
    void rebuild();
    void updateSnapshot(std::vector<Connection> next,bool periodic);
    View makeView(const std::vector<Connection>& data) const;
    void setPeriod();
    void show(wstring path={});
    void destroy();
    void hide();
    void resize();
    void choose(int id);
    bool go(Page newPage,const Connection* process=nullptr,wstring path={});
    void activate(Op op);
    bool awaitingConfirmation() const;
    bool finishLaunch(std::wstring_view why,bool cancelled=false);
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
