@echo off
setlocal
set "SETUP_SCRIPT=%~dp0Setup-Spearmint.ps1"
set "SETUP_URL=https://github.com/T3chnobone/spearmint/releases/latest/download/Setup-Spearmint.ps1"

where powershell.exe >nul 2>&1
if errorlevel 1 (
    echo Windows PowerShell is required to install Spearmint.
    pause
    exit /b 1
)

if not exist "%SETUP_SCRIPT%" (
    echo Downloading the Spearmint setup script...
    powershell.exe -NoLogo -NoProfile -ExecutionPolicy Bypass -Command "[Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12; Invoke-WebRequest -UseBasicParsing -Uri '%SETUP_URL%' -OutFile '%SETUP_SCRIPT%'"
    if errorlevel 1 (
        echo Could not download Setup-Spearmint.ps1.
        echo Download it from https://github.com/T3chnobone/spearmint/releases/latest
        pause
        exit /b 1
    )
)

powershell.exe -NoLogo -NoProfile -ExecutionPolicy Bypass -File "%SETUP_SCRIPT%" %*
if errorlevel 1 (
    echo.
    echo Spearmint setup did not complete.
    pause
    exit /b 1
)

endlocal
