#include "tray.h"

#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <string>
#include <algorithm>
#include <memory>

namespace icm {
namespace {
constexpr ULONG_PTR inspectMessage=0x49434D01;
constexpr size_t maxPathChars=30000;

bool sameImage(HWND window) {
    DWORD pid{};
    if (!window || !GetWindowThreadProcessId(window, &pid)) return false;
    auto process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return false;
    std::wstring other(32768,L'\0'), self(32768,L'\0');
    DWORD count=static_cast<DWORD>(other.size());
    auto length=GetModuleFileNameW(nullptr,self.data(),static_cast<DWORD>(self.size()));
    bool ok = length && length<self.size() &&
              QueryFullProcessImageNameW(process,0,other.data(),&count) &&
              CompareStringOrdinal(self.data(),length,other.data(),count,TRUE)==CSTR_EQUAL;
    CloseHandle(process);
    return ok;
}

bool forwardInspect(HWND dest, HWND sender, const std::wstring& path) {
    COPYDATASTRUCT data{inspectMessage,static_cast<DWORD>((path.size()+1)*sizeof(wchar_t)),
                        const_cast<wchar_t*>(path.c_str())};
    DWORD_PTR reply{};
    return SendMessageTimeoutW(dest, WM_COPYDATA, reinterpret_cast<WPARAM>(sender),
            reinterpret_cast<LPARAM>(&data), SMTO_ABORTIFHUNG|SMTO_ERRORONEXIT, 2000, &reply) && reply;
}

constexpr UINT trayEvent = WM_APP + 1, openWindow = WM_APP + 10, closeWindow = WM_APP + 11;
constexpr UINT_PTR retryIcon = 1, retryOpen = 2;

// The tray host has no renderer, snapshot, worker thread or periodic timer.
// The UI is a disposable child process, so closing it returns all of its memory.
struct Host {
    HWND window{};
    NOTIFYICONDATAW icon{};
    UINT taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    unsigned retries{}, openRetries{};
    HANDLE child{};
    std::wstring inspect;
    DWORD pid{};

