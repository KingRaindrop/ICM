<p align="center">
  <img src="docs/icm.svg" width="76" height="76" alt="">
</p>

<h1 align="center">ICM 网络连接管理器</h1>

<p align="center">
  <strong>Internet Connection Manager</strong> &nbsp;·&nbsp; Windows&nbsp;x64
</p>

<p align="center">
  从端口找到联网进程，查看连接去向，按需断开或阻止重连。<br>
  Trace a port to a process, inspect its connections, and control outbound access.
</p>

<p align="center">
  <a href="https://github.com/KingRaindrop/ICM/releases/latest"><strong>下载 · Download</strong></a> &nbsp;·&nbsp;
  <a href="#功能展示">功能展示</a> &nbsp;·&nbsp;
  <a href="#english">English</a>
</p>

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/screenshots/compact.png">
  <img src="docs/screenshots/connections.png" width="100%" alt="ICM 实时连接列表，按进程显示 PID、协议、本地与远程地址和状态 / Live connections with process IDs, addresses and status">
</picture>

<p align="center">
  <sub>截图来自 ICM 1.0.10，使用模拟数据 / Sample data from ICM 1.0.10</sub>
</p>

## 功能展示

ICM 从 Windows 网络表读取 **TCP 连接和 UDP 本地端点**。输入进程名、PID、IP 或端口，就能查到对应的记录。日常查看使用普通账户权限，管理连接和防火墙规则时按需请求管理员授权。

<table>
  <tr>
    <td width="50%" valign="top">
      <a href="docs/screenshots/processes.png"><img src="docs/screenshots/processes.png" width="100%" alt="同名程序的不同 PID 和连接数量 / Processes and endpoint counts"></a>
      <br><strong>定位进程 · Processes</strong><br>
      比较各个 PID 的 TCP 连接和 UDP 端点数量，区分同名程序的不同实例。
    </td>
    <td width="50%" valign="top">
      <a href="docs/screenshots/by-process.png"><img src="docs/screenshots/by-process.png" width="100%" alt="只显示 PID 1136 的两条 TCP 连接和四个 UDP 端点 / Connections for PID 1136"></a>
      <br><strong>筛选连接 · Filter by PID</strong><br>
      只看选中进程的连接，核对它使用的本地端口和 TCP 远程地址。
    </td>
  </tr>
  <tr>
    <td valign="top">
      <a href="docs/screenshots/detail.png"><img src="docs/screenshots/detail.png" width="100%" alt="核对程序路径和远程地址，选择连接操作 / Connection details and controls"></a>
      <br><strong>控制连接 · Controls</strong><br>
      核对程序路径和目标，选择终止当前连接、临时阻断 60 秒或设置持久规则。
    </td>
    <td valign="top">
      <a href="docs/screenshots/outbound-rules.png"><img src="docs/screenshots/outbound-rules.png" width="100%" alt="临时阻断倒计时和持久出站规则的范围与状态 / Temporary blocks and outbound firewall rules"></a>
      <br><strong>管理拦截 · Rules</strong><br>
      查看阻断倒计时，提前恢复通信，或按程序、远程地址和端口核对持久规则。
    </td>
  </tr>
</table>

## 快速使用

**哪个浏览器进程连到了远程端口 993？**

1. 在「实时连接」按 <kbd>Ctrl</kbd> + <kbd>F</kbd>，输入 `993`，在「远程地址」列确认端口。
2. 点击记录查看程序路径和 PID。示例中，`browser.exe` 有多个实例，连接到 `203.0.113.23:993` 的是 PID `1136`。
3. 在「应用进程」选择 PID `1136`，点击「查看该进程连接」。筛选后可以看到这个实例的 2 条 TCP 连接和 4 个 UDP 本地端点。

**只想暂停列表，还是要临时阻断通信？**

- 点击「暂停刷新」可固定当前列表，网络通信照常进行。按 <kbd>F5</kbd> 可手动刷新一次。
- 要暂时阻止一条受支持的 TCP 连接收发数据，在详情里选择「临时阻断 60 秒」。如需提前解除，在「拦截规则」中打开这条记录并点击「立即恢复」。原会话若已超时，程序可能需要重连。

<details>
<summary><strong>如何查看同一个软件的多个实例？</strong></summary>

