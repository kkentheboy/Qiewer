@echo off
setlocal EnableExtensions
cd /d "%~dp0\.."

set "PYTHON_EXE="
for /f "delims=" %%I in ('where python.exe 2^>nul') do if not defined PYTHON_EXE set "PYTHON_EXE=%%I"
if defined PYTHON_EXE (
  "%PYTHON_EXE%" tools\validate_source.py
  if errorlevel 1 goto :failed
) else (
  echo [WARN] Python not found; skipping static source validator.
)

set "FASTICC_NO_PAUSE=1"
set "FASTICC_NO_OPEN=1"
call build_release.bat
if errorlevel 1 goto :failed

if defined PYTHON_EXE (
  "%PYTHON_EXE%" tools\test_custom_png_worker.py "build\Qiewer.exe" --stress
  if errorlevel 1 goto :failed
  "%PYTHON_EXE%" tools\test_gui_stress.py "build\Qiewer.exe" 10000 10
  if errorlevel 1 goto :failed
) else (
  echo [WARN] Python not found; skipping GUI navigation/start-close stress test.
)

echo.
echo [OK] Source validation, MSVC build, core tests, PNG integration, and GUI stress completed.
exit /b 0

:failed
echo.
echo [ERROR] Validation failed.
pause
exit /b 1
