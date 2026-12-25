<p align="center">
  <img src="docs/icm.svg" width="76" height="76" alt="">
</p>

<h1 align="center">ICM 网络连接管理器</h1>

<p align="center">
  <strong>Internet Connection Manager</strong> &nbsp;·&nbsp; Windows&nbsp;x64
</p>

<p align="center">
  查端口、找进程，按程序或目标管理出站连接。<br>
  Trace a port to its process, inspect connections and control outbound access.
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
  <sub>ICM 1.0.10 · 所有截图均为模拟数据 / Sample data</sub>
</p>

## 功能展示

ICM 是一款 Windows 原生桌面工具。它从本机网络表读取 **TCP 连接**和 **UDP 本地端点**。用进程名、PID、IP 或端口搜索，再从一条记录查看对应的程序路径。日常查看使用普通账户权限，执行管理操作时按需请求管理员授权。

<table>
  <tr>
    <td width="50%" valign="top">
      <a href="docs/screenshots/processes.png"><img src="docs/screenshots/processes.png" width="100%" alt="应用进程列表中同名程序的不同 PID / Processes and endpoint counts"></a>
      <br><strong>进程 · Processes</strong><br>
      按 PID 查看 TCP 连接和 UDP 端点，区分同名程序的不同实例。
    </td>
    <td width="50%" valign="top">
      <a href="docs/screenshots/detail.png"><img src="docs/screenshots/detail.png" width="100%" alt="连接详情中的程序路径、远端地址和操作范围 / Connection details and controls"></a>
      <br><strong>详情 · Details</strong><br>
      核对程序路径和远端地址，再选择终止连接、临时阻断或创建持久规则。
    </td>
  </tr>
  <tr>
    <td valign="top">
      <a href="docs/screenshots/about.png"><img src="docs/screenshots/about.png" width="100%" alt="关于与反馈窗口中的异常次数和复制按钮 / Diagnostics and manual feedback"></a>
      <br><strong>诊断 · Diagnostics</strong><br>
      查看读取、绘图与管理失败次数。反馈模板由你手动复制和分享。
    </td>
    <td valign="top">
      <a href="docs/screenshots/settings.png"><img src="docs/screenshots/settings.png" width="100%" alt="深色模式下的 16 种主题色和刷新间隔 / Dark mode, accent colors and refresh intervals"></a>
      <br><strong>外观 · Appearance</strong><br>
      浅色和深色模式各有 16 种主题色。可每 1、2、5 或 10 秒刷新一次。
    </td>
  </tr>
</table>

## 快速使用

**哪个浏览器进程连到了远程端口 993？**

1. 在「实时连接」按 <kbd>Ctrl</kbd> + <kbd>F</kbd>，输入 `993`。检查「远程地址」一列，区分本地端口和远程端口。
2. 点击一条记录查看详情。图中的 `browser.exe` 有多个实例，其中连接 `203.0.113.23:993` 属于 PID `1136`。
3. 切到「应用进程」，选择同一 PID，点击「查看该进程连接」。需要仔细查看时可暂停刷新，网络通信仍会继续。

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

ICM 会将持久规则写入 Windows 防火墙。**退出 ICM 或重启电脑后，规则仍然有效。**创建规则时不会额外执行终止连接。实际效果取决于防火墙开关、组策略和网络环境。

在「拦截规则」中可结束临时阻断或逐条解除 ICM 创建的持久规则。若权限不足，选择「以管理员身份查看规则」。操作前请核对程序路径和目标范围。UDP 表只显示本地端点，IPv6 不支持强制终止单条连接。

## 后台与隐私

- **连接数据留在本机。** ICM 不上传连接列表，不将列表保存为历史记录，也不抓取通信内容。
- **收起后停止轮询。** 默认每 2 秒刷新一次可见列表。收起后通常会释放界面进程，重新打开时再次采集，搜索、翻页和临时筛选也会重置。仍有待确认的操作或临时阻断时，所需进程会保留。彻底退出 ICM 会解除临时阻断。
- **偏好按当前账户保存。** 安装版使用 `HKCU\Software\ICM\Preferences`，便携版写入同目录的 `ICM.settings.ini`。默认不注册开机启动。

## 安装与更新

支持 Windows 10 1709 及以上的 x64 系统，无需另装运行库。升级前请先从系统托盘退出 ICM。主界面为简体中文，安装向导和离线指南支持简体中文与英文。

