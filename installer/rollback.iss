{ The application owns the two files published before Inno writes its journal.
  Keep a verified, same-directory copy for the duration of an in-place update. }
type
  TPreviousFile = record
    Path, Backup, BackupStamp, PreviousHash, PreviousStamp, NewHash, Stage, StageStamp, VerifiedStamp: String;
    InstalledBySetup: Boolean;
  end;
  TPreviousValue = record
    Name, Previous, Updated: String;
    Existed: Boolean;
  end;
var
  PriorProgram, PriorGuide: TPreviousFile;
  FilesVerified: Boolean;
  PriorState: array[0..4] of TPreviousValue;
#ifdef TestTag
  LateLock, LateCore, LateGuide: TFileStream;
#endif

function CopyPrevious(Source, Target: String; FailIfExists: Boolean): Boolean;
  external 'CopyFileW@kernel32.dll stdcall setuponly';
function ReplacePrevious(Source, Target: String; Flags: Cardinal): Boolean;
  external 'MoveFileExW@kernel32.dll stdcall setuponly';

function ReadSetupValue(const Name: String; var Data: String): Boolean;
begin
#ifdef FileTest
  Data := GetIniString('State',Name,'',AddBackslash(InstallPath)+'ICM.test.ini');
  Result := Data<>'';
#else
  Result := RegQueryStringValue(HKCU,StateKey,Name,Data);
#endif
end;

procedure SaveValue(Index: Integer; const Name, Updated: String);
begin
  PriorState[Index].Name := Name;
  PriorState[Index].Updated := Updated;
  PriorState[Index].Existed := ReadSetupValue(Name,PriorState[Index].Previous);
end;

function WriteSetupValue(const Name, Data: String): Boolean;
begin
#ifdef FileTest
  Result := SetIniString('State',Name,Data,AddBackslash(InstallPath)+'ICM.test.ini');
#else
  Result := RegWriteStringValue(HKCU,StateKey,Name,Data);
#endif
end;

{ A failed first install has no uninstall record. Keep the recovery token
  outside the destination and bind it to one absolute path. }
function RetryKey(const Path: String): String;
begin
  Result := 'Interrupted'+GetSHA256OfUnicodeString(Lowercase(Path));
end;

