@echo off
setlocal DisableDelayedExpansion
if "%~1"=="" (
  echo Usage: tests\snapshot-bench.cmd path\to\old-project
  exit /b 1
)
set "OLD=%~f1"
if exist "%OLD%\src\model.cpp" set "OLD=%OLD%\src"
for %%f in (model.cpp model.h network.h) do if not exist "%OLD%\%%f" (
  echo Missing "%OLD%\%%f"
  exit /b 1
)
cd /d "%~dp0.." || exit /b 1
set "OUT=build\snapshot-bench"
if not exist "%OUT%" mkdir "%OUT%" || exit /b 1
set "TEMP=%CD%\%OUT%"
set "TMP=%TEMP%"
if /i not "%VSCMD_ARG_TGT_ARCH%"=="x64" (
  for /f "tokens=*" %%i in ('"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath') do set "VS=%%i"
)
if /i not "%VSCMD_ARG_TGT_ARCH%"=="x64" call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
set "FLAGS=/nologo /c /std:c++20 /permissive- /utf-8 /EHsc /W4 /O2 /MT /DUNICODE /D_UNICODE /DNOMINMAX /DWIN32_LEAN_AND_MEAN /D_WIN32_WINNT=0x0A00"
rem Isolate the old model in its own namespace for alternating same-process trials.
cl %FLAGS% /Dicm=baseline /Fo:%OUT%\baseline.obj "%OLD%\model.cpp" || exit /b 1
cl %FLAGS% /Fo:%OUT%\current.obj src\model.cpp || exit /b 1
for %%m in (timing allocations) do call :measure %%m || exit /b 1
exit /b 0

:measure
set "MODE="
if /i "%~1"=="allocations" set "MODE=/DCOUNT_ALLOCATIONS"
cl %FLAGS% %MODE% /I "%OLD%" /Fo:%OUT%\%1.obj tests\snapshot-bench.cpp || exit /b 1
link /nologo /out:%OUT%\%1.exe %OUT%\%1.obj %OUT%\baseline.obj %OUT%\current.obj || exit /b 1
%OUT%\%1.exe || exit /b 1
exit /b 0
