@echo off
setlocal DisableDelayedExpansion
cd /d "%~dp0" || exit /b 1
set "OUT=build\dev"
set "EXE=build\dev\ICM.exe"
set "MODE=/DICM_DEVELOPMENT"
if /i "%~1"=="release" (
  if not defined _ICM_BUILD_OWNER goto portableBuild
  set "OUT=build\portable"
  set "MODE="
  set "EXE=build\portable\ICM.exe"
) else if /i "%~1"=="installed" (
  if not defined _ICM_BUILD_OWNER goto installedBuild
  set "OUT=build\installed"
  set "MODE=/DICM_INSTALLED"
  set "EXE=build\installed\ICM.exe"
) else if /i "%~1"=="preview" (
  set "OUT=build\preview"
  set "MODE=/DICM_PREVIEW"
  set "EXE=build\preview.exe"
) else if not "%~1"=="" (
  echo Usage: build.cmd [release^|installed^|preview]
  exit /b 1
)
if not exist "%OUT%" mkdir "%OUT%" || exit /b 1
rem Validate environment values as data, never as cmd or compiler arguments.
powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass -Command ^
  "$ErrorActionPreference='Stop'; if($env:_ICM_BUILD_OWNER){. .\scripts\publication.ps1; Assert-ICMProjectLock};" ^
  "$v=$env:ICM_VERSION; if(!$v){$v=(Get-Content -Raw -LiteralPath VERSION).Trim()};" ^
  "if($v -cnotmatch '\A(?:0|[1-9][0-9]{0,4})(?:\.(?:0|[1-9][0-9]{0,4})){2}\z' -or ([version]$v).Major -gt 65535 -or ([version]$v).Minor -gt 65535 -or ([version]$v).Build -gt 65535){throw 'Invalid VERSION. Expected X.Y.Z with each part in 0..65535.'};" ^
  "$tag=$env:ICM_TEST_TAG; if($tag -and $tag -cnotmatch '\A[a-zA-Z0-9]{1,64}\z'){throw 'Invalid ICM_TEST_TAG. Use 1-64 ASCII letters or digits.'};" ^
  "$q=[char]34; $defs=@(('#define ICM_VERSION_TEXT '+$q+$v+$q), ('#define ICM_VERSION_PARTS '+$v.Replace('.',',')+',0')); if($tag){$defs+=('#define ICM_TEST_TAG L'+$q+$tag+$q)};" ^
  "Set-Content -LiteralPath '%OUT%\icm_build.h' -Value $defs -Encoding Ascii" || exit /b 1
if /i not "%VSCMD_ARG_TGT_ARCH%"=="x64" (
  for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
)
if /i not "%VSCMD_ARG_TGT_ARCH%"=="x64" call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
set "FLAGS=/nologo /std:c++20 /permissive- /utf-8 /EHsc /W4 /O2 /MT /DUNICODE /D_UNICODE /DNOMINMAX /DWIN32_LEAN_AND_MEAN /D_WIN32_WINNT=0x0A00 /I src /I %OUT% /Fo:%OUT%\\ %MODE%"
set "LIBS=user32.lib gdi32.lib shell32.lib advapi32.lib dwmapi.lib d2d1.lib dwrite.lib windowscodecs.lib ole32.lib oleaut32.lib iphlpapi.lib ws2_32.lib fwpuclnt.lib uuid.lib comctl32.lib"
set "LIBS=%LIBS% delayimp.lib /DELAYLOAD:WindowsCodecs.dll /DELAYLOAD:d2d1.dll /DELAYLOAD:dwrite.dll /DELAYLOAD:FWPUCLNT.dll /DELAYLOAD:IPHLPAPI.DLL /DELAYLOAD:WS2_32.dll /DELAYLOAD:dwmapi.dll /DELAYLOAD:COMCTL32.dll"
rc /nologo /I %OUT% /fo %OUT%\icm.res ICM.rc || exit /b 1
cl %FLAGS% /MP src\*.cpp %OUT%\icm.res /Fe:%EXE% /link /SUBSYSTEM:WINDOWS /MANIFEST:NO /OPT:REF /OPT:ICF /DYNAMICBASE /NXCOMPAT %LIBS% || exit /b 1
exit /b 0

:portableBuild
powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass -Command "$ErrorActionPreference='Stop'; . .\scripts\publication.ps1; Invoke-ICMProjectBuild release" || exit /b 1
exit /b 0
:installedBuild
powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass -Command "$ErrorActionPreference='Stop'; . .\scripts\publication.ps1; Invoke-ICMProjectBuild installed" || exit /b 1
exit /b 0
