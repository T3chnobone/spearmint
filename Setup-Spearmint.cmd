@echo off
setlocal
set "SETUP_SCRIPT=%~dp0Setup-Spearmint.ps1"

if not exist "%SETUP_SCRIPT%" (
    echo Setup-Spearmint.ps1 must be in the same folder as this file.
    echo Download both setup files from https://github.com/T3chnobone/spearmint
    pause
    exit /b 1
)

where powershell.exe >nul 2>&1
if errorlevel 1 (
    echo Windows PowerShell is required to install Spearmint.
    pause
    exit /b 1
)

powershell.exe -NoLogo -NoProfile -ExecutionPolicy Bypass -File "%SETUP_SCRIPT%" %*
if errorlevel 1 (
    echo.
    echo Spearmint setup did not complete.
    pause
    exit /b 1
)

endlocal
