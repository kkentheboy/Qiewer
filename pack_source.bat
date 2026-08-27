@echo off
setlocal EnableExtensions
cd /d "%~dp0"

echo ============================================================
echo  Qiewer Clean Source Packaging
echo ============================================================

where python >nul 2>&1
if %ERRORLEVEL% equ 0 (
    python pack_source.py %*
    goto :done
)

where py >nul 2>&1
if %ERRORLEVEL% equ 0 (
    py pack_source.py %*
    goto :done
)

echo [ERROR] Python is required to run pack_source.py.
echo Please ensure Python is installed and added to PATH.
pause
exit /b 1

:done
if "%~1"=="" (
    echo.
    echo Packaging finished. Press any key to exit...
    pause >nul
)
exit /b 0
