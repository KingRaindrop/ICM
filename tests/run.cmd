@echo off
setlocal
cd /d "%~dp0.." || exit /b 1
if /i not "%VSCMD_ARG_TGT_ARCH%"=="x64" (
  for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
)
if /i not "%VSCMD_ARG_TGT_ARCH%"=="x64" call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1

set "OUT=build\tests"
if not exist "%OUT%\src" mkdir "%OUT%\src" || exit /b 1
set "FLAGS=/nologo /c /MP /std:c++20 /permissive- /utf-8 /EHsc /W4 /MT /DUNICODE /D_UNICODE /DNOMINMAX /DWIN32_LEAN_AND_MEAN /D_WIN32_WINNT=0x0A00 /UNDEBUG"
cl %FLAGS% /Fo:%OUT%\src\ src\network.cpp src\firewall.cpp src\pause.cpp src\model.cpp || exit /b 1
cl %FLAGS% /Fo:%OUT%\ tests\network.cpp tests\firewall.cpp tests\pause.cpp tests\model.cpp tests\actions.cpp tests\snapshot.cpp tests\ruleviewer.cpp || exit /b 1

rem WFP is stubbed in tests\pause.cpp. Do not link fwpuclnt.lib or the real process lookup.
link /nologo /out:%OUT%\pause.exe %OUT%\pause.obj %OUT%\src\pause.obj ws2_32.lib iphlpapi.lib || exit /b 1
link /nologo /out:%OUT%\network.exe %OUT%\network.obj %OUT%\src\network.obj %OUT%\src\model.obj ws2_32.lib iphlpapi.lib || exit /b 1
link /nologo /out:%OUT%\snapshot.exe %OUT%\snapshot.obj %OUT%\src\model.obj ws2_32.lib || exit /b 1
link /nologo /out:%OUT%\model.exe %OUT%\model.obj %OUT%\src\model.obj || exit /b 1
link /nologo /out:%OUT%\actions.exe %OUT%\actions.obj ole32.lib shell32.lib || exit /b 1
link /nologo /out:%OUT%\ruleviewer.exe %OUT%\ruleviewer.obj || exit /b 1
link /nologo /out:%OUT%\firewall.exe %OUT%\firewall.obj %OUT%\src\firewall.obj ws2_32.lib ole32.lib oleaut32.lib uuid.lib || exit /b 1

%OUT%\pause.exe || exit /b 1
%OUT%\model.exe || exit /b 1
%OUT%\snapshot.exe || exit /b 1
%OUT%\actions.exe || exit /b 1
%OUT%\ruleviewer.exe || exit /b 1
call tests\activation.cmd || exit /b 1
call tests\interactions.cmd || exit /b 1
call tests\tray.cmd || exit /b 1
%OUT%\network.exe || exit /b 1
%OUT%\firewall.exe || exit /b 1
rem The parent may have supplied PowerShell 7 modules to Windows PowerShell.
set "PSModulePath=%SystemRoot%\System32\WindowsPowerShell\v1.0\Modules"
powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass -File tests\publication.ps1 || exit /b 1
powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass -File tests\development.ps1 || exit /b 1
echo ICM test run completed.
