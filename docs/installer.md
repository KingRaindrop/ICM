# ICM 1.0.12 正式版安装、升级与卸载

[下载](https://github.com/KingRaindrop/ICM/releases/tag/v1.0.12) · [本版验证记录](validation-1.0.12.md) · [扫描与绘制对照](validation-1.0.11-fifteen.md#扫描交互与绘制)

| 发行文件 | 内容 |
|---|---|
| `ICM-Setup-1.0.12-x64.exe` | Inno Setup 7 x64 安装器，使用 Pascal Script 与 LZMA2 固实压缩 |
| `ICM-Portable-1.0.12-x64.zip` | 便携版和中英双语离线指南 |
| `ICM.exe` | ZIP 内的便携程序，偏好保存在同目录的 `ICM.settings.ini` |
| `SHA256SUMS.txt` | 安装器、便携 ZIP 和解压后便携程序的 SHA-256 |

## 校验下载文件

下载所需文件和 `SHA256SUMS.txt`。可用 PowerShell 在下载目录计算摘要，将结果与清单中对应文件名的值逐字核对。以下示例校验安装器。校验便携版时，将命令中的文件名换成 ZIP 文件名。

```powershell
Get-FileHash -Algorithm SHA256 -LiteralPath .\ICM-Setup-1.0.12-x64.exe
```

若摘要不一致，请停止运行并核对下载来源。同一页面提供的清单可以帮助发现下载损坏，无法独立证明发布者身份。

安装器、内嵌卸载器、安装版和便携版的主程序沿用 1.0.4 的 **ICM Software** 自签名证书。可在 EXE 的「属性 → 数字签名 → 详细信息 → 查看证书」核对证书。以下是公开证书标识。

| 标识 | 值 |
|---|---|
| 证书指纹（SHA-1） | `8E5CAABADF985254FA0F9A56C5FC5362D35E2AC1` |
| 证书 SHA-256 | `9ED60D4FBDAE0F1608ECDBB21D52022905D9B7DAEE4FB162633B79F71F9E5489` |

Windows 默认不信任自签名证书，SmartScreen 仍可能警告或阻止运行。请不要将此证书导入受信任的根证书库，也不要关闭系统防护。签名校验只能说明文件是否与指定的签名证书匹配。若不能确认来源，请勿运行。参阅[微软的 Windows 应用代码签名说明](https://learn.microsoft.com/zh-cn/windows/apps/package-and-deploy/code-signing-options)。

## 安装

双击 `ICM-Setup-1.0.12-x64.exe`，默认位置为 `%LOCALAPPDATA%\Programs\ICM`。也可选择当前用户可写的本地空目录。安装无需管理员权限、命令行或额外运行库。管理网络连接和系统规则时仍按需请求管理员授权。

如果安装器提示无法写入临时目录或当前用户注册表，请确认文件和安装目录未被标为低完整性。可将发行包重新下载到当前账户的常规下载文件夹，并使用默认安装路径。无需修改系统权限或安全策略。

安装向导截图来自 1.0.4 Beta 的隔离预览版，使用示例路径。关于页来自 1.0.3 Beta。

[中文界面](installer-zh.png) · [英文界面](installer-en.png) · [安装进度](installer-progress.png) · [关于与反馈](about.png)

## 升级和卸载

使用安装版时，先右击托盘图标并选「退出」，再运行新版安装包或从 Windows 设置的「应用」中卸载。升级保留原目录、选项和偏好。同版本执行修复，低版本拒绝覆盖。

如果安装或升级中断、取消指南未完成或快捷方式无法验证，请关闭占用相应文件的程序，再用同一安装包在原目录重试。从 1.0.11 升级中断时，请先重试 1.0.12 安装器，旧版卸载器无法识别新增的恢复记录。卸载期间若主程序、指南或快捷方式持续被占用，卸载会中止，解除占用后可再次卸载。

重试时安装器会核对文件路径、身份和摘要。即使内容相同，原件被替换后的文件也可能需要手动核实。若看到目录冲突提示或以 `.unverified` 结尾的文件，请对照安装日志核实并保留需要的内容，避免批量删除备份。

取消桌面或开始菜单快捷方式时，若出现占用提示，解锁后可修复、重新勾选或卸载。安装器会核对原位置、文件摘要和快捷方式属性，保留已被修改的链接。右键菜单保留首次安装语言。标题、图标或命令已自定义时，取消和卸载会保留该菜单，重新勾选时会提示冲突。

使用便携版时，先从托盘退出，再将新版 ZIP 解压到原目录，替换 `ICM.exe` 和 `Guide.html`。保留同目录的 `ICM.settings.ini` 即可沿用原有偏好。

交互卸载提供以下选择。

- **保留现有规则并继续卸载**。默认选项，不申请管理员权限。静默卸载也保留规则。未解除的持久规则可能继续阻止程序联网。
- **逐条查看或解除规则**。核对安装记录、版本、同目录的实际文件路径和程序 SHA-256，通过后请求管理员授权打开 ICM 的查看器。每条规则单独确认，解除前重新读取并核验。拒绝授权或验证失败后可返回再选，不会自动清空规则。
- **取消卸载**。保留安装。已经明确解除的防火墙规则不会恢复。程序的取消分支使用 Inno Setup 的 [Abort](https://jrsoftware.org/inno-setup/documentation/topic_isxfunc_abort.htm) 和 [原生任务对话框](https://jrsoftware.org/inno-setup/documentation/topic_isxfunc_taskdialogmsgbox.htm)。

卸载按记录清理程序、指南、快捷方式、右键菜单、已知偏好和卸载注册项。用户替换的文件、改过的指南、无关内容、外部依赖和独立便携版偏好均保留。卸载器临时副本由 Windows 自带 PowerShell 在退出后按路径、标志及摘要核对清理，只删除匹配文件和空目录。若 PowerShell 不可用或文件被占用，副本可能留给 Inno 后续清理。无需用户手动执行脚本。

[1.0.12 发行验证和已知限制](validation-1.0.12.md) · [1.0.11 历史记录](validation-1.0.11.md) · [1.0.10 历史记录](validation-1.0.10.md) · [1.0.4 历史记录](validation-1.0.4.md) · [1.0.3 历史记录](validation-1.0.3.md) · [1.0.3 离屏渲染 12 小时观察](stability-12h.md)

## 开发者构建

1.0.12 在写入安装记录前校验主程序和可选指南。静默安装返回非零退出码时，请先检查安装日志。开发阶段的测试范围见[安装恢复验证](validation-eighteen-fixes.md#安装恢复)和[文件占用与替换验证](validation-1.0.11-fifteen.md#安装与打包验证)。

需要 MSVC x64、Windows SDK、PowerShell 和 Inno Setup 7 x64。自签名构建和验签请使用 PowerShell 7.4 或更高版本。版本来自 `VERSION`。低完整性工作区会自动改用用户的「下载 → ICM」作为发行目录。编译器缓存、隔离测试和本地验证日志位于 `%LOCALAPPDATA%\ICM-Build` 和项目的 `build`，不随应用发布。

`release.cmd` 优先调用 `pwsh.exe`，回退到 Windows PowerShell 5.1 时会提示当前环境。执行策略须允许该宿主运行项目脚本，遇到限制可在对应宿主运行 `Get-ExecutionPolicy -List` 查看，或使用已获准的 PowerShell 7 环境。安装测试组合运行时，测试版本使用独立标识，结束后统一恢复正常安装版构建。

| 命令 | 用途 |
|---|---|
| `.\build.cmd` | 生成开发版 `build\dev\ICM.exe`，使用独立的编译中间目录、托盘和窗口 |
| `pwsh -NoProfile -File .\tests\development.ps1` | 在临时项目中构建开发版，验证已有发行文件及摘要清单保持原样 |
| `.\release.cmd` | 构建未签名的安装版和便携版，校验成功后仅清理上一份完整清单中摘要仍匹配的旧版安装包和便携 ZIP |
| `.\release.cmd -StageOnly` | 将候选包写入独立的临时发行目录，保留原发行目录用于升级测试 |
| `.\release.cmd -Bootstrap` | 缺少 Inno Setup 7 时获取固定版本并验证摘要与签名 |
| `.\release.cmd -WizardTest -FileTest -Test` | 运行界面、文件、当前账户注册和卸载回归，测试通过后打包 |
| `.\release.cmd -StageOnly -HistoryTest` | 从 Git 中的 1.0.5 源码构建旧版，使用随机测试标识验证到当前版本的升级和卸载 |
| `pwsh -NoProfile -File .\scripts\verify.ps1` | 校验架构、版本、便携版通道、Inno 安装器标识、ZIP 内容和文件摘要，默认不检查签名 |
| `pwsh -NoProfile -File .\tests\publication.ps1` | 使用独立目录测试发行文件占用、校验失败、回滚和外部修改保护 |

一次发布会独占项目构建目录、共享编译缓存和目标目录的发布锁。直接执行 `build.cmd release` 或 `build.cmd installed` 也会检查项目锁。如果另一进程正在构建，请等待它结束后重试。发现外部写入冲突时，先检查错误信息中的恢复目录，核对文件和摘要后再继续。默认开发构建回归只清理自己创建并核对过的临时内容，失败时保留本次目录。

打包脚本先在输出目录内的独立子目录生成并验证主程序、安装器、便携 ZIP 和摘要文件，再逐项替换。最终复核开始前，脚本同时打开所有输出和现有备份，只允许其他程序读取，直至决定是否提交。提交完成后其他程序可再次修改文件。

替换或最终验证失败时，脚本按相反顺序恢复旧文件并撤回新增文件。如果文件在锁定前被其他程序改写，脚本会保留外部修改，提示包含原件备份的目录。断电或强制终止进程可能中断恢复，重新发布前应核对目录中保留的备份和摘要。

`-Test` 以当前源码构建两个版本，用于验证相邻版本的升级流程。`-HistoryTest` 另外使用本地 Git 中固定的 [1.0.5 源码](https://github.com/KingRaindrop/ICM/tree/0bc531917348f7b08d9d0b98acfc878a3e21b6e0)，包括原有程序、安装脚本和指南。若本地缺少该提交，历史回归会报错。两项可同时执行。每次测试会临时创建独立标识的当前账户注册表项、快捷方式和右键命令，核对升级后安装位置、勾选任务、主题、强调色和刷新间隔，验证失败回滚、降级拦截、修复及卸载。旧版测试包使用本机工具链重新编译，已发布包的签名和摘要应独立验证。

### 验证官方发行包

使用 `v1.0.12` 标签下的源码和脚本，保留 `installer/Guide.html` 的原始内容和换行符。将安装器、便携 ZIP、从 ZIP 解压的 `ICM.exe` 及 `SHA256SUMS.txt` 放进同一个目录。以下示例从项目根目录验证 `dist` 目录中的文件。验签无需私钥，也不会向 Windows 添加受信任根。

```powershell
$thumbprint = '8E5CAABADF985254FA0F9A56C5FC5362D35E2AC1'
pwsh -NoProfile -File .\scripts\verify.ps1 -Directory .\dist -SignThumbprint $thumbprint -SelfSigned
```

脚本检查安装器和便携程序的签名及文件摘要，并核对 ZIP 内的文件内容。安装后的主程序和卸载器需在安装环境中另行检查。自签名模式不使用外部时间戳服务，脚本也会检查证书当前是否在有效期内。

### 为自己的构建签名

签名使用当前用户个人证书库中带私钥的代码签名证书。请用自己的 40 位十六进制证书指纹设置 `$thumbprint`。不要上传私钥、证书容器或口令。构建调用 [Windows SDK SignTool](https://learn.microsoft.com/en-us/windows/win32/seccrypto/signtool) 和 [Inno Setup 签名工具](https://jrsoftware.org/inno-setup/documentation/topic_setup_signtool.htm) 签名，发生签名错误时停止。自签名构建与默认发行目录的验签命令如下。

```powershell
.\release.cmd -SignThumbprint $thumbprint -SelfSigned
pwsh -NoProfile -File .\scripts\verify.ps1 -SignThumbprint $thumbprint -SelfSigned
```

使用 Windows 已信任的证书时，省略 `-SelfSigned`。需要时间戳时，另行指定 HTTPS 时间戳服务，并在验签时要求时间戳。

```powershell
.\release.cmd -WizardTest -FileTest -Test -SignThumbprint $thumbprint -TimestampUrl $timestampUrl
pwsh -NoProfile -File .\scripts\verify.ps1 -SignThumbprint $thumbprint -RequireTimestamp
```

[主安装脚本](../installer/ICM.iss) · [界面](../installer/window.iss) · [生命周期](../installer/lifecycle.iss) · [卸载前规则检查](../installer/uninstall-rules.iss) · [临时文件处理](../installer/uninstall-temp.iss)
