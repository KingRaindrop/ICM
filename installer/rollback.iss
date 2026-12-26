{ Inno does not restore replaced files marked uninsneveruninstall. Keep a
  verified, same-directory copy for the duration of an in-place update. }
type
  TPreviousFile = record
    Path, Backup, PreviousHash, NewHash, VerifiedStamp: String;
  end;
  TPreviousValue = record
    Name, Previous, Updated: String;
    Existed: Boolean;
  end;
var
  PriorProgram, PriorGuide: TPreviousFile;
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

procedure RestoreState;
var I: Integer; Item: TPreviousValue; Current: String;
begin
  for I := 0 to 4 do begin
    Item := PriorState[I];
    if not Item.Existed then continue;
    { Leave concurrent changes, other registry values and preferences alone. }
    if ReadSetupValue(Item.Name,Current) and (Current<>Item.Updated) then continue;
    if not WriteSetupValue(Item.Name,Item.Previous) then Log('Unable to restore setup value '+Item.Name);
  end;
end;

procedure SavePrevious(var Item: TPreviousFile; const Name, Expected, Updated: String);
var Original, CopyPath, Digest: String;
begin
  Original := AddBackslash(InstallPath)+Name;
  if not FileExists(Original) then exit;
  if not PlainFile(Original) then RaiseException(CustomMessage('FolderConflict'));
  Digest := GetSHA256OfFile(Original);
  if (CompareText(Digest,Expected)<>0) and
     not ((Name='ICM.exe') and
          (CompareText(Digest,'e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855')=0)) then
    RaiseException(CustomMessage('FolderConflict'));
  CopyPath := Original+'.'+ExtractFileName(ExpandConstant('{tmp}'))+'.bak';
  if not CopyPrevious(Original,CopyPath,True) then RaiseException(FileBusy(Original));
  if not PlainFile(CopyPath) or (CompareText(GetSHA256OfFile(CopyPath),Digest)<>0) then
    RaiseException(CustomMessage('CoreError'));
  Item.Path := Original;
  Item.Backup := CopyPath;
  Item.PreviousHash := Digest;
  Item.NewHash := Updated;
end;

procedure BeginUpdate;
begin
  if InstalledDir='' then exit;
  SaveValue(0,'CoreSHA256','{#ProgramHash}');
  SaveValue(1,'Version','{#AppVersion}');
#ifdef FileTest
  SaveValue(2,'Components',WizardSelectedComponents(False));
#else
  SaveValue(2,'Options',WizardSelectedTasks(False));
  SaveValue(4,'Location',InstallPath);
#endif
  SaveValue(3,'GuideSHA256','{#GuideHash}');
  SavePrevious(PriorProgram,'ICM.exe',OldCoreHash,'{#ProgramHash}');
  if WizardIsComponentSelected('guide') then
    SavePrevious(PriorGuide,'Guide.html',OldGuideHash,'{#GuideHash}');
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
  try
    if CompareText(GetSHA256OfFile(Item.Path),Item.NewHash)<>0 then exit;
  except
    { The post-copy callback verified the packaged bytes before the lock.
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

procedure FinishFile(const Item: TPreviousFile; Index: Integer);
var Flags: Cardinal; Digest: String; Attempt: Integer;
begin
  if Item.Backup='' then exit;
  try
    for Attempt := 1 to 4 do begin
      if Attempt>1 then Sleep(180);
      if not PlainFile(Item.Backup) or (CompareText(GetSHA256OfFile(Item.Backup),Item.PreviousHash)<>0) then exit;
      if Completed then begin
        if DeleteFile(Item.Backup) then exit;
        continue;
      end;
      try
        Flags := 0;
        if FileExists(Item.Path) then begin
          if not PlainFile(Item.Path) then exit;
          Digest := GetSHA256OfFile(Item.Path);
          if CompareText(Digest,Item.PreviousHash)=0 then begin
            if DeleteFile(Item.Backup) then exit;
            continue;
          end;
          if CompareText(Digest,Item.NewHash)<>0 then exit;
          Flags := 1; { MOVEFILE_REPLACE_EXISTING, only for our new bytes. }
        end;
        if ReplacePrevious(Item.Backup,Item.Path,Flags) then begin
          Log('ICM restored previous '+ExtractFileName(Item.Path));
          exit;
        end;
      except
        Log('Cannot restore file: '+GetExceptionMessage);
      end;
    end;
    if not Completed and RegisterForRetry(Item,Index) and PlainFile(Item.Backup) and
       (CompareText(GetSHA256OfFile(Item.Backup),Item.PreviousHash)=0) and DeleteFile(Item.Backup) then exit;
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
  if not Installing or (InstalledDir='') then exit;
  if not Completed then RestoreState;
  FinishFile(PriorProgram,0);
  FinishFile(PriorGuide,3);
#ifdef TestTag
  if LateCore<>nil then LateCore.Free;
#endif
end;
