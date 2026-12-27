# ICM 1.0.12 正式版验证记录

[下载 Windows x64 版](https://github.com/KingRaindrop/ICM/releases/tag/v1.0.12) · [安装与验签](installer.md) · [更新日志](../CHANGELOG.md)

## 发行文件与 SHA-256

升级前请先从系统托盘退出 ICM。下载后核对所选安装器或便携包的摘要。`SHA256SUMS.txt` 还列出了便携 ZIP 内主程序的摘要。

| 文件 | SHA-256 |
| --- | --- |
| [ICM-Setup-1.0.12-x64.exe](https://github.com/KingRaindrop/ICM/releases/download/v1.0.12/ICM-Setup-1.0.12-x64.exe) | `df3320e22c61d3b7abc7c90546dab4b5a99f48d547216036cfc7dd8faeb6d2d2` |
| [ICM-Portable-1.0.12-x64.zip](https://github.com/KingRaindrop/ICM/releases/download/v1.0.12/ICM-Portable-1.0.12-x64.zip) | `0e09d84d51758320e507eba0a1dcfb059bd8d1827d02cfa07e9e3a0804e73c57` |
| [SHA256SUMS.txt](https://github.com/KingRaindrop/ICM/releases/download/v1.0.12/SHA256SUMS.txt) | `b1b19655d6797d678e42880a6aabc0238c4ea722d6a7db0f97e4c3682db9cd74` |
| `ICM.exe`（ZIP 内） | `e91a164fdc7a8d1c640c40f361db8d93049707d61b3dc48b8371f447be319cbb` |

沿用 1.0.11 的 **ICM Software 自签名证书**，未使用受信任的时间戳。Windows 可能显示警告，请按[校验下载文件](installer.md#校验下载文件)核对签名和指纹。不要将证书导入受信任的根证书库。

## 本版复测

- 使用 1.0.12 版本号在两个独立目录中分别执行常规回归和签名构建，启用 MSVC x64 的 `/WX`。每个目录的 80 个输入文件均与工作区逐一比对一致。
- [常规回归](../tests/run.cmd)完成，记录 129 条通过、1 条跳过。通过项包括大表扫描、搜索与规则刷新、托盘通知、模拟管理操作、IPv4 和 IPv6 本机回环及打包回滚。
- [发行校验](../scripts/verify.ps1)通过，覆盖架构、版本、可执行文件用途、签名和清单内三份文件的 SHA-256。便携 ZIP 仅含签名的 `ICM.exe` 与 `Guide.html`，内容与输入一致。安装版主程序另行验签通过。
- [签名反向测试](../tests/signatures.ps1)的 9 个用例均通过。安装器和便携程序分别拒绝错误指纹和三处字节改动，缺少指南的 ZIP 即使重算了清单也无法通过校验。

## 验证范围

当前测试账户无权枚举真实 Windows 防火墙规则，已跳过该项。规则修改和临时阻断采用模拟测试。正式签名安装器只做静态检查，未运行安装、升级或卸载，也未单独提取内嵌卸载器验签。

安装中断恢复、文件替换和并发写入的开发阶段测试见[首轮 20 项](validation-twenty-fixes.md)、[第二轮 18 项](validation-eighteen-fixes.md)和[第三轮 15 项](validation-1.0.11-fifteen.md)。其中使用的隔离测试包与本页的签名文件不同。
