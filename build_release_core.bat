@echo off
setlocal EnableExtensions
cd /d "%~dp0"

rem Keep installer version generated from the single CMake version source even in a clean tree.
set "QIEWER_VERSION="
for /f "tokens=2" %%V in ('findstr /B /C:"set(QIEWER_VERSION " CMakeLists.txt') do if not defined QIEWER_VERSION set "QIEWER_VERSION=%%V"
if not defined QIEWER_VERSION (
  echo [ERROR] QIEWER_VERSION was not found in CMakeLists.txt.
  goto :failed
)
set "QIEWER_VERSION=%QIEWER_VERSION:"=%"
set "QIEWER_VERSION=%QIEWER_VERSION:)=%"
>"version.iss" echo #define QiewerVersion "%QIEWER_VERSION%"

rem Run the cheap source regression guard before spending time on MSVC.
set "PYTHON_EXE="
for /f "delims=" %%I in ('where python.exe 2^>nul') do if not defined PYTHON_EXE set "PYTHON_EXE=%%I"
if not defined PYTHON_EXE (
  echo [ERROR] Python is required for release validation.
  echo Install Python or make python.exe available on PATH.
  goto :failed
)
if "%QIEWER_PREFLIGHT_COMPLETE%"=="1" goto :preflight_done
powershell.exe -NoProfile -ExecutionPolicy Bypass -File tools\run_validation.ps1 -Mode Preflight
if errorlevel 1 goto :failed
:preflight_done
if exist "tools\test_v499_ai_element_workspace_contract.py" (
  "%PYTHON_EXE%" tools\test_v499_ai_element_workspace_contract.py
  if errorlevel 1 goto :failed
)
"%PYTHON_EXE%" tools\check_qiewer_instance_preflight.py --target "%CD%\build\Qiewer.exe"
if errorlevel 1 goto :failed

if not exist "_deps\pdfium\bin\pdfium.dll" (
  echo [ERROR] PDFium runtime is missing.
  echo [ERROR] Run: powershell -NoProfile -ExecutionPolicy Bypass -File tools\bootstrap_deps.ps1
  goto :failed
)

set "VSROOT="
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"

if exist "%VSWHERE%" (
  for /f "usebackq tokens=*" %%I in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSROOT=%%I"
)

if not defined VSROOT if exist "%ProgramFiles%\Microsoft Visual Studio\2022\BuildTools\Common7\Tools\VsDevCmd.bat" set "VSROOT=%ProgramFiles%\Microsoft Visual Studio\2022\BuildTools"
if not defined VSROOT if exist "%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools\Common7\Tools\VsDevCmd.bat" set "VSROOT=%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools"

if not defined VSROOT (
  echo [ERROR] Visual Studio 2022 C++ Build Tools not found.
  echo Open Visual Studio Installer and install Desktop development with C++.
  if not defined FASTICC_NO_PAUSE pause
  exit /b 1
)

call "%VSROOT%\Common7\Tools\VsDevCmd.bat" -no_logo -arch=x64 -host_arch=x64
if errorlevel 1 goto :vs_failed

set "CMAKE_EXE="
for /f "delims=" %%I in ('where cmake.exe 2^>nul') do if not defined CMAKE_EXE set "CMAKE_EXE=%%I"
if not defined CMAKE_EXE if exist "%VSROOT%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe" set "CMAKE_EXE=%VSROOT%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"

if not defined CMAKE_EXE (
  echo [ERROR] Visual Studio CMake component not found.
  echo Open Visual Studio Installer, click Modify, and select C++ CMake tools for Windows.
  if not defined FASTICC_NO_PAUSE pause
  exit /b 1
)

