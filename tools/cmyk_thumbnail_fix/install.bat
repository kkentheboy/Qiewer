@echo off
setlocal EnableExtensions
cd /d "%~dp0\..\.."

echo ============================================================
echo  Qiewer Extended Raster Thumbnail Provider 1.15.0
echo ============================================================
echo [INFO] Building the standalone x64 thumbnail provider...
call tools\vscode_build.bat cmykthumb
if errorlevel 1 exit /b %ERRORLEVEL%

echo [INFO] Installing the provider for the current Windows user...
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0install.ps1" -DllPath "%CD%\build\vscode\QiewerCmykThumbnail.dll"
if errorlevel 1 exit /b %ERRORLEVEL%
echo [OK] Done.
pause
