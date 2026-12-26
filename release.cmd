@echo off
setlocal DisableDelayedExpansion
cd /d "%~dp0" || exit /b 1
set "PSHOST=powershell.exe"
where.exe pwsh.exe >nul 2>nul && (
  set "PSHOST=pwsh.exe"
) || (
  >&2 echo PowerShell 7 ^(pwsh.exe^) was not found. Falling back to Windows PowerShell 5.1.
  >&2 echo If script execution is blocked, check Get-ExecutionPolicy -List or use an approved PowerShell 7 environment.
)
"%PSHOST%" -NoProfile -NonInteractive -File "%~dp0scripts\release.ps1" %*
exit /b %errorlevel%
