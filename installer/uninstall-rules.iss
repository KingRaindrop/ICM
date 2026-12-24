{ Optional, interactive review before uninstall. The uninstaller itself never
  enumerates or removes firewall rules. Only the installed copy of ICM may
  open its existing viewer, which confirms each individual rule removal. }
type TRuleReview = (rrFirst, rrUnverified, rrDenied, rrFailed, rrClosed);

function RuleImagePath(Handle: THandle; Buffer: String; Size, Flags: Cardinal): Cardinal;
  external 'GetFinalPathNameByHandleW@kernel32.dll stdcall uninstallonly';
function RuleDriveType(Root: String): Cardinal;
  external 'GetDriveTypeW@kernel32.dll stdcall uninstallonly';

function RuleViewerStatus(Started: Boolean; Code: Integer): TRuleReview;
begin
  Result := rrFailed;
  if (not Started) and (Code=1223) then Result := rrDenied
  else if Started and (Code=0) then Result := rrClosed;
end;

function RuleRecordMatches(const Dir, Location, Version, Digest: String): Boolean;
begin
  Result := SamePath(Dir,Location) and (Version='{#AppVersion}') and
    (CompareText(Digest,'{#ProgramHash}')=0);
end;

{ Compare the physical paths of both opened files. A packaged shell may
  virtualize all of LocalAppData, even on a fixed drive. The original
  uninstaller is the anchor, never a registry-supplied executable path. }
function PhysicalImage(FileStream: TFileStream): String;
var N: Cardinal;
begin
  Result := StringOfChar(' ',32768);
  N := RuleImagePath(FileStream.Handle,Result,Length(Result),0);
  if (N=0) or (N>=Length(Result)) then begin Result := '';exit;end;
  SetLength(Result,N);
  if (Copy(Result,1,4)<>'\\?\') or (Copy(Result,6,2)<>':\') then begin Result := '';exit;end;
  Delete(Result,1,4);
  if RuleDriveType(Copy(Result,1,3))<>3 then Result := '';
end;

function ReviewInstalledRules: TRuleReview;
var
  Dir, Image, Location, Version, Digest, Resolved: String;
  Locked, Anchor: TFileStream;
  Original, Physical: String;
#ifndef TestTag
  Code: Integer;
  Started: Boolean;
#endif
begin
  Result := rrUnverified;
  try
    { Only use paths from this uninstaller. Never launch a registry command. }
    Dir := RemoveBackslashUnlessRoot(ExpandConstant('{app}'));
    Image := AddBackslash(Dir)+'ICM.exe';
    Original := ExpandConstant('{uninstallexe}');
    Log('ICM rule review checking local installation');
    if (Length(Dir)<4) or (Copy(Dir,2,2)<>':\') or (RuleDriveType(Copy(Dir,1,3))<>3) or
       not SamePath(Dir,ExtractFileDir(ExpandConstant('{uninstallexe}'))) then exit;
    Log('ICM rule review checking installation record');
    if not RegQueryStringValue(HKCU,InstallRecord,'InstallLocation',Location) or
       not SamePath(Dir,Location) or
       not RegQueryStringValue(HKCU,InstallRecord,'DisplayVersion',Version) or
       (Version<>'{#AppVersion}') then exit;
    Log('ICM rule review checking application record');
    if not RegQueryStringValue(HKCU,StateKey,'Location',Location) or
       not RegQueryStringValue(HKCU,StateKey,'Version',Version) or
       not RegQueryStringValue(HKCU,StateKey,'CoreSHA256',Digest) or
       not RuleRecordMatches(Dir,Location,Version,Digest) then exit;

    { fmOpenRead or fmShareDenyWrite. Keep the file locked through verification
      and viewer exit. Refuse redirected paths and compare against the digest
      embedded at compile time, independently of the per-user registry. }
    Log('ICM rule review checking physical directory');
    Locked := TFileStream.Create(Image,$0020);
    try
      Resolved := PhysicalImage(Locked);
      if Resolved='' then exit;
      Anchor := TFileStream.Create(Original,$0040);
      try
        Physical := PhysicalImage(Anchor);
        if (Physical='') or (CompareText(ExtractFileName(Physical),ExtractFileName(Original))<>0)
          or (CompareText(Resolved,AddBackslash(ExtractFileDir(Physical))+'ICM.exe')<>0) then exit;
      finally
        Anchor.Free;
      end;
      Log('ICM rule review checking executable digest');
      Image := Resolved;
      if CompareText(GetSHA256OfFile(Image),'{#ProgramHash}')<>0 then exit;
#ifdef TestTag
      { No elevation or executable launch is compiled into a fixture. }
      Result := RuleViewerStatus(False,1223);
#else
      Result := rrFailed;
      Code := -1;
      Started := ShellExec('runas',Image,LocalText('--rules','--rules-en'),ExpandConstant('{sys}'),
                           SW_SHOWNORMAL,ewWaitUntilTerminated,Code);
      Result := RuleViewerStatus(Started,Code);
#endif
    finally
      Locked.Free;
    end;
  except
    Log('ICM rule review unavailable: '+GetExceptionMessage);
  end;
end;

procedure ChooseRuleReview;
#ifdef TestTag
var Dir: String;
begin
  { Exercise the real path, version and hash checks plus simulated outcomes
    during the isolated registry test. The file-only test omits this unit. }
  Dir := ExpandConstant('{app}');
  if (ReviewInstalledRules=rrDenied) and
     not RuleRecordMatches(Dir,AddBackslash(Dir)+'Other','{#AppVersion}','{#ProgramHash}') and
     not RuleRecordMatches(Dir,Dir,'{#AppVersion}','invalid') and
     (RuleViewerStatus(False,5)=rrFailed) and (RuleViewerStatus(True,1)=rrFailed) and
     (RuleViewerStatus(True,0)=rrClosed) then
    Log('ICM rule review fixture PASS without launch')
  else Log('ICM rule review fixture FAILED without launch');
end;
#else
var Status: TRuleReview; Heading, Detail: String; Choice: Integer;
begin
  if UninstallSilent then begin
    Log('ICM silent uninstall preserves firewall rules.');
    exit;
  end;
  Status := rrFirst;
  repeat
    case Status of
      rrFirst: Heading := LocalText('是否检查 ICM 创建的持久规则？',
        'Review persistent firewall rules created by ICM?');
      rrUnverified: Heading := LocalText('无法验证已安装的 ICM，未打开规则窗口。',
        'The installed copy of ICM could not be verified. The viewer did not start.');
      rrDenied: Heading := LocalText('已取消管理员授权。','Administrator approval was canceled.');
      rrFailed: Heading := LocalText('无法打开规则窗口或读取规则。',
        'ICM could not open the viewer or read the rules.');
      rrClosed: Heading := LocalText('规则窗口已关闭。','The rule viewer has closed.');
    end;
    Detail := LocalText('未解除的规则在卸载后仍然生效。查看规则需要管理员授权，每条规则分别确认。取消卸载不会恢复已解除的规则。',
      'Remaining rules stay in effect after uninstall. Review requires administrator approval. Each removal needs confirmation and cannot be undone by canceling uninstall.');
    Choice := TaskDialogMsgBox(Heading,Detail,mbConfirmation,MB_YESNOCANCEL, [LocalText('保留现有规则并继续卸载','Keep current rules and continue uninstalling'),
       LocalText('逐条查看或解除规则','Review or remove individual rules'),
       LocalText('取消卸载','Cancel uninstall')],IDNO);
    if Choice=IDYES then exit;
    if Choice<>IDNO then Abort;
    Status := ReviewInstalledRules;
  until False;
end;
#endif
