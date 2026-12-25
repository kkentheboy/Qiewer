@echo off
setlocal
chcp 65001 >nul
set "SCRIPT=%~dp0tools\switch_dev_associations.ps1"
if not exist "%SCRIPT%" (
    echo [ERROR] Missing script: %SCRIPT%
    pause
    exit /b 1
)
if "%~1"=="" (
    powershell -NoProfile -ExecutionPolicy Bypass -File "%SCRIPT%" -Mode Menu
) else (
    powershell -NoProfile -ExecutionPolicy Bypass -File "%SCRIPT%" %*
)
set "EXITCODE=%ERRORLEVEL%"
if "%EXITCODE%" neq "0" (
    echo.
    echo [ERROR] Exit code: %EXITCODE%
    if "%~1"=="" pause
)
exit /b %EXITCODE%
