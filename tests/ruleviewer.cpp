// Run the real bilingual viewer state machine without creating dialogs,
// elevating helpers or touching the Windows firewall.
#include "../src/actions.h"
#include "../src/ruleviewer.h"
#include "rule-fixture.h"
#include "allocation-failure.h"
#include <commctrl.h>
#include <shellapi.h>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <string_view>
#include <utility>

namespace {
using namespace icm;
constexpr wchar_t firstId[]=L"{31415926-5358-9793-2384-626433832795}";
constexpr wchar_t secondId[]=L"{31415926-5358-9793-2384-626433832796}";
enum class Refresh { Stable, Reorder, Missing, HiddenConflict, VisibleConflict };
enum class Failure { None, FirstView, CopyId, Redraw };
struct Fixture {
    Failure failure{};
    bool english{}, duplicate{}, readFailure{}, dialogFailure{}, messageFailure{};
    unsigned reads{}, views{}, removes{}, messages{};
    int outcome{};
    Refresh refresh{};
    std::size_t expectedIndex{};
    std::vector<Rule> rows;
} test;
DWORD launchError{};
BOOL noLaunch(SHELLEXECUTEINFOW*) {
    if(!launchError)std::abort();
    SetLastError(launchError);
    return FALSE;
}
int noMessage(HWND, LPCWSTR body, LPCWSTR title, UINT flags) {
    ++test.messages;
    assert(body && *body && title && *title);
    assert(bool(flags & MB_ICONERROR)==(test.readFailure || test.dialogFailure || test.failure!=Failure::None));
    if(test.failure!=Failure::None){
        assert(wcsstr(body,test.english?L"Not enough memory":L"内存不足"));
        assert(wcsstr(title,test.english?L"Persistent blocks":L"持久拦截规则"));
        assert(!wcsstr(body,firstId) && !wcsstr(body,L"demo.exe"));
    }
    return test.messageFailure ? 0 : IDOK;
}
HRESULT noDialog(const TASKDIALOGCONFIG* current, int* choice, int*, BOOL*) {
    if(test.dialogFailure)return E_FAIL;
    assert(current && current->nDefaultButton==IDCLOSE);
    ++test.views;
    const auto index=test.expectedIndex;
    assert(index<test.rows.size());
    auto& rule=test.rows[index];
    const std::wstring_view text(current->pszContent);
    assert(text.find(rule.id)!=text.npos);
    assert(text.find(test.english?L"ID    ":L"编号")!=text.npos);
    const bool conflict=text.find(test.english?L"share this ID":L"同一编号")!=text.npos;
    assert(conflict==test.duplicate);
    const bool all=text.find(test.english?L"All programs":L"所有程序")!=text.npos;
    assert(all==(rule.path.empty() && !rule.customScope && !rule.unsupportedScope));
    if(!rule.path.empty())assert(text.find(rule.path)!=text.npos);
    if(rule.path.empty() && rule.customScope && !rule.unsupportedScope){
        assert(text.find(test.english?L"No program path specified":L"未指定路径")!=text.npos);
        assert(text.find(test.english?L"additional restrictions":L"额外限制")!=text.npos);
    }
    if(rule.unsupportedScope){
        assert(text.find(test.english?L"All remote addresses":L"所有远程地址")==text.npos);
        assert(text.find(test.english?L"All protocols and ports":L"全部协议和端口")==text.npos);
    }
    bool remove=false;
    for(UINT i=0;i<current->cButtons;++i)remove|=current->pButtons[i].nButtonID==103;
    assert(remove==(!test.duplicate && !rule.readOnly()));
    // Even a spurious remove result on a read-only entry must be ignored.
    if(test.reads>1)*choice=IDCLOSE;
    else if(index+1<test.rows.size()){++test.expectedIndex;*choice=102;}
    else *choice=103;
    if(test.failure==Failure::CopyId)denyAfter=0;
    return S_OK;
}
}
namespace icm {
std::vector<Rule> listRules(std::wstring& error) {
    ++test.reads;
    if(test.readFailure)error=L"simulated failure";
    auto result=fixtureRules(test.rows);
    if(test.failure==Failure::FirstView || (test.failure==Failure::Redraw && test.reads==2))denyAfter=0;
    return result;
}
int manage(int argc,wchar_t** args,bool english) {
    assert(argc==4 && english==test.english && !test.duplicate);
    assert(args[2]==std::to_wstring(static_cast<unsigned>(Op::Remove)));
    assert(args[3]==test.rows.back().id && !test.rows.back().readOnly());
    assert(!test.removes);
    ++test.removes;
    if(!test.outcome)test.rows.clear();
    else if(test.refresh==Refresh::Missing){
        test.rows.pop_back();
        test.expectedIndex=0;
    }else if(test.refresh!=Refresh::Stable){
        std::swap(test.rows[0],test.rows[1]);
        // B is now first. Keep B only when it is still unique, otherwise
        // fall back to the old position, which now contains A.
        if(test.refresh==Refresh::Reorder)test.expectedIndex=0;
        if(test.refresh==Refresh::HiddenConflict)test.rows.front().duplicateId=true;
        if(test.refresh==Refresh::VisibleConflict)test.rows.push_back(test.rows.front());
    }
    return test.outcome;
}
}
#define InitCommonControlsEx(p) ((void)(p))
#define TaskDialogIndirect noDialog
#define MessageBoxW noMessage
#define ShellExecuteExW noLaunch
#include "../src/ruleviewer.cpp"

