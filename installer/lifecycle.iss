const
  InstallRecord = 'Software\Microsoft\Windows\CurrentVersion\Uninstall\{#Identity}_is1';
  StateKey = '{#SetupKey}';
  MenuKey = '{#Verb}';
  PrefsKey = '{#Root}\Preferences';
var
  InstalledDir, InstalledVersion, OldGuideHash, OldOptions: String;
  IsRepair, Installing, Completed, NewDesktop, NewStart, NewVerb, NewGuide, NewCore, NewFolder: Boolean;
  InstallPath, ValidationError: String;

function SelectedOptions(Param: String): String;
begin
  Result := WizardSelectedTasks(False);
end;

function LocalText(const Chinese, English: String): String;
begin
  if ActiveLanguage = 'zh' then Result := Chinese else Result := English;
end;

function SamePath(const A, B: String): Boolean;
begin
  Result := CompareText(RemoveBackslashUnlessRoot(A),RemoveBackslashUnlessRoot(B)) = 0;
end;

function DependenciesPresent: Boolean;
begin
  Result := FileExists(ExpandConstant('{sys}\d2d1.dll')) and
    FileExists(ExpandConstant('{sys}\dwrite.dll')) and
    FileExists(ExpandConstant('{sys}\WindowsCodecs.dll')) and
    FileExists(ExpandConstant('{sys}\iphlpapi.dll')) and
    FileExists(ExpandConstant('{sys}\fwpuclnt.dll')) and
    FileExists(ExpandConstant('{sys}\FirewallAPI.dll'));
end;

