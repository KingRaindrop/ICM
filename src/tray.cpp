#include "tray.h"

#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <string>
#include <algorithm>
#include <memory>
#include <new>
#include <utility>
#include <vector>

namespace icm {
namespace {
constexpr ULONG_PTR inspectMessage=0x49434D01;
constexpr size_t maxPathChars=30000;
constexpr DWORD imageCapacity=32768;
constexpr auto closingProperty=L"ICM.Network.Tray.Closing.1" ICM_CHANNEL;

bool sameImage(HWND window) {
    DWORD pid{};
    if (!window || !GetWindowThreadProcessId(window, &pid)) return false;
    std::unique_ptr<void,decltype(&CloseHandle)> process(
        OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid),CloseHandle);
    if (!process) return false;
    // Most paths fit in the usual Win32 buffer. Only a long peer path
    // can match a long local path, so grow both buffers on demand.
    wchar_t local[MAX_PATH*2];
    std::unique_ptr<wchar_t[]> paths;
    DWORD capacity=MAX_PATH;
    auto other=local;
    DWORD count=capacity;
    if (!QueryFullProcessImageNameW(process.get(),0,other,&count)) {
        if (GetLastError()!=ERROR_INSUFFICIENT_BUFFER) return false;
        capacity=count=imageCapacity;
        paths.reset(new(std::nothrow) wchar_t[capacity*2]);
        if (!paths) return false;
        other=paths.get();
        if (!QueryFullProcessImageNameW(process.get(),0,other,&count)) return false;
    }
    if (!count || count>=capacity) return false;
    auto self=other+capacity;
    auto matches=[&](DWORD n) {
        return n==count && n<capacity && CompareStringOrdinal(self,n,other,count,TRUE)==CSTR_EQUAL;
    };
    if (matches(GetModuleFileNameW(nullptr,self,capacity))) return true;
    // The module name may preserve the launcher's extended path prefix.
    // Only a mismatch needs the second process query in Win32 path format.
    DWORD length=capacity;
    return QueryFullProcessImageNameW(GetCurrentProcess(),0,self,&length) && matches(length);
}

constexpr UINT trayEvent = WM_APP + 1, openWindow = WM_APP + 10, closeWindow = WM_APP + 11;
enum class Delivery { Accepted, Rejected, Closing, Unavailable, TimedOut };

Delivery sendActivation(HWND dest, UINT message, WPARAM wp, LPARAM lp, UINT timeout) {
    DWORD_PTR reply{};
    SetLastError(ERROR_SUCCESS);
    if (SendMessageTimeoutW(dest, message, wp, lp, SMTO_ABORTIFHUNG|SMTO_ERRORONEXIT|SMTO_BLOCK,
                            timeout, &reply)) {
        if (reply==openUnavailable) return Delivery::Closing;
        return message==WM_COPYDATA && !reply ? Delivery::Rejected : Delivery::Accepted;
    }
    // A timeout can be reported even when the receiving procedure has begun.
    const DWORD error=GetLastError();
    return !error || error==ERROR_TIMEOUT ? Delivery::TimedOut : Delivery::Unavailable;
}

Delivery forwardInspect(HWND dest, HWND sender, const std::wstring& path, UINT timeout, DWORD request=0) {
    // The launcher uses the original tag. On the x64 host-to-window hop the
    // upper half identifies one user action across all its delivery attempts.
    static_assert(sizeof(ULONG_PTR)==8);
    COPYDATASTRUCT data{inspectMessage|(ULONG_PTR(request)<<32),static_cast<DWORD>((path.size()+1)*sizeof(wchar_t)),
                        const_cast<wchar_t*>(path.c_str())};
    return sendActivation(dest, WM_COPYDATA, reinterpret_cast<WPARAM>(sender),
                          reinterpret_cast<LPARAM>(&data), timeout);
}

constexpr UINT inspectAccepted = WM_APP + 13, inspectRejected = WM_APP + 14;
constexpr UINT forgetChild = WM_APP + 17;
constexpr UINT activationWait = 50;

// The tray host has no renderer, snapshot, worker thread or periodic timer.
// The UI is a disposable child process, so closing it returns all of its memory.
struct Host {
    HWND window{};
    NOTIFYICONDATAW icon{};
    UINT taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    unsigned retries{}, openRetries{};
    bool iconReady{}, iconV4{};
    bool registering{}, taskbarChanged{}, closing{};
    UINT_PTR iconTimer{}, openTimer{}, nextTimer{};
    DWORD request{};
    bool checkingStartup{}, startupInspect{}, uncertain{};
    HANDLE child{};
    std::wstring inspect;
    DWORD pid{};
    LPARAM lastNotice{-1};
    struct Retired { DWORD pid; LPARAM last; };
    std::vector<Retired> retired;

