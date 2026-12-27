const
  InstallRecord = 'Software\Microsoft\Windows\CurrentVersion\Uninstall\{#Identity}_is1';
  StateKey = '{#SetupKey}';
  MenuKey = '{#Verb}';
  PrefsKey = '{#Root}\Preferences';
var
  InstalledDir, InstalledVersion, OldCoreHash, OldGuideHash, OldOptions: String;
  DesktopHash, StartHash: String;
  DesktopPending, StartPending: Boolean;
  RecoverComponents: Boolean;
  IsRepair, Installing, Completed, NewDesktop, NewStart, NewVerb, NewGuide, NewCore, NewFolder: Boolean;
  InstallPath, ValidationError, PreviousUninstaller: String;

function SelectedOptions(Param: String): String;
begin
  Result := WizardSelectedTasks(False);
end;

#ifdef FileTest
function SelectedComponents(Param: String): String;
begin
  Result := WizardSelectedComponents(False);
end;
#endif

function LocalText(const Chinese, English: String): String;
begin
  if ActiveLanguage = 'zh' then Result := Chinese else Result := English;
end;

function SamePath(const A, B: String): Boolean;
begin
  Result := CompareText(RemoveBackslashUnlessRoot(A),RemoveBackslashUnlessRoot(B)) = 0;
end;

function FileAttrs(Name: String): Cardinal;
  external 'GetFileAttributesW@kernel32.dll stdcall';

function PlainFile(const Path: String): Boolean;
begin
  Result := (FileAttrs(Path) and $410)=0; { Not a directory or reparse point. }
end;

function PreviousComponents(const Dir: String): String;
begin
#ifdef FileTest
  Result := GetIniString('State','Components','',AddBackslash(Dir)+'ICM.test.ini');
#else
  Result := '';
  RegQueryStringValue(HKCU,InstallRecord,'Inno Setup: Selected Components',Result);
#endif
end;

function ValidFileDigest(const Value: String): Boolean;
var I: Integer;
begin
  Result := False;
  if Length(Value)<>64 then exit;
  for I := 1 to 64 do
    if Pos(Value[I],'0123456789abcdefABCDEF')=0 then exit;
  Result := True;
end;

#ifndef FileTest
function SavedShortcutHash(const Name, Dir: String; var Pending: Boolean): String;
var Saved, Location: String;
begin
  Result := '';
  { Old installers did not store link digests. A present but damaged
    record is different and never grants permission to replace a link. }
  if RegValueExists(HKCU,StateKey,Name) then begin
    if not RegQueryStringValue(HKCU,StateKey,Name,Result) or
       (not ValidFileDigest(Result) and
        ((Copy(Result,1,1)<>'@') or not RegQueryStringValue(HKCU,StateKey,'Location',Location)
         or not SamePath(Dir,Location))) then Result := 'invalid';
  end;
  { A deselected task is never restored from a stale digest alone. Pending
    removal requires the original, verified digest and matching location. }
  Pending := ValidFileDigest(Result) and
    RegQueryStringValue(HKCU,StateKey,'Pending'+Name,Saved) and (Saved=Result) and
    RegQueryStringValue(HKCU,StateKey,'Location',Location) and SamePath(Dir,Location);
end;
#endif

function PendingGuideRemoval(const Dir: String): Boolean;
#ifndef FileTest
var Pending, Location: String;
#endif
begin
  Result := ValidFileDigest(OldGuideHash) and
#ifdef FileTest
    (GetIniString('State','PendingGuideSHA256','',AddBackslash(Dir)+'ICM.test.ini')=OldGuideHash);
#else
    RegQueryStringValue(HKCU,StateKey,'PendingGuideSHA256',Pending) and (Pending=OldGuideHash) and
    RegQueryStringValue(HKCU,StateKey,'Location',Location) and SamePath(Dir,Location);
#endif
end;

{ Never infer ownership from the file name. A confirmed deselection takes
  precedence over stale hashes left by older installers. On this exact
  version, recover a damaged digest only from an identical packaged file. }
procedure ReadOwnership(const Dir: String);
var Components, RecordPath, Path: String; WithGuide: Boolean;
#ifndef FileTest
    Version: String;
#endif
begin
  Components := Lowercase(PreviousComponents(Dir));
  { If the selection is damaged, only a well-formed digest can serve as
    independent evidence that the optional guide was selected. }
  WithGuide := (Components='core,guide') or (Components='guide,core');
  RecoverComponents := (Components<>'core') and not WithGuide;
  if ((Components='core') and not PendingGuideRemoval(Dir)) or
     (RecoverComponents and not ValidFileDigest(OldGuideHash)) then
    OldGuideHash := '';
#ifdef FileTest
  RecordPath := AddBackslash(Dir)+'ICM.test.ini';
  if GetIniString('State','Version','',RecordPath)<>'{#AppVersion}' then exit;
#else
  DesktopHash := SavedShortcutHash('DesktopSHA256',Dir,DesktopPending);
  StartHash := SavedShortcutHash('StartSHA256',Dir,StartPending);
  if not RegQueryStringValue(HKCU,InstallRecord,'InstallLocation',RecordPath) or
     not SamePath(Dir,RecordPath) or
     not RegQueryStringValue(HKCU,InstallRecord,'DisplayVersion',Version) or
     (Version<>'{#AppVersion}') or
     not RegQueryStringValue(HKCU,StateKey,'Location',RecordPath) or
     not SamePath(Dir,RecordPath) or
     not RegQueryStringValue(HKCU,StateKey,'Version',Version) or
     (Version<>'{#AppVersion}') then exit;
