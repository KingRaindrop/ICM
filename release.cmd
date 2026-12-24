@echo off
setlocal DisableDelayedExpansion
cd /d "%~dp0" || exit /b 1
set "PSHOST=powershell.exe"
where.exe pwsh.exe >nul 2>nul && set "PSHOST=pwsh.exe"
"%PSHOST%" -NoProfile -NonInteractive -File "%~dp0scripts\release.ps1" %*
exit /b %errorlevel%