    void retireChild() try {
        // Synchronous launches can overtake several queued pause warnings.
        // Each exited process gets its own queue boundary, even on PID reuse.
        retired.push_back({pid,lastNotice});
        if (!PostMessageW(window,forgetChild,pid,0)) retired.pop_back();
    } catch (const std::bad_alloc&) {
        // Do not accept a stale PID without a matching queue boundary.
    }

    auto retiredChild(WPARAM owner) {
        return std::find_if(retired.begin(),retired.end(),
                            [owner](const Retired& entry){return entry.pid==owner;});
    }

    UINT_PTR armTimer(UINT delay) {
        // KillTimer does not remove queued messages. Both retry paths must
        // use fresh IDs, including across repeated Explorer restarts.
        if (++nextTimer==0) ++nextTimer;
        return SetTimer(window,nextTimer,delay,nullptr) ? nextTimer : 0;
    }

    void installIcon() {
        if (closing) return;
        // Shell calls may dispatch another TaskbarCreated. Defer the new
        // registration to the bounded retry path instead of nesting calls.
        if (registering) { taskbarChanged=true; return; }
        registering=true;
        if (iconTimer) KillTimer(window,iconTimer);
        iconTimer=0;
        const bool added = Shell_NotifyIconW(NIM_ADD, &icon) ||
                           (!closing && Shell_NotifyIconW(NIM_MODIFY, &icon));
        if (added && !closing) {
            icon.uVersion = NOTIFYICON_VERSION_4;
            iconV4 = Shell_NotifyIconW(NIM_SETVERSION, &icon) != FALSE;
        }
        registering=false;
        iconReady = added && !taskbarChanged && !closing;
        taskbarChanged=false;
        if (iconReady) {
            retries = 0;
        } else if (!closing && ++retries <= 3) {
            // Explorer may not yet be ready when it broadcasts TaskbarCreated.
            iconTimer=armTimer(1200);
        }
    }

    // Retry an exhausted registration on user activity, never by polling.
    void ensureIcon() {
        if (iconReady || iconTimer || registering || closing) return;
        retries = 0;
        installIcon();
    }

    HWND childWindow() const {
        if (!child || WaitForSingleObject(child, 0) != WAIT_TIMEOUT) return nullptr;
        HWND found = nullptr;
        while ((found = FindWindowExW(nullptr, found, appClass, nullptr))) {
            DWORD owner{};
            GetWindowThreadProcessId(found, &owner);
            if (owner == pid) return found;
        }
        return nullptr;
    }

    void cancelOpen() {
        if (openTimer) KillTimer(window,openTimer);
        openTimer=0;
        openRetries=0;
        checkingStartup=startupInspect=uncertain=false;
        if (inspect.capacity()>MAX_PATH) std::wstring{}.swap(inspect);
        else inspect.clear();
    }

    bool schedule() {
        if (openRetries>=16) return false;
        openTimer=armTimer(250u << (openRetries/4));
        if (!openTimer) return false;
        ++openRetries;
        return true;
    }