set "ISCC_EXE="
for /f "delims=" %%I in ('where ISCC.exe 2^>nul') do if not defined ISCC_EXE set "ISCC_EXE=%%I"
if not defined ISCC_EXE if exist "%ProgramFiles(x86)%\Inno Setup 6\ISCC.exe" set "ISCC_EXE=%ProgramFiles(x86)%\Inno Setup 6\ISCC.exe"
if not defined ISCC_EXE if exist "%ProgramFiles%\Inno Setup 6\ISCC.exe" set "ISCC_EXE=%ProgramFiles%\Inno Setup 6\ISCC.exe"
if not defined ISCC_EXE if exist "%LOCALAPPDATA%\Programs\Antigravity IDE\resources\app\node_modules\innosetup\bin\ISCC.exe" set "ISCC_EXE=%LOCALAPPDATA%\Programs\Antigravity IDE\resources\app\node_modules\innosetup\bin\ISCC.exe"
if not defined ISCC_EXE (
  echo [ERROR] Inno Setup compiler not found.
  echo Install Inno Setup 6 or add ISCC.exe to PATH.
  if not defined FASTICC_NO_PAUSE pause
  exit /b 1
)


set "NINJA_EXE="
for /f "delims=" %%I in ('where ninja.exe 2^>nul') do if not defined NINJA_EXE set "NINJA_EXE=%%I"
if not defined NINJA_EXE if exist "%VSROOT%\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe" (
  set "NINJA_EXE=%VSROOT%\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe"
  set "PATH=%VSROOT%\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja;%PATH%"
)
set "QIEWER_CMAKE_GENERATOR=NMake Makefiles"
if defined NINJA_EXE set "QIEWER_CMAKE_GENERATOR=Ninja"
echo [INFO] Using CMake generator: %QIEWER_CMAKE_GENERATOR%

if /I not "%QIEWER_INCREMENTAL_RELEASE%"=="1" (
  call :remove_dir_strict "build"
  if errorlevel 1 goto :failed
) else if exist "build\CMakeCache.txt" (
  findstr /B /L /C:"CMAKE_GENERATOR:INTERNAL=%QIEWER_CMAKE_GENERATOR%" "build\CMakeCache.txt" >nul
  if errorlevel 1 (
    echo [INFO] Incremental build cache generator differs from %QIEWER_CMAKE_GENERATOR%; cleaning build.
    call :remove_dir_strict "build"
    if errorlevel 1 goto :failed
  )
)
call :remove_dir_strict "dist"
if errorlevel 1 goto :failed
if not exist build mkdir build 2>nul
if not exist build (
  echo [ERROR] Could not create clean release build directory.
  goto :failed
)

if not exist "_deps\libjpeg-turbo-install\include\jpeglib.h" goto :deps_missing
if not exist "_deps\libjpeg-turbo-install\lib\jpeg-static.lib" goto :deps_missing
if not exist "_deps\tinyexr-v1.0.13\tinyexr-1.0.13\tinyexr.h" goto :deps_missing
if not exist "_deps\tinyexr-v1.0.13\tinyexr-1.0.13\deps\miniz\miniz.c" goto :deps_missing
if not exist "_deps\libraw-0.22.2-win64\LibRaw-0.22.2\bin\libraw.dll" goto :deps_missing
if not exist "_deps\zstd-1.5.7-win64\libzstd.dll" goto :deps_missing
if not exist "_deps\opencv-4.13.0\opencv\build\include\opencv2\core.hpp" goto :deps_missing
if not exist "_deps\opencv-4.13.0\opencv\build\x64\vc16\bin\opencv_world4130.dll" goto :deps_missing
if not exist "_deps\opencv-4.13.0\opencv\sources\data\haarcascades\haarcascade_frontalface_alt2.xml" goto :deps_missing
if not exist "_deps\opencv-4.13.0\opencv\sources\data\haarcascades\haarcascade_eye.xml" goto :deps_missing
goto :core_deps_ready
:deps_missing
echo [ERROR] A pinned local dependency is missing or incomplete.
echo [ERROR] Run: powershell -NoProfile -ExecutionPolicy Bypass -File tools\bootstrap_deps.ps1
goto :failed
:core_deps_ready
echo [INFO] Using pinned local JPEG, TinyEXR, and LibRaw dependencies.
echo [INFO] Using pinned local Zstandard dependency for Illustrator private-vector recovery.

