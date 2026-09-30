@echo off
setlocal EnableExtensions
cd /d "%~dp0\.."

powershell.exe -NoProfile -ExecutionPolicy Bypass -File tools\run_validation.ps1 -Mode Preflight
if errorlevel 1 goto :failed

set "PYTHON_EXE="
for /f "delims=" %%I in ('where python.exe 2^>nul') do if not defined PYTHON_EXE set "PYTHON_EXE=%%I"
if not defined PYTHON_EXE (
  echo [ERROR] Python is required for Windows validation.
  goto :failed
)

set "FASTICC_NO_PAUSE=1"
set "FASTICC_NO_OPEN=1"
call build_release.bat
if errorlevel 1 goto :failed

"%PYTHON_EXE%" tools\test_png_worker.py "build\Qiewer.exe" --stress
if errorlevel 1 goto :failed
"%PYTHON_EXE%" tools\test_gui_stress.py "build\Qiewer.exe" 10000 10
if errorlevel 1 goto :failed
"%PYTHON_EXE%" tools\test_zoom_stress.py "build\Qiewer.exe" 2000
if errorlevel 1 goto :failed

echo.
echo [OK] G0 preflight, clean release, extended PNG/GUI/zoom runtime validation completed.
exit /b 0

:failed
echo.
echo [ERROR] Validation failed.
pause
exit /b 1