    void launch() try {
        wchar_t local[MAX_PATH];
        std::unique_ptr<wchar_t[]> extended;
        auto path=local;
        DWORD n=GetModuleFileNameW(nullptr,path,MAX_PATH);
        if (n==MAX_PATH) {
            extended.reset(new wchar_t[imageCapacity]);
            path=extended.get();
            n=GetModuleFileNameW(nullptr,path,imageCapacity);
        }
        if (!n || n>=imageCapacity) {
            cancelOpen();
            MessageBoxW(window, L"无法获取 ICM 程序路径。", L"ICM", MB_ICONERROR);
            return;
        }
        std::wstring command;
        command.reserve(n+inspect.size()+32);
        command.append(L"\"").append(path,n).append(L"\" --window ").append(std::to_wstring(GetCurrentProcessId()));
        // The only executable here is this ICM binary. The validated path is
        // passed as a single inert argument and may never contain a quote.
        if (!inspect.empty()) command.append(L" \"").append(inspect).append(L"\"");
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        if (!CreateProcessW(path, command.data(), nullptr, nullptr, FALSE, 0, nullptr,
                            nullptr, &si, &pi)) {
            cancelOpen();
            MessageBoxW(window, L"无法打开 ICM 窗口，请检查程序路径和运行权限。", L"ICM", MB_ICONERROR);
            return;
        }
        const bool inspection=!inspect.empty();
        cancelOpen();
        CloseHandle(pi.hThread);
        child = pi.hProcess;
        pid = pi.dwProcessId;
        AllowSetForegroundWindow(pid);
        // CreateProcess can succeed before the window fails to initialize.
        // Observe startup briefly without ever launching a replacement here.
        checkingStartup=true;
        startupInspect=inspection;
        if (!schedule()) reportFailure();
    } catch (const std::bad_alloc&) {
        // A forwarding launcher may already have received ReplyMessage(TRUE).
        // Clear the failed request and provide feedback even without an icon.
        cancelOpen();
        MessageBoxW(window,L"内存不足，未能打开 ICM 窗口，请稍后重试。",L"ICM",MB_ICONERROR);
    }

    void reportFailure(bool unconfirmed=false) {
        // Never put a selected application path in a shell notification.
        auto note = icon;
        note.uFlags = NIF_INFO;
        note.dwInfoFlags = NIIF_WARNING;
        const bool inspection=startupInspect || !inspect.empty();
        if (unconfirmed) {
            wcscpy_s(note.szInfoTitle, L"ICM · 未收到窗口确认");
            wcscpy_s(note.szInfo, !inspection ? L"窗口已关闭。如需打开，请稍后点击托盘图标重试。"
                : L"窗口已关闭。如需查看所选程序的连接，请稍后右键重试。");
        } else if (checkingStartup && child) {
            wcscpy_s(note.szInfoTitle, L"ICM · 无法确认窗口状态");
            wcscpy_s(note.szInfo, !inspection ? L"已请求启动 ICM。如果窗口没有出现，请稍后点击托盘图标重试。"
                : L"已请求启动 ICM。如果窗口没有出现，请确认文件仍存在，稍后再次右键查看。");
        } else {
            wcscpy_s(note.szInfoTitle, L"ICM · 未能打开窗口");
            wcscpy_s(note.szInfo, !inspection ? L"请稍后点击托盘图标，重新打开 ICM。"
                : L"未能显示所选程序的连接。请确认文件仍存在，稍后再次右键查看。");
        }
        cancelOpen();
        if (!iconReady || !Shell_NotifyIconW(NIM_MODIFY, &note)) MessageBeep(MB_ICONWARNING);
    }

    void attemptOpen() {
        if (child && WaitForSingleObject(child, 0) == WAIT_OBJECT_0) {
            DWORD exitCode=1;
            GetExitCodeProcess(child,&exitCode);
            retireChild();
            lastNotice=-1;
            CloseHandle(child);
            child = nullptr;
            // The user may have closed a window after it handled a message
            // but before its acknowledgement reached the host.
            if (checkingStartup || uncertain) {
                if (exitCode) reportFailure();
                else if (uncertain) reportFailure(true);
                else cancelOpen();
                return;
            }
        }
        if (checkingStartup) {
            // A legacy window or a lost receipt is confirmed by the first
            // show, never by a handle still inside a failing WM_CREATE.
            if (auto ui=childWindow(); ui && IsWindowVisible(ui)) cancelOpen();
            else if (!schedule()) reportFailure();
            return;
        }
        if (!child) {
            launch();
            return;
        }
        AllowSetForegroundWindow(pid);
        if (HWND ui = childWindow()) {
            auto result=inspect.empty() ? sendActivation(ui,openWindow,request,reinterpret_cast<LPARAM>(window),activationWait)
                                        : forwardInspect(ui,window,inspect,activationWait,request);
            if (result==Delivery::Accepted) {cancelOpen();return;}
            if (result==Delivery::Rejected) {reportFailure();return;}
            if (result==Delivery::TimedOut) uncertain=true;
            // Both UI handlers check the receipt before returning Closing.
            // Only an unapplied request can be retried after the UI exits.
            if (result==Delivery::Closing) uncertain=false;
        }
        // Handle an activation arriving between DestroyWindow and process exit.
        // Never start a duplicate while the original child is still alive.
        // Give slow startups up to 15 s of timer delays. Also stop on timer
        // allocation failure so neither case leaves an invisible request.
        if (!schedule()) reportFailure();
    }

