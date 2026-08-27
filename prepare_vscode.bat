@echo off
setlocal EnableExtensions
cd /d "%~dp0"

echo [INFO] Preparing Qiewer for VS Code...
echo [INFO] This only validates/configures the project. It does not apply old patch scripts.

call tools\vscode_build.bat configure
if errorlevel 1 exit /b %ERRORLEVEL%

echo.
echo [OK] VS Code build environment is ready.
echo [INFO] Ctrl+Shift+B default: Qiewer: Build ^(FULL clean MSVC rebuild^)
echo [INFO] For normal incremental development choose: Qiewer: Fast Build
exit /b 0
