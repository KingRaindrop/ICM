@echo off
setlocal DisableDelayedExpansion
if not "%~2"=="" exit /b 2
if not "%~1"=="" if /i not "%~1"=="--stress" exit /b 2
cd /d "%~dp0.." || exit /b 1
if /i not "%VSCMD_ARG_TGT_ARCH%"=="x64" (
  for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
)
if /i not "%VSCMD_ARG_TGT_ARCH%"=="x64" call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
set "OUT=build\interactions"
set "STRESS="
if /i "%~1"=="--stress" (
  set "OUT=build\interactions-stress"
  set "STRESS=--stress"
)
if not exist "%OUT%" mkdir "%OUT%" || exit /b 1
set "TEMP=%CD%\%OUT%"
set "TMP=%TEMP%"
> "%OUT%\icm_build.h" echo #define ICM_VERSION_TEXT "0.0.0"
>> "%OUT%\icm_build.h" echo #define ICM_TEST_TAG L"Interactions"
set "FLAGS=/nologo /MP /std:c++20 /permissive- /utf-8 /EHsc /W4 /MT /DUNICODE /D_UNICODE /DNOMINMAX /DWIN32_LEAN_AND_MEAN /D_WIN32_WINNT=0x0A00"
if defined STRESS set "FLAGS=%FLAGS% /O2 /D_ITERATOR_DEBUG_LEVEL=1 /DICM_INTERACTIONS_STRESS"
if not defined STRESS set "FLAGS=%FLAGS% /DICM_TEST_ALLOCATIONS"
rem Real layout, hit testing and projection. Do not link the app, scanner or action implementations.
set "LIBS=user32.lib gdi32.lib dwmapi.lib delayimp.lib /DELAYLOAD:user32.dll /DELAYLOAD:gdi32.dll /DELAYLOAD:dwmapi.dll"
cl %FLAGS% /I %OUT% /Fo:%OUT%\\ tests\interactions.cpp src\model.cpp /Fe:%OUT%\interactions.exe /link %LIBS% || exit /b 1
%OUT%\interactions.exe %STRESS% || exit /b 1
exit /b 0