    void installIcon() {
        KillTimer(window, retryIcon);
        if (Shell_NotifyIconW(NIM_ADD, &icon)) {
            icon.uVersion = NOTIFYICON_VERSION_4;
            Shell_NotifyIconW(NIM_SETVERSION, &icon);
            retries = 0;
        } else if (++retries <= 3) {
            // Explorer may not yet be ready when it broadcasts TaskbarCreated.
            SetTimer(window, retryIcon, 1200, nullptr);
        }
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

    void launch() {
        std::wstring path(32768, L'\0');
        DWORD n = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
        if (!n || n >= path.size()) {
            MessageBoxW(window, L"无法获取 ICM 程序路径。", L"ICM", MB_ICONERROR);
            return;
        }
        path.resize(n);
        std::wstring command = L"\"" + path + L"\" --window " + std::to_wstring(GetCurrentProcessId());
        // The only executable here is this ICM binary. The validated path is
        // passed as a single inert argument and may never contain a quote.
        if (!inspect.empty()) command += L" \"" + inspect + L"\"";
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        if (!CreateProcessW(path.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr,
                            nullptr, &si, &pi)) {
            MessageBoxW(window, L"无法打开 ICM 窗口，请检查程序路径和运行权限。", L"ICM", MB_ICONERROR);
            return;
        }
        inspect.clear();
        CloseHandle(pi.hThread);
        child = pi.hProcess;
        pid = pi.dwProcessId;
        AllowSetForegroundWindow(pid);
    }

    void show(unsigned retry = 0) {
        KillTimer(window, retryOpen);
        if (child && WaitForSingleObject(child, 0) == WAIT_OBJECT_0) {
            CloseHandle(child);
            child = nullptr;
        }
        if (!child) {
            launch();
            return;
        }
        AllowSetForegroundWindow(pid);
        if (HWND ui = childWindow()) {
            if (!inspect.empty()) {
                if (forwardInspect(ui, window, inspect)) {
                    inspect.clear();
                    return;
                }
            } else if (SendMessageTimeoutW(ui, openWindow, 0, 0,
                                    SMTO_ABORTIFHUNG | SMTO_ERRORONEXIT, 300, nullptr)) return;
        }
        // Handle an activation arriving between DestroyWindow and process exit.
        // Never start a duplicate while the original child is still alive.
        if (retry < 8) {
            openRetries = retry + 1;
            SetTimer(window, retryOpen, 250, nullptr);
        } else inspect.clear();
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
        if (command == 2) PostMessageW(window, WM_CLOSE, 0, 0);
    }

    void close() {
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
        host->retries = 0;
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
        if (wp == retryIcon) host->installIcon();
        if (wp == retryOpen) host->show(host->openRetries);
        return 0;
    case trayEvent:
        switch (LOWORD(lp)) {
        case NIN_KEYSELECT:
        case NIN_SELECT: host->show(); break;
        case WM_CONTEXTMENU: host->menu({GET_X_LPARAM(wp), GET_Y_LPARAM(wp)}); break;
        }
        return 0;
    case WM_COPYDATA: {
        std::wstring path;
        if (!receiveInspect(wp,lp,path)) return FALSE;
        host->inspect=std::move(path);
        host->show();
        return TRUE;
    }
    case openWindow:
        host->show();
        return 0;
    case WM_DESTROY:
        host->close();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, message, wp, lp);
}
} // namespace

bool validInspectPath(const std::wstring& path) {
    if (path.size()<8 || path.size()>maxPathChars || path.compare(1,2,L":\\")!=0 ||
        !((path[0]>=L'a' && path[0]<=L'z') || (path[0]>=L'A' && path[0]<=L'Z')) ||
        path.find_first_of(L":/*?\"<>|",2)!=path.npos ||
        std::any_of(path.begin(),path.end(),[](wchar_t ch){return ch<32;}) ||
        _wcsicmp(path.c_str()+path.size()-4,L".exe")) return false;
    std::wstring canonical(path.size()+1,L'\0');
    DWORD n=GetFullPathNameW(path.c_str(),static_cast<DWORD>(canonical.size()),canonical.data(),nullptr);
    if (n!=path.size() || _wcsicmp(path.c_str(),canonical.c_str())) return false;
    auto attributes=GetFileAttributesW(path.c_str());
    return attributes!=INVALID_FILE_ATTRIBUTES && !(attributes&FILE_ATTRIBUTE_DIRECTORY);
}

bool receiveInspect(WPARAM wp, LPARAM lp, std::wstring& path, HWND expected) {
    const auto sender=reinterpret_cast<HWND>(wp);
    const auto data=reinterpret_cast<const COPYDATASTRUCT*>(lp);
    if (!data || data->dwData!=inspectMessage || !data->lpData ||
        data->cbData<2*sizeof(wchar_t) || data->cbData>(maxPathChars+1)*sizeof(wchar_t) ||
        data->cbData%sizeof(wchar_t) || (expected && expected!=sender) || !sameImage(sender)) return false;
    const auto chars=data->cbData/sizeof(wchar_t);
    const auto text=static_cast<const wchar_t*>(data->lpData);
    if (text[chars-1]) return false;
    path.assign(text,chars-1);
    return validInspectPath(path);
}

int runTray(bool startHidden, const std::wstring& inspect) {
    // Serialize discovery + creation during simultaneous double launches.
    HANDLE gate = CreateMutexW(nullptr, FALSE, trayMutex);
    if (!gate) return 1;
    DWORD wait = WaitForSingleObject(gate, 5000);
    if (wait != WAIT_OBJECT_0 && wait != WAIT_ABANDONED) {
        CloseHandle(gate);
        return 1;
    }
    HWND existing = FindWindowW(trayClass, nullptr);
    if (existing) {
        bool delivered=true;
        if (!startHidden) {
            DWORD owner{};
            GetWindowThreadProcessId(existing, &owner);
            AllowSetForegroundWindow(owner);
            if (inspect.empty()) PostMessageW(existing, openWindow, 0, 0);
            else {
                auto sender=CreateWindowExW(0,L"STATIC",nullptr,0,0,0,0,0,HWND_MESSAGE,nullptr,nullptr,nullptr);
                delivered=sender && sameImage(existing) && forwardInspect(existing,sender,inspect);
                if (sender) DestroyWindow(sender);
            }
        }
        ReleaseMutex(gate);
        CloseHandle(gate);
        return delivered?0:1;
    }

#ifdef ICM_INSTALLED
#ifdef ICM_TEST_TAG
    constexpr auto runningName=L"Local\\ICM.Running.Test" ICM_TEST_TAG;
#else
    constexpr auto runningName=L"Local\\ICM.Running.Installed";
#endif
    std::unique_ptr<void,decltype(&CloseHandle)> running(CreateMutexW(nullptr,FALSE,runningName),CloseHandle);
    if (!running) { ReleaseMutex(gate); CloseHandle(gate); return 1; }
#endif
    Host host;
    host.inspect=inspect;
    WNDCLASSW wc{};
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpfnWndProc = trayProc;
    wc.lpszClassName = trayClass;
    // A hidden top-level window receives Explorer's broadcast after a restart.
    if (RegisterClassW(&wc))
        CreateWindowExW(WS_EX_TOOLWINDOW, trayClass, L"ICM", WS_POPUP,
                        0, 0, 0, 0, nullptr, nullptr, wc.hInstance, &host);
    ReleaseMutex(gate);
    CloseHandle(gate);
    if (!IsWindow(host.window)) return 1;
    if (!startHidden) host.show();
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return static_cast<int>(msg.wParam);
}
} // namespace icm