{ Remember whether setup created the directory. A path match alone must
  never turn a user's pre-existing or replacement folder into an uninstall item. }
function FolderStamp(const Dir: String): String;
var H: THandle; Info: TProbeFileInfo;
begin
  Result := '';
  H := ProbeFile(Dir,0,7,0,3,$02200000,0);
  if H=THandle(-1) then exit;
  try
    if not ProbeFileInfo(H,Info) or ((Info.Attributes and $410)<>$10) or
       ((Info.IndexHigh=0) and (Info.IndexLow=0)) then exit;
    Result := IntToStr(Info.Volume)+'-'+IntToStr(Info.IndexHigh)+'-'+IntToStr(Info.IndexLow)+
      '-'+IntToStr(Info.CreatedHigh)+'-'+IntToStr(Info.CreatedLow);
  finally
    CloseProbe(H);
  end;
end;

{ The only temporary names we create are <payload>.is-<token>.tmp
  and the same name with a .bak extension for a previous copy. }
function SetupLeaf(const Leaf: String; Backup: Boolean): Boolean;
var Suffix: String; I: Integer;
begin
  Result := False;
  if Copy(Leaf,1,11)='ICM.exe.is-' then Suffix := Copy(Leaf,12,Length(Leaf))
  else if Copy(Leaf,1,14)='Guide.html.is-' then Suffix := Copy(Leaf,15,Length(Leaf))
  else exit;
  if Backup then begin
    if (Length(Suffix)<=8) or (Copy(Suffix,Length(Suffix)-3,4)<>'.bak') then exit;
    Delete(Suffix,Length(Suffix)-3,4);
  end;
  if (Length(Suffix)<=4) or (Copy(Suffix,Length(Suffix)-3,4)<>'.tmp') then exit;
  for I := 1 to Length(Suffix)-4 do
    if Pos(Suffix[I],'0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ')=0 then exit;
  Result := True;
end;

procedure SaveInterrupted(const Item: TPreviousFile; const Path, Stamp: String);
var Key, Data: String; Saved: Boolean;
begin
  if (Stamp='') or (Stamp<>FileStamp(Path)) then exit;
  { Each payload can be either in staging or at its destination. Always key
    by the destination so a manually removed stage also retires its token. }
  Key := RetryKey(Item.Path);
  Data := Item.NewHash + Stamp;
  if NewFolder then Data := Data+'#'+FolderStamp(InstallPath);
  if Path<>Item.Path then Data := Data+'|'+ExtractFileName(Path);
#ifdef FileTest
  Saved := SetIniString('Retry',Key,Data,InstallPath+'.pending.ini');
#else
  Saved := WriteSetupValue(Key,Data);
#endif
  if Saved then Log('ICM retained interrupted file: '+Path)
  else Log('Unable to save interrupted file record: '+Path);
end;

function CheckInterrupted(const Dir, Name: String; Remove: Boolean; var Staged: String): String;
var Path, Key, Data, Digest, Stamp, Folder: String; P: Integer;
#ifdef FileTest
    EmptyIni: AnsiString;
#endif
begin
  Result := '';
  Path := AddBackslash(Dir)+Name;
  Key := RetryKey(Path);
#ifdef FileTest
  Data := GetIniString('Retry',Key,'',Dir+'.pending.ini');
#else
  RegQueryStringValue(HKCU,StateKey,Key,Data);
#endif
  P := Pos('|',Data);
  if P>0 then begin
    Result := CustomMessage('FolderConflict');
    if FileExists(Path) or DirExists(Path) or (Staged<>'') then exit;
    Staged := Copy(Data,P+1,Length(Data));
    if not SetupLeaf(Staged,False) or (Copy(Staged,1,Length(Name))<>Name) then exit;
    Path := AddBackslash(Dir)+Staged;
    Data := Copy(Data,1,P-1);
    Result := '';
  end;
  if FileExists(Path) or DirExists(Path) then begin
    Result := CustomMessage('FolderConflict');
    Digest := Copy(Data,1,64);
    Stamp := Copy(Data,65,Length(Data));
    P := Pos('#',Stamp);
    if P>0 then begin
      Folder := Copy(Stamp,P+1,Length(Stamp));
      Stamp := Copy(Stamp,1,P-1);
    end;
    if not ValidFileDigest(Digest) or (Stamp='') or (Stamp<>FileStamp(Path)) then exit;
    try
      if CompareText(GetSHA256OfFile(Path),Digest)<>0 then begin
        Result := CustomMessage('FolderConflict');
        exit;
      end;
    except
      Result := FileBusy(Path);
      exit;
    end;
    if Remove and (RemoveRecordedFile(Dir,ExtractFileName(Path),Digest,Stamp)<>RemovalDone) then begin
      Result := FileBusy(Path);
      exit;
    end;
    if Remove and (Folder<>'') and (FolderStamp(Dir)=Folder) then NewFolder := True;
    Result := '';
  end;
  if Remove and (Data<>'') then begin
#ifdef FileTest
    DeleteIniEntry('Retry',Key,Dir+'.pending.ini');
    if PlainFile(Dir+'.pending.ini') and LoadStringFromFile(Dir+'.pending.ini',EmptyIni) and
       (Trim(String(EmptyIni))='[Retry]') then DeleteFile(Dir+'.pending.ini');
#else
    RegDeleteValue(HKCU,StateKey,Key);
#endif
    Log('ICM cleared interrupted file: '+Path);
  end;
end;

function CheckFirstInstall(const Dir: String; Remove: Boolean): String;
var Staged: String;
begin
  Result := CheckInterrupted(Dir,'ICM.exe',Remove,Staged);
  if Result='' then Result := CheckInterrupted(Dir,'Guide.html',Remove,Staged);
  if (Result='') and not EmptyFolder(Dir,not Remove,Staged) then Result := CustomMessage('FolderConflict');
end;

{ Upgrades can leave either a backup or an unpublished copy. Both are
  removed only after a successful retry or at uninstall, with proof. }
procedure RememberCopy(const Path, Digest, Stamp: String);
var Data: String;
begin
  if (Stamp='') or (Stamp<>FileStamp(Path)) then exit;
  ReadSetupValue('PendingBackups',Data);
  Data := Data+ExtractFileName(Path)+'|'+Digest+Stamp+';';
  if not WriteSetupValue('PendingBackups',Data) then Log('Unable to register pending backup');
end;

function CleanupBackups: String;
var Data, Keep, Entry, Leaf, Digest, Stamp, Path: String; P: Integer;
begin
  Result := '';
  if not ReadSetupValue('PendingBackups',Data) then exit;
  Keep := '';
  while Pos(';',Data)>0 do begin
    P := Pos(';',Data);
    Entry := Copy(Data,1,P-1);
    Delete(Data,1,P);
    P := Pos('|',Entry);
    if P<2 then continue;
    Leaf := Copy(Entry,1,P-1);
    Digest := Copy(Entry,P+1,64);
    Stamp := Copy(Entry,P+65,Length(Entry));
    if not (SetupLeaf(Leaf,True) or SetupLeaf(Leaf,False)) or
       not ValidFileDigest(Digest) or (Stamp='') then continue;
    Path := AddBackslash(InstallPath)+Leaf;
    if not FileExists(Path) or (Stamp<>FileStamp(Path)) then continue;
    if RemoveRecordedFile(InstallPath,Leaf,Digest,Stamp)=RemovalBusy then begin
      Result := Path;
      Keep := Keep+Entry+';';
    end;
  end;
  if Keep<>'' then WriteSetupValue('PendingBackups',Keep)
  else begin
#ifdef FileTest
    DeleteIniEntry('State','PendingBackups',AddBackslash(InstallPath)+'ICM.test.ini');
#else
    RegDeleteValue(HKCU,StateKey,'PendingBackups');
#endif
  end;
end;

procedure RestoreState;
var I: Integer; Item: TPreviousValue; Current: String;
begin
  for I := 0 to 4 do begin
    Item := PriorState[I];
    if not Item.Existed then continue;
    { Leave concurrent changes, other registry values and preferences alone. }
    if ReadSetupValue(Item.Name,Current) and ((Current=Item.Previous) or (Current<>Item.Updated)) then continue;
    if not WriteSetupValue(Item.Name,Item.Previous) then Log('Unable to restore setup value '+Item.Name);
  end;
end;

#ifdef FileTest
procedure LockTestCopy(const Step, Name, Path: String);
var Before, Peer: String;
begin
  if (Step='published') and (ExpandConstant('{param:ICMTestSwapCopy|}')=Name) then begin
    Before := FileStamp(Path);
    Peer := Path+'.peer';
    if (Before='') or not CopyPrevious(Path,Peer,True) or not ReplacePrevious(Peer,Path,1) or
       (FileStamp(Path)='') or (Before=FileStamp(Path)) then RaiseException('Test replacement failed');
    Log('ICM test identical replacement: '+Name);
    exit;
  end;
  if ExpandConstant('{param:ICMTestLockCopy|}')<>Step+'-'+Name then exit;
  LateCore := TFileStream.Create(Path,$0010);
  Log('ICM test copy lock: '+Step+'-'+Name);
end;
#endif

procedure SavePrevious(var Item: TPreviousFile; const Name, Expected, Updated: String);
var Original, CopyPath, Digest: String;
begin
  Original := AddBackslash(InstallPath)+Name;
  { A missing file has no backup, but a verified replacement may still be
    locked when failed-setup cleanup tries to remove it. }
  Item.Path := Original;
  Item.NewHash := Updated;
  if not FileExists(Original) then exit;
  if not PlainFile(Original) then RaiseException(CustomMessage('FolderConflict'));
  Item.PreviousStamp := FileStamp(Original);
  Digest := GetSHA256OfFile(Original);
  if (CompareText(Digest,Expected)<>0) and
     not ((Name='ICM.exe') and
          (CompareText(Digest,'e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855')=0)) then
    RaiseException(CustomMessage('FolderConflict'));
  CopyPath := Original+'.'+ExtractFileName(ExpandConstant('{tmp}'))+'.bak';
  if not CopyPrevious(Original,CopyPath,True) then begin
    Log('ICM backup copy failed: '+Name+' error '+IntToStr(DLLGetLastError));
    RaiseException(FileBusy(Original));
  end;
  { A reader can already hold the backup exclusively. FileStamp does not
    request data access. Keep the expected digest even if reading fails. }
  Item.Backup := CopyPath;
  Item.BackupStamp := FileStamp(CopyPath);
  Item.PreviousHash := Digest;
#ifdef FileTest
  LockTestCopy('backup',Name,CopyPath);
#endif
  if not PlainFile(CopyPath) or (CompareText(GetSHA256OfFile(CopyPath),Digest)<>0) then
    RaiseException(CustomMessage('CoreError'));
end;

function CreatedInstallFolder: Boolean;
begin
  Result := NewFolder;
end;

procedure BeginUpdate;
var Why: String;
begin
  if InstalledDir='' then begin
    if not DirExists(InstallPath) and not ForceDirectories(InstallPath) then RaiseException(FileBusy(InstallPath));
    Why := CheckFirstInstall(InstallPath,True);
    if Why<>'' then RaiseException(Why);
    NewCore := True;
    NewGuide := WizardIsComponentSelected('guide');
  end else begin
    SaveValue(0,'CoreSHA256','{#ProgramHash}');
    SaveValue(1,'Version','{#AppVersion}');
#ifdef FileTest
    SaveValue(2,'Components',WizardSelectedComponents(False));
#else
    SaveValue(2,'Options',WizardSelectedTasks(False));
    SaveValue(4,'Location',InstallPath);
#endif
    SaveValue(3,'GuideSHA256','{#GuideHash}');
  end;
  SavePrevious(PriorProgram,'ICM.exe',OldCoreHash,'{#ProgramHash}');
  if WizardIsComponentSelected('guide') then
    SavePrevious(PriorGuide,'Guide.html',OldGuideHash,'{#GuideHash}');
end;

procedure WaitForWriter(const Step, Path: String; Attempt: Integer; Code: Cardinal);
begin
  Log('ICM '+Step+' failed: '+ExtractFileName(Path)+' attempt '+IntToStr(Attempt)+' error '+IntToStr(Code));
  { Access denied, sharing violation or lock violation. Never retry a
    collision or an unrelated I/O failure. }
  if (Attempt>=3) or ((Code<>5) and (Code<>32) and (Code<>33)) then RaiseException(FileBusy(Path));
  Sleep(120);
end;

{ AfterInstall exceptions can be ignored by Inno, including in silent mode.
  Run the entire copy transaction in ssInstall, where errors are fatal. Stage
  beside the destination so publication is a rename, even across volumes. }
procedure PublishFile(var Item: TPreviousFile);
var Source, Stage, Leaf: String; Flags, Code: Cardinal; H: THandle; Attempt: Integer; Moved: Boolean;
#ifdef FileTest
    Hold: TFileStream; ShortLock: Boolean;
#endif
begin
  Leaf := ExtractFileName(Item.Path);
  ExtractTemporaryFile(Leaf);
  Source := AddBackslash(ExpandConstant('{tmp}'))+Leaf;
  if CompareText(GetSHA256OfFile(Source),Item.NewHash)<>0 then RaiseException(CustomMessage('CoreError'));
  Stage := Item.Path+'.'+ExtractFileName(ExpandConstant('{tmp}'));
#ifdef FileTest
  ShortLock := (Item.Backup<>'') and (ExpandConstant('{param:ICMTestShortLock|}')=Leaf);
#endif
  for Attempt := 1 to 3 do begin
#ifdef FileTest
    if ShortLock and (Attempt=1) then Hold := TFileStream.Create(Source,$0010);
#endif
    Moved := CopyPrevious(Source,Stage,True);
    if not Moved then Code := DLLGetLastError;
#ifdef FileTest
    if ShortLock and (Attempt=1) then Hold.Free;
#endif
    if Moved then break;
    WaitForWriter('stage copy',Item.Path,Attempt,Code);
  end;
  { Save the staging identity before any fallible verification work. }
  Item.Stage := Stage;
  Item.StageStamp := FileStamp(Stage);
  if not PlainFile(Stage) or (CompareText(GetSHA256OfFile(Stage),Item.NewHash)<>0) then
    RaiseException(CustomMessage('CoreError'));
  Flags := 0;
  if Item.Backup<>'' then begin
    if not PlainFile(Item.Path) or ((Item.PreviousStamp<>'') and (Item.PreviousStamp<>FileStamp(Item.Path))) or
       (CompareText(GetSHA256OfFile(Item.Path),Item.PreviousHash)<>0) then
      RaiseException(CustomMessage('FolderConflict'));
    Flags := 1;
  end;
#ifdef FileTest
  LockTestCopy('stage',Leaf,Stage);
#endif
  { A recent reinstall can give the destination its old creation time
    during rename. Resolve the new stamp via the same handle, not by
    opening a name that could already belong to a replacement. }
  H := ProbeFile(Stage,0,7,0,3,$00200000,0);
  if H=THandle(-1) then RaiseException(FileBusy(Stage));
  try
    if Item.StageStamp<>HandleStamp(H) then RaiseException(CustomMessage('FolderConflict'));
    for Attempt := 1 to 3 do begin
      if Attempt>1 then begin
        { Both names may have changed during the wait. A fresh install
          still uses a no-replace rename, even after a sharing failure. }
        if (Item.StageStamp='') or (Item.StageStamp<>FileStamp(Stage)) or
           (CompareText(GetSHA256OfFile(Stage),Item.NewHash)<>0) then
          RaiseException(CustomMessage('FolderConflict'));
        if (Flags<>0) and ((Item.PreviousStamp='') or (Item.PreviousStamp<>FileStamp(Item.Path)) or
           (CompareText(GetSHA256OfFile(Item.Path),Item.PreviousHash)<>0)) then
          RaiseException(CustomMessage('FolderConflict'));
      end;
#ifdef FileTest
      if ShortLock and (Attempt=1) then Hold := TFileStream.Create(Item.Path,$0020);
#endif
      Moved := ReplacePrevious(Stage,Item.Path,Flags);
      if not Moved then Code := DLLGetLastError;
#ifdef FileTest
      if ShortLock and (Attempt=1) then begin
        Hold.Free;
        if not Moved then begin
          if ExpandConstant('{param:ICMTestSwapCopy|}')='incoming' then begin
            if not CopyPrevious(Stage,Item.Path+'.peer',True) or
               not ReplacePrevious(Item.Path+'.peer',Item.Path,1) then RaiseException('Test replacement failed');
            Log('ICM test identical replacement: incoming');
          end else LockTestCopy('published',Leaf,Item.Path);
        end;
      end;
#endif
      if Moved then break;
      WaitForWriter('publish',Item.Path,Attempt,Code);
    end;
    Item.InstalledBySetup := True;
    Item.VerifiedStamp := HandleStamp(H);
  finally
    CloseProbe(H);
  end;
#ifdef FileTest
  LockTestCopy('published',Leaf,Item.Path);
#endif
end;

{ DeinitializeSetup also runs after fatal ssInstall exceptions. Keep the
  staging record until then, just like the old file backup. }
procedure FinishStage(const Item: TPreviousFile);
begin
  if (Item.Stage='') or Item.InstalledBySetup then exit;
  if RemoveRecordedFile(InstallPath,ExtractFileName(Item.Stage),Item.NewHash,Item.StageStamp)<>RemovalBusy then exit;
  if InstalledDir='' then SaveInterrupted(Item,Item.Stage,Item.StageStamp)
  else RememberCopy(Item.Stage,Item.NewHash,Item.StageStamp);
end;

{ A reader may have opened the new file after setup replaced it. If it still
  denies replacement, retain the verified installed hash for retry or removal.
  Do not dereference a replacement link or claim unknown content. }
function RegisterForRetry(const Item: TPreviousFile; Index: Integer): Boolean;
var Current: String; Value: TPreviousValue;
begin
  Result := False;
  Value := PriorState[Index];
  if not PlainFile(Item.Path) then exit;
  if (Item.VerifiedStamp<>'') and (FileStamp(Item.Path)<>Item.VerifiedStamp) then exit;
  try
    if CompareText(GetSHA256OfFile(Item.Path),Item.NewHash)<>0 then exit;
  except
    { The post-copy check verified the packaged bytes before the lock.
      Register only that digest, and only for the same unchanged file.
      Repair and removal still re-read the actual bytes after unlocking. }
    if (Item.VerifiedStamp='') or (FileStamp(Item.Path)<>Item.VerifiedStamp) then exit;
    Log('ICM retained post-copy identity during sharing violation: '+ExtractFileName(Item.Path));
  end;
  if ReadSetupValue(Value.Name,Current) and (Current<>Value.Previous) and
     (Current<>Value.Updated) then exit;
  Result := WriteSetupValue(Value.Name,Item.NewHash) and ReadSetupValue(Value.Name,Current)
            and (Current=Item.NewHash);
  if Result then begin
    Log('ICM retained verified digest for retry: '+ExtractFileName(Item.Path));
    if not WizardSilent then MsgBox(LocalText(
      '文件正在使用，未能恢复旧版本。请关闭占用它的程序后重新运行此安装包。',
      'A file is in use. Close the program using it and rerun this installer to finish the update.'),mbError,MB_OK);
  end;
end;

procedure RemoveNewFile(const Item: TPreviousFile; Index: Integer; const Name, Digest: String);
begin
  if not Item.InstalledBySetup or
     (RemoveRecordedFile(InstallPath,Name,Digest,Item.VerifiedStamp)<>RemovalBusy) then exit;
  if Item.VerifiedStamp='' then exit;
  if InstalledDir='' then begin SaveInterrupted(Item,Item.Path,Item.VerifiedStamp); exit; end;
  if not RegisterForRetry(Item,Index) then exit;
  { A failed upgrade may have added a guide to a core-only installation.
    Preserve that selection and let repair or uninstall retry removal. }
  if (Index=3) and not WriteSetupValue('PendingGuideSHA256',Digest) then
    Log('ICM could not record pending guide removal');
end;

procedure FinishFile(const Item: TPreviousFile; Index: Integer);
var Flags: Cardinal; Digest: String; Attempt: Integer;
begin
  if Item.Backup='' then exit;
  try
    for Attempt := 1 to 4 do begin
      if Attempt>1 then Sleep(180);
#ifdef TestTag
      if (Index=0) and (Attempt=2) and (ExpandConstant('{param:ICMLockAfterCore|}')='5') then begin
        LateCore.Free;
        LateCore := nil;
      end;
#endif
      try
        { Backup reads can fail with a sharing violation too. Retry them
          without bypassing the independent check of the installed bytes. }
        if not PlainFile(Item.Backup) or
           ((Item.BackupStamp<>'') and (Item.BackupStamp<>FileStamp(Item.Backup))) or
           (CompareText(GetSHA256OfFile(Item.Backup),Item.PreviousHash)<>0) then break;
        if Completed then begin
          if DeleteFile(Item.Backup) then exit;
          continue;
        end;
        Flags := 0;
        if FileExists(Item.Path) then begin
          if not PlainFile(Item.Path) then exit;
          Digest := GetSHA256OfFile(Item.Path);
          if CompareText(Digest,Item.PreviousHash)=0 then begin
            if DeleteFile(Item.Backup) then exit;
            continue;
          end;
          { A competing writer can install the incoming bytes while our
            rename is blocked. Keep both its file and the old backup. }
          if not Item.InstalledBySetup then begin
            Log('ICM destination changed before publication, backup preserved: '+Item.Backup);
            exit;
          end;
          if (CompareText(Digest,Item.NewHash)<>0) or
             ((Item.VerifiedStamp<>'') and (FileStamp(Item.Path)<>Item.VerifiedStamp)) then begin
            { A post-publication edit must survive, but leave the old
              application usable at its original path whenever possible. }
            if FilesVerified or
               not ReplacePrevious(Item.Path,Item.Backup+'.unverified',0) then exit;
            Log('ICM preserved unverified bytes at '+Item.Backup+'.unverified');
          end else Flags := 1; { MOVEFILE_REPLACE_EXISTING, only for our new bytes. }
        end;
        if ReplacePrevious(Item.Backup,Item.Path,Flags) then begin
          Log('ICM restored previous '+ExtractFileName(Item.Path));
          exit;
        end;
      except
        Log('Cannot restore file: '+GetExceptionMessage);
      end;
    end;
    if not Completed and Item.InstalledBySetup and RegisterForRetry(Item,Index) then begin
      if RemoveRecordedFile(InstallPath,ExtractFileName(Item.Backup),Item.PreviousHash,
          Item.BackupStamp)<>RemovalBusy then exit;
    end;
    { A lock can also outlast rollback before publication starts. In that
      case there is no new digest to register but the old copy is still ours. }
    RememberCopy(Item.Backup,Item.PreviousHash,Item.BackupStamp);
    Log('ICM retained previous version at '+Item.Backup);
  except
    Log('ICM rollback copy retained: '+GetExceptionMessage);
  end;
end;

procedure FinishUpdate;
begin
#ifdef TestTag
  if LateLock<>nil then LateLock.Free;
  if LateGuide<>nil then LateGuide.Free;
#endif
  if not Installing then exit;
  FinishStage(PriorProgram);
  FinishStage(PriorGuide);
  if InstalledDir='' then exit;
  if not Completed then RestoreState;
  if Completed then CleanupBackups;
  FinishFile(PriorProgram,0);
  FinishFile(PriorGuide,3);
end;