function RequiredBytes(const WantGuide: Boolean): Int64;
begin
  { App, uninstaller with log, rounded up for two shortcuts and cluster slack. }
  Result := {#FileSize(Program)} + {#FileSize(AddBackslash(CompilerPath) + "Setup.e64")} + 160 * 1024;
  if WantGuide then Result := Result + {#FileSize("Guide.html")};
end;

function FreeAt(Path: String; var Free: Int64): Boolean;
var Total: Int64; Up: String;
begin
  Result := False;
  Path := RemoveBackslashUnlessRoot(Trim(Path));
  if (Length(Path) < 3) or (Copy(Path,2,2) <> ':\') then exit;
  while not DirExists(Path) do begin
    Up := ExtractFileDir(Path);
    if (Up = '') or (Up = Path) then exit;
    Path := Up;
  end;
  Result := GetSpaceOnDisk64(Path, Free, Total);
end;

function EmptyFolder(const Dir: String): Boolean;
var F: TFindRec;
begin
  Result := True;
  if FindFirst(AddBackslash(Dir)+'*', F) then begin
    try
      repeat
        if (F.Name<>'.') and (F.Name<>'..') then begin Result := False; break; end;
      until not FindNext(F);
    finally
      FindClose(F);
    end;
  end;
end;

function IsOurShortcut(const Link, Dir: String): Boolean;
var Shell, Shortcut: Variant; Target, Args: String;
begin
  Result := False;
  if not FileExists(Link) then exit;
  try
    Shell := CreateOleObject('WScript.Shell');
    Shortcut := Shell.CreateShortcut(Link);
    Target := Shortcut.TargetPath;
    Args := Shortcut.Arguments;
    Result := SamePath(Target,AddBackslash(Dir)+'ICM.exe') and (Args='');
  except
    Log('Shortcut ownership unavailable. Leaving it unchanged.');
  end;
end;

function DesktopLink: String;
begin Result := ExpandConstant('{userdesktop}\{#Identity}.lnk'); end;
function StartLink: String;
begin Result := ExpandConstant('{userprograms}\{#Identity}.lnk'); end;

function IsOurMenu(const Dir: String): Boolean;
var Cmd: String;
begin
  Result := RegQueryStringValue(HKCU, MenuKey+'\command', '', Cmd) and
    (CompareText(Cmd, '"'+AddBackslash(Dir)+'ICM.exe" --inspect "%1"')=0);
end;

function Conflict(const Dir: String): Boolean;
begin
  Result := (WizardIsTaskSelected('desktopicon') and FileExists(DesktopLink) and
            not IsOurShortcut(DesktopLink,Dir)) or
           (WizardIsTaskSelected('startmenu') and FileExists(StartLink) and
            not IsOurShortcut(StartLink,Dir)) or
           (WizardIsTaskSelected('contextmenu') and RegKeyExists(HKCU, MenuKey) and not IsOurMenu(Dir));
end;

procedure RemoveOurMenu(const Dir: String);
begin
  if not IsOurMenu(Dir) then exit;
  RegDeleteValue(HKCU, MenuKey+'\command', '');
  RegDeleteKeyIfEmpty(HKCU, MenuKey+'\command');
  RegDeleteValue(HKCU, MenuKey, 'Icon');
  RegDeleteValue(HKCU, MenuKey, '');
  RegDeleteKeyIfEmpty(HKCU, MenuKey);
end;

procedure RemoveOwnedFile(const Dir, Name, Digest: String);
var Path: String;
begin
  Path := AddBackslash(Dir)+Name;
  if (Digest<>'') and FileExists(Path) then begin
    if CompareText(GetSHA256OfFile(Path),Digest)=0 then begin
      if not DeleteFile(Path) then Log('Unable to delete the installed file: '+Path);
    end
    else Log('Preserving modified file: '+Path);
  end;
end;

function StopSetup(const Reason: String): Boolean;
begin
  Log(Reason);
  if not WizardSilent then MsgBox(Reason,mbError,MB_OK);
  Result := False;
end;

#ifdef TestTag
function HasRestrictedToken(Token: THandle): Boolean;
  external 'IsTokenRestricted@advapi32.dll stdcall';
#endif

function InitializeSetup: Boolean;
var Old, Current, DiskVersion: Int64; Recorded, StateVersion: String;
begin
  Result := True;
#ifdef TestTag
  if HasRestrictedToken(THandle(-4)) then Log('Test process has a restricted Windows token.')
  else Log('No restricting SID reported for the test process.');
#endif
  if not DependenciesPresent then begin
    Result := StopSetup(CustomMessage('Missing')); exit;
  end;
#ifdef FileTest
  Recorded := ExpandConstant('{param:DIR|}');
  if (Recorded='') or (Pos('{#Identity}',Recorded)=0) then begin Result:=False;exit;end;
#ifdef Preview
  if not SamePath(Recorded,ExpandConstant('{src}\{#Identity}')) or DirExists(Recorded) then begin
    Result := False; exit;
  end;
#endif
  StateVersion := AddBackslash(Recorded)+'ICM.test.ini';
  if not FileExists(StateVersion) then exit;
  InstalledDir := Recorded;
  InstalledVersion := GetIniString('State','Version','',StateVersion);
  OldGuideHash := GetIniString('State','GuideSHA256','',StateVersion);
  if not StrToVersion(InstalledVersion,Old) or not StrToVersion('{#AppVersion}',Current) then begin
    Result:=False;exit;
  end;
  StateVersion := InstalledVersion;
#else
  if not RegKeyExists(HKCU,InstallRecord) then exit;
  if not RegQueryStringValue(HKCU,InstallRecord,'InstallLocation',InstalledDir) or
     (InstalledDir='') or not RegQueryStringValue(HKCU,InstallRecord,'DisplayVersion',InstalledVersion) or
     not RegQueryStringValue(HKCU,StateKey,'Location',Recorded) or not SamePath(Recorded,InstalledDir) or
     not StrToVersion(InstalledVersion,Old) or not StrToVersion('{#AppVersion}',Current) then begin
    Result := StopSetup(CustomMessage('Broken')); exit;
  end;
  RegQueryStringValue(HKCU,StateKey,'Options',OldOptions);
  RegQueryStringValue(HKCU,StateKey,'Version',StateVersion);
  RegQueryStringValue(HKCU,StateKey,'GuideSHA256',OldGuideHash);
#endif
  IsRepair := ComparePackedVersion(Old,Current)=0;
  if (ComparePackedVersion(Old,Current)>0) or
     ((StateVersion<>'') and StrToVersion(StateVersion,Old) and
      (ComparePackedVersion(Old,Current)>0)) or
     (GetPackedVersion(AddBackslash(InstalledDir)+'ICM.exe',DiskVersion) and
       (ComparePackedVersion(DiskVersion,Current)>0)) then begin
    Result := StopSetup(CustomMessage('Downgrade')); exit;
  end;
  InstalledDir := RemoveBackslashUnlessRoot(InstalledDir);
end;

function CheckLocation(const Dir: String): String;
var Free: Int64; Path: String;
begin
  Result := CustomMessage('FolderConflict');
  if (Length(Dir)<4) or (Copy(Dir,2,2)<>':\') or FileExists(Dir) then exit;
  if InstalledDir<>'' then begin
    if not SamePath(Dir,InstalledDir) then exit;
  end else if DirExists(Dir) and not EmptyFolder(Dir) then exit;
  Path := AddBackslash(Dir)+'Guide.html';
  if WizardIsComponentSelected('guide') and FileExists(Path) and
      ((OldGuideHash='') or (CompareText(GetSHA256OfFile(Path),OldGuideHash)<>0)) then begin
    Result := LocalText('请先备份并移走目录中改动过的 Guide.html。','Move the modified Guide.html to a safe location first.'); exit;
  end;
  if Conflict(Dir) then begin Result := CustomMessage('Foreign');exit;end;
  if not FreeAt(Dir,Free) or (Free<RequiredBytes(WizardIsComponentSelected('guide'))) then begin
    Result := CustomMessage('NoDisk');exit;
  end;
  Result := '';
end;

#ifndef FileTest
function CanRegisterApp: Boolean;
var Probe: String; CreatedRoot, CreatedState: Boolean;
begin
  { Test the exact user scope before writing files or shortcuts. The normal
    registry section alone owns the persistent keys and uninstall records. }
  CreatedRoot := not RegKeyExists(HKCU, '{#Root}');
  CreatedState := not RegKeyExists(HKCU, StateKey);
  Probe := 'WriteTest' + GetDateTimeString('hhnnsszzz', #0, #0);
  Result := not RegValueExists(HKCU,StateKey,Probe) and RegWriteStringValue(HKCU,StateKey,Probe,'');
  if Result then Result := RegDeleteValue(HKCU,StateKey,Probe);
  if CreatedState then RegDeleteKeyIfEmpty(HKCU,StateKey);
  if CreatedRoot then RegDeleteKeyIfEmpty(HKCU,'{#Root}');
end;
#endif

function PrepareToInstall(var NeedsRestart: Boolean): String;
begin
  InstallPath := ExpandConstant('{app}');
  Result := CheckLocation(InstallPath);
#ifndef FileTest
  if (Result='') and not CanRegisterApp then
    Result := LocalText('无法写入当前用户注册表，安装已停止。请检查账户写入权限，或使用便携版。','Setup cannot write to your user registry. Check access or use the portable edition.');
#endif
  ValidationError := Result;
  if Result<>'' then begin Log(Result);exit;end;
  NewFolder := not DirExists(InstallPath);
  NewCore := not FileExists(AddBackslash(InstallPath)+'ICM.exe');
  NewGuide := WizardIsComponentSelected('guide') and not FileExists(AddBackslash(InstallPath)+'Guide.html');
#ifndef FileTest
  NewDesktop := WizardIsTaskSelected('desktopicon') and not FileExists(DesktopLink);
  NewStart := WizardIsTaskSelected('startmenu') and not FileExists(StartLink);
  NewVerb := WizardIsTaskSelected('contextmenu') and not RegKeyExists(HKCU,MenuKey);
#endif
  Log('ICM selected components: '+WizardSelectedComponents(False)+' / tasks: '+WizardSelectedTasks(False));
end;

procedure VerifyCore;
begin
  if CompareText(GetSHA256OfFile(ExpandConstant('{app}\ICM.exe')),'{#ProgramHash}')<>0 then
    RaiseException(CustomMessage('CoreError'));
end;

procedure VerifyGuide;
begin
  if CompareText(GetSHA256OfFile(ExpandConstant('{app}\Guide.html')),'{#GuideHash}')<>0 then
    RaiseException(CustomMessage('CoreError'));
end;

function OwnedTask(const Task: String): Boolean;
begin
  Result := Pos(','+Task+',',','+Lowercase(OldOptions)+',')>0;
end;

procedure ReconcileOptions;
var Dir: String;
begin
  Dir := ExpandConstant('{app}');
#ifndef FileTest
  if OwnedTask('desktopicon') and not WizardIsTaskSelected('desktopicon') and IsOurShortcut(DesktopLink,Dir) then DeleteFile(DesktopLink);
  if OwnedTask('startmenu') and not WizardIsTaskSelected('startmenu') and IsOurShortcut(StartLink,Dir) then DeleteFile(StartLink);
  if OwnedTask('contextmenu') and not WizardIsTaskSelected('contextmenu') then RemoveOurMenu(Dir);
#endif
  if not WizardIsComponentSelected('guide') then begin
    RemoveOwnedFile(Dir,'Guide.html',OldGuideHash);
#ifndef FileTest
    if not FileExists(AddBackslash(Dir)+'Guide.html') then
      RegDeleteValue(HKCU,StateKey,'GuideSHA256');
#endif
  end;
end;

procedure DeinitializeSetup;
begin
  if Completed or not Installing or (InstallPath='') then exit;
  { Undo only newly created entries for which Inno cannot infer ownership. }
  if NewDesktop and IsOurShortcut(DesktopLink,InstallPath) then DeleteFile(DesktopLink);
  if NewStart and IsOurShortcut(StartLink,InstallPath) then DeleteFile(StartLink);
  if NewVerb then RemoveOurMenu(InstallPath);
  if NewGuide then RemoveOwnedFile(InstallPath,'Guide.html','{#GuideHash}');
  if NewCore then RemoveOwnedFile(InstallPath,'ICM.exe','{#ProgramHash}');
  if NewFolder then RemoveDir(InstallPath);
end;

#include "uninstall-temp.iss"
#ifndef FileTest
#include "uninstall-rules.iss"
#endif

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var Dir, Digest: String;
begin
#ifndef FileTest
  { After Inno's initial confirmation, before any uninstall changes. }
  if CurUninstallStep=usAppMutexCheck then begin
    ChooseRuleReview;
    exit;
  end;
#endif
  if CurUninstallStep=usDone then begin
    try
      FinishUninstallTemp;
    except
      Log('Deferred Inno cleanup: '+GetExceptionMessage);
    end;
    exit;
  end;
  if CurUninstallStep<>usUninstall then exit;
  Dir := ExpandConstant('{app}');
#ifdef FileTest
  Digest := GetIniString('State','GuideSHA256','',AddBackslash(Dir)+'ICM.test.ini');
  RemoveOwnedFile(Dir,'Guide.html',Digest);
  Digest := GetIniString('State','CoreSHA256','',AddBackslash(Dir)+'ICM.test.ini');
  RemoveOwnedFile(Dir,'ICM.exe',Digest);
#else
  RegQueryStringValue(HKCU,StateKey,'Options',OldOptions);
  if OwnedTask('desktopicon') and IsOurShortcut(DesktopLink,Dir) then DeleteFile(DesktopLink);
  if OwnedTask('startmenu') and IsOurShortcut(StartLink,Dir) then DeleteFile(StartLink);
  if OwnedTask('contextmenu') then RemoveOurMenu(Dir);
  if RegQueryStringValue(HKCU,StateKey,'GuideSHA256',Digest) then RemoveOwnedFile(Dir,'Guide.html',Digest);
  if RegQueryStringValue(HKCU,StateKey,'CoreSHA256',Digest) then RemoveOwnedFile(Dir,'ICM.exe',Digest);
  { These are the only values the installed application writes. Never delete
    the entire preferences tree, external dependencies or firewall policies. }
  RegDeleteValue(HKCU,PrefsKey,'Dark');
  RegDeleteValue(HKCU,PrefsKey,'Accent');
  RegDeleteValue(HKCU,PrefsKey,'Period');
  RegDeleteKeyIfEmpty(HKCU,PrefsKey);
#endif
end;
