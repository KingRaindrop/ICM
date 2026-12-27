const
  Ink = $291D22;
  Muted = $71645F;
  Purple = $B84763;
  Banner = $FFEBF0;
  Good = $557000;
  Danger = $1E26B3;

var
  Art: TBitmapImage;
  Subheading, Storage, Phase, Eta, CaptionMode, Hint, Selection: TNewStaticText;
  DesktopBox, StartBox, VerbBox, GuideBox: TNewCheckBox;
  Browse: TNewButton;
  Track, Gauge: TBitmapImage;
  Started: Int64;
  LastPct: Integer;
  IsBusy, Initializing, OptionsLoaded: Boolean;
#ifdef Preview
  ProgressCaptured: Boolean;
#endif

function Clock: Int64;
  external 'GetTickCount64@kernel32.dll stdcall';

procedure Place(C: TControl; X,Y,W,H: Integer);
begin
  C.SetBounds(ScaleX(X),ScaleY(Y),ScaleX(W),ScaleY(H));
end;

function TextAt(const S: String; X,Y,W,H,Size: Integer; Shade: TColor; Bold: Boolean): TNewStaticText;
begin
  Result := TNewStaticText.Create(WizardForm);
  Result.Parent := WizardForm;
  Result.AutoSize := False;
  Result.ShowAccelChar := False;
  Result.Font.Name := WizardForm.Font.Name;
  Result.Font.Size := Size;
  Result.Font.Color := Shade;
  if Bold then Result.Font.Style := [fsBold];
  Result.Caption := S;
  Place(Result,X,Y,W,H);
end;

function OptionAt(const Name: String; X,Y: Integer): TNewCheckBox;
begin
  Result := TNewCheckBox.Create(WizardForm);
  Result.Parent := WizardForm;
  Result.Caption := CustomMessage(Name);
  Result.Font.Size := 10;
  Result.Font.Color := Ink;
  Place(Result,X,Y,276,26);
end;

function DisplayBytes(N: Int64): String;
begin
  if N>1073741824 then Result := Format('%.1f GiB',[N/1073741824.0])
  else Result := Format('%.2f MiB',[N/1048576.0]);
end;

procedure RefreshDisk(Sender: TObject);
var Available, Need: Int64; S: String;
begin
  if Initializing or IsBusy then exit;
  Need := RequiredBytes(GuideBox.Checked);
  S := LocalText('预计占用 ','Estimated size ') + DisplayBytes(Need);
  Storage.Font.Color := Muted;
  if FreeAt(WizardForm.DirEdit.Text,Available) then begin
    S := S + LocalText('     ·     可用空间 ','     ·     Available ') + DisplayBytes(Available);
    if Available < Need then begin
      S := S + LocalText('   空间不足','   Low disk space');
      Storage.Font.Color := Danger;
    end;
  end else S := S + LocalText('     ·     请检查路径','     ·     Check the path');
  Storage.Caption := S;
end;

procedure PickFolder(Sender: TObject);
var Dir: String;
begin
  Dir := WizardForm.DirEdit.Text;
  if BrowseForFolder(LocalText('选择 ICM 安装目录','Choose an ICM installation folder'),Dir,True) then
    WizardForm.DirEdit.Text := Dir;
end;

procedure ApplyChoices;
begin
  WizardSelectComponents('core,' + SelectionToken('guide', GuideBox.Checked));
  WizardSelectTasks(SelectionToken('desktopicon',DesktopBox.Checked)+','+
    SelectionToken('startmenu',StartBox.Checked)+','+SelectionToken('contextmenu',VerbBox.Checked));
end;

procedure EnableChoices(Enable: Boolean);
begin
  WizardForm.DirEdit.Enabled := Enable and (InstalledDir='');
  Browse.Enabled := WizardForm.DirEdit.Enabled;
  GuideBox.Enabled := Enable;
  VerbBox.Enabled := Enable;
  StartBox.Enabled := Enable;
  DesktopBox.Enabled := Enable;
end;

function BarLayer(Shade: TColor): TBitmapImage;
begin
  Result := TBitmapImage.Create(WizardForm);
  Result.Parent := WizardForm;
  Result.AutoSize := False;
  Result.Stretch := True;
  Result.Bitmap.Width := 4;
  Result.Bitmap.Height := 4;
  Result.Bitmap.Canvas.Brush.Color := Shade;
  Result.Bitmap.Canvas.Pen.Color := Shade;
  Result.Bitmap.Canvas.Rectangle(0,0,4,4);
  Place(Result,34,428,600,6);
end;

procedure SetProgress(Pct: Integer);
begin
  Gauge.Width := (Track.Width * Pct) div 100;
  Gauge.Visible := Pct>0;
  if not WizardSilent then WizardForm.Update;
end;

procedure LayoutButtons;
begin
  WizardForm.BackButton.Visible := False;
  Place(WizardForm.NextButton,420,477,110,34);
  Place(WizardForm.CancelButton,540,477,106,34);
