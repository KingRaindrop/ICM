#include "ruleviewer.h"
#include "actions.h"
#include "firewall.h"

#include <commctrl.h>
#include <new>
#include <shellapi.h>

namespace icm {
using std::wstring;
using std::to_wstring;

wstring openRuleViewer(HWND owner, HANDLE& process, bool& cancelled) {
    cancelled = false;
    if (process) return L"已有操作正在处理。";
    wstring path(32768, L'\0');
    DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (!length || length >= path.size()) return L"无法确定 ICM 程序路径。";
    SHELLEXECUTEINFOW launch{};
    launch.cbSize = sizeof(launch);
    launch.hwnd = owner;
    launch.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
    launch.lpVerb = L"runas";
    launch.lpFile = path.c_str();
    launch.lpParameters = L"--rules";
    launch.nShow = SW_SHOWNORMAL;
    const auto started = ShellExecuteExW(&launch);
    if (!started || !launch.hProcess) {
        cancelled = !started && GetLastError() == ERROR_CANCELLED;
        if (cancelled) return L"已取消管理员授权。";
        return L"无法启动管理员规则查看器。";
    }
    process = launch.hProcess;
    return {};
}

int runRuleViewer(bool english) try {
    auto txt = [english](const wchar_t* zh, const wchar_t* en) { return english ? en : zh; };
    const auto title = txt(L"ICM · 持久拦截规则", L"ICM · Persistent blocks");
    constexpr int previous = 101, next = 102, remove = 103;
    const INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&controls);
    wstring error;
    auto rules = listRules(error);
    std::size_t index{};
    while (error.empty()) {
        if (rules.empty()) {
            return MessageBoxW(nullptr, txt(L"目前没有 ICM 创建的持久拦截规则。", L"ICM has no persistent rules to display."), title,
                               MB_OK | MB_ICONINFORMATION | MB_SETFOREGROUND) ? 0 : 1;
        }
        if (index >= rules.size()) index = rules.size() - 1;
        const auto& rule = rules[index];
        wstring heading = txt(L"出站拦截  ", L"Outbound block  ") + to_wstring(index + 1) + L" / " + to_wstring(rules.size())
                        + (rule.enabled ? txt(L"　已启用", L"   Enabled") : txt(L"　已停用", L"   Disabled"));
        wstring detail;
        if (rule.unsupportedScope) {
            if (!rule.path.empty()) detail = txt(L"程序　", L"Program    ") + rule.path + L"\n";
            detail += txt(L"此规则为只读。ICM 无法完整显示其范围，请在 Windows 防火墙中查看和管理。",
                          L"Read-only. ICM cannot display the full scope. Review and manage this rule in Windows Firewall.");
        } else {
            detail = txt(L"程序　", L"Program    ");
            if (!rule.path.empty()) detail += rule.path;
            else detail += rule.allPrograms() ? txt(L"所有程序", L"All programs")
                                              : txt(L"未指定路径", L"No program path specified");
            detail += txt(L"\n地址　", L"\nAddress    ");
            detail += rule.address.empty() ? txt(L"所有远程地址", L"All remote addresses") : rule.address;
            detail += txt(L"\n协议　", L"\nProtocol    ");
            if (rule.port) {
                detail += rule.protocol == 6 ? txt(L"TCP　端口 ", L"TCP    port ") : txt(L"UDP　端口 ", L"UDP    port ");
                detail += to_wstring(rule.port);
            } else detail += txt(L"全部协议和端口", L"All protocols and ports");
            if (rule.customScope) detail += txt(
                L"\n\n此规则有额外限制，请在 Windows 防火墙中查看和管理。",
                L"\n\nThis rule has additional restrictions. Review and manage it in Windows Firewall.");
        }
        if (rule.duplicateId) detail += txt(
            L"\n\n多个规则使用同一编号。此项只读，请在 Windows 防火墙中核对。",
            L"\n\nMultiple rules share this ID. This entry is read-only. Check Windows Firewall.");
        detail += txt(L"\n\n编号　", L"\n\nID    ") + rule.id;
        TASKDIALOG_BUTTON buttons[3]{};
        unsigned count = 0;
        if (index > 0) buttons[count++] = {previous, txt(L"上一条", L"Previous")};
        if (index + 1 < rules.size()) buttons[count++] = {next, txt(L"下一条", L"Next")};
        if (!rule.readOnly()) buttons[count++] = {remove, txt(L"解除此规则…", L"Remove this rule…")};
        TASKDIALOGCONFIG dialog{};
        dialog.cbSize = sizeof(dialog);
        dialog.pszWindowTitle = title;
        dialog.pszMainInstruction = heading.c_str();
        dialog.pszContent = detail.c_str();
        dialog.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION;
        dialog.dwCommonButtons = TDCBF_CLOSE_BUTTON;
        dialog.cButtons = count;
        dialog.pButtons = buttons;
        dialog.nDefaultButton = IDCLOSE;
        dialog.cxWidth = 330;
        int choice{};
        if (FAILED(TaskDialogIndirect(&dialog, &choice, nullptr, nullptr))) {
            error = txt(L"无法显示规则详情。", L"Could not show rule details.");
            break;
        }
        if (choice == previous && index > 0) --index;
        else if (choice == next && index + 1 < rules.size()) ++index;
        else if (choice == remove && !rule.readOnly()) {
            // Reuse the elevated action's ownership checks, explicit confirmation
            // and post-confirmation revalidation. No external arguments or IPC.
            wchar_t exe[] = L"ICM", command[] = L"--manage";
            auto operation = to_wstring(static_cast<unsigned>(Op::Remove));
            auto id = rule.id;
            wchar_t* argv[] = {exe, command, operation.data(), id.data()};
            const int outcome = manage(4, argv, english);
            rules = listRules(error);
            if (outcome != 0 && error.empty()) {
                // A cancelled or failed operation may still reorder the list.
                // Retain the slot only if the ID vanished or became ambiguous.
                for (std::size_t i = 0; i < rules.size(); ++i) {
                    if (rules[i].id == id && !rules[i].duplicateId) {
                        index = i;
                        break;
                    }
                }
            }
        } else return 0;
    }
    if (english) error = L"ICM could not read or display the firewall rules. Check access and try again.";
    MessageBoxW(nullptr, error.c_str(), title, MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
    return 1;
} catch (const std::bad_alloc&) {
    MessageBoxW(nullptr, english ? L"Not enough memory to display the firewall rules. Try again later."
                                 : L"内存不足，无法显示防火墙规则，请稍后重试。",
                english ? L"ICM · Persistent blocks" : L"ICM · 持久拦截规则",
                MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
    return 1;
}
} // namespace icm
