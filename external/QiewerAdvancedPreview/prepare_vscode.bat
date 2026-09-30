@echo off
setlocal EnableExtensions
cd /d "%~dp0"

echo [INFO] Preparing Qiewer PreviewCore PR for VS Code...
call tools\vscode_build.bat configure
if errorlevel 1 exit /b %ERRORLEVEL%

echo.
echo [OK] VS Code build environment is ready.
echo [INFO] Ctrl+Shift+B: PreviewCore: Build ^(FULL clean MSVC rebuild^)
echo [INFO] Normal incremental development: PreviewCore: Fast Build
echo [INFO] F5: builds incrementally, then launches build\vscode\ModelPeekHarness.exe
exit /b 0