    void show(std::wstring path={}) {
        if (closing) return;
        cancelOpen();
        if (++request==0) ++request;
        const auto current=request;
        inspect=std::move(path);
        ensureIcon();
        // A nested activation already owns the latest path and its timer.
        if (!closing && current==request) attemptOpen();
    }

    void menu(POINT point) {
        if (point.x == -1 && point.y == -1) GetCursorPos(&point);
        HMENU popup = CreatePopupMenu();
        if (!popup) return;
        AppendMenuW(popup, MF_STRING, 1, L"打开 ICM(&O)");
        AppendMenuW(popup, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(popup, MF_STRING, 2, L"退出(&X)");
        SetMenuDefaultItem(popup, 1, FALSE);
        SetForegroundWindow(window);
        UINT command = TrackPopupMenu(popup, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_BOTTOMALIGN,
                                      point.x, point.y, 0, window, nullptr);
        DestroyMenu(popup);
        PostMessageW(window, WM_NULL, 0, 0);
        if (command == 1) show();
        if (command == 2) DestroyWindow(window);
    }

    void close() {
        if (closing) return;
        closing=true;
        cancelOpen();
        if (iconTimer) KillTimer(window,iconTimer);
        iconTimer=0;
        Shell_NotifyIconW(NIM_DELETE, &icon);
        if (HWND ui = childWindow()) PostMessageW(ui, closeWindow, 0, 0);
        if (child) CloseHandle(child);
        child = nullptr;
    }
};

LRESULT CALLBACK trayProc(HWND hwnd, UINT message, WPARAM wp, LPARAM lp) {
    auto host = reinterpret_cast<Host*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        host = static_cast<Host*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        host->window = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(host));
    }
    if (!host) return DefWindowProcW(hwnd, message, wp, lp);
    if (message == host->taskbarCreated && message != 0) {
        if (!host->registering) host->retries = 0;
        host->installIcon();
        return 0;
    }
    switch (message) {
    case WM_CREATE: {
        auto& icon = host->icon;
        icon.cbSize = sizeof(icon);
        icon.hWnd = hwnd;
        icon.uID = 1;
        icon.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
        icon.uCallbackMessage = trayEvent;
        icon.hIcon = static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(101),
            IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED));
        if (!icon.hIcon) icon.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
        swprintf_s(icon.szTip, L"ICM · 网络连接管理器 · %s",edition);
        host->installIcon();
        return 0;
    }
    case WM_TIMER:
        if (host->iconTimer && wp==host->iconTimer) host->installIcon();
        if (host->openTimer && wp==host->openTimer) {
            KillTimer(hwnd,host->openTimer);
            host->openTimer=0;
            host->attemptOpen();
        }
        return 0;
    case windowReady:
        if (host->checkingStartup && wp==host->pid && lp &&
            host->childWindow()==reinterpret_cast<HWND>(lp)) host->cancelOpen();
        return 0;
    case openAccepted: case inspectAccepted: case inspectRejected:
        if (host->uncertain && (host->inspect.empty()==(message==openAccepted)) && wp==host->request &&
            static_cast<DWORD>(lp)==host->pid) {
            if (message==inspectRejected) host->reportFailure();
            else host->cancelOpen();
        }
        return 0;
    case trayEvent:
        // A shell that declines version 4 reports the icon ID in wParam
        // instead of the high word of lParam. Decode only one convention.
        if (!host->iconV4 && !HIWORD(lp)) {
            if (wp == host->icon.uID) {
                if (lp == WM_LBUTTONUP) host->show();
                else if (lp == WM_RBUTTONUP) host->menu({-1,-1});
            }
            return 0;
        }
        switch (LOWORD(lp)) {
        case NIN_KEYSELECT:
        case NIN_SELECT: host->show(); break;
        case WM_CONTEXTMENU: host->menu({GET_X_LPARAM(wp), GET_Y_LPARAM(wp)}); break;
        }
        return 0;
    case WM_COPYDATA: {
        std::wstring path;
        // Removing the shell icon can dispatch a final synchronous request.
        // Never acknowledge work that show() can no longer accept.
        if (host->closing || receiveInspect(wp,lp,path)!=TRUE) return FALSE;
        // The validated payload is now owned by this process. Let the
        // forwarding launcher release its startup mutex before opening the UI.
        ReplyMessage(TRUE);
        host->show(std::move(path));
        return TRUE;
    }
    case checkTrayIcon:
        host->ensureIcon();
        return 0;
    case forgetChild: {
        auto it=host->retiredChild(wp);
        if (it!=host->retired.end()) host->retired.erase(it);
        return 0;
    }
    case pauseFailed: {
        auto it=host->retiredChild(wp);
        auto last = it!=host->retired.end() ? &it->last :
                    host->child && wp==host->pid ? &host->lastNotice : nullptr;
        if(!host->closing && wp && last && lp>*last && lp<=MAXDWORD){
            *last=lp;
            auto note=host->icon;
            note.uFlags=NIF_INFO;
            note.dwInfoFlags=NIIF_WARNING;
            wcscpy_s(note.szInfoTitle,L"ICM · 临时阻断异常结束");
            wcscpy_s(note.szInfo,L"临时阻断已提前结束，请检查连接状态。");
            if(!host->iconReady || !Shell_NotifyIconW(NIM_MODIFY,&note))MessageBeep(MB_ICONWARNING);
        }
        return 0;
    }
    case openWindow:
        host->show();
        return 0;
    case WM_DESTROY:
        // The tray menu can initiate destruction without an external request.
        SetPropW(hwnd,closingProperty,hwnd);
        host->close();
        PostQuitMessage(0);
        return 0;
    case WM_NCDESTROY:
        RemovePropW(hwnd,closingProperty);
        break;
    }
    return DefWindowProcW(hwnd, message, wp, lp);
}
} // namespace

