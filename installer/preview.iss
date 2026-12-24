// Only built for the Preview file test. Capture this wizard's client area.
var PreviewDir: String;
function FormDC(Window: THandle): THandle;
  external 'GetDC@user32.dll stdcall';
function ReleaseFormDC(Window, Context: THandle): Integer;
  external 'ReleaseDC@user32.dll stdcall';
function CopyClient(Dest: THandle; X,Y,CX,CY: Integer; Source: THandle; SX,SY: Integer; Op: Cardinal): Boolean;
  external 'BitBlt@gdi32.dll stdcall';
procedure CaptureWizard(const Name: String);
var B: TBitmap; DC: THandle;
begin
  PreviewDir := WizardForm.DirEdit.Text;
  WizardForm.DirEdit.Text := 'C:\Users\User\AppData\Local\Programs\ICM';
  B := TBitmap.Create;
  try
    B.Width := WizardForm.ClientWidth;
    B.Height := WizardForm.ClientHeight;
    WizardForm.Refresh;
    WizardForm.Update;
    Sleep(100);
    DC := FormDC(WizardForm.Handle);
    if not CopyClient(B.Canvas.Handle,0,0,B.Width,B.Height,DC,0,0,$CC0020) then RaiseException('No client buffer');
    ReleaseFormDC(WizardForm.Handle,DC);
    B.SaveToFile(ExpandConstant('{src}\'+ActiveLanguage+'-'+Name+'.bmp'));
  finally
    WizardForm.DirEdit.Text := PreviewDir;
    B.Free;
  end;
end;
