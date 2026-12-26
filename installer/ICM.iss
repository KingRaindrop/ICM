#if Ver < EncodeVer(7, 0, 0)
  #error Inno Setup 7 is required
#endif
#ifndef AppVersion
  #define AppVersion GetFileProductVersionString("..\build\installed\ICM.exe")
#endif
#define Program "..\build\installed\ICM.exe"
#if GetFileProductVersionString(Program) != AppVersion
  #error Application and installer versions differ
#endif
#ifdef Preview
  #define TestTag "Preview"
  #define FileTest 1
#endif
#ifdef TestTag
  #define Identity "ICMTest" + TestTag
  #define Channel "Test" + TestTag
#else
  #define Identity "ICM"
  #define Channel "Installed"
#endif
#define Root "Software\" + Identity
#define Verb "Software\Classes\exefile\shell\" + Identity
#define InspectEN "View network connections in ICM"
#define InspectZH "在 ICM 中查看网络连接"
#define SetupKey Root + "\Setup"
#define GuideHash GetSHA256OfFile("Guide.html")
#define ProgramHash GetSHA256OfFile(Program)
#define WizardVersion AppVersion

[Setup]
AppId={#Identity}
AppName={#Identity}
AppVersion={#AppVersion}
AppVerName={#Identity} {#WizardVersion}
#ifdef ICMSignRelease
SignTool=icmsign
SignedUninstaller=yes
#endif
AppPublisher=ICM
VersionInfoVersion={#AppVersion}.0
VersionInfoTextVersion={#AppVersion}
#ifdef FileTest
  #ifndef TestTag
    #error FileTest is restricted to tagged test builds
  #endif
CreateUninstallRegKey=no
VersionInfoProductName={#Identity}.FileTest
#else
VersionInfoProductName={#Identity}
#endif
VersionInfoProductVersion={#AppVersion}.0
VersionInfoProductTextVersion={#AppVersion}
VersionInfoDescription=ICM Network Connection Manager
SetupArchitecture=x64
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.16299
PrivilegesRequired=lowest
DefaultDirName={localappdata}\Programs\{#Identity}
UsePreviousAppDir=yes
UsePreviousTasks=yes
UsePreviousSetupType=yes
UsePreviousLanguage=no
DisableDirPage=no
DisableWelcomePage=yes
DisableProgramGroupPage=yes
DisableReadyPage=yes
DisableFinishedPage=no
DirExistsWarning=no
AppendDefaultDirName=no
AllowRootDirectory=no
AllowUNCPath=no
CreateAppDir=yes
UninstallDisplayIcon={app}\ICM.exe
UninstallDisplayName={#Identity}
Uninstallable=yes
SetupIconFile=..\assets\ICM.ico
OutputDir=..\dist
OutputBaseFilename={#Identity}-Setup-{#AppVersion}-x64
Compression=lzma2/ultra64
SolidCompression=yes
LZMAUseSeparateProcess=no
InternalCompressLevel=ultra
DiskSpanning=no
SetupMutex=Local\ICM.Setup.{#Channel}
AppMutex=Local\ICM.Running.{#Channel}
CloseApplications=no
RestartApplications=no
#ifndef FileTest
ChangesAssociations=yes
#endif
WizardStyle=modern light excludelightbuttons hidebevels
WizardResizable=no
ShowLanguageDialog=no
LanguageDetectionMethod=uilanguage
ShowTasksTreeLines=no
ShowComponentSizes=no
ShowUndisplayableLanguages=no

[Languages]
Name: "en"; MessagesFile: "compiler:Default.isl"
Name: "zh"; MessagesFile: "compiler:Languages\ChineseSimplified.isl"

[CustomMessages]
en.Core=Network Connection Manager
zh.Core=网络连接管理器
en.Guide=Offline user guide
zh.Guide=离线使用指南
en.Desktop=Desktop shortcut
zh.Desktop=桌面快捷方式
en.Start=Start menu shortcut
zh.Start=开始菜单快捷方式
en.RightClick=Explorer menu for .exe files
zh.RightClick=程序文件右键菜单
en.Inspect={#InspectEN}
zh.Inspect={#InspectZH}
en.Downgrade=A newer version of ICM is installed. Setup will exit without changing it.
zh.Downgrade=已安装更高版本的 ICM。为防止意外降级，安装已停止。
en.FolderConflict=Choose an empty local folder. Existing installations can only be updated in place.
zh.FolderConflict=请选择空的本地目录。升级和修复只能使用原安装路径。
en.Foreign=A shortcut or Explorer command has been customized or belongs to another application. Clear the conflicting option to preserve it.
zh.Foreign=同名快捷方式或右键命令已被修改或属于其他程序。请取消勾选冲突的选项以保留原内容。
en.Broken=Setup could not verify the installation record. Please check Apps in Windows Settings.
zh.Broken=无法核实已有安装记录。请在 Windows 设置的应用列表中检查 ICM。
en.NoDisk=Check that this location is accessible and there is sufficient disk space.
zh.NoDisk=请检查安装位置能否访问，以及磁盘空间是否充足。
en.Missing=Windows components required by ICM are missing. Please repair Windows before installing.
zh.Missing=缺少 ICM 需要的 Windows 内置组件，请先修复系统。
en.CoreError=Application integrity check failed.
zh.CoreError=程序完整性校验失败。

[Messages]
#ifdef TestTag
en.ConfirmUninstall=Remove %1 and its test settings? Firewall rules will be preserved.
zh.ConfirmUninstall=确定卸载 %1 并清除测试设置？防火墙规则将保留。
#else
en.ConfirmUninstall=Remove %1 and its settings?%n%nNext, you can keep your firewall rules or review them individually.
zh.ConfirmUninstall=确定卸载 %1 并清除应用设置？%n%n下一步可以选择保留防火墙规则，或逐条查看和解除。
#endif

[Types]
Name: "custom"; Description: "ICM"; Flags: iscustom

[Components]
Name: "core"; Description: "{cm:Core}"; Types: custom; Flags: fixed
Name: "guide"; Description: "{cm:Guide}"; Types: custom

[Tasks]
Name: "desktopicon"; Description: "{cm:Desktop}"; Flags: unchecked
Name: "startmenu"; Description: "{cm:Start}"
Name: "contextmenu"; Description: "{cm:RightClick}"; Flags: unchecked

[Files]
Source: "brand.bmp"; Flags: dontcopy
Source: "{#Program}"; DestDir: "{app}"; Components: core; Flags: ignoreversion uninsneveruninstall; AfterInstall: VerifyCore
Source: "Guide.html"; DestDir: "{app}"; Components: guide; Flags: ignoreversion uninsneveruninstall; AfterInstall: VerifyGuide

#ifdef FileTest
[INI]
Filename: "{app}\ICM.test.ini"; Section: "State"; Key: "CoreSHA256"; String: "{#ProgramHash}"; Flags: uninsdeleteentry
Filename: "{app}\ICM.test.ini"; Section: "State"; Key: "Version"; String: "{#AppVersion}"; Flags: uninsdeleteentry
Filename: "{app}\ICM.test.ini"; Section: "State"; Key: "Components"; String: "{code:SelectedComponents}"; Flags: uninsdeleteentry
Filename: "{app}\ICM.test.ini"; Section: "State"; Key: "GuideSHA256"; String: "{#GuideHash}"; Components: guide; Flags: uninsdeleteentry
[UninstallDelete]
Type: files; Name: "{app}\ICM.test.ini"
#else
[Icons]
Name: "{userdesktop}\{#Identity}"; Filename: "{app}\ICM.exe"; WorkingDir: "{app}"; Tasks: desktopicon; Check: CreateDesktopLink; AfterInstall: CreatedDesktopLink; Flags: uninsneveruninstall
Name: "{userprograms}\{#Identity}"; Filename: "{app}\ICM.exe"; WorkingDir: "{app}"; Tasks: startmenu; Check: CreateStartLink; AfterInstall: CreatedStartLink; Flags: uninsneveruninstall

[Registry]
Root: HKCU; Subkey: "{#Root}"; Flags: uninsdeletekeyifempty
Root: HKCU; Subkey: "{#SetupKey}"; Flags: uninsdeletekeyifempty
Root: HKCU; Subkey: "{#SetupKey}"; ValueType: string; ValueName: "CoreSHA256"; ValueData: "{#ProgramHash}"; Flags: uninsdeletevalue
Root: HKCU; Subkey: "{#SetupKey}"; ValueType: string; ValueName: "Options"; ValueData: "{code:SelectedOptions}"; Flags: uninsdeletevalue
Root: HKCU; Subkey: "{#SetupKey}"; ValueType: string; ValueName: "Version"; ValueData: "{#AppVersion}"; Flags: uninsdeletevalue
Root: HKCU; Subkey: "{#SetupKey}"; ValueType: string; ValueName: "Location"; ValueData: "{app}"; Flags: uninsdeletevalue
Root: HKCU; Subkey: "{#SetupKey}"; ValueType: string; ValueName: "GuideSHA256"; ValueData: "{#GuideHash}"; Components: guide; Flags: uninsdeletevalue
Root: HKCU; Subkey: "{#Verb}"; ValueType: string; ValueName: ""; ValueData: "{cm:Inspect}"; Tasks: contextmenu; Flags: createvalueifdoesntexist
Root: HKCU; Subkey: "{#Verb}"; ValueType: string; ValueName: "Icon"; ValueData: """{app}\ICM.exe"",0"; Tasks: contextmenu; Flags: createvalueifdoesntexist
Root: HKCU; Subkey: "{#Verb}\command"; ValueType: string; ValueName: ""; ValueData: """{app}\ICM.exe"" --inspect ""%1"""; Tasks: contextmenu; Flags: createvalueifdoesntexist

#endif

[Code]
#include "lifecycle.iss"
#include "window.iss"
