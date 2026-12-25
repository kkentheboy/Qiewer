@echo off
setlocal EnableExtensions
cd /d "%~dp0"

rem Native build/test children may not have access to the caller's profile Temp.
rem Keep scratch files outside build/dist, which the release flow recreates.
rem SETLOCAL restores the caller's TEMP/TMP on every exit path.
set "TEMP=%CD%\tmp\release"
set "TMP=%TEMP%"
if not exist "%TEMP%\" mkdir "%TEMP%"
if not exist "%TEMP%\" (
  echo [ERROR] Could not create project-local release temporary directory: "%TEMP%"
  exit /b 1
)

rem Formal Restore SDK shipping wrapper. The complete historical Qiewer release
rem build/test/package flow remains in build_release_core.bat; this wrapper only
rem establishes the exact Restore authority runtime before that flow starts.
set "QIEWER_CALLER_NO_OPEN=%FASTICC_NO_OPEN%"
set "QIEWER_CALLER_NO_PAUSE=%FASTICC_NO_PAUSE%"
set "FASTICC_NO_OPEN=1"
set "FASTICC_NO_PAUSE=1"

rem G0 rejects stale validation references before bootstrap, Restore staging, build, or soak.
powershell.exe -NoProfile -ExecutionPolicy Bypass -File tools\run_validation.ps1 -Mode Preflight
if errorlevel 1 goto :failed
set "QIEWER_PREFLIGHT_COMPLETE=1"

rem Restore staging runs before build_release_core.bat, so initialize the same
rem x64 MSVC environment it uses before CMake configures the bundled SDK.
set "VSROOT="
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if exist "%VSWHERE%" (
  for /f "usebackq tokens=*" %%I in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSROOT=%%I"
)
if not defined VSROOT if exist "%ProgramFiles%\Microsoft Visual Studio\2022\BuildTools\Common7\Tools\VsDevCmd.bat" set "VSROOT=%ProgramFiles%\Microsoft Visual Studio\2022\BuildTools"
if not defined VSROOT if exist "%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools\Common7\Tools\VsDevCmd.bat" set "VSROOT=%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools"
if not defined VSROOT goto :vs_failed
call "%VSROOT%\Common7\Tools\VsDevCmd.bat" -no_logo -arch=x64 -host_arch=x64
if errorlevel 1 goto :vs_failed

powershell.exe -NoProfile -ExecutionPolicy Bypass -File tools\bootstrap_core_archives.ps1
if errorlevel 1 goto :failed
powershell.exe -NoProfile -ExecutionPolicy Bypass -File tools\bootstrap_deps.ps1 -Offline
if errorlevel 1 goto :failed

set "OpenCV_DIR=%CD%\_deps\opencv-4.13.0\opencv\build\x64\vc16\lib"
if not exist "%OpenCV_DIR%\OpenCVConfig.cmake" (
  echo [ERROR] OpenCV 4.13.0 configuration is missing: %OpenCV_DIR%
  goto :failed
)

set "QIEWER_RESTORE_RUNTIME=%CD%\_deps\restore-sdk-runtime"
powershell.exe -NoProfile -ExecutionPolicy Bypass -File tools\stage_restore_sdk_runtime.ps1 -OutputDir "%QIEWER_RESTORE_RUNTIME%"
if errorlevel 1 goto :failed
set "QIEWER_RESTORE_SDK_DLL=%QIEWER_RESTORE_RUNTIME%\restore_sdk.dll"
set "QIEWER_RESTORE_CASCADE_ROOT=%QIEWER_RESTORE_RUNTIME%\haarcascades"