enum class Selection { Invalid, Unavailable, Valid };
static Selection checkSelection(const std::wstring& path) {
    if (path.size()<8 || path.size()>maxPathChars || path.compare(1,2,L":\\")!=0 ||
        !((path[0]>=L'a' && path[0]<=L'z') || (path[0]>=L'A' && path[0]<=L'Z')) ||
        path.find_first_of(L":/*?\"<>|",2)!=path.npos ||
        std::any_of(path.begin(),path.end(),[](wchar_t ch){return ch<32;}) ||
        _wcsicmp(path.c_str()+path.size()-4,L".exe")) return Selection::Invalid;
    std::wstring canonical(path.size()+1,L'\0');
    DWORD n=GetFullPathNameW(path.c_str(),static_cast<DWORD>(canonical.size()),canonical.data(),nullptr);
    if (n!=path.size() || _wcsicmp(path.c_str(),canonical.c_str())) return Selection::Invalid;
    auto attributes=GetFileAttributesW(path.c_str());
    return attributes!=INVALID_FILE_ATTRIBUTES && !(attributes&FILE_ATTRIBUTE_DIRECTORY)
        ? Selection::Valid : Selection::Unavailable;
}

bool validInspectPath(const std::wstring& path) {
    return checkSelection(path)==Selection::Valid;
}