- **同一个 EXE**　安装时勾选右键菜单后，右击程序文件并选择「在 ICM 中查看网络连接」。ICM 按完整路径精确匹配多个 PID，排除其他目录的同名程序。选中的 EXE 不会被启动。
- **多个 EXE**　在「实时连接」搜索软件的专用目录。文本匹配可能漏掉目录外的辅助程序，也可能匹配同一目录下的其他软件。ICM 不自动合并进程树或拆分共享服务。
- **采样范围**　列表只显示本次采样时系统可见的记录。无权读取路径的进程无法通过路径归类。两次采样之间的短暂连接可能不会显示。

</details>

<details>
<summary><strong>键盘操作与托盘</strong></summary>

| 快捷键 | 操作 |
| --- | --- |
| <kbd>Ctrl</kbd> + <kbd>F</kbd> / <kbd>F5</kbd> | 搜索 / 手动刷新 |
| <kbd>↑</kbd> <kbd>↓</kbd> / <kbd>Enter</kbd> | 选择记录 / 打开详情 |
| <kbd>Page Up</kbd> / <kbd>Page Down</kbd> | 上一页 / 下一页 |
| <kbd>Esc</kbd> | 关闭详情或清空搜索 |

点击表头可切换升序、降序和默认排序。最小化或关闭窗口会收起到托盘，点击托盘图标或再次打开程序即可返回。右击托盘图标选择「退出」，或在设置里选择「退出 ICM」，可彻底退出。

</details>

## 选择合适的操作

| 操作 | 作用范围 | 持续时间与影响 |
| --- | --- | --- |
| 终止连接 | 一条已建立且可核验进程身份的 IPv4 TCP 连接 | 仅本次连接。传输中的数据可能丢失，程序可以重连。 |
| 临时阻断 | 支持的非回环 IPv4 / IPv6 TCP 连接，按两端地址和端口双向阻断 | 最长 60 秒，可提前解除。相同端点再次使用时也可能命中，解除后原会话可能已超时。 |
| 禁止该程序连接此 IP 和端口 | 指定程序路径发往该 IP 和远程 TCP 端口的出站连接 | 持久生效，重连时更换本地端口仍受限制。 |
| 全局禁止该 IP | 本机所有程序发往该 IP 的出站流量 | 持久生效，共用该 IP 的其他服务也可能受影响。 |
| 禁止程序联网 | 同一程序路径下所有实例的出站流量 | 持久生效，共享宿主进程内的其他服务也可能受影响。 |

ICM 会将持久规则写入 Windows 防火墙。**退出 ICM 或重启电脑后，规则仍然有效。** 创建规则时不会主动断开已有连接。实际效果取决于防火墙开关、组策略和网络环境。

**解除持久规则**　进入「拦截规则」，打开 ICM 创建的规则，核对程序和目标范围后点击「解除拦截」并确认。若权限不足，选择「以管理员身份查看规则」。标记为「只读」的规则需在 Windows 防火墙中管理。

UDP 表只显示本地端点，IPv6 不支持强制终止单条连接。

## 后台与隐私

- **连接数据留在本机。** ICM 不上传连接列表，不将列表保存为历史记录，也不抓取通信内容。
- **收起后停止轮询。** 可见列表默认每 2 秒刷新一次，也可在设置中选择 1、5 或 10 秒。收起后通常会释放界面进程，重新打开时再次采集，搜索、翻页和临时筛选也会重置。仍有待确认的操作或临时阻断时，所需进程会保留。彻底退出 ICM 会解除临时阻断。
- **偏好按当前账户保存。** 安装版使用 `HKCU\Software\ICM\Preferences`，便携版写入同目录的 `ICM.settings.ini`。默认不注册开机启动。

## 安装与更新

支持 Windows 10 1709 及以上的 x64 系统，无需另装运行库。升级前请先从系统托盘退出 ICM。主界面为简体中文，安装向导和离线指南支持简体中文与英文。