if not exist "%QIEWER_RESTORE_SDK_DLL%" (
  echo [ERROR] Formal Restore SDK runtime was not staged: %QIEWER_RESTORE_SDK_DLL%
  goto :failed
)
if not exist "%QIEWER_RESTORE_RUNTIME%\restore_runtime_manifest.txt" (
  echo [ERROR] Restore runtime authority manifest is missing.
  goto :failed
)
if not exist "%QIEWER_RESTORE_CASCADE_ROOT%\haarcascade_frontalface_alt2.xml" goto :restore_missing
if not exist "%QIEWER_RESTORE_CASCADE_ROOT%\haarcascade_eye.xml" goto :restore_missing

call build_release_core.bat
if errorlevel 1 goto :failed

rem Stage verified Restore runtime without overwriting OpenCV resources.
powershell.exe -NoProfile -ExecutionPolicy Bypass -File tools\copy_restore_runtime.ps1 -SourceDir "%QIEWER_RESTORE_RUNTIME%" -DestinationDir "dist"
if errorlevel 1 goto :failed

if not exist "dist\Qiewer.exe" goto :failed
if not exist "dist\QiewerPdfWorker.exe" goto :failed
if not exist "dist\QiewerShellDropHost.exe" goto :failed
if not exist "dist\libraw.dll" goto :failed
if not exist "dist\pdfium.dll" goto :failed
if not exist "dist\libzstd.dll" goto :failed
if not exist "dist\opencv_world4130.dll" goto :failed
if not exist "dist\restore_sdk.dll" goto :failed
if not exist "dist\restore_runtime_manifest.txt" goto :failed
if not exist "dist\haarcascades\haarcascade_frontalface_alt2.xml" goto :failed
if not exist "dist\haarcascades\haarcascade_eye.xml" goto :failed
if not exist "dist\QiewerThumbnail.dll" goto :failed
if not exist "dist\QiewerCmykThumbnail.dll" goto :failed
if not exist "dist\QiewerAiPreviewHost.exe" goto :failed
if not exist "dist\QiewerMediaWorker.exe" goto :failed
if not exist "dist\QiewerModelPreviewHost.exe" goto :failed
if not exist "dist\QiewerModelWorker.exe" goto :failed
if not exist "dist\QiewerRestoreWorker.exe" goto :failed

echo.
echo [PASS] Qiewer release includes formal Restore SDK authority runtime.

rem Check current process integrity level before exporting installers outside the repo.
rem Never modify NTFS permissions or inheritance labels on the repository or dist directory.
set "QIEWER_IS_LOW_INTEGRITY=0"
set "QIEWER_WHOAMI_OK=0"
set "QIEWER_WHOAMI_TMP=%TEMP%\qiewer_whoami_%RANDOM%.txt"
whoami /groups >"%QIEWER_WHOAMI_TMP%" 2>nul
if not errorlevel 1 (
  set "QIEWER_WHOAMI_OK=1"
  findstr /I /C:"S-1-16-4096" /C:"S-1-16-0" /C:"Low Mandatory Level" /C:"Untrusted Mandatory Level" "%QIEWER_WHOAMI_TMP%" >nul 2>&1
  if not errorlevel 1 set "QIEWER_IS_LOW_INTEGRITY=1"
)
if exist "%QIEWER_WHOAMI_TMP%" del /Q "%QIEWER_WHOAMI_TMP%" >nul 2>&1

set "QIEWER_RELEASE_EXPORT_DIR=%USERPROFILE%\Desktop\Qiewer_Releases"
if "%QIEWER_WHOAMI_OK%"=="0" (
  echo.
  echo [WARN] Could not determine process integrity level; skipping automatic external export.
  echo [WARN] Do not double-click or drag dist\Qiewer_Setup_*.exe directly if it inherits Low Mandatory Level.
  echo [INFO] Export with a local PowerShell terminal:
  echo   Copy-Item -Path "%CD%\dist\Qiewer_Setup_*.exe" -Destination ^(New-Item -ItemType Directory -Force -Path "$env:USERPROFILE\Desktop\Qiewer_Releases"^).FullName -Force
) else if "%QIEWER_IS_LOW_INTEGRITY%"=="1" (
  echo.
  echo [WARN] Sandbox / Low integrity environment detected; skipping automatic external export.
  echo [WARN] Do not double-click or drag dist\Qiewer_Setup_*.exe directly ^(may trigger SmartScreen and Error 5^).
  echo [INFO] Run this command in a local PowerShell terminal to export a clean copy:
  echo   Copy-Item -Path "%CD%\dist\Qiewer_Setup_*.exe" -Destination ^(New-Item -ItemType Directory -Force -Path "$env:USERPROFILE\Desktop\Qiewer_Releases"^).FullName -Force
) else (
  call :export_clean_installers "dist" "%QIEWER_RELEASE_EXPORT_DIR%"
  if errorlevel 1 goto :failed
)