end;

#ifdef Preview
#include "preview.iss"
#endif
procedure InitializeWizard;
var Title, TitleHint: TNewStaticText; Mode: String;
begin
  Initializing := True;
  WizardForm.OuterNotebook.Visible := False;
  WizardForm.Bevel.Visible := False;
  WizardForm.Color := clWhite;
  WizardForm.Font.Name := LocalText('Microsoft YaHei UI','Segoe UI');
  WizardForm.NextButton.Font.Name := WizardForm.Font.Name;
  WizardForm.CancelButton.Font.Name := WizardForm.Font.Name;
  WizardForm.CancelButton.Caption := LocalText('取消','Cancel');
  WizardForm.ClientWidth := ScaleX(668);
  WizardForm.ClientHeight := ScaleY(532);
  WizardForm.Caption := LocalText('安装 ICM','ICM Setup')+'  ·  {#WizardVersion}';

  ExtractTemporaryFile('brand.bmp');
  Art := TBitmapImage.Create(WizardForm);
  Art.Parent := WizardForm;
  Art.AutoSize := False;
  Art.Stretch := True;
  Art.Bitmap.LoadFromFile(ExpandConstant('{tmp}\brand.bmp'));
  Place(Art,22,18,624,108);
  Title := TextAt('ICM',117,35,270,42,23,$602F42,True);
  Title.Color := Banner;
  TitleHint := TextAt(CustomMessage('Core')+'   ·   {#WizardVersion}',118,80,284,26,10,$724E50,False);
  TitleHint.Color := Banner;

  if InstalledDir='' then Mode := LocalText('安装位置','Install location')
  else if IsRepair then Mode := LocalText('修复当前版本','Repair this installation')
  else Mode := LocalText('升级现有版本','Upgrade in place');
  CaptionMode := TextAt(Mode,34,143,300,25,11,Ink,True);
  if InstalledDir='' then Mode := LocalText('仅当前用户  ·  无需管理员权限','Current user only  ·  No elevation')
  else Mode := LocalText('已安装 ','Installed ')+InstalledVersion+LocalText('  ·  保留设置','  ·  Settings preserved');
  Subheading := TextAt(Mode,320,146,313,22,9,Muted,False);
  Subheading.Alignment := taRightJustify;
  WizardForm.DirEdit.Parent := WizardForm;
  WizardForm.DirEdit.Font.Size := 10;
  Place(WizardForm.DirEdit,34,176,499,29);
  Browse := TNewButton.Create(WizardForm);
  Browse.Parent := WizardForm;
  Browse.Caption := LocalText('浏览…','Browse…');
  Browse.OnClick := @PickFolder;
  Place(Browse,543,173,91,30);
  Storage := TextAt('',34,213,600,22,9,Muted,False);
  Selection := TextAt(LocalText('安装选项','Options'),34,248,600,24,11,Ink,True);
  DesktopBox := OptionAt('Desktop',34,279);
  StartBox := OptionAt('Start',338,279);
  VerbBox := OptionAt('RightClick',34,311);
  GuideBox := OptionAt('Guide',338,311);
  Hint := TextAt('',34,348,602,38,9,Good,False);
  Hint.WordWrap := True;
  Phase := TextAt(LocalText('准备就绪','Ready to install'),34,397,364,25,10,Purple,True);
  Eta := TextAt('0%',385,398,249,22,9,Muted,False);
  Eta.Alignment := taRightJustify;
  Track := BarLayer($F5E5E9);
  Gauge := BarLayer(Purple);
  SetProgress(0);
  TextAt(LocalText('Windows  ·  64 位','Windows  ·  x64'),34,485,250,24,9,Muted,False);
  WizardForm.DirEdit.OnChange := @RefreshDisk;
  GuideBox.OnClick := @RefreshDisk;
  LayoutButtons;
  Initializing := False;

end;

function ShouldSkipPage(PageID: Integer): Boolean;
begin
  { Inno populates the task list only after the directory page. }
  if (PageID=wpSelectTasks) and not WizardSilent then ApplyChoices;
  Result := (PageID=wpSelectComponents) or (PageID=wpSelectTasks);
end;

procedure CurPageChanged(CurPageID: Integer);
begin
  LayoutButtons;
  if CurPageID=wpSelectDir then begin
    Initializing := True;
    IsBusy := False;
    WizardForm.NextButton.Visible := True;
    if not OptionsLoaded then begin
      DesktopBox.Checked := InitialTask('desktopicon');
      StartBox.Checked := InitialTask('startmenu');
      VerbBox.Checked := InitialTask('contextmenu');
      if MissingComponentChoice then GuideBox.Checked := OldGuideHash<>''
      else GuideBox.Checked := WizardIsComponentSelected('guide');
      OptionsLoaded := True;
    end;
    Hint.Font.Color := Good;
    Hint.Caption := LocalText('已检测到 Windows 图形和网络组件，无需额外运行库。',
      'Windows graphics and network components found. No extra runtime needed.');
    EnableChoices(True);
    Initializing := False;
    RefreshDisk(nil);
    if IsRepair then WizardForm.NextButton.Caption := LocalText('修复','Repair')
    else if InstalledDir<>'' then WizardForm.NextButton.Caption := LocalText('升级','Upgrade')
    else WizardForm.NextButton.Caption := SetupMessage(msgButtonInstall);
    WizardForm.NextButton.Default := True;