本版使用 **ICM Software 自签名证书**，Windows 可能显示警告或阻止运行。请先[核对摘要和签名](docs/installer.md#校验下载文件)，不要将证书导入受信任的根证书库。

[下载 1.0.12](https://github.com/KingRaindrop/ICM/releases/tag/v1.0.12) · [安装、升级与卸载](docs/installer.md) · [更新日志](CHANGELOG.md) · [发行验证与 SHA-256](docs/validation-1.0.12.md)

## English

**ICM (Internet Connection Manager)** is a native Windows app for inspecting TCP connections and local UDP endpoints. Search by process name, PID, IP address or port, then open a row to see the executable path and connection details.

**Try the example above.** Press <kbd>Ctrl</kbd> + <kbd>F</kbd> and search for `993`. In the sample data, PID `1136` owns the connection to `203.0.113.23:993`. Under **应用进程** (Processes), select that PID and click **查看该进程连接** to see its two TCP connections and four local UDP endpoints. Pausing the list leaves traffic unaffected.

| Task | What ICM does |
| --- | --- |
| Inspect connections by app | Compare endpoint counts by PID. The optional Explorer command finds running instances by exact EXE path without launching the file. |
| Close one connection | Ends an established IPv4 TCP connection after checking the process identity. The app can reconnect. |
| Block temporarily | Blocks both directions for a supported non-loopback IPv4 or IPv6 TCP endpoint pair for up to 60 seconds. To end it early, open the entry under **拦截规则** (Rules) and click **立即恢复** (Resume). |
| Set an outbound rule | Restrict an executable, a remote IP, or an executable and a specific remote IP and TCP port. Windows Firewall keeps these rules until you remove them. |
| Remove a rule | Open an ICM rule under **拦截规则** (Rules), check its scope and confirm **解除拦截** (Unblock). Manage read-only entries in Windows Firewall. |

**Privacy** — ICM reads local network tables. It does not capture packet contents, upload the connection list or keep a connection history. Polling stops when the window is hidden in the tray.

**Requirements** — Windows 10 version 1709 or later, x64. The app interface is in Simplified Chinese. The installer and offline guide also support English. Viewing connections works as a standard user. Management actions request elevation when needed.

**Before installing** — Exit ICM from the tray before upgrading. Windows may warn about the self-signed ICM Software certificate. Check the [SHA-256 hashes for 1.0.12](docs/validation-1.0.12.md) and [signer fingerprint](docs/installer.md#校验下载文件). Do not add the certificate to your trusted roots.

## 性能与稳定性

<details>
<summary><strong>查看版本对照与长期运行记录</strong></summary>

1.0.12 扫描大型连接表时会预估后续表的行数，减少数组反复扩容。按进程筛选时只为匹配的进程预留分组空间。读取不同网络表时仍会重新核对进程身份，避免将旧连接归到复用同一 PID 的新进程。

- [1.0.12 发行验证](docs/validation-1.0.12.md)列出发行文件及校验结果。[开发阶段的扫描与绘制记录](docs/validation-1.0.11-fifteen.md#扫描交互与绘制)包含大表分配峰值和离线交互压力测试。
- [1.0.11 发行验证](docs/validation-1.0.11.md)汇总了安装、签名及文件校验结果。[开发阶段的性能对照](docs/validation-twenty-four-fixes.md#性能对照)列出了内存占用和合成快照耗时。
- [1.0.10 稳定性和性能复查](docs/validation-1.0.10-resilience.md)记录了网络采样、托盘通信、绘制和资源占用的对照结果。
- [1.0.4 与 1.0.5 前台性能对照](docs/performance-1.0.5.md)分别列出大列表基准和真实系统采样，便于区分列表处理耗时与整机 CPU 占用。
- [1.0.3 离屏渲染 12 小时观察](docs/stability-12h.md)使用模拟连接，记录画面一致性、内存和句柄变化。[1.0.4 发行验证](docs/validation-1.0.4.md)记录了此前版本的签名和安装测试。
- [1.0.1 与 1.0.2 资源对比](docs/performance.md)包括空闲托盘、实时连接窗口和大列表构建耗时。

</details>

## 开发与验证

1.0.12 的变更和测试范围见[更新日志](CHANGELOG.md)和[发行验证](docs/validation-1.0.12.md)。开发版、预览版、发行便携版和安装版各有独立的托盘和窗口。启动、查看 EXE 连接和退出请求只发往同类构建。各个发行便携版副本仍共用一个实例。

需要 Visual Studio 2022 Build Tools 的 MSVC x64 工具链及 Windows SDK。使用 `C++20`、Win32、Direct2D 和 DirectWrite，静态链接 `C++` 运行库。资源图标已包含。打包另需 Inno Setup 7 x64。自签名构建与验签请使用 PowerShell 7.4 或更高版本，详见[开发者构建](docs/installer.md#开发者构建)。日常运行无需安装额外运行库。

`release.cmd` 优先使用 PowerShell 7，找不到 `pwsh.exe` 时回退到 Windows PowerShell 5.1。所选环境需允许执行项目脚本。若提示脚本被阻止，可用 `Get-ExecutionPolicy -List` 查看限制。发行入口不会更改执行策略。

1.0.12 开发阶段的验证记录按轮次分为[首轮 20 项](docs/validation-twenty-fixes.md)、[第二轮 18 项](docs/validation-eighteen-fixes.md)和[第三轮 15 项](docs/validation-1.0.11-fifteen.md)，覆盖搜索和规则刷新、安装中断恢复、托盘通知、打包时的并发写入和大表扫描。

打包完成后，只清理上一份完整清单中版本有效且摘要仍相符的旧版安装包和便携 ZIP。清单缺失或无法核验时保留旧包。

<details>
<summary><strong>构建、打包和测试命令</strong></summary>

| 命令 | 用途 |
| --- | --- |
| `.\release.cmd` | 构建未签名的安装版和便携版并校验，版本号来自 `VERSION`。输出目录默认为 `dist`，检测到低完整性标签时改用当前账户的「下载 → ICM」。 |
| `.\release.cmd -Bootstrap` | 缺少 Inno Setup 7 时，下载并核对固定版本工具链。 |
| `.\release.cmd -WizardTest -FileTest` | 运行中英文原生界面、文件安装与卸载测试，再打包。 |
| `.\release.cmd -Test` | 在当前用户环境创建带随机标识的测试注册表项、快捷方式和右键命令，验证升级和卸载。测试期间桌面可能反复刷新。 |
| `.\release.cmd -StageOnly -HistoryTest` | 使用本地 Git 中的 1.0.5 源码构建旧安装器，验证历史升级、修复与卸载。测试使用随机标识，正式发行目录保持不变。 |
| `.\build.cmd` | 开发用便携版输出到 `build\dev\ICM.exe`。重新编译前先从托盘退出运行中的开发版。 |
| `pwsh -NoProfile -File .\tests\development.ps1` | 在独立副本执行默认构建，核对开发版通道和已有发行文件。成功后清理本次副本，失败时保留现场。 |
| `.\tests\run.cmd` | 执行 TCP/UDP 回环、列表筛选和排序、模拟管理操作、窗口交互、防火墙内存草稿、中英文规则查看器、开发构建隔离与发行回滚测试。无权读取规则时标记 SKIP。 |
| `.\tests\interactions.cmd --stress` | 执行 100 万步离线交互压力测试，覆盖刷新、筛选、分页、缩放和任务切换。 |
| `.\tests\snapshot-bench.cmd ..\ICM-1.0.4\src` | 与相邻目录中的 1.0.4 源码对比快照、排序、筛选和内存分配。 |
| `.\tests\view-bench.cmd ..\ICM-1.0.4\src` | 对比连接列表与进程分组的顺序、计数及构建耗时。 |
| `.\build.cmd preview` | 构建独立的离屏预览测试程序。 |
| `.\build\preview.exe --preview` | 用模拟连接生成界面预览，检查控件响应，并在五档 DPI 下对比局部刷新和完整重绘。 |
| `.\tests\performance.ps1 -Seconds 30 -WarmupSeconds 4 -Output .\build\performance.json` | 默认采样发行目录中无配置的便携版。测试开发版时添加 `-Exe .\build\dev\ICM.exe`。 |
| `.\build\preview.exe --soak 60` | 运行 60 秒离屏压力测试。将参数改为 43200 可测试 12 小时，休眠时间不计入。日志位于预览程序旁的 soak 子目录。 |
| `.\tests\soak-report.ps1 -Path <metrics.csv 路径>` | 检查测试时长、绘制结果、点击区域与 DPI 覆盖，并汇总句柄与内存。 |
| `.\tests\tray.ps1 -Seconds 20` | 在没有运行中实例时测量发行目录中便携版的空闲托盘进程，测试后自行退出。 |
| `.\build\dev\ICM.exe --tray` | 仅启动开发版托盘。 |
| `.\build\dev\ICM.exe --exit` | 退出当前会话的开发版 ICM，等待托盘进程结束。等待超时会返回失败。 |

普通回归使用模拟规则与回环连接。[1.0.3 的五项独立网络验证](docs/validation-1.0.3.md)使用自建连接、Ubuntu 回显端和一条临时创建的专用出站规则。完整复测条件见[受控网络测试说明](tests/live-network.md)。

</details>
