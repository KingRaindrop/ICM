#include "ui.h"
#include "tray.h"
#include "ruleviewer.h"
#include <shellapi.h>
#include <new>
#include <string_view>

#ifdef ICM_PREVIEW
namespace icm { int soak(const wchar_t* seconds); }
#endif

int WINAPI wWinMain(HINSTANCE,HINSTANCE,PWSTR,int) {
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
    int argc{};
    auto argv=CommandLineToArgvW(GetCommandLineW(),&argc);
    if(!argv)return 1;
    std::wstring_view mode=argc>1?argv[1]:L"";
    int code=1;
    if(mode==L"--exit" && argc==2){
        code=icm::requestTrayExit();
    }else if(argc==1 || (mode==L"--tray" && argc==2)){
        code=icm::runTray(mode==L"--tray");
    }else if(mode==L"--inspect" && argc==3){
        code=icm::runInspect(argv[2]);
    }else{
        HRESULT hr=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED|COINIT_DISABLE_OLE1DDE);
        if(mode==L"--window" && (argc==3 || argc==4)){
            try{
                std::wstring path(argc==4?argv[3]:L"");
                DWORD pid{};
                auto host=FindWindowW(icm::trayClass,nullptr);
                if((argc==3 || icm::validInspectPath(path)) && host &&
                   GetWindowThreadProcessId(host,&pid) && std::to_wstring(pid)==argv[2])
                    code=icm::runWindow(pid,path);
            }catch(const std::bad_alloc&){
                // Return failure so the tray's startup watcher can notify the user.
                code=1;
            }
        }else if(mode==L"--manage")code=icm::manage(argc,argv);
        else if((mode==L"--rules" || mode==L"--rules-en") && argc==2)
            code=icm::runRuleViewer(mode==L"--rules-en");
#ifdef ICM_PREVIEW
        else if(mode==L"--preview")code=icm::preview();
        else if(mode==L"--soak" && argc==3 && SUCCEEDED(hr))code=icm::soak(argv[2]);
#endif
        if(SUCCEEDED(hr))CoUninitialize();
    }
    LocalFree(argv);
    return code;
}