#endif
  try
    Path := AddBackslash(Dir)+'ICM.exe';
    if (OldCoreHash='') or ((CompareText(OldCoreHash,'{#ProgramHash}')<>0) and
       PlainFile(Path) and (CompareText(GetSHA256OfFile(Path),'{#ProgramHash}')=0)) then
      OldCoreHash := '{#ProgramHash}';
    Path := AddBackslash(Dir)+'Guide.html';
    if WithGuide and ((OldGuideHash='') or ((CompareText(OldGuideHash,'{#GuideHash}')<>0) and
       PlainFile(Path) and (CompareText(GetSHA256OfFile(Path),'{#GuideHash}')=0))) then
      OldGuideHash := '{#GuideHash}';
  except
    Log('Unable to recover file ownership: '+GetExceptionMessage);
  end;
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
var Size: Int64;
begin
  { App, uninstaller with log, rounded up for two shortcuts and cluster slack. }
  Result := {#FileSize(Program)} + {#FileSize(AddBackslash(CompilerPath) + "Setup.e64")} + 160 * 1024;
  if WantGuide then Result := Result + {#FileSize("Guide.html")};
  if InstalledDir<>'' then begin
    if FileSize64(AddBackslash(InstalledDir)+'ICM.exe',Size) then Result := Result+Size;
    if WantGuide and FileSize64(AddBackslash(InstalledDir)+'Guide.html',Size) then Result := Result+Size;
  end;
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

function EmptyFolder(const Dir: String; AllowInterrupted: Boolean; const Staged: String): Boolean;
var F: TFindRec;
begin
  Result := True;
  if FindFirst(AddBackslash(Dir)+'*', F) then begin
    try
      repeat
        if (F.Name='.') or (F.Name='..') then continue;
        if AllowInterrupted and ((F.Name='ICM.exe') or (F.Name='Guide.html') or (F.Name=Staged)) then continue;
        Result := False;
        break;
      until not FindNext(F);
    finally
      FindClose(F);
    end;
  end;
end;

#ifndef FileTest
function ValidTasks(const Tasks: String): Boolean;
var Remaining, Seen, Part: String; Delimiter: Integer;
begin
  Result := False;
  if Length(Tasks)>Length('desktopicon,startmenu,contextmenu') then exit;
  Remaining := Lowercase(Tasks);
  Seen := ',';
  while Remaining<>'' do begin
    Delimiter := Pos(',',Remaining);
    if Delimiter=0 then begin
      Part := Remaining;
      Remaining := '';
    end else begin
      if Delimiter=Length(Remaining) then exit;
      Part := Copy(Remaining,1,Delimiter-1);
      Delete(Remaining,1,Delimiter);
    end;
    if (Part<>'desktopicon') and (Part<>'startmenu') and (Part<>'contextmenu') then exit;
    if Pos(','+Part+',',Seen)>0 then exit;
    Seen := Seen+Part+',';
  end;
  Result := True;
end;

function PreviousTasks(const Dir: String): String;
var Location, Tasks: String;
begin
  Result := '';
  { Prefer Inno's own record, including an explicitly empty selection.
    The extra Options value may be missing or stale after a repair. }
  if RegQueryStringValue(HKCU,InstallRecord,'InstallLocation',Location) and
     SamePath(Dir,Location) and
     RegQueryStringValue(HKCU,InstallRecord,'Inno Setup: Selected Tasks',Tasks) and
     ValidTasks(Tasks) then begin Result := Tasks; exit; end;
  if RegQueryStringValue(HKCU,StateKey,'Location',Location) and SamePath(Dir,Location) and
     RegQueryStringValue(HKCU,StateKey,'Options',Tasks) and ValidTasks(Tasks) then
    Result := Tasks;
end;
#endif

function OwnedTask(const Task: String): Boolean;
begin
  Result := Pos(','+Task+',',','+Lowercase(OldOptions)+',')>0;
end;

type
  TProbeFileInfo = record
    Attributes, CreatedLow, CreatedHigh, AccessedLow, AccessedHigh,
    WrittenLow, WrittenHigh, Volume, SizeHigh, SizeLow, Links, IndexHigh, IndexLow: Cardinal;
  end;
function ProbeFileInfo(Handle: THandle; var Info: TProbeFileInfo): Boolean;
  external 'GetFileInformationByHandle@kernel32.dll stdcall';
function ProbeFile(Name: String; Access, Sharing: Cardinal; Security: THandle;
  Disposition, Flags: Cardinal; Template: THandle): THandle;
  external 'CreateFileW@kernel32.dll stdcall';
function CloseProbe(Handle: THandle): Boolean;
  external 'CloseHandle@kernel32.dll stdcall';

{ A zero-access handle can identify the file even during a read-sharing
  violation. A replacement or edit invalidates this provisional identity. }
function HandleStamp(H: THandle): String;
var Info: TProbeFileInfo;
begin
  Result := '';
  if not ProbeFileInfo(H,Info) or ((Info.Attributes and $410)<>0) or (Info.Links<>1) or
     ((Info.IndexHigh=0) and (Info.IndexLow=0)) then exit;
  Result := '@'+IntToStr(Info.Volume)+'-'+IntToStr(Info.IndexHigh)+'-'+IntToStr(Info.IndexLow)+
    '-'+IntToStr(Info.CreatedHigh)+'-'+IntToStr(Info.CreatedLow)+'-'+IntToStr(Info.WrittenHigh)+
    '-'+IntToStr(Info.WrittenLow)+'-'+IntToStr(Info.SizeHigh)+'-'+IntToStr(Info.SizeLow);
end;

function FileStamp(const Path: String): String;
var H: THandle;
begin
  Result := '';
  H := ProbeFile(Path,0,7,0,3,$00200000,0);
  if H=THandle(-1) then exit;
  try
    Result := HandleStamp(H);
  finally
    CloseProbe(H);
  end;
end;

type TShortcutStatus = (ShortcutUnknown, ShortcutOurs, ShortcutForeign);
     TRemovalStatus = (RemovalDone, RemovalForeign, RemovalBusy);
function ShortcutStatus(const Link, Dir, Expected: String; var Digest: String): TShortcutStatus;
var Shell, Shortcut: Variant; Target, Args, Work, Icon, Hotkey, Description: String; Style: Integer;
begin
  Result := ShortcutUnknown;
  if not PlainFile(Link) then begin Result := ShortcutForeign; exit; end;
  try
    Digest := GetSHA256OfFile(Link);
    if (Copy(Expected,1,1)='@') then begin
      if FileStamp(Link)<>Expected then begin Result := ShortcutForeign; exit; end;
    end else if (Expected<>'') and (CompareText(Expected,Digest)<>0) then begin
      Result := ShortcutForeign; exit;
    end;
    Shell := CreateOleObject('WScript.Shell');
    Shortcut := Shell.CreateShortcut(Link);
    Target := Shortcut.TargetPath;
    if Target='' then exit;
    Args := Shortcut.Arguments;
    Work := Shortcut.WorkingDirectory;
    Icon := Shortcut.IconLocation;
    Hotkey := Shortcut.Hotkey;
    Description := Shortcut.Description;
    Style := Shortcut.WindowStyle;
    { These are the defaults written by the current and legacy [Icons]
      entries. A matching path alone cannot identify a customized link. }
    if SamePath(Target,AddBackslash(Dir)+'ICM.exe') and (Args='') and SamePath(Work,Dir)
       and (Icon=',0') and (Hotkey='') and (Description='') and (Style=1) then
      Result := ShortcutOurs
    else Result := ShortcutForeign;
  except
    Log('Shortcut ownership unavailable: '+GetExceptionMessage);
  end;
end;

{ Only called for a recorded task or a link created by this installation.
  A shell reader may briefly hold the link after preflight. Recheck the
  original bytes, target and arguments on every retry. }
function RemoveOwnedShortcut(const Link, Dir, Expected: String): TRemovalStatus;
var Attempt: Integer; Digest, Current: String; Status: TShortcutStatus;
#ifdef TestTag
    Busy, Hold: TFileStream;
#endif
begin
  Result := RemovalDone;
  Digest := Expected;
#ifdef TestTag
  Hold := nil;
  if FileExists(Link) and PlainFile(Link) then begin
    if ExpandConstant('{param:ICMTestBusyShortcut|}')='4' then Hold := TFileStream.Create(Link,$0010);
    if ExpandConstant('{param:ICMTestBusyShortcut|}')='5' then Hold := TFileStream.Create(Link,$0020);
  end;
  try
#endif
  for Attempt := 1 to 4 do begin
    if Attempt>1 then Sleep(120);
    if not FileExists(Link) then exit;
    if not PlainFile(Link) then begin Result := RemovalForeign; exit; end;
    try
#ifdef TestTag
      Busy := nil;
      if ((Attempt=1) and (ExpandConstant('{param:ICMTestBusyShortcut|}')='2')) or
         ((Attempt=2) and (ExpandConstant('{param:ICMTestBusyShortcut|}')='3')) then
        Busy := TFileStream.Create(Link,$0010);
      try
#endif
        Status := ShortcutStatus(Link,Dir,Digest,Current);
#ifdef TestTag
      finally
        if Busy<>nil then Busy.Free;
      end;
#endif
      if Status=ShortcutForeign then begin
        Result := RemovalForeign;
        Log('ICM preserved foreign shortcut: '+Link);
        exit;
      end;
      if Status=ShortcutOurs then begin
        Digest := Current;
#ifdef TestTag
        Busy := nil;
        if (Attempt=1) and ((ExpandConstant('{param:ICMTestBusyShortcut|}')='1') or
           (ExpandConstant('{param:ICMTestBusyShortcut|}')='3')) then
          Busy := TFileStream.Create(Link,$0020);
        try
#endif
          if DeleteFile(Link) then begin
            if Attempt>1 then Log('ICM shortcut removed on retry: '+Link);
            exit;
          end;
          Log('ICM shortcut deletion failed: '+Link);
#ifdef TestTag
        finally
          if Busy<>nil then Busy.Free;
        end;
#endif
      end;
    except
      Log('ICM shortcut removal unavailable: '+GetExceptionMessage);
    end;
  end;
  Result := RemovalBusy;
  Log('ICM could not verify or remove shortcut: '+Link);
#ifdef TestTag
  finally
    if Hold<>nil then Hold.Free;
  end;
#endif
end;

{ OPEN_EXISTING, share read/write/delete. This neither deletes nor
  changes the file. Do this before committing any component or registry change. }
function CanAccessFile(const Path: String; Access, Sharing: Cardinal): Boolean;
var H: THandle; Attempt: Integer; Info: TProbeFileInfo;
begin
  Result := False;
  for Attempt := 1 to 3 do begin
    if not FileExists(Path) then begin Result := True; exit; end;
    if not PlainFile(Path) or ((Access<>1) and ((FileAttrs(Path) and 1)<>0)) then exit;
    H := ProbeFile(Path,Access,Sharing,0,3,$00200000,0);
    if H<>THandle(-1) then begin
      { Inno appends to the journal in place. A second hard link would
        silently change a separate backup despite our exclusive open. }
      Result := ((Access and 2)=0) or (ProbeFileInfo(H,Info) and (Info.Links=1));
      if not CloseProbe(H) then Result := False;
      exit;
    end;
    if Attempt<3 then Sleep(120);
  end;
end;

function CanRemove(const Path: String): Boolean;
begin
  Result := CanAccessFile(Path,$10000,7); { DELETE }
end;

function FileBusy(const Path: String): String;
begin
  Log('ICM file unavailable: '+Path);
  Result := LocalText('文件正被使用或无法访问。请关闭占用它的程序并检查权限后重试。 ',
    'File in use or inaccessible. Close the program using it and check permissions before retrying. ')+ExtractFileName(Path);
end;

function CheckRemoval(const Path, Digest: String): String;
begin
  Result := '';
  if (Digest='') or not FileExists(Path) or not PlainFile(Path) then exit;
  try
    if CompareText(GetSHA256OfFile(Path),Digest)<>0 then exit;
    if CanRemove(Path) then exit;
  except
    Log('Could not read the installed file: '+GetExceptionMessage);
  end;
  Result := FileBusy(Path);
end;

function DesktopLink: String;
begin Result := ExpandConstant('{userdesktop}\{#Identity}.lnk'); end;
function StartLink: String;
begin Result := ExpandConstant('{userprograms}\{#Identity}.lnk'); end;

#ifndef FileTest
{ An in-place update uses the same target. Leave existing shortcuts intact,
  including when a later installer step forces a rollback. }
function CreateDesktopLink: Boolean;
begin Result := not FileExists(DesktopLink); end;
function CreateStartLink: Boolean;
begin Result := not FileExists(StartLink); end;
{ The absence of a shortcut at preflight does not prove creation. Only
  the icon creation callback authorizes cleanup after a failed install. }
#ifdef TestTag
var HeldDesktop, HeldStart: TFileStream;
#endif
function CreatedShortcutId(const Link: String): String;
begin
  { Capture the exact digest before shell extensions can delay registration.
    If a reader got there first, require matching file identity, size and
    times as well as all normal link properties before adopting any digest. }
  Result := FileStamp(Link);
  try
    if PlainFile(Link) then Result := GetSHA256OfFile(Link);
  except
    Log('ICM shortcut digest deferred: '+Link);
  end;
  if Result='' then Result := 'unverified';
end;
procedure CreatedDesktopLink;
begin
  NewDesktop := True;
#ifdef TestTag
  if ExpandConstant('{param:ICMTestBusyShortcut|}')='6' then HeldDesktop := TFileStream.Create(DesktopLink,$0010);
#endif
  DesktopHash := CreatedShortcutId(DesktopLink);
end;
procedure CreatedStartLink;
begin
  NewStart := True;
  StartHash := CreatedShortcutId(StartLink);
#ifdef TestTag
  if ExpandConstant('{param:ICMTestBusyShortcut|}')='6' then HeldStart := TFileStream.Create(StartLink,$0010);
#endif
end;

function TrackedShortcut(const Task: String): Boolean;
begin
  Result := OwnedTask(Task) or ((Task='desktopicon') and DesktopPending)
    or ((Task='startmenu') and StartPending);
end;

function CheckShortcut(const Link, Dir, Task: String; Selected: Boolean; var Expected: String): String;
var Digest: String; Status: TShortcutStatus; Attempt: Integer;
begin
  Result := '';
  if not FileExists(Link) then begin Expected := 'absent'; exit; end;
  { A manually created shortcut can use the same target and arguments. }
  if Selected and not TrackedShortcut(Task) then begin Result := CustomMessage('Foreign'); exit; end;
  { WScript.Shell may report an empty target for a locked shortcut. Only a
    readable shortcut can be classified as a replacement and left alone. }
  for Attempt := 1 to 3 do begin
    if Attempt>1 then Sleep(120);
    Status := ShortcutStatus(Link,Dir,Expected,Digest);
    if Status<>ShortcutUnknown then break;
  end;
  if Status=ShortcutUnknown then Result := FileBusy(Link)
  else if Status=ShortcutForeign then begin
    if not Selected then Expected := 'foreign';
    if Selected then Result := CustomMessage('Foreign');
  end else begin
    Expected := Digest;
    if not CanRemove(Link) then Result := FileBusy(Link);
  end;
end;

{ Called only after Inno has committed all files and registration. Adopt a
  legacy link only if its preflight digest and standard properties agree. }
procedure CommitShortcut(const Link, Dir, Task, Name, Expected: String);
var Attempt: Integer; Digest: String; Status: TShortcutStatus;
begin
  if not WizardIsTaskSelected(Task) then begin
    if TrackedShortcut(Task) and ValidFileDigest(Expected) and
       (RemoveOwnedShortcut(Link,Dir,Expected)=RemovalBusy) then begin
      { Keep the user's task choice off. A later repair, explicit selection
        or uninstall must recheck the exact preflight bytes and properties. }
      if RegWriteStringValue(HKCU,StateKey,Name,Expected) and
         RegWriteStringValue(HKCU,StateKey,'Pending'+Name,Expected) then
        Log('ICM shortcut pending removal: '+Link)
      else Log('ICM could not record pending shortcut removal: '+Link);
      if not WizardSilent then MsgBox(LocalText(
        '未能移除快捷方式。请关闭占用它的程序后重新运行安装程序。 ',
        'Could not remove the shortcut. Close the program using it and rerun setup. ')+Link,mbError,MB_OK);
      exit;
    end;
    RegDeleteValue(HKCU,StateKey,'Pending'+Name);
    RegDeleteValue(HKCU,StateKey,Name);
    exit;
  end;
  RegDeleteValue(HKCU,StateKey,'Pending'+Name);
  for Attempt := 1 to 3 do begin
    if Attempt>1 then Sleep(120);
    Status := ShortcutStatus(Link,Dir,Expected,Digest);
    if Status=ShortcutForeign then break;
    if (Status=ShortcutOurs) and RegWriteStringValue(HKCU,StateKey,Name,Digest) then exit;
  end;
  { Never treat an unverified replacement as a legacy shortcut. }
  if ValidFileDigest(Expected) or (Copy(Expected,1,1)='@') then
    RegWriteStringValue(HKCU,StateKey,Name,Expected)
  else RegWriteStringValue(HKCU,StateKey,Name,'unverified');
  Log('ICM could not record shortcut ownership: '+Link);
  if not WizardSilent then MsgBox(LocalText(
    '未能完成快捷方式验证。请关闭占用它的程序后重新运行安装程序。 ',
    'Could not verify this shortcut. Close the program using it and rerun setup. ')+Link,mbError,MB_OK);
end;
#endif

function CheckRemovals(const Dir: String; Uninstalling: Boolean): String;
begin
  Result := '';
  if Uninstalling then
    Result := CheckRemoval(AddBackslash(Dir)+'ICM.exe',OldCoreHash);
  if Result='' then
    Result := CheckRemoval(AddBackslash(Dir)+'Guide.html',OldGuideHash);
#ifndef FileTest
  if (Result='') and TrackedShortcut('desktopicon') and (Uninstalling or not WizardIsTaskSelected('desktopicon')) then
    Result := CheckShortcut(DesktopLink,Dir,'desktopicon',False,DesktopHash);
  if (Result='') and TrackedShortcut('startmenu') and (Uninstalling or not WizardIsTaskSelected('startmenu')) then
    Result := CheckShortcut(StartLink,Dir,'startmenu',False,StartHash);
#endif
end;

function BinaryType(const Path: String; var Kind: Cardinal): Boolean;
  external 'GetBinaryTypeW@kernel32.dll stdcall setuponly';
function VersionSize(const Path: String; var H: Cardinal): Cardinal;
  external 'GetFileVersionInfoSizeW@version.dll stdcall setuponly';
function VersionData(const Path: String; H, Size: Cardinal; Buffer: String): Boolean;
  external 'GetFileVersionInfoW@version.dll stdcall setuponly';
function VersionField(Buffer, Field: String; var Address: NativeUInt; var Size: Cardinal): Boolean;
  external 'VerQueryValueW@version.dll stdcall setuponly';
procedure ReadTranslation(var Destination: Cardinal; Source, Count: NativeUInt);
  external 'RtlMoveMemory@kernel32.dll stdcall setuponly';
function ReadName(Destination: String; Source: NativeUInt; Capacity: Integer): NativeUInt;
  external 'lstrcpynW@kernel32.dll stdcall setuponly';

{ The journal can outlive the original uninstaller. Do not overwrite a
  replacement just because the journal still matches. Check only positive
  mismatches, allowing missing files, older stubs and missing metadata. }
function ReplacedUninstaller(const Path: String): Boolean;
var H, Size, Languages, Pair, I, Chars: Cardinal; Pairs, Value: NativeUInt;
    Info, Key, Name: String;
begin
  Result := False;
  if not FileExists(Path) then exit;
  if not BinaryType(Path,H) then begin Result := DLLGetLastError=193; exit; end;
  { GetBinaryType can identify arbitrary text named *.exe as DOS. }
  if (H<>0) and (H<>6) then begin Result := True; exit; end; { Win32 or Win64 }
  Size := VersionSize(Path,H);
  if (Size=0) or (Size>MaxInt) then exit;
  Info := StringOfChar(' ',(Size+1) div 2);
  if not VersionData(Path,0,Size,Info) or
     not VersionField(Info,'\VarFileInfo\Translation',Pairs,Languages) or
     (Languages<4) or (Languages>Size) then exit;
  for I := 0 to (Languages div 4)-1 do begin
    ReadTranslation(Pair,Pairs+4*I,4);
    Key := Format('\StringFileInfo\%.4x%.4x\ProductName',[Pair and $FFFF,Pair shr 16]);
    if not VersionField(Info,Key,Value,Chars) or (Chars<2) or (Chars>Size div 2) then continue;
    Name := StringOfChar(' ',Chars);
    if ReadName(Name,Value,Chars)=0 then continue;
    Name := Trim(Name);
    if Name='' then continue;
    Result := CompareText(Name,'{#SetupSetting("VersionInfoProductName")}')<>0;
    if not Result then exit;
  end;
end;

{ Use only the recorded leaf of this installation. Do not enumerate similar
  names, execute a registry command or act on a different directory. }
function CheckUpdateFiles(const Dir: String): String;
var Path, Leaf: String; I: Integer;
begin
  Result := '';
  Path := AddBackslash(Dir)+'ICM.exe';
  if FileExists(Path) and not CanRemove(Path) then begin Result := FileBusy(Path); exit; end;
#ifdef FileTest
  Path := AddBackslash(Dir)+'unins000.exe';
#else
  Result := CustomMessage('Broken');
  if not RegQueryStringValue(HKCU,InstallRecord,'UninstallString',Path) then exit;
  if (Length(Path)>2) and (Path[1]='"') and (Path[Length(Path)]='"') then
    Path := Copy(Path,2,Length(Path)-2);
#endif
  Result := CustomMessage('Broken');
  Leaf := Lowercase(ExtractFileName(Path));
  if not SamePath(Dir,ExtractFileDir(Path)) or (Length(Leaf)<>12) or
     (Copy(Leaf,1,5)<>'unins') or (Copy(Leaf,9,4)<>'.exe') then exit;
  for I := 6 to 8 do if Pos(Leaf[I],'0123456789')=0 then exit;
  PreviousUninstaller := AddBackslash(Dir)+Leaf;
  if not CanRemove(PreviousUninstaller) then begin Result := FileBusy(PreviousUninstaller); exit; end;
  if ReplacedUninstaller(PreviousUninstaller) then begin
    Log('ICM uninstaller differs from installation record');
    exit;
  end;
  Path := ChangeFileExt(PreviousUninstaller,'.dat');
  { Inno opens the existing journal for an exclusive update. }
  if not CanAccessFile(Path,3,0) then begin Result := FileBusy(Path); exit; end;
  Result := '';
end;

function MatchesMenuValue(const Value, Quoted, Suffix: String): Boolean;
begin
  { Match the same path casing variations allowed by CheckLocation, but
    never normalize a custom command argument or icon index. }
  Result := (CompareText(Copy(Value,1,Length(Quoted)),Quoted)=0) and
    (Copy(Value,Length(Quoted)+1,Length(Value))=Suffix);
end;

function IsOurMenu(const Dir: String): Boolean;
var Title, Icon, Cmd, Quoted: String;
begin
  { Setup may run in a different language from the previous installation. }
  Quoted := '"'+AddBackslash(Dir)+'ICM.exe"';
  Result := RegQueryStringValue(HKCU,MenuKey,'',Title) and
    ((Title='{#InspectEN}') or (Title='{#InspectZH}')) and
    RegQueryStringValue(HKCU,MenuKey,'Icon',Icon) and MatchesMenuValue(Icon,Quoted,',0') and
    RegQueryStringValue(HKCU,MenuKey+'\command','',Cmd) and MatchesMenuValue(Cmd,Quoted,' --inspect "%1"');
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

function RemoveRecordedFile(const Dir, Name, Digest, Stamp: String): TRemovalStatus;
var Path: String; Attempt: Integer;
#ifdef TestTag
    Busy: TFileStream; Mode: String;
#endif
begin
  Result := RemovalDone;
  Path := AddBackslash(Dir)+Name;
  if not ValidFileDigest(Digest) then exit;
#ifdef TestTag
  Busy := nil;
  if IsUninstaller and PlainFile(Path) then begin
    Mode := ExpandConstant('{param:ICMTestBusyFile|}');
    if (Mode=Name) or (Mode='short') then begin
      if Name='ICM.exe' then Busy := TFileStream.Create(Path,$0020)
      else Busy := TFileStream.Create(Path,$0010);
      Log('ICM test lock acquired during uninstall: '+Name);
    end;
  end;
  try
#endif
  for Attempt := 1 to 4 do begin
    if Attempt>1 then Sleep(120);
#ifdef TestTag
    if (Mode='short') and (Attempt=2) then begin Busy.Free; Busy := nil; end;
#endif
    if not FileExists(Path) then exit;
    if not PlainFile(Path) or ((Stamp<>'') and (FileStamp(Path)<>Stamp)) then begin
      Result := RemovalForeign;
      exit;
    end;
    try
      if CompareText(GetSHA256OfFile(Path),Digest)<>0 then begin
        Result := RemovalForeign;
        Log('Preserving modified file: '+Path);
        exit;
      end;
      if (Stamp<>'') and (FileStamp(Path)<>Stamp) then begin Result := RemovalForeign; exit; end;
      if DeleteFile(Path) then exit;
    except
      Log('ICM file removal unavailable: '+GetExceptionMessage);
    end;
  end;
  Result := RemovalBusy;
  Log('Unable to delete the installed file: '+Path);
#ifdef TestTag
  finally
    if Busy<>nil then Busy.Free;
  end;
#endif
end;

function RemoveOwnedFile(const Dir, Name, Digest: String): TRemovalStatus;
begin
  Result := RemoveRecordedFile(Dir,Name,Digest,'');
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
  OldCoreHash := GetIniString('State','CoreSHA256','',StateVersion);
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
  OldOptions := PreviousTasks(InstalledDir);
  RegQueryStringValue(HKCU,StateKey,'Version',StateVersion);
  RegQueryStringValue(HKCU,StateKey,'CoreSHA256',OldCoreHash);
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
  ReadOwnership(InstalledDir);
end;

#include "rollback.iss"

function CheckLocation(const Dir: String): String;
var Free: Int64; Path, Digest: String;
begin
  Result := CustomMessage('FolderConflict');
  if (Length(Dir)<4) or (Copy(Dir,2,2)<>':\') or FileExists(Dir) then exit;
  if InstalledDir<>'' then begin
    if not SamePath(Dir,InstalledDir) then exit;
  end else if DirExists(Dir) then begin
    Result := CheckFirstInstall(Dir,False);
    if Result<>'' then exit;
    Result := CustomMessage('FolderConflict');
  end;
  Path := AddBackslash(Dir)+'ICM.exe';
  if DirExists(Path) then exit;
  try
    if (InstalledDir<>'') and FileExists(Path) then begin
      if not PlainFile(Path) then exit;
      Digest := GetSHA256OfFile(Path);
      { Repair a missing or zero-length image, but never replace unknown content. }
      if (CompareText(Digest,OldCoreHash)<>0) and
         (CompareText(Digest,'e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855')<>0) then begin
        Log('ICM core content differs from installation record');
        Result := LocalText('请先备份并移走目录中改动过的 ICM.exe。','Move the modified ICM.exe to a safe location first.'); exit;
      end;
    end;
    Path := AddBackslash(Dir)+'Guide.html';
    if WizardIsComponentSelected('guide') and DirExists(Path) then exit;
    if (InstalledDir<>'') and WizardIsComponentSelected('guide') and FileExists(Path) and
        (not PlainFile(Path) or (OldGuideHash='') or (CompareText(GetSHA256OfFile(Path),OldGuideHash)<>0)) then begin
      Result := LocalText('请先备份并移走目录中改动过的 Guide.html。','Move the modified Guide.html to a safe location first.'); exit;
    end;
  except
    Result := FileBusy(Path); exit;
  end;
#ifndef FileTest
  Result := '';
  if WizardIsTaskSelected('desktopicon') then Result := CheckShortcut(DesktopLink,Dir,'desktopicon',True,DesktopHash);
  if (Result='') and WizardIsTaskSelected('startmenu') then Result := CheckShortcut(StartLink,Dir,'startmenu',True,StartHash);
  if Result<>'' then exit;
  if WizardIsTaskSelected('contextmenu') and RegKeyExists(HKCU, MenuKey) and
     (not OwnedTask('contextmenu') or not IsOurMenu(Dir)) then begin
    Result := CustomMessage('Foreign');exit;
  end;
#endif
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

{ Silent mode never uses the custom task controls. Do not let Inno's defaults
  or a damaged task list override verified selections on repair or upgrade. }
function SelectionToken(const Name: String; Selected: Boolean): String;
begin
  if Selected then Result := Name else Result := '!'+Name;
end;

function HasSetupParam(const Prefix: String): Boolean;
var I: Integer;
begin
  Result := True;
  for I := 1 to ParamCount do
    if CompareText(Copy(ParamStr(I),1,Length(Prefix)),Prefix)=0 then exit;
  Result := False;
end;

function MissingComponentChoice: Boolean;
begin
  Result := RecoverComponents and not HasSetupParam('/COMPONENTS=') and
            not HasSetupParam('/TYPE=') and not HasSetupParam('/LOADINF=');
end;

{ The three tasks are independent. Merge only the named overrides into
  verified choices, never into the damaged task record Inno may have read. }
function InitialTask(const Task: String): Boolean;
var I: Integer; Arg, Options: String;
begin
  if InstalledDir='' then Result := Task='startmenu' else Result := OwnedTask(Task);
  for I := 1 to ParamCount do begin
    Arg := Lowercase(ParamStr(I));
    if Copy(Arg,1,7)='/tasks=' then begin
      Options := ','+Copy(Arg,8,Length(Arg))+',';
      Result := Pos(','+Task+',',Options)>0;
    end else if Copy(Arg,1,12)='/mergetasks=' then begin
      Options := ','+Copy(Arg,13,Length(Arg))+',';
      if Pos(','+Task+',',Options)>0 then Result := True;
      if Pos(',!'+Task+',',Options)>0 then Result := False;
    end;
  end;
end;

procedure RestoreSilentChoices;
begin
  if not WizardSilent or (InstalledDir='') or HasSetupParam('/LOADINF=') then exit;
  if MissingComponentChoice then begin
    if OldGuideHash<>'' then WizardSelectComponents('core,guide')
    else WizardSelectComponents('core,!guide');
  end;
#ifndef FileTest
  if HasSetupParam('/TASKS=') then exit;
  WizardSelectTasks(SelectionToken('desktopicon',InitialTask('desktopicon'))+','+
    SelectionToken('startmenu',InitialTask('startmenu'))+','+SelectionToken('contextmenu',InitialTask('contextmenu')));
#endif
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
begin
  RestoreSilentChoices;
  InstallPath := ExpandConstant('{app}');
  Result := CheckLocation(InstallPath);
  if (Result='') and (InstalledDir<>'') then Result := CheckUpdateFiles(InstallPath);
  if (Result='') and (InstalledDir<>'') then Result := CheckRemovals(InstallPath,False);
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
  NewVerb := WizardIsTaskSelected('contextmenu') and not RegKeyExists(HKCU,MenuKey);
#endif
  Log('ICM selected components: '+WizardSelectedComponents(False)+' / tasks: '+WizardSelectedTasks(False));
end;

function ExpectedDigest(const Name, Digest: String): String;
begin
  Result := Digest;
#ifdef TestTag
  if ExpandConstant('{param:ICMVerifyFailure|}')=Name then begin
    Log('ICM test verification failure: '+Name);
    Result := StringOfChar('0',64);
  end;
#endif
end;

procedure VerifyPublishedFile(var Item: TPreviousFile; const Kind: String);
var Stamp: String;
begin
  if CompareText(GetSHA256OfFile(Item.Path),ExpectedDigest(Kind,Item.NewHash))<>0 then
    RaiseException(CustomMessage('CoreError'));
  { The handle held across the rename identifies the file we published.
    A new occupant with identical bytes must not inherit that identity. }
  Stamp := FileStamp(Item.Path);
  if (Item.VerifiedStamp<>'') and (Item.VerifiedStamp<>Stamp) then
    RaiseException(CustomMessage('FolderConflict'));
  if Item.VerifiedStamp='' then Item.VerifiedStamp := Stamp;
end;

procedure VerifyCore;
begin
  VerifyPublishedFile(PriorProgram,'core');
#ifdef TestTag
  { A controlled, post-preflight sharing violation in isolated tests only. }
  if (InstalledDir='') and (ExpandConstant('{param:ICMLockAfterCore|}')='7') then begin
    LateCore := TFileStream.Create(ExpandConstant('{app}\ICM.exe'),$0010);
    Log('ICM test lock during first install');
    RaiseException(CustomMessage('CoreError'));
  end;
  if (PreviousUninstaller<>'') and (ExpandConstant('{param:ICMLockAfterCore|}')<>'') then begin
    LateLock := TFileStream.Create(PreviousUninstaller,$0020);
    if ExpandConstant('{param:ICMLockAfterCore|}')='2' then
      LateCore := TFileStream.Create(ExpandConstant('{app}\ICM.exe'),$0020);
    if ExpandConstant('{param:ICMLockAfterCore|}')='3' then
      LateCore := TFileStream.Create(ExpandConstant('{app}\ICM.exe'),$0010);
    if (ExpandConstant('{param:ICMLockAfterCore|}')='4') or
       (ExpandConstant('{param:ICMLockAfterCore|}')='5') then
      LateCore := TFileStream.Create(PriorProgram.Backup,$0010);
    Log('ICM test lock acquired after core replacement');
  end;
#endif
end;

procedure VerifyGuide;
begin
  VerifyPublishedFile(PriorGuide,'guide');
#ifdef TestTag
  if ExpandConstant('{param:ICMLockAfterCore|}')='6' then
    LateCore := TFileStream.Create(ExpandConstant('{app}\Guide.html'),$0010);
#endif
end;

procedure ReconcileOptions;
var Dir: String;
begin
  Dir := ExpandConstant('{app}');
#ifndef FileTest
  CommitShortcut(DesktopLink,Dir,'desktopicon','DesktopSHA256',DesktopHash);
  CommitShortcut(StartLink,Dir,'startmenu','StartSHA256',StartHash);
  if OwnedTask('contextmenu') and not WizardIsTaskSelected('contextmenu') then RemoveOurMenu(Dir);
#endif
  if not WizardIsComponentSelected('guide') then begin
#ifdef TestTag
    if ExpandConstant('{param:ICMGuideBusy|}')='1' then
      LateGuide := TFileStream.Create(AddBackslash(Dir)+'Guide.html',$0020);
#endif
    if RemoveOwnedFile(Dir,'Guide.html',OldGuideHash)=RemovalBusy then begin
      if WriteSetupValue('GuideSHA256',OldGuideHash) and
         WriteSetupValue('PendingGuideSHA256',OldGuideHash) then
        Log('ICM guide pending removal')
      else Log('ICM could not record pending guide removal');
      if not WizardSilent then MsgBox(LocalText(
        '未能移除指南。请关闭占用它的程序后重新运行安装程序。',
        'Could not remove the guide. Close the program using it and rerun setup.'),mbError,MB_OK);
      exit;
    end;
    { From this point an edited or separately added guide belongs to the user. }
#ifdef FileTest
    DeleteIniEntry('State','GuideSHA256',AddBackslash(Dir)+'ICM.test.ini');
#else
    RegDeleteValue(HKCU,StateKey,'GuideSHA256');
#endif
  end;
#ifdef FileTest
  DeleteIniEntry('State','PendingGuideSHA256',AddBackslash(Dir)+'ICM.test.ini');
#else
  RegDeleteValue(HKCU,StateKey,'PendingGuideSHA256');
#endif
end;

procedure DeinitializeSetup;
begin
#ifdef TestTag
#ifndef FileTest
  if HeldDesktop<>nil then HeldDesktop.Free;
  if HeldStart<>nil then HeldStart.Free;
#endif
#endif
  FinishUpdate;
  if Completed or not Installing or (InstallPath='') then exit;
  { Undo only newly created entries for which Inno cannot infer ownership. }
  if NewDesktop then RemoveOwnedShortcut(DesktopLink,InstallPath,DesktopHash);
  if NewStart then RemoveOwnedShortcut(StartLink,InstallPath,StartHash);
  if NewVerb then RemoveOurMenu(InstallPath);
  if NewGuide then RemoveNewFile(PriorGuide,3,'Guide.html','{#GuideHash}');
  if NewCore then RemoveNewFile(PriorProgram,0,'ICM.exe','{#ProgramHash}');
#ifdef TestTag
  if LateCore<>nil then LateCore.Free;
#endif
  if NewFolder then RemoveDir(InstallPath);
end;

#include "uninstall-temp.iss"
#ifndef FileTest
#include "uninstall-rules.iss"
#endif

procedure RequireRemovable(const Dir: String);
var Reason: String;
begin
  { The uninstaller runs from a temporary copy, the original must be removable. }
  if not CanRemove(ExpandConstant('{uninstallexe}')) then
    Reason := FileBusy(ExpandConstant('{uninstallexe}'))
  else Reason := CheckRemovals(Dir,True);
  if Reason<>'' then begin
    if not UninstallSilent then MsgBox(Reason,mbError,MB_OK);
    Abort;
  end;
end;

procedure RequireRemoved(Status: TRemovalStatus; const Path: String);
var Reason: String;
begin
  if Status<>RemovalBusy then exit;
  { Inno still permits an abort here. Preserve the application, ownership
    record and uninstaller so the user can close the reader and retry. }
  Reason := FileBusy(Path);
  if not UninstallSilent then MsgBox(Reason,mbError,MB_OK);
  Abort;
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var Dir, BusyBackup: String;
begin
  { After Inno's initial confirmation, before any uninstall changes. }
  if CurUninstallStep=usAppMutexCheck then begin
    Dir := ExpandConstant('{app}');
#ifdef FileTest
    OldGuideHash := GetIniString('State','GuideSHA256','',AddBackslash(Dir)+'ICM.test.ini');
    OldCoreHash := GetIniString('State','CoreSHA256','',AddBackslash(Dir)+'ICM.test.ini');
#else
    OldOptions := PreviousTasks(Dir);
    RegQueryStringValue(HKCU,StateKey,'GuideSHA256',OldGuideHash);
    RegQueryStringValue(HKCU,StateKey,'CoreSHA256',OldCoreHash);
#endif
    ReadOwnership(Dir);
    RequireRemovable(Dir);
#ifndef FileTest
    ChooseRuleReview;
    { Interactive review can remain open for an arbitrary time. }
    if not UninstallSilent then RequireRemovable(Dir);
#endif
    exit;
  end;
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
  InstallPath := Dir;
  BusyBackup := CleanupBackups;
  if BusyBackup<>'' then RequireRemoved(RemovalBusy,BusyBackup);
#ifndef FileTest
  if TrackedShortcut('desktopicon') then
    RequireRemoved(RemoveOwnedShortcut(DesktopLink,Dir,DesktopHash),DesktopLink);
  if TrackedShortcut('startmenu') then
    RequireRemoved(RemoveOwnedShortcut(StartLink,Dir,StartHash),StartLink);
#endif
  RequireRemoved(RemoveOwnedFile(Dir,'Guide.html',OldGuideHash),AddBackslash(Dir)+'Guide.html');
  RequireRemoved(RemoveOwnedFile(Dir,'ICM.exe',OldCoreHash),AddBackslash(Dir)+'ICM.exe');
#ifndef FileTest
  { A core-only install has no Inno uninstall entry for the guide digest.
    Failed additions can still have registered it for a later retry. }
  if PendingGuideRemoval(Dir) then RegDeleteValue(HKCU,StateKey,'GuideSHA256');
  RegDeleteValue(HKCU,StateKey,'PendingGuideSHA256');
  RegDeleteValue(HKCU,StateKey,'PendingDesktopSHA256');
  RegDeleteValue(HKCU,StateKey,'PendingStartSHA256');
  RegDeleteValue(HKCU,StateKey,'DesktopSHA256');
  RegDeleteValue(HKCU,StateKey,'StartSHA256');
  if OwnedTask('contextmenu') then RemoveOurMenu(Dir);
  { These are the only values the installed application writes. Never delete
    the entire preferences tree, external dependencies or firewall policies. }
  RegDeleteValue(HKCU,PrefsKey,'Dark');
  RegDeleteValue(HKCU,PrefsKey,'Accent');
  RegDeleteValue(HKCU,PrefsKey,'Period');
  RegDeleteKeyIfEmpty(HKCU,PrefsKey);
#endif
end;
