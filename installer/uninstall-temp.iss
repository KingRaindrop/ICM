{ The Inno uninstaller is still executing its temporary copy at usDone.
  A short-lived, non-elevated Windows PowerShell process can wait until it
  exits. Only a strict leaf name, a digest and a numeric PID cross the
  command line. No user-supplied paths or uninstall parameters are executed. }
function ModulePath(Module: THandle; Buffer: String; Count: Cardinal): Cardinal;
  external 'GetModuleFileNameW@kernel32.dll stdcall uninstallonly';
function UninstallPid: Cardinal;
  external 'GetCurrentProcessId@kernel32.dll stdcall uninstallonly';

procedure FinishUninstallTemp;
var Image, Folder, Leaf, Digest, Host, Cmd: String; I, Status, N: Integer;
begin
  Image := StringOfChar(' ',32768);
  N := ModulePath(0,Image,Length(Image));
  if (N<=0) or (N>=Length(Image)) then exit;
  SetLength(Image,N);
  if CompareText(ExtractFileName(Image),'_unins.tmp')<>0 then exit;
  Folder := ExtractFileDir(Image);
  Leaf := ExtractFileName(Folder);
  if not SamePath(ExtractFileDir(Folder), ExtractFileDir(ExpandConstant('{tmp}'))) then exit;
  if (Length(Leaf)<>27) or (Copy(Leaf,1,3)<>'is-') or (Copy(Leaf,14,14)<>'-uninstall.tmp') then exit;
  for I:=4 to 13 do
    if Pos(Leaf[I],'ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789')=0 then exit;
  if not FileExists(AddBackslash(Folder)+'_unins-done.tmp') then exit;
  Digest := GetSHA256OfFile(Image);
  if Length(Digest)<>64 then exit;
  Host := ExpandConstant('{sys}\WindowsPowerShell\v1.0\powershell.exe');
  if not FileExists(Host) then exit;

  { Never scan the Temp tree. Refuse junctions, extra files and mismatched
    content. If anything prevents cleanup, leave it to Inno's normal policy. }
  Cmd := '-NoLogo -NoProfile -NonInteractive -Command "' +
    '$ErrorActionPreference=''Stop''; ' +
    '$p=Get-Process -Id '+IntToStr(UninstallPid)+' -ErrorAction SilentlyContinue; ' +
    'if($p -and !$p.WaitForExit(15000)){exit 1}; ' +
    '$d=[IO.Path]::Combine([IO.Path]::GetTempPath(),'''+Leaf+'''); ' +
    '$f=[IO.Path]::Combine($d,''_unins.tmp''); ' +
    '$m=[IO.Path]::Combine($d,''_unins-done.tmp''); ' +
    'foreach($path in @($d,$f,$m)){if([IO.File]::GetAttributes($path) -band [IO.FileAttributes]::ReparsePoint){exit 1}}; ' +
    'if([IO.Directory]::GetFileSystemEntries($d).Length -ne 2 -or [IO.FileInfo]::new($m).Length -ne 0){exit 1}; ' +
    '$sha=[Security.Cryptography.SHA256]::Create(); $s=[IO.File]::OpenRead($f); ' +
    'try{$hash=[BitConverter]::ToString($sha.ComputeHash($s)).Replace(''-'','''')}finally{$s.Dispose();$sha.Dispose()}; ' +
    'if($hash -ne '''+Digest+'''){exit 1}; ' +
    '[IO.File]::Delete($f); [IO.File]::Delete($m); ' +
    '[IO.Directory]::Delete($d,$false)' +
    '"';
  if Exec(Host, Cmd, ExpandConstant('{sys}'), SW_HIDE, ewNoWait, Status) then
    Log('ICM temporary copy cleanup started for '+Leaf)
  else Log('Inno will clean its own temporary copy.');
end;