if not exist "external\QiewerAdvancedPreview\_deps\openexr-install\lib\cmake\OpenEXR\OpenEXRConfig.cmake" goto :preview_deps_missing
if not exist "external\QiewerAdvancedPreview\third_party\ufbx\ufbx.c" goto :preview_deps_missing
if not exist "external\QiewerAdvancedPreview\third_party\cgltf\cgltf.h" goto :preview_deps_missing
goto :preview_deps_ready
:preview_deps_missing
echo [ERROR] AdvancedPreview dependencies are missing or incomplete.
echo [ERROR] Run: powershell -NoProfile -ExecutionPolicy Bypass -File tools\bootstrap_deps.ps1
goto :failed
:preview_deps_ready

rem Use the x64 developer environment with Ninja when available (parallel builds
rem and immune to NMake's Chinese showIncludes compiler_depend.make bug), falling
rem back to NMake Makefiles. Both retain identical MSVC, manifest, and release flags.
"%CMAKE_EXE%" -S . -B build -G "%QIEWER_CMAKE_GENERATOR%" -DCMAKE_BUILD_TYPE=Release -DQIEWER_ENABLE_TEST_HOOKS=ON -DFASTICC_FETCH_LIBJPEG_TURBO=OFF -DQIEWER_FETCH_LIBRAW=OFF -DQIEWER_FETCH_TINYEXR=OFF
if errorlevel 1 goto :failed
set "QIEWER_EXE=build\Qiewer.exe"

rem Build every C++ test executable and the GUI together so Ninja parallelizes
rem compilation across all CPU cores before CTest starts.
echo [INFO] Building targets QiewerReleaseValidationTargets and Qiewer
"%CMAKE_EXE%" --build build --target QiewerReleaseValidationTargets Qiewer
if errorlevel 1 goto :failed
call :require_artifact "build\QiewerCoreTests.exe"
if errorlevel 1 goto :failed
call :require_artifact "build\QiewerOcrTests.exe"
if errorlevel 1 goto :failed
call :require_artifact "build\QiewerThumbnail.dll"
if errorlevel 1 goto :failed
call :require_artifact "build\QiewerCmykThumbnail.dll"
if errorlevel 1 goto :failed
call :require_artifact "build\QiewerAiPreviewHost.exe"
if errorlevel 1 goto :failed
call :require_artifact "build\QiewerMediaWorker.exe"
if errorlevel 1 goto :failed
call :require_artifact "build\QiewerModelPreviewHost.exe"
if errorlevel 1 goto :failed
call :require_artifact "build\QiewerModelWorker.exe"
if errorlevel 1 goto :failed
call :require_artifact "build\QiewerRestoreWorker.exe"
if errorlevel 1 goto :failed
call :require_artifact "build\QiewerMediaWorkerTests.exe"
if errorlevel 1 goto :failed
call :require_artifact "build\QiewerRestoreWorkerTests.exe"
if errorlevel 1 goto :failed
call :require_artifact "build\QiewerThumbnailRegistrationProbe.exe"
if errorlevel 1 goto :failed
call :require_artifact "build\QiewerThumbnailProviderProbe.exe"
if errorlevel 1 goto :failed
call :require_artifact "build\external\QiewerAdvancedPreview\QiewerPreviewPbrTests.exe"
if errorlevel 1 goto :failed
call :require_artifact "build\external\PsdQuickEdit\QiewerPsdQuickEditTests.exe"
if errorlevel 1 goto :failed
call :require_artifact "build\external\AiElementEdit\QiewerAiElementEditTests.exe"
if errorlevel 1 goto :failed
call :require_artifact "build\QiewerPdfWorker.exe"
if errorlevel 1 goto :failed
call :require_artifact "build\QiewerPdfWorkerSmokeTests.exe"
if errorlevel 1 goto :failed
call :require_artifact "build\QiewerPdfWorkerFacadeTests.exe"
if errorlevel 1 goto :failed

call :require_artifact "%QIEWER_EXE%"
if errorlevel 1 goto :failed
call :require_artifact "build\QiewerPdfWorker.exe"
if errorlevel 1 goto :failed

powershell.exe -NoProfile -ExecutionPolicy Bypass -File tools\run_validation.ps1 -Mode Full -BuildDir build -Configuration Release -PreflightComplete
if errorlevel 1 goto :failed

rem Reconfigure and rebuild shipping binaries without test hooks.
"%CMAKE_EXE%" -S . -B build -DQIEWER_ENABLE_TEST_HOOKS=OFF
if errorlevel 1 goto :failed
"%CMAKE_EXE%" --build build --target Qiewer QiewerPdfWorker QiewerShellDropHost QiewerThumbnail QiewerCmykThumbnail QiewerAiPreviewHost QiewerMediaWorker QiewerModelPreviewHost QiewerModelWorker QiewerRestoreWorker QiewerStageOpenCV QiewerStageRestoreForViewer QiewerStageLibRaw QiewerStagePdfium QiewerStageZstd
if errorlevel 1 goto :failed
call :require_artifact "%QIEWER_EXE%"
if errorlevel 1 goto :failed

call :require_artifact "build\pdfium.dll"
if errorlevel 1 goto :failed
call :require_artifact "build\libzstd.dll"
if errorlevel 1 goto :failed
call :require_artifact "build\opencv_world4130.dll"
if errorlevel 1 goto :failed
call :require_artifact "build\opencv_haarcascades\haarcascade_frontalface_alt2.xml"
if errorlevel 1 goto :failed
call :require_artifact "build\opencv_haarcascades\haarcascade_eye.xml"
if errorlevel 1 goto :failed

rem TaskDialogIndirect is ordinal 345 and requires ComCtl32 v6.  Verify the
rem dependency made it into the EXE, otherwise Windows can compile/link the app
rem successfully but fail before WinMain with "ordinal 345 not found".
set "MT_EXE="
for /f "delims=" %%I in ('where mt.exe 2^>nul') do if not defined MT_EXE set "MT_EXE=%%I"
if not defined MT_EXE (
  echo [ERROR] Windows Manifest Tool mt.exe not found; cannot verify embedded Common Controls v6 manifest.
  goto :failed
)
"%MT_EXE%" -nologo -inputresource:"%QIEWER_EXE%";#1 -out:"build\Qiewer.embedded.manifest"
if errorlevel 1 goto :failed
findstr /c:"Microsoft.Windows.Common-Controls" "build\Qiewer.embedded.manifest" >nul
if errorlevel 1 (
  echo [ERROR] Qiewer.exe is missing Microsoft.Windows.Common-Controls v6 in its embedded manifest.
  goto :failed
)
findstr /c:"6.0.0.0" "build\Qiewer.embedded.manifest" >nul
if errorlevel 1 (
  echo [ERROR] Qiewer.exe embedded manifest does not request Common Controls 6.0.0.0.
  goto :failed
)

rem Actually start the linked GUI image once.  This catches loader failures such
rem as STATUS_ORDINAL_NOT_FOUND even when Python is unavailable.
"%PYTHON_EXE%" tools\check_qiewer_instance_preflight.py --target "%CD%\build\Qiewer.exe"
if errorlevel 1 goto :failed
start /wait "" "%QIEWER_EXE%" --qiewer-loader-smoke
if errorlevel 1 (
  echo [ERROR] Qiewer.exe loader smoke test failed.
  goto :failed
)

rem Exercise the real Windows WIC PNG worker, including Adam7/interlaced, 16-bit,
rem indexed+tRNS, metadata preservation, CRC rejection, and unsafe-chunk refusal.
"%PYTHON_EXE%" tools\check_qiewer_instance_preflight.py --target "%CD%\build\Qiewer.exe"
if errorlevel 1 goto :failed
"%PYTHON_EXE%" tools\test_png_worker.py "%QIEWER_EXE%"
set "PNG_WORKER_ERROR=%ERRORLEVEL%"
if not "%PNG_WORKER_ERROR%"=="0" goto :failed

rem A short real-window pass catches failures that loader smoke cannot: image-open,
rem folder navigation, async cancellation, and WM_CLOSE worker teardown.
"%PYTHON_EXE%" tools\check_qiewer_instance_preflight.py --target "%CD%\build\Qiewer.exe"
if errorlevel 1 goto :failed
"%PYTHON_EXE%" tools\test_gui_stress.py "%QIEWER_EXE%" 1200 2
set "GUI_STRESS_ERROR=%ERRORLEVEL%"
if not "%GUI_STRESS_ERROR%"=="0" goto :failed
"%PYTHON_EXE%" tools\test_zoom_stress.py "%QIEWER_EXE%" 500
set "ZOOM_STRESS_ERROR=%ERRORLEVEL%"
if not "%ZOOM_STRESS_ERROR%"=="0" goto :failed

rem G5 long stability normally runs here. The isolated local-validation package may
rem defer exactly this gate so it can run once, with -ForceSoak, after all manual gates.
if /I "%QIEWER_DEFER_MODEL_3D_SOAK%"=="1" (
  echo [INFO] G5 model 3D soak deferred by validation caller.
) else (
  powershell.exe -NoProfile -ExecutionPolicy Bypass -File tools\run_validation.ps1 -Mode Soak -BuildDir build
  if errorlevel 1 goto :failed
)

mkdir dist 2>nul
copy /y "%QIEWER_EXE%" "dist\Qiewer.exe" >nul
copy /y "build\QiewerPdfWorker.exe" "dist\QiewerPdfWorker.exe" >nul
copy /y "build\QiewerShellDropHost.exe" "dist\QiewerShellDropHost.exe" >nul || goto :failed
copy /y "build\libraw.dll" "dist\libraw.dll" >nul
copy /y "build\pdfium.dll" "dist\pdfium.dll" >nul
copy /y "build\libzstd.dll" "dist\libzstd.dll" >nul
copy /y "build\opencv_world4130.dll" "dist\opencv_world4130.dll" >nul
if not exist "dist\opencv_haarcascades" mkdir "dist\opencv_haarcascades" >nul 2>&1
copy /y "build\opencv_haarcascades\haarcascade_frontalface_alt2.xml" "dist\opencv_haarcascades\haarcascade_frontalface_alt2.xml" >nul
copy /y "build\opencv_haarcascades\haarcascade_eye.xml" "dist\opencv_haarcascades\haarcascade_eye.xml" >nul
copy /y "build\QiewerThumbnail.dll" "dist\QiewerThumbnail.dll" >nul
copy /y "build\QiewerCmykThumbnail.dll" "dist\QiewerCmykThumbnail.dll" >nul
copy /y "build\QiewerAiPreviewHost.exe" "dist\QiewerAiPreviewHost.exe" >nul
copy /y "build\QiewerMediaWorker.exe" "dist\QiewerMediaWorker.exe" >nul
copy /y "build\QiewerModelPreviewHost.exe" "dist\QiewerModelPreviewHost.exe" >nul
copy /y "build\QiewerModelWorker.exe" "dist\QiewerModelWorker.exe" >nul
copy /y "build\QiewerRestoreWorker.exe" "dist\QiewerRestoreWorker.exe" >nul

if not exist "dist\Qiewer.exe" goto :failed
if not exist "dist\QiewerPdfWorker.exe" goto :failed
if not exist "dist\QiewerShellDropHost.exe" goto :failed
if not exist "dist\libraw.dll" goto :failed
if not exist "dist\pdfium.dll" goto :failed
if not exist "dist\libzstd.dll" goto :failed
if not exist "dist\opencv_world4130.dll" goto :failed
if not exist "dist\opencv_haarcascades\haarcascade_frontalface_alt2.xml" goto :failed
if not exist "dist\opencv_haarcascades\haarcascade_eye.xml" goto :failed
if not exist "dist\QiewerThumbnail.dll" goto :failed
if not exist "dist\QiewerCmykThumbnail.dll" goto :failed
if not exist "dist\QiewerAiPreviewHost.exe" goto :failed
if not exist "dist\QiewerMediaWorker.exe" goto :failed
if not exist "dist\QiewerModelPreviewHost.exe" goto :failed
if not exist "dist\QiewerModelWorker.exe" goto :failed
if not exist "dist\QiewerRestoreWorker.exe" goto :failed

rem Compile the installer from a private stage, not dist\. dist may contain a
rem Qiewer.exe currently used for manual testing or DLLs temporarily held by
rem Explorer/AV. The installer input must always come from this build.
set "PACKAGE_STAGE=installer\_package_stage"
if exist "%PACKAGE_STAGE%" rmdir /s /q "%PACKAGE_STAGE%" >nul 2>&1
if exist "%PACKAGE_STAGE%" (
  echo [ERROR] Previous package stage is still in use: %PACKAGE_STAGE%
  goto :failed
)
mkdir "%PACKAGE_STAGE%" >nul 2>&1
if errorlevel 1 goto :failed
copy /y "%QIEWER_EXE%" "%PACKAGE_STAGE%\Qiewer.exe" >nul || goto :failed
copy /y "build\QiewerPdfWorker.exe" "%PACKAGE_STAGE%\QiewerPdfWorker.exe" >nul || goto :failed
copy /y "build\QiewerShellDropHost.exe" "%PACKAGE_STAGE%\QiewerShellDropHost.exe" >nul || goto :failed
copy /y "build\libraw.dll" "%PACKAGE_STAGE%\libraw.dll" >nul || goto :failed
copy /y "build\pdfium.dll" "%PACKAGE_STAGE%\pdfium.dll" >nul || goto :failed
copy /y "build\libzstd.dll" "%PACKAGE_STAGE%\libzstd.dll" >nul || goto :failed
copy /y "build\opencv_world4130.dll" "%PACKAGE_STAGE%\opencv_world4130.dll" >nul || goto :failed
mkdir "%PACKAGE_STAGE%\opencv_haarcascades" >nul 2>&1
copy /y "build\opencv_haarcascades\haarcascade_frontalface_alt2.xml" "%PACKAGE_STAGE%\opencv_haarcascades\haarcascade_frontalface_alt2.xml" >nul || goto :failed
copy /y "build\opencv_haarcascades\haarcascade_eye.xml" "%PACKAGE_STAGE%\opencv_haarcascades\haarcascade_eye.xml" >nul || goto :failed
copy /y "build\QiewerThumbnail.dll" "%PACKAGE_STAGE%\QiewerThumbnail.dll" >nul || goto :failed
copy /y "build\QiewerCmykThumbnail.dll" "%PACKAGE_STAGE%\QiewerCmykThumbnail.dll" >nul || goto :failed
copy /y "build\QiewerAiPreviewHost.exe" "%PACKAGE_STAGE%\QiewerAiPreviewHost.exe" >nul || goto :failed
copy /y "build\QiewerMediaWorker.exe" "%PACKAGE_STAGE%\QiewerMediaWorker.exe" >nul || goto :failed
copy /y "build\QiewerModelPreviewHost.exe" "%PACKAGE_STAGE%\QiewerModelPreviewHost.exe" >nul || goto :failed
copy /y "build\QiewerModelWorker.exe" "%PACKAGE_STAGE%\QiewerModelWorker.exe" >nul || goto :failed
copy /y "build\QiewerRestoreWorker.exe" "%PACKAGE_STAGE%\QiewerRestoreWorker.exe" >nul || goto :failed

powershell.exe -NoProfile -ExecutionPolicy Bypass -File tools\copy_restore_runtime.ps1 -SourceDir "_deps\restore-sdk-runtime" -DestinationDir "%PACKAGE_STAGE%"
if errorlevel 1 goto :failed
powershell.exe -NoProfile -ExecutionPolicy Bypass -File tools\test_installer_encoding.ps1
if errorlevel 1 goto :failed
rem Compile the installer from the private release stage.
"%PYTHON_EXE%" tools\generate_installer_registry_cleanup.py --output installer\_package_stage\qiewer-owned-registry-values.json
if errorlevel 1 goto :failed
"%ISCC_EXE%" /Q installer\Qiewer.iss
if errorlevel 1 (
  echo [ERROR] Inno Setup packaging failed.
  goto :failed
)

rem GUI smoke is deliberately manual: production uses the real Windows profile.
rem Run tools\test_release_production_smoke.ps1 only from a disposable Windows account.
set "SETUP_EXE="
for %%I in ("dist\Qiewer_Setup_*.exe") do if not defined SETUP_EXE set "SETUP_EXE=%%~fI"
if not defined SETUP_EXE (
  echo [ERROR] Installer was not generated.
  goto :failed
)

echo.
echo Build, core/OCR tests, and installer packaging succeeded:
echo %~dp0dist\Qiewer.exe
echo %SETUP_EXE%
if not defined FASTICC_NO_OPEN start "" "%~dp0dist"
if not defined FASTICC_NO_PAUSE pause
exit /b 0

:remove_dir_strict
set "REMOVE_TARGET=%~1"
set "QIEWER_REMOVE_PATH=%CD%\%REMOVE_TARGET%"
set "QIEWER_RELEASE_EXE=%CD%\%REMOVE_TARGET%\Qiewer.exe"
set "QIEWER_PROJECT_ROOT=%CD%"
rem Resolve and validate the target before checking process state or existence.
powershell.exe -NoProfile -ExecutionPolicy Bypass -Command ^
  "$root=[IO.Path]::GetFullPath($env:QIEWER_PROJECT_ROOT); $dir=[IO.Path]::GetFullPath($env:QIEWER_REMOVE_PATH); if ($dir.Equals($root,[StringComparison]::OrdinalIgnoreCase) -or -not $dir.StartsWith($root + [IO.Path]::DirectorySeparatorChar,[StringComparison]::OrdinalIgnoreCase)) { throw 'Refusing cleanup outside the current Qiewer project root.' }"
set "QIEWER_PATH_ERROR=%ERRORLEVEL%"
if not "%QIEWER_PATH_ERROR%"=="0" (
  echo [ERROR] Refusing to clean a path outside the current Qiewer project root.
  exit /b %QIEWER_PATH_ERROR%
)
if not exist "%REMOVE_TARGET%" exit /b 0
rem Process names, PIDs, and executable paths are diagnostic only.  Never
rem terminate an instance merely because it appears to match this artifact.
"%PYTHON_EXE%" tools\check_qiewer_instance_preflight.py --target "%QIEWER_RELEASE_EXE%"
set "QIEWER_CONFLICT_ERROR=%ERRORLEVEL%"
if not "%QIEWER_CONFLICT_ERROR%"=="0" (
  echo [ERROR] A potentially conflicting Qiewer.exe instance is running.
  echo [ERROR] Close the affected instance and retry; no process was terminated.
  exit /b %QIEWER_CONFLICT_ERROR%
)
echo [INFO] Removing generated directory: %QIEWER_REMOVE_PATH%
powershell.exe -NoProfile -ExecutionPolicy Bypass -Command ^
  "$ErrorActionPreference='Stop'; $root=[IO.Path]::GetFullPath($env:QIEWER_PROJECT_ROOT); $dir=[IO.Path]::GetFullPath($env:QIEWER_REMOVE_PATH); " ^
  "if ($dir.Equals($root,[StringComparison]::OrdinalIgnoreCase) -or -not $dir.StartsWith($root + [IO.Path]::DirectorySeparatorChar,[StringComparison]::OrdinalIgnoreCase)) { throw 'Refusing cleanup outside the current Qiewer project root.' }; " ^
  "1..5 | ForEach-Object { try { if (Test-Path -LiteralPath $dir) { $entry=Get-Item -LiteralPath $dir -Force -ErrorAction Stop; if (-not $entry.PSIsContainer) { throw 'Cleanup target is not a directory.' }; if ($entry.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw 'Refusing to remove a reparse-point cleanup target.' }; Remove-Item -LiteralPath $dir -Recurse -Force -ErrorAction Stop }; break } catch { if ($_ -eq 5) { throw }; Start-Sleep -Milliseconds 500 } }"
if errorlevel 1 (
  echo [ERROR] Failed to remove generated directory: %REMOVE_TARGET%
  exit /b 1
)
if exist "%REMOVE_TARGET%" (
  echo [ERROR] Generated directory still exists after cleanup: %REMOVE_TARGET%
  exit /b 1
)
exit /b 0

:vs_failed
echo.
echo [ERROR] Failed to initialize Visual Studio build environment.
if not defined FASTICC_NO_PAUSE pause
exit /b 1

:failed
echo.
echo [ERROR] Build failed.
if not defined FASTICC_NO_PAUSE pause
exit /b 1

:build_target
echo [INFO] Building target %~1
"%CMAKE_EXE%" --build build --target %~1
set "TARGET_ERROR=%ERRORLEVEL%"
if not "%TARGET_ERROR%"=="0" exit /b 1
exit /b 0

:require_artifact
if exist "%~1" exit /b 0
echo [ERROR] Required build artifact is missing: %~1
exit /b 1