LRESULT receiveInspect(WPARAM wp, LPARAM lp, std::wstring& path, HWND expected, bool closing) {
    const auto sender=reinterpret_cast<HWND>(wp);
    const auto data=reinterpret_cast<const COPYDATASTRUCT*>(lp);
    if (!data || static_cast<DWORD>(data->dwData)!=inspectMessage || !data->lpData ||
        data->cbData<2*sizeof(wchar_t) || data->cbData>(maxPathChars+1)*sizeof(wchar_t) ||
        data->cbData%sizeof(wchar_t) || (expected && expected!=sender) || !sameImage(sender)) return false;
    const auto chars=data->cbData/sizeof(wchar_t);
    const auto text=static_cast<const wchar_t*>(data->lpData);
    if (text[chars-1]) return false;
    const auto request=static_cast<DWORD>(data->dwData>>32);
    if (!expected && request) return false;
    // One UI thread belongs to one host. Keep only a receipt, never a second
    // copy of a selected path. A retry cannot repeat an already handled action.
    struct Receipt { HWND host{}; DWORD request{}; bool accepted{}; };
    thread_local Receipt last;
    auto acknowledge=[&](bool accepted) {
        PostMessageW(expected,accepted?inspectAccepted:inspectRejected,request,GetCurrentProcessId());
        return accepted;
    };
    if (request && last.host==expected) {
        if (request==last.request) {
            path.clear();
            // A previous receipt may have failed to queue. The synchronous
            // duplicate can also time out, so repeat only the acknowledgement.
            return acknowledge(last.accepted);
        }
        if (request-last.request>MAXDWORD/2) return false;
    }
    bool accepted{};
    try {
        path.assign(text,chars-1);
        accepted=validInspectPath(path);
    } catch (const std::bad_alloc&) {
        // Keep the rejection receipt for a numbered, timed-out request.
        path.clear();
    }
    // Never issue a receipt for work left to the next UI. Older, unnumbered
    // senders only understand TRUE/FALSE, so keep their shutdown rejection.
    if (closing) {
        path.clear();
        return request && accepted ? openUnavailable : FALSE;
    }
    if (request) {
        last={expected,request,accepted};
        // A file lookup may outlast SendMessageTimeout. Cancel any outstanding
        // retry as well as returning the synchronous result to the caller.
        return acknowledge(accepted);
    }
    return accepted;
}

namespace {
// All entry points serialize discovery and changes to the closing marker.
struct ReleaseGate {
    void operator()(HANDLE gate) const { ReleaseMutex(gate); CloseHandle(gate); }
};
std::unique_ptr<void,ReleaseGate> lockTray(DWORD timeout) {
    HANDLE gate = CreateMutexW(nullptr, FALSE, trayMutex);
    if (!gate) return {};
    DWORD wait = WaitForSingleObject(gate, timeout);
    if (wait != WAIT_OBJECT_0 && wait != WAIT_ABANDONED) {
        CloseHandle(gate);
        return {};
    }
    return std::unique_ptr<void,ReleaseGate>(gate);
}

// The marker belongs to this HWND and outlives both an asynchronous Settings
// request and an --exit caller whose wait for the old process timed out.
bool postExit(HWND host) {
    if (GetPropW(host,closingProperty)) return true;
    if (!SetPropW(host,closingProperty,host)) return false;
    if (PostMessageW(host,WM_CLOSE,0,0)) return true;
    RemovePropW(host,closingProperty);
    return false;
}

DWORD remainingWait(ULONGLONG start,DWORD budget) {
    const auto elapsed=GetTickCount64()-start;
    return elapsed>=budget ? 0 : budget-static_cast<DWORD>(elapsed);
}

using ProcessHandle=std::unique_ptr<void,decltype(&CloseHandle)>;
ProcessHandle trayProcess(HWND host) {
    DWORD pid{};
    if (!GetWindowThreadProcessId(host,&pid) || !pid || pid==GetCurrentProcessId())
        return {nullptr,CloseHandle};
    ProcessHandle process(OpenProcess(SYNCHRONIZE,FALSE,pid),CloseHandle);
    DWORD owner{};
    if (process && (FindWindowW(trayClass,nullptr)!=host ||
        !GetWindowThreadProcessId(host,&owner) || owner!=pid)) process.reset();
    return process;
}
}

bool requestOwnedTrayExit(HANDLE process) {
    // Do not block the UI behind another launch or shutdown operation.
    auto gate=lockTray(0);
    if (!gate || !process || WaitForSingleObject(process,0)!=WAIT_TIMEOUT) return false;
    auto host=FindWindowW(trayClass,nullptr);
    DWORD owner{};
    return host && GetWindowThreadProcessId(host,&owner) && owner &&
           owner==GetProcessId(process) && postExit(host);
}

int requestTrayExit() {
    constexpr DWORD budget=4000;
    const auto start=GetTickCount64();
    auto gate=lockTray(budget);
    if (!gate) return 1;
    auto host=FindWindowW(trayClass,nullptr);
    if (!host) return 0;
    auto process=trayProcess(host);
    if (!process || !postExit(host)) return 1;
    return WaitForSingleObject(process.get(),remainingWait(start,budget))==WAIT_OBJECT_0 ? 0 : 1;
}

