# ICM 1.0.10 Beta 安装、升级与卸载

[下载 Windows x64 发行包](https://github.com/KingRaindrop/ICM/releases/tag/v1.0.10) · [本版验证记录](validation-1.0.10.md) · [性能与稳定性复查](validation-1.0.10-resilience.md)

| 发行文件 | 内容 |
|---|---|
| `ICM-Setup-1.0.10-x64.exe` | Inno Setup 7 x64 安装器，使用 Pascal Script 与 LZMA2 固实压缩 |
| `ICM-Portable-1.0.10-x64.zip` | 便携版和中英双语离线指南 |
| `ICM.exe` | ZIP 内的便携程序，偏好保存在同目录的 `ICM.settings.ini` |
| `SHA256SUMS.txt` | 安装器、便携 ZIP 和解压后便携程序的 SHA-256 |

## 校验下载文件

下载所需文件和 `SHA256SUMS.txt`。可用 PowerShell 在下载目录计算摘要，将结果与清单中对应文件名的值逐字核对。以下示例校验安装器。校验便携版时，将命令中的文件名换成 ZIP 文件名。

```powershell
Get-FileHash -Algorithm SHA256 -LiteralPath .\ICM-Setup-1.0.10-x64.exe
```

若摘要不一致，请停止运行并核对下载来源。同一页面提供的清单可以帮助发现下载损坏，无法独立证明发布者身份。

安装器、内嵌卸载器、安装版和便携版的主程序沿用 1.0.4 的 **ICM Software** 自签名证书。可在 EXE 的「属性 → 数字签名 → 详细信息 → 查看证书」核对证书。以下是公开证书标识。

| 标识 | 值 |
|---|---|
| 证书指纹（SHA-1） | `8E5CAABADF985254FA0F9A56C5FC5362D35E2AC1` |
| 证书 SHA-256 | `9ED60D4FBDAE0F1608ECDBB21D52022905D9B7DAEE4FB162633B79F71F9E5489` |

Windows 默认不信任自签名证书，SmartScreen 仍可能警告或阻止运行。请不要将此证书导入受信任的根证书库，也不要关闭系统防护。签名校验只能说明文件是否与指定的签名证书匹配。若不能确认来源，请勿运行。参阅[微软的 Windows 应用代码签名说明](https://learn.microsoft.com/zh-cn/windows/apps/package-and-deploy/code-signing-options)。

## 安装

双击 `ICM-Setup-1.0.10-x64.exe`，默认位置为 `%LOCALAPPDATA%\Programs\ICM`。也可选择当前用户可写的本地空目录。安装无需管理员权限、命令行或额外运行库。管理网络连接和系统规则时仍按需请求管理员授权。

如果安装器提示无法写入临时目录或当前用户注册表，请确认文件和安装目录未被标为低完整性。可将发行包重新下载到当前账户的常规下载文件夹，并使用默认安装路径。无需修改系统权限或安全策略。

安装向导截图来自 1.0.4 Beta 的隔离预览版，使用示例路径。关于页来自 1.0.3 Beta。

[中文界面](installer-zh.png) · [英文界面](installer-en.png) · [安装进度](installer-progress.png) · [关于与反馈](about.png)

## 升级和卸载

使用安装版时，先右击托盘图标并选「退出」，再运行新版安装包或从 Windows 设置的「应用」中卸载。升级保留原目录、选项和偏好。同版本执行修复，低版本拒绝覆盖。

使用便携版时，先从托盘退出，再将新版 ZIP 解压到原目录，替换 `ICM.exe` 和 `Guide.html`。保留同目录的 `ICM.settings.ini` 即可沿用原有偏好。

交互卸载提供以下选择。

- **保留现有规则并继续卸载**。默认选项，不申请管理员权限。静默卸载也保留规则。未解除的持久规则可能继续阻止程序联网。
- **逐条查看或解除规则**。核对安装记录、版本、同目录的实际文件路径和程序 SHA-256，通过后请求管理员授权打开 ICM 的查看器。每条规则单独确认，解除前重新读取并核验。拒绝授权或验证失败后可返回再选，不会自动清空规则。
- **取消卸载**。保留安装。已经明确解除的防火墙规则不会恢复。程序的取消分支使用 Inno Setup 的 [Abort](https://jrsoftware.org/inno-setup/documentation/topic_isxfunc_abort.htm) 和 [原生任务对话框](https://jrsoftware.org/inno-setup/documentation/topic_isxfunc_taskdialogmsgbox.htm)。

卸载按记录清理程序、指南、快捷方式、右键菜单、已知偏好和卸载注册项。用户替换的文件、改过的指南、无关内容、外部依赖和独立便携版偏好均保留。卸载器临时副本由 Windows 自带 PowerShell 在退出后按路径、标志及摘要核对清理，只删除匹配文件和空目录。若 PowerShell 不可用或文件被占用，副本可能留给 Inno 后续清理。无需用户手动执行脚本。

[1.0.10 发行验证和已知限制](validation-1.0.10.md) · [1.0.4 历史记录](validation-1.0.4.md) · [1.0.3 历史记录](validation-1.0.3.md) · [1.0.3 离屏渲染 12 小时观察](stability-12h.md)

## 开发者构建

需要 MSVC x64、Windows SDK、PowerShell 和 Inno Setup 7 x64。自签名构建和验签请使用 PowerShell 7.4 或更高版本。版本来自 `VERSION`。低完整性工作区会自动改用用户的「下载 → ICM」作为发行目录。编译器缓存、隔离测试和本地验证日志位于 `%LOCALAPPDATA%\ICM-Build` 和项目的 `build`，不随应用发布。

| 命令 | 用途 |
|---|---|
| `.\release.cmd` | 构建未签名的安装版和便携版，完成校验后清理旧发行包 |
| `.\release.cmd -StageOnly` | 将候选包写入独立的临时发行目录，保留原发行目录用于升级测试 |
| `.\release.cmd -Bootstrap` | 缺少 Inno Setup 7 时获取固定版本并验证摘要与签名 |
| `.\release.cmd -WizardTest -FileTest -Test` | 运行界面、文件、当前账户注册和卸载回归，测试通过后打包 |
| `pwsh -NoProfile -File .\scripts\verify.ps1` | 校验架构、版本、ZIP 内容和文件摘要，默认不检查签名 |

### 验证官方发行包

使用 `v1.0.10` 标签下的源码和脚本，保留 `installer/Guide.html` 的原始内容和换行符。将安装器、便携 ZIP、从 ZIP 解压的 `ICM.exe` 及 `SHA256SUMS.txt` 放进同一个目录。以下示例从项目根目录验证 `dist` 目录中的文件。验签无需私钥，也不会向 Windows 添加受信任根。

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
