@echo off
setlocal EnableExtensions
cd /d "%~dp0"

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

rem Standalone dist must be self-contained just like the installer. The core
rem release already carries opencv_world4130.dll and the Haar directory; overwrite
rem the Haar files with the exact authority package and add the formal SDK+manifest.
copy /y "%QIEWER_RESTORE_SDK_DLL%" "dist\restore_sdk.dll" >nul || goto :failed
copy /y "%QIEWER_RESTORE_RUNTIME%\restore_runtime_manifest.txt" "dist\restore_runtime_manifest.txt" >nul || goto :failed
if not exist "dist\haarcascades" mkdir "dist\haarcascades" >nul 2>&1
copy /y "%QIEWER_RESTORE_CASCADE_ROOT%\haarcascade_frontalface_alt2.xml" "dist\haarcascades\haarcascade_frontalface_alt2.xml" >nul || goto :failed
copy /y "%QIEWER_RESTORE_CASCADE_ROOT%\haarcascade_eye.xml" "dist\haarcascades\haarcascade_eye.xml" >nul || goto :failed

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
if not defined QIEWER_CALLER_NO_OPEN start "" "%~dp0dist"
if not defined QIEWER_CALLER_NO_PAUSE pause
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
