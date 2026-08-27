@echo off
setlocal EnableExtensions
cd /d "%~dp0"

echo ============================================================
echo  Qiewer Project Cleanup
echo  Source files, root _deps, and openexr-install are preserved.
echo ============================================================

for %%D in ("build" "dist" "tmp" "test_artifacts" "test_runtime" "settings_persistence_store_test" "external\QiewerAdvancedPreview\_deps\build" "external\QiewerAdvancedPreview\_deps\src" "external\QiewerAdvancedPreview\_deps\archives") do (
  if exist %%D (
    echo [INFO] Removing %%~D...
    powershell.exe -NoProfile -ExecutionPolicy Bypass -Command "$p=[IO.Path]::GetFullPath('%%~D'); if(Test-Path -LiteralPath $p){Remove-Item -LiteralPath $p -Recurse -Force -ErrorAction SilentlyContinue}"
  )
)

if exist "third_party" (
  echo [INFO] Removing vendored Git metadata under third_party...
  powershell.exe -NoProfile -ExecutionPolicy Bypass -Command ^
    "$root=[IO.Path]::GetFullPath('third_party'); Get-ChildItem -LiteralPath $root -Force -Recurse -ErrorAction SilentlyContinue | Where-Object {$_.Name -eq '.git'} | Sort-Object FullName -Descending | ForEach-Object {Remove-Item -LiteralPath $_.FullName -Recurse -Force -ErrorAction SilentlyContinue}"
)

del /q "Qiewer.zip" >nul 2>&1
del /q "external\external.zip" >nul 2>&1
del /q "validate_after_capture.log" >nul 2>&1
del /q "tools\inno-install.log" >nul 2>&1
del /q "tools\innosetup-*.exe" >nul 2>&1
del /q "FIX_VALIDATION_*.txt" >nul 2>&1
del /q "V135_VERIFICATION.txt" >nul 2>&1
del /q "PROCESSING_TIME_LOADER_PR.md" >nul 2>&1

powershell.exe -NoProfile -ExecutionPolicy Bypass -Command "Get-ChildItem -Recurse -Force -Filter '__pycache__' -ErrorAction SilentlyContinue | Remove-Item -Recurse -Force -ErrorAction SilentlyContinue; Get-ChildItem -Recurse -Force -Filter '*.pyc' -ErrorAction SilentlyContinue | Remove-Item -Force -ErrorAction SilentlyContinue"

if exist "_deps" (
  echo [OK] Preserved root _deps.
)
if exist "external\QiewerAdvancedPreview\_deps\openexr-install" (
  echo [OK] Preserved external\QiewerAdvancedPreview\_deps\openexr-install.
)
if exist "pack_source.py" (
  echo [OK] Preserved pack_source.py.
)
echo ============================================================
echo [OK] Project cleanup completed successfully.
echo ============================================================
if "%~1"=="" (
  echo Press any key to exit...
  pause >nul
)
exit /b 0
