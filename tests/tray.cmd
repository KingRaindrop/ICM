@echo off
setlocal DisableDelayedExpansion
cd /d "%~dp0.." || exit /b 1
if /i not "%VSCMD_ARG_TGT_ARCH%"=="x64" (
  for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
)
if /i not "%VSCMD_ARG_TGT_ARCH%"=="x64" call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
set "OUT=build\tray-test"
if not exist "%OUT%" mkdir "%OUT%" || exit /b 1
set "TEMP=%CD%\%OUT%"
set "TMP=%TEMP%"
> "%OUT%\icm_build.h" echo #define ICM_VERSION_TEXT "0.0.0"
>> "%OUT%\icm_build.h" echo #define ICM_TEST_TAG L"TrayTest"
set "FLAGS=/nologo /std:c++20 /permissive- /utf-8 /EHsc /W4 /MT /DUNICODE /D_UNICODE /DNOMINMAX /DWIN32_LEAN_AND_MEAN /D_WIN32_WINNT=0x0A00 /UNDEBUG"
cl %FLAGS% /I %OUT% /Fo:%OUT%\\ tests\tray.cpp /Fe:%OUT%\tray.exe /link user32.lib delayimp.lib /DELAYLOAD:user32.dll || exit /b 1
%OUT%\tray.exe || exit /b 1
exit /b 0