static int startTray(bool startHidden, std::wstring inspect, bool& unconfirmed) {
    constexpr DWORD budget=5000;
    const auto start=GetTickCount64();
    auto gate=lockTray(budget);
    if (!gate) return 1;
    HWND existing = FindWindowW(trayClass, nullptr);
    if (existing && GetPropW(existing,closingProperty)) {
        auto process=trayProcess(existing);
        if (process && WaitForSingleObject(process.get(),remainingWait(start,budget))!=WAIT_OBJECT_0)
            return 1;
        // The old window may have disappeared during OpenProcess. Only the
        // gate owner can start a replacement, and only after a fresh lookup.
        if (FindWindowW(trayClass,nullptr)) return 1;
        existing=nullptr;
    }
    if (existing) {
        bool delivered=true;
        if (startHidden) delivered=PostMessageW(existing, checkTrayIcon, 0, 0)!=FALSE;
        else {
            DWORD owner{};
            GetWindowThreadProcessId(existing, &owner);
            AllowSetForegroundWindow(owner);
            if (inspect.empty()) delivered=PostMessageW(existing, openWindow, 0, 0)!=FALSE;
            else {
                auto sender=CreateWindowExW(0,L"STATIC",nullptr,0,0,0,0,0,HWND_MESSAGE,nullptr,nullptr,nullptr);
                const auto result=sender && sameImage(existing)
                    ? forwardInspect(existing,sender,inspect,2000) : Delivery::Unavailable;
                delivered=result==Delivery::Accepted;
                unconfirmed=result==Delivery::TimedOut;
                if (sender) DestroyWindow(sender);
            }
        }
        return delivered?0:1;
    }

#ifdef ICM_INSTALLED
#ifdef ICM_TEST_TAG
    constexpr auto runningName=L"Local\\ICM.Running.Test" ICM_TEST_TAG;
#else
    constexpr auto runningName=L"Local\\ICM.Running.Installed";
#endif
    std::unique_ptr<void,decltype(&CloseHandle)> running(CreateMutexW(nullptr,FALSE,runningName),CloseHandle);
    if (!running) return 1;
#endif
    Host host;
    WNDCLASSW wc{};
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpfnWndProc = trayProc;
    wc.lpszClassName = trayClass;
    // A hidden top-level window receives Explorer's broadcast after a restart.
    if (RegisterClassW(&wc))
        CreateWindowExW(WS_EX_TOOLWINDOW, trayClass, L"ICM", WS_POPUP,
                        0, 0, 0, 0, nullptr, nullptr, wc.hInstance, &host);
    gate.reset();
    if (!IsWindow(host.window)) return 1;
    if (!startHidden) host.show(std::move(inspect));
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return static_cast<int>(msg.wParam);
}

int runTray(bool startHidden, std::wstring inspect) {
    const bool selected=!inspect.empty();
    bool unconfirmed{};
    const int code=startTray(startHidden,std::move(inspect),unconfirmed);
    // A modal dialog must never hold the tray startup mutex. The launcher
    // cannot safely replay a timed-out request that may already be running.
    if (code && selected) {
        MessageBoxW(nullptr,unconfirmed ? L"尚未收到 ICM 的确认，请稍候并查看窗口是否已显示所选程序的连接。"
                                        : L"未能打开所选程序的连接视图。请确认文件仍存在，稍后再次右键查看。",
                    L"ICM",MB_OK | MB_SETFOREGROUND | (unconfirmed ? MB_ICONWARNING : MB_ICONERROR));
    }
    return code;
}

int runInspect(const wchar_t* selected) try {
    std::wstring path(selected);
    const auto selection=checkSelection(path);
    if (selection==Selection::Invalid) return 1;
    if (selection==Selection::Unavailable) {
        MessageBoxW(nullptr,L"无法访问所选程序，请确认文件仍存在且有权读取。",L"ICM",MB_OK|MB_SETFOREGROUND|MB_ICONERROR);
        return 1;
    }
    return runTray(false,std::move(path));
} catch (const std::bad_alloc&) {
    MessageBoxW(nullptr,L"内存不足，无法查看所选程序，请稍后重试。",L"ICM",MB_ICONERROR | MB_SETFOREGROUND);
    return 1;
}
} // namespace icm
