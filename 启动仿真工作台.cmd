@echo off
setlocal
where pwsh.exe >nul 2>nul
if errorlevel 1 (
    "%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -File "%~dp0tools\start-desktop.ps1" %*
) else (
    pwsh.exe -NoProfile -File "%~dp0tools\start-desktop.ps1" %*
)
exit /b %ERRORLEVEL%