本版使用 **ICM Software 自签名证书**，Windows 可能显示警告或阻止运行。请先[核对摘要和签名](docs/installer.md#校验下载文件)，不要将证书导入受信任的根证书库。

[安装、升级与卸载](docs/installer.md) · [更新日志](CHANGELOG.md) · [1.0.10 发行验证与 SHA-256](docs/validation-1.0.10.md)

## English

**ICM (Internet Connection Manager)** is a native Windows app for inspecting TCP connections and local UDP endpoints. Search by process name, PID, IP address or port, then open a row to see the executable path and connection details.

**Try the example above.** Press <kbd>Ctrl</kbd> + <kbd>F</kbd> and search for `993`. In the sample data, PID `1136` owns the connection to `203.0.113.23:993`. Open **应用进程** (Processes) and select that PID to see its other connections. Pausing the list keeps network traffic flowing.

| Task | What ICM does |
| --- | --- |
| Inspect connections by app | Compare endpoint counts by PID. The optional Explorer command finds running instances by exact EXE path without launching the file. |
| Close one connection | Ends an established IPv4 TCP connection after checking the process identity. The app can reconnect. |
| Block temporarily | Blocks both directions for a supported non-loopback IPv4 or IPv6 TCP endpoint pair for up to 60 seconds. End the block early under **拦截规则** (Rules). |
| Set an outbound rule | Restrict an executable, a remote IP, or an executable and a specific remote IP and TCP port. Windows Firewall keeps these rules until you remove them. |

**Privacy** — ICM reads local network tables. It does not capture packet contents, upload the connection list or keep a connection history. Polling stops when the window is hidden in the tray.

**Requirements** — Windows 10 version 1709 or later, x64. The app interface is in Simplified Chinese. The installer and offline guide also support English. Viewing connections works as a standard user. Management actions request elevation when needed.

**Before installing** — Exit ICM from the tray before upgrading. Windows may warn about the self-signed ICM Software certificate. Check the [SHA-256 hashes](docs/validation-1.0.10.md) and [signer fingerprint](docs/installer.md#校验下载文件). Do not add the certificate to your trusted roots.

## 性能与稳定性

<details>
<summary><strong>查看版本对照与长期运行记录</strong></summary>

1.0.10 在一次搜索中复用重复长路径的匹配结果。读取不同网络表时会重新核对进程身份，避免将旧连接归到复用同一 PID 的新进程。管理操作仍会复核目标连接。

- [1.0.10 稳定性和性能复查](docs/validation-1.0.10-resilience.md)记录了网络采样、托盘通信、绘制和资源占用的对照结果。
- [1.0.4 与 1.0.5 前台性能对照](docs/performance-1.0.5.md)分别列出大列表基准和真实系统采样，便于区分列表处理耗时与整机 CPU 占用。
- [1.0.3 离屏渲染 12 小时观察](docs/stability-12h.md)使用模拟连接，记录画面一致性、内存和句柄变化。[1.0.4 发行验证](docs/validation-1.0.4.md)记录了此前版本的签名和安装测试。
- [1.0.1 与 1.0.2 资源对比](docs/performance.md)包括空闲托盘、实时连接窗口和大列表构建耗时。

</details>

## 开发与验证

需要 Visual Studio 2022 Build Tools 的 MSVC x64 工具链及 Windows SDK。使用 `C++20`、Win32、Direct2D 和 DirectWrite，静态链接 `C++` 运行库。资源图标已包含。打包另需 Inno Setup 7 x64。自签名构建与验签请使用 PowerShell 7.4 或更高版本，详见[开发者构建](docs/installer.md#开发者构建)。日常运行无需安装额外运行库。

<details>
<summary><strong>构建、打包和测试命令</strong></summary>

| 命令 | 用途 |
| --- | --- |
| `.\release.cmd` | 构建未签名的安装版和便携版并校验，版本号来自 `VERSION`。输出目录默认为 `dist`，检测到低完整性标签时改用当前账户的「下载 → ICM」。 |
| `.\release.cmd -Bootstrap` | 缺少 Inno Setup 7 时，下载并核对固定版本工具链。 |
| `.\release.cmd -WizardTest -FileTest` | 运行中英文原生界面、文件安装与卸载测试，再打包。 |
| `.\release.cmd -Test` | 在当前用户环境实际创建随机标识的测试注册表项、快捷方式、右键命令，验证升级和卸载。 |
| `.\build.cmd` | 仅在项目内生成开发用便携版 `dist\ICM.exe`。重新编译前先从托盘退出运行中的旧版。 |
| `.\tests\run.cmd` | 执行 TCP/UDP 回环、进程分组与筛选、模拟提权操作、模拟双向过滤和防火墙内存草稿测试。无权读取规则时标记 SKIP。 |
| `.\tests\interactions.cmd --stress` | 执行 100 万步离线交互压力测试，覆盖刷新、筛选、分页、缩放和任务切换。 |
| `.\tests\snapshot-bench.cmd ..\ICM-1.0.4\src` | 与相邻目录中的 1.0.4 源码对比快照、排序、筛选和内存分配。 |
| `.\tests\view-bench.cmd ..\ICM-1.0.4\src` | 对比连接列表与进程分组的顺序、计数及构建耗时。 |
| `.\build.cmd preview` | 构建独立的离屏预览测试程序。 |
| `.\build\preview.exe --preview` | 通过示例数据生成预览，检查 32 种主题组合的渲染、色块命中、文字对比度和图标转换。另在五档 DPI 下对比局部刷新和完整重绘。 |
| `.\tests\performance.ps1 -Seconds 30 -WarmupSeconds 4 -Output .\build\performance.json` | 用无配置的便携版按秒采样托盘与前台，保存结果并正常退出。 |
| `.\build\preview.exe --soak 60` | 运行 60 秒离屏压力测试。将参数改为 43200 可测试 12 小时，休眠时间不计入。日志位于预览程序旁的 soak 子目录。 |
| `.\tests\soak-report.ps1 -Path <metrics.csv 路径>` | 检查时长、绘制与点击区域比对、主题和 DPI 覆盖，并汇总句柄与内存。 |
| `.\tests\tray.ps1 -Seconds 20` | 在没有运行中实例时测量空闲托盘进程，测试后自行退出。 |
| `.\dist\ICM.exe --tray` | 仅启动托盘。 |
| `.\dist\ICM.exe --exit` | 正常退出当前会话的 ICM。 |

普通回归使用模拟规则与回环连接。[1.0.3 的五项独立网络验证](docs/validation-1.0.3.md)使用自建连接、Ubuntu 回显端和一条临时创建的专用出站规则。完整复测条件见[受控网络测试说明](tests/live-network.md)。

</details>
