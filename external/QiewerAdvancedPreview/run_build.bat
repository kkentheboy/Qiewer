@echo off
setlocal EnableExtensions
cd /d "%~dp0"
call tools\vscode_build.bat build
if errorlevel 1 exit /b %ERRORLEVEL%
echo.
echo [OK] Build completed.
pause