#ifdef Preview
    WizardForm.Show;
    CaptureWizard('install');
    { Exercise the custom controls and the normal validation and navigation. }
    DesktopBox.Checked := True;
    StartBox.Checked := False;
    VerbBox.Checked := True;
    PostMessage(WizardForm.NextButton.Handle,$00F5,0,0);
#endif
  end else if CurPageID=wpPreparing then begin
    if ValidationError<>'' then begin
      WizardForm.NextButton.Visible := False;
      Hint.Font.Color := Danger;
      Hint.Caption := ValidationError;
      WizardForm.BackButton.Visible := True;
      Place(WizardForm.BackButton,420,477,110,34);
    end;
  end else if CurPageID=wpInstalling then begin
    WizardForm.NextButton.Visible := False;
    IsBusy := True;
    EnableChoices(False);
    Phase.Caption := LocalText('正在安装 ICM','Installing ICM');
    Eta.Caption := LocalText('正在估算…','Estimating…');
  end else if CurPageID=wpFinished then begin
    WizardForm.NextButton.Visible := True;
    Phase.Caption := LocalText('安装完成','Installation complete');
    SetProgress(100);
    Eta.Caption := '100%';
    Hint.Font.Color := Good;
    Hint.Caption := LocalText('ICM 已安装。可从安装目录或所选快捷方式启动。',
      'ICM is ready. Open it from the installation folder or a selected shortcut.');
    WizardForm.NextButton.Caption := SetupMessage(msgButtonFinish);
    Place(WizardForm.NextButton,536,477,110,34);
#ifdef Preview
    CaptureWizard('finished');
    PostMessage(WizardForm.NextButton.Handle,$00F5,0,0);
#endif
  end;
end;

function NextButtonClick(CurPageID: Integer): Boolean;
var Why: String;
begin
  Result := True;
  if (CurPageID=wpSelectDir) and not WizardSilent then begin
    ApplyChoices;
    Why := CheckLocation(RemoveBackslashUnlessRoot(WizardForm.DirEdit.Text));
    Result := Why='';
    if not Result then MsgBox(Why,mbError,MB_OK);
  end;
end;

procedure CurStepChanged(CurStep: TSetupStep);
begin
  if CurStep=ssInstall then begin
    Installing := True;
    Started := Clock;
    LastPct := -1;
    BeginUpdate;
    PublishFile(PriorProgram);
    VerifyCore;
    if WizardIsComponentSelected('guide') then begin
      PublishFile(PriorGuide);
      VerifyGuide;
    end;
    { The guide may have taken time to copy. Recheck both identities
      before letting Inno write the uninstall, task and component records. }
    if ((PriorProgram.VerifiedStamp<>'') and (FileStamp(PriorProgram.Path)<>PriorProgram.VerifiedStamp)) or
       ((PriorGuide.VerifiedStamp<>'') and (FileStamp(PriorGuide.Path)<>PriorGuide.VerifiedStamp)) then
      RaiseException(CustomMessage('CoreError'));
    FilesVerified := True;
  end;
  if CurStep=ssPostInstall then begin
    if not FilesVerified then RaiseException(CustomMessage('CoreError'));
    Completed := True;
    ReconcileOptions;
    Phase.Caption := LocalText('正在完成安装','Finishing installation');
  end;
end;

procedure CurInstallProgressChanged(CurProgress, MaxProgress: Integer);
var Pct: Integer; Seconds: Int64; S: String;
begin
  if (MaxProgress<=0) or (Started=0) then exit;
  Pct := (Int64(CurProgress)*100) div MaxProgress;
  if Pct=LastPct then exit;
  LastPct := Pct;
  SetProgress(Pct);
#ifdef FileTest
  Log('ICM progress '+IntToStr(Pct)+'%');
#endif
  S := IntToStr(Pct)+'%';
  if (Pct>0) and (Pct<100) then begin
    Seconds := ((Clock-Started)*(100-Pct)) div (1000*Pct);
    if Seconds<1 then S := S + LocalText('   ·   剩余不到 1 秒','   ·   < 1 s left')
    else S := S + LocalText('   ·   预计剩余 ','   ·   About ') + IntToStr(Seconds) + LocalText(' 秒',' s left');
  end;
  Eta.Caption := S;
  if not WizardSilent then begin
    Eta.Update;
#ifdef Preview
    if not ProgressCaptured and (Pct>=60) and (Pct<100) then begin
      ProgressCaptured := True;
      CaptureWizard('progress');
    end;
#endif
  end;
end;