if not defined QIEWER_CALLER_NO_OPEN start "" "%~dp0dist"
if not defined QIEWER_CALLER_NO_PAUSE pause
exit /b 0

:export_clean_installers
set "QIEWER_EXPORT_SRC=%~1"
set "QIEWER_EXPORT_DST=%~2"
set "QIEWER_EXPORT_COUNT=0"
if not exist "%QIEWER_EXPORT_SRC%\Qiewer_Setup_*.exe" (
  echo [WARN] No installer matched "%QIEWER_EXPORT_SRC%\Qiewer_Setup_*.exe"; skipping clean export.
  exit /b 0
)
if not exist "%QIEWER_EXPORT_DST%\" mkdir "%QIEWER_EXPORT_DST%"
if not exist "%QIEWER_EXPORT_DST%\" (
  echo [ERROR] Could not create clean release export directory: "%QIEWER_EXPORT_DST%"
  exit /b 1
)
for %%F in ("%QIEWER_EXPORT_SRC%\Qiewer_Setup_*.exe") do (
  call :copy_and_verify_installer "%%~fF" "%QIEWER_EXPORT_DST%\%%~nxF"
  if errorlevel 1 exit /b 1
  set /a QIEWER_EXPORT_COUNT+=1
)
echo [PASS] Exported %QIEWER_EXPORT_COUNT% clean installer^(s^) to "%QIEWER_EXPORT_DST%"
exit /b 0

:copy_and_verify_installer
copy /Y "%~1" "%~2" >nul
if errorlevel 1 (
  echo [ERROR] Failed to copy installer "%~1" to "%~2"
  exit /b 1
)
set "QIEWER_ICACLS_TMP=%TEMP%\qiewer_icacls_%RANDOM%.txt"
icacls "%~2" >"%QIEWER_ICACLS_TMP%" 2>&1
if errorlevel 1 (
  if exist "%QIEWER_ICACLS_TMP%" del /Q "%QIEWER_ICACLS_TMP%" >nul 2>&1
  echo [ERROR] Failed to inspect integrity label for "%~2"
  exit /b 1
)
findstr /I /C:"Low Mandatory Level" /C:"Untrusted Mandatory Level" "%QIEWER_ICACLS_TMP%" >nul 2>&1
if not errorlevel 1 (
  type "%QIEWER_ICACLS_TMP%"
  if exist "%QIEWER_ICACLS_TMP%" del /Q "%QIEWER_ICACLS_TMP%" >nul 2>&1
  echo [ERROR] Exported installer still carries Low/Untrusted Mandatory Level: "%~2"
  exit /b 1
)
if exist "%QIEWER_ICACLS_TMP%" del /Q "%QIEWER_ICACLS_TMP%" >nul 2>&1
echo [PASS] Verified clean integrity label: "%~2"
exit /b 0

:restore_missing
echo [ERROR] Formal Restore SDK Haar resources are incomplete.
goto :failed

:vs_failed
echo [ERROR] Failed to initialize Visual Studio C++ build environment for bundled Restore staging.
goto :failed

:failed
echo.
echo [ERROR] Build failed.
if not defined QIEWER_CALLER_NO_PAUSE pause
exit /b 1
