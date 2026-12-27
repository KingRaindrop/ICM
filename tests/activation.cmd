@echo off
setlocal DisableDelayedExpansion
cd /d "%~dp0.." || exit /b 1
if /i not "%VSCMD_ARG_TGT_ARCH%"=="x64" (
  for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
)
if /i not "%VSCMD_ARG_TGT_ARCH%"=="x64" call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
set "OUT=build\activation"
if not exist "%OUT%" mkdir "%OUT%" || exit /b 1
set "TEMP=%CD%\%OUT%"
set "TMP=%TEMP%"
> "%OUT%\icm_build.h" echo #define ICM_VERSION_TEXT "0.0.0"
>> "%OUT%\icm_build.h" echo #define ICM_TEST_TAG L"ActivationTest"
set "FLAGS=/nologo /MP /std:c++20 /permissive- /utf-8 /EHsc /W4 /MT /DUNICODE /D_UNICODE /DNOMINMAX /DWIN32_LEAN_AND_MEAN /D_WIN32_WINNT=0x0A00 /UNDEBUG"
set "LIBS=user32.lib gdi32.lib shell32.lib advapi32.lib dwmapi.lib d2d1.lib dwrite.lib windowscodecs.lib ole32.lib uuid.lib"
set "LIBS=%LIBS% delayimp.lib /DELAYLOAD:WindowsCodecs.dll /DELAYLOAD:d2d1.dll /DELAYLOAD:dwrite.dll /DELAYLOAD:dwmapi.dll"
set "LIBS=%LIBS% /DELAYLOAD:user32.dll /DELAYLOAD:gdi32.dll /DELAYLOAD:shell32.dll /DELAYLOAD:ole32.dll"
cl %FLAGS% /I %OUT% /Fo:%OUT%\\ tests\activation.cpp src\draw.cpp src\paint.cpp src\model.cpp /Fe:%OUT%\activation.exe /link %LIBS% || exit /b 1
%OUT%\activation.exe || exit /b 1
exit /b 0