int main() {
    HANDLE viewer{};
    bool cancelled{};
    for(DWORD code:{DWORD(ERROR_CANCELLED),DWORD(ERROR_ACCESS_DENIED)}){
        launchError=code;
        assert(!openRuleViewer(nullptr,viewer,cancelled).empty() && !viewer);
        assert(cancelled==(code==ERROR_CANCELLED));
    }
    launchError=0;
    const Rule ordinary{firstId,L"C:\\Programs\\demo.exe",L"192.0.2.1",443,6,true};
    const auto sameName=fixtureRules({Rule{L"AbC"},Rule{L"aBc"},ordinary});
    assert(sameName[0].duplicateId && sameName[1].duplicateId && !sameName[2].duplicateId);
    for(bool english:{false,true}){
        for(auto failure:{Failure::FirstView,Failure::CopyId,Failure::Redraw}){
            test={};test.english=english;test.failure=failure;
            test.rows={ordinary};test.outcome=2;
            assert(runRuleViewer(english)==1 && denyAfter==-1 && test.messages==1);
            assert(test.views==unsigned(failure!=Failure::FirstView));
            assert(test.removes==unsigned(failure==Failure::Redraw));
            assert(test.reads==1+test.removes && test.rows.size()==1);
        }
        for(int scope:{0,1,2}){
            test={};test.english=english;
            test.rows={{firstId,L"",L"192.0.2.1",0,0,true,scope==1,scope==2}};
            assert(runRuleViewer(english)==0 && test.removes==unsigned(scope==0));
            assert(test.views==1);
        }
        for(int outcome:{1,2})for(auto refresh:{Refresh::Reorder,Refresh::Missing,
                                                Refresh::HiddenConflict,Refresh::VisibleConflict}){
            test={};test.english=english;test.outcome=outcome;test.refresh=refresh;
            test.rows={ordinary,ordinary};
            test.rows.back().id=secondId;
            assert(runRuleViewer(english)==0);
            assert(test.removes==1 && test.reads==2 && test.views==3 && !test.messages);
        }
        for(bool duplicate:{false,true})for(int scope:{0,1,2})for(int outcome:{0,1,2}){
            test={};test.english=english;test.duplicate=duplicate;test.outcome=outcome;
            auto other=ordinary;
            if(!duplicate)other.id=secondId;
            other.port=8443;
            other.customScope=scope==1;
            other.unsupportedScope=scope==2;
            test.rows={ordinary,other};
            assert(runRuleViewer(english)==0);
            const bool attempt=!duplicate && !scope;
            assert(test.removes==unsigned(attempt) && test.reads==1u+attempt);
            assert(test.messages==unsigned(attempt && outcome==0));
        }
        // Only one rule was returned. A different, filtered entry has the
        // same display name and must keep this one read-only.
        test={};test.english=english;test.duplicate=true;
        test.rows={ordinary};
        test.rows.front().duplicateId=true;
        assert(runRuleViewer(english)==0);
        assert(test.reads==1 && test.views==1 && !test.removes && !test.messages);
        for(int failure:{0,1,2,3}){
            test={};test.english=english;
            test.readFailure=failure==1;
            test.dialogFailure=failure==2;
            test.messageFailure=failure==3;
            if(test.readFailure || test.dialogFailure)test.rows={ordinary};
            assert(runRuleViewer(english)==(failure?1:0));
            assert(test.messages==1 && test.removes==0);
        }
    }
    std::puts("PASS: 68 bilingual viewer cases, reordered lists, duplicate IDs, scopes, removal, cancellation and failures");
    std::puts("PASS: 6 bilingual allocation failures at first display, ID copy and redraw after cancellation");
}
