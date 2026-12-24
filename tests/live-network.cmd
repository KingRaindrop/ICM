@echo off
setlocal DisableDelayedExpansion
cd /d "%~dp0.." || exit /b 1
if not "%~1"=="" (
  echo This command only compiles the optional live tests. See tests\live-network.md.
  exit /b 1
)
if /i not "%VSCMD_ARG_TGT_ARCH%"=="x64" (
  for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
)
if /i not "%VSCMD_ARG_TGT_ARCH%"=="x64" call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
set "OUT=build\live-network"
if not exist "%OUT%" mkdir "%OUT%" || exit /b 1
set "TMP=%CD%\%OUT%"
set "TEMP=%TMP%"
set "FLAGS=/nologo /std:c++20 /permissive- /utf-8 /EHsc /W4 /O2 /MT /DUNICODE /D_UNICODE /DNOMINMAX /DWIN32_LEAN_AND_MEAN /D_WIN32_WINNT=0x0A00"
cl %FLAGS% /MP /Fo:%OUT%\ /Fe:%OUT%\ICM-LiveNetwork.exe tests\live-network.cpp src\network.cpp src\firewall.cpp src\pause.cpp /link /OPT:REF /OPT:ICF advapi32.lib shell32.lib user32.lib ws2_32.lib iphlpapi.lib fwpuclnt.lib ole32.lib oleaut32.lib uuid.lib || exit /b 1
copy /b /y "%OUT%\ICM-LiveNetwork.exe" "%OUT%\ICM-LiveControl.exe" >nul || exit /b 1
echo Built two test images in %OUT%. No tests were run. See tests\live-network.md.
