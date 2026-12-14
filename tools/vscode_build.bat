@echo off
setlocal EnableExtensions EnableDelayedExpansion
cd /d "%~dp0\.."

set "ACTION=%~1"
if not defined ACTION set "ACTION=build"
set "BUILD_DIR=build\vscode"
set "CONFIG=Release"
set "TEST_HOOKS=ON"

call :find_vs
if errorlevel 1 exit /b 1
call "%VSROOT%\Common7\Tools\VsDevCmd.bat" -no_logo -arch=x64 -host_arch=x64
if errorlevel 1 (
  echo [ERROR] Failed to initialize the Visual Studio x64 developer environment.
  exit /b 1
)
call :find_cmake
if errorlevel 1 exit /b 1

if /I "%ACTION%"=="configure" goto :do_configure_only
if /I "%ACTION%"=="build" goto :do_clean_build
if /I "%ACTION%"=="build-package" goto :do_build_package
if /I "%ACTION%"=="clean" goto :do_clean_build
if /I "%ACTION%"=="rebuild" goto :do_clean_build
if /I "%ACTION%"=="fast" goto :do_fast_build
if /I "%ACTION%"=="dist" goto :do_build_dist
if /I "%ACTION%"=="tests" goto :do_tests
if /I "%ACTION%"=="icon" goto :do_icon
if /I "%ACTION%"=="cmykthumb" goto :do_cmykthumb
if /I "%ACTION%"=="run" goto :do_run
if /I "%ACTION%"=="package" goto :do_package
if /I "%ACTION%"=="release" goto :do_release

echo [ERROR] Unknown action: %ACTION%
echo [INFO] Supported actions: configure, build, build-package, clean, rebuild, fast, dist, tests, icon, cmykthumb, run, package, release
exit /b 2

:check_local_deps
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
echo [OK] Local JPEG, TinyEXR, and LibRaw dependencies are ready.
exit /b 0

:deps_missing
if /I "%~1"=="quiet" exit /b 1
echo [ERROR] A pinned local dependency is missing or incomplete.
echo [ERROR] Run: powershell -NoProfile -ExecutionPolicy Bypass -File tools\bootstrap_deps.ps1
exit /b 1


:ensure_package_deps
call :check_local_deps quiet
if not errorlevel 1 (
  if exist "_deps\pdfium\bin\pdfium.dll" (
    set "PREVIEW_ROOT=external\QiewerAdvancedPreview"
    if exist "!PREVIEW_ROOT!\_deps\openexr-install\lib\cmake\OpenEXR\OpenEXRConfig.cmake" if exist "!PREVIEW_ROOT!\third_party\ufbx\ufbx.c" if exist "!PREVIEW_ROOT!\third_party\cgltf\cgltf.h" (
      set "QIEWER_PACKAGE_DEPS_READY=1"
      echo [OK] All package dependencies are already ready.
      exit /b 0
    )
  )
)
echo [INFO] One or more pinned dependencies are missing. Bootstrapping automatically...
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "tools\bootstrap_deps.ps1"
if errorlevel 1 (
  echo [ERROR] Automatic dependency bootstrap failed.
  exit /b 1
)
call :check_local_deps
if errorlevel 1 (
  echo [ERROR] Local dependencies are still incomplete after bootstrap.
  exit /b 1
)
if not exist "_deps\pdfium\bin\pdfium.dll" (
  echo [ERROR] PDFium runtime is still missing after bootstrap.
  exit /b 1
)
call :prepare_advanced_preview_deps
if errorlevel 1 (
  echo [ERROR] AdvancedPreview dependencies are still incomplete after bootstrap.
  exit /b 1
)
set "QIEWER_PACKAGE_DEPS_READY=1"
echo [OK] Automatic dependency bootstrap completed.
exit /b 0

:ensure_pdfium_runtime
if exist "_deps\pdfium\bin\pdfium.dll" exit /b 0
echo [ERROR] PDFium runtime is missing.
echo [ERROR] Run: powershell -NoProfile -ExecutionPolicy Bypass -File tools\bootstrap_deps.ps1
exit /b 1

:configure_if_needed
if exist "%BUILD_DIR%\CMakeCache.txt" (
  findstr /B /L /C:"QIEWER_ENABLE_TEST_HOOKS:BOOL=%TEST_HOOKS%" "%BUILD_DIR%\CMakeCache.txt" >nul && exit /b 0
)
call :configure
exit /b %ERRORLEVEL%

:prepare_advanced_preview_deps
set "PREVIEW_ROOT=external\QiewerAdvancedPreview"
if exist "%PREVIEW_ROOT%\_deps\openexr-install\lib\cmake\OpenEXR\OpenEXRConfig.cmake" if exist "%PREVIEW_ROOT%\third_party\ufbx\ufbx.c" if exist "%PREVIEW_ROOT%\third_party\cgltf\cgltf.h" (
  echo [OK] AdvancedPreview dependencies are already ready.
  exit /b 0
)
echo [ERROR] AdvancedPreview dependencies are missing or incomplete.
echo [ERROR] Run: powershell -NoProfile -ExecutionPolicy Bypass -File tools\bootstrap_deps.ps1
exit /b 1

:configure
call :check_local_deps
if errorlevel 1 exit /b 1
call :prepare_advanced_preview_deps
if errorlevel 1 exit /b 1
if not exist "%BUILD_DIR%" mkdir "%BUILD_DIR%" >nul 2>&1
echo [INFO] Configuring Qiewer for VS Code: x64 %CONFIG% / NMake Makefiles
"%CMAKE_EXE%" -S . -B "%BUILD_DIR%" -G "NMake Makefiles" -DCMAKE_BUILD_TYPE=%CONFIG% -DQIEWER_ENABLE_TEST_HOOKS=!TEST_HOOKS! -DFASTICC_FETCH_LIBJPEG_TURBO=OFF -DQIEWER_FETCH_LIBRAW=OFF -DQIEWER_FETCH_TINYEXR=OFF
exit /b %ERRORLEVEL%


:do_configure_only
call :configure
exit /b %ERRORLEVEL%

:do_fast_build
echo [INFO] FAST incremental build - unchanged object files may be reused.
call :configure_if_needed
if errorlevel 1 exit /b 1
echo [INFO] Building target Qiewer...
"%CMAKE_EXE%" --build "%BUILD_DIR%" --target Qiewer
if errorlevel 1 exit /b 1
echo [INFO] Building target QiewerPdfWorker...
"%CMAKE_EXE%" --build "%BUILD_DIR%" --target QiewerPdfWorker QiewerShellDropHost
if errorlevel 1 exit /b 1
if not exist "%BUILD_DIR%\Qiewer.exe" (
  echo [ERROR] Build finished without %BUILD_DIR%\Qiewer.exe
  exit /b 1
)
if not exist "%BUILD_DIR%\QiewerPdfWorker.exe" (
  echo [ERROR] Build finished without %BUILD_DIR%\QiewerPdfWorker.exe
  exit /b 1
)
if not exist "%BUILD_DIR%\QiewerShellDropHost.exe" (
  echo [ERROR] Build finished without %BUILD_DIR%\QiewerShellDropHost.exe
  exit /b 1
)
echo [OK] Qiewer.exe: %CD%\%BUILD_DIR%\Qiewer.exe
echo [OK] QiewerPdfWorker.exe: %CD%\%BUILD_DIR%\QiewerPdfWorker.exe
exit /b 0

:do_build_dist
echo [INFO] Incremental build ^-^> dist\
call :configure_if_needed
if errorlevel 1 exit /b 1
for %%T in (Qiewer QiewerMediaWorker QiewerRestoreWorker QiewerPdfWorker QiewerShellDropHost QiewerStageRestoreForViewer QiewerStageLibRaw QiewerStagePdfium QiewerStageZstd QiewerStageOpenCV QiewerThumbnail QiewerCmykThumbnail QiewerAiPreviewHost QiewerModelPreviewHost QiewerModelWorker) do (
  echo [INFO] Building target %%T...
  "%CMAKE_EXE%" --build "%BUILD_DIR%" --target %%T
  if errorlevel 1 exit /b 1
)
for %%F in (Qiewer.exe QiewerMediaWorker.exe QiewerRestoreWorker.exe QiewerPdfWorker.exe QiewerShellDropHost.exe libraw.dll pdfium.dll libzstd.dll opencv_world4130.dll QiewerThumbnail.dll QiewerCmykThumbnail.dll QiewerAiPreviewHost.exe QiewerModelPreviewHost.exe QiewerModelWorker.exe) do (
  if not exist "%BUILD_DIR%\%%F" (
    echo [ERROR] Missing build artifact: %BUILD_DIR%\%%F
    exit /b 1
  )
)
if not exist "dist" mkdir "dist" >nul 2>&1
rem A running dist copy is reported read-only; it is never force-closed.
call :check_qiewer_artifact_conflict "%CD%\dist\Qiewer.exe"
set "QIEWER_CONFLICT_ERROR=%ERRORLEVEL%"
if not "%QIEWER_CONFLICT_ERROR%"=="0" exit /b %QIEWER_CONFLICT_ERROR%
for %%F in (Qiewer.exe QiewerMediaWorker.exe QiewerRestoreWorker.exe QiewerPdfWorker.exe QiewerShellDropHost.exe libraw.dll pdfium.dll libzstd.dll opencv_world4130.dll QiewerThumbnail.dll QiewerCmykThumbnail.dll QiewerAiPreviewHost.exe QiewerModelPreviewHost.exe QiewerModelWorker.exe) do (
  copy /y "%BUILD_DIR%\%%F" "dist\%%F" >nul
  if errorlevel 1 (
    echo [ERROR] Failed to copy %%F to dist\
    exit /b 1
  )
)
if not exist "dist\opencv_haarcascades" mkdir "dist\opencv_haarcascades" >nul 2>&1
copy /y "%BUILD_DIR%\opencv_haarcascades\haarcascade_frontalface_alt2.xml" "dist\opencv_haarcascades\haarcascade_frontalface_alt2.xml" >nul || exit /b 1
copy /y "%BUILD_DIR%\opencv_haarcascades\haarcascade_eye.xml" "dist\opencv_haarcascades\haarcascade_eye.xml" >nul || exit /b 1
powershell.exe -NoProfile -ExecutionPolicy Bypass -File tools\copy_restore_runtime.ps1 -SourceDir "_deps\restore-sdk-runtime" -DestinationDir "dist"
if errorlevel 1 exit /b 1
rem 清理 build 目录里的链接产物；obj 保留供下次增量复用
for %%F in (Qiewer.exe QiewerMediaWorker.exe QiewerRestoreWorker.exe QiewerPdfWorker.exe QiewerShellDropHost.exe libraw.dll pdfium.dll libzstd.dll opencv_world4130.dll QiewerThumbnail.dll QiewerCmykThumbnail.dll QiewerThumbnail.lib QiewerThumbnail.exp QiewerCmykThumbnail.lib QiewerCmykThumbnail.exp QiewerAiPreviewHost.exe QiewerModelPreviewHost.exe QiewerModelWorker.exe) do (
  if exist "%BUILD_DIR%\%%F" del /q "%BUILD_DIR%\%%F" >nul 2>&1
)
echo [OK] dist\Qiewer.exe: %CD%\dist\Qiewer.exe
exit /b 0


:do_clean_build
echo.
echo ============================================================
echo  Qiewer FULL CLEAN BUILD - every Qiewer C++ source is rebuilt
echo ============================================================
call :remove_vscode_build_dir
if errorlevel 1 exit /b 1

call :configure
if errorlevel 1 exit /b 1

if not exist "%BUILD_DIR%\CMakeCache.txt" (
  echo [ERROR] Clean configure did not create %BUILD_DIR%\CMakeCache.txt
  exit /b 1
)

echo [INFO] Full MSVC compile started. Verbose compiler commands follow...
"%CMAKE_EXE%" --build "%BUILD_DIR%" --target Qiewer --verbose
if errorlevel 1 exit /b 1
"%CMAKE_EXE%" --build "%BUILD_DIR%" --target QiewerPdfWorker --verbose
if errorlevel 1 exit /b 1

if not exist "%BUILD_DIR%\Qiewer.exe" (
  echo [ERROR] Full build finished without %BUILD_DIR%\Qiewer.exe
  exit /b 1
)
if not exist "%BUILD_DIR%\QiewerPdfWorker.exe" (
  echo [ERROR] Full build finished without %BUILD_DIR%\QiewerPdfWorker.exe
  exit /b 1
)

set "QIEWER_OBJ_COUNT=0"
for /f %%N in ('dir /s /b "%BUILD_DIR%\CMakeFiles\Qiewer.dir\*.obj" 2^>nul ^| find /c /v ""') do set "QIEWER_OBJ_COUNT=%%N"
if !QIEWER_OBJ_COUNT! LSS 10 (
  echo [ERROR] Full-build verification failed: only !QIEWER_OBJ_COUNT! Qiewer object files were found.
  echo [ERROR] The build directory may not have been cleaned correctly.
  exit /b 1
)

echo [OK] Full MSVC compile verified: !QIEWER_OBJ_COUNT! Qiewer object files rebuilt.
echo [OK] Qiewer.exe: %CD%\%BUILD_DIR%\Qiewer.exe
echo [OK] QiewerPdfWorker.exe: %CD%\%BUILD_DIR%\QiewerPdfWorker.exe
exit /b 0

:do_tests
call :configure_if_needed
if errorlevel 1 exit /b 1
echo [INFO] Running the unified scope-aware Auto validation entry...
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "tools\run_validation.ps1" -Mode Auto -BuildDir "%BUILD_DIR%" -Configuration "%CONFIG%"
exit /b !ERRORLEVEL!

:do_icon
call :configure_if_needed
if errorlevel 1 exit /b 1
echo [INFO] Building target QiewerThumbnail...
"%CMAKE_EXE%" --build "%BUILD_DIR%" --target QiewerThumbnail
if errorlevel 1 exit /b 1
echo [INFO] Building target QiewerThumbnailProviderProbe...
"%CMAKE_EXE%" --build "%BUILD_DIR%" --target QiewerThumbnailProviderProbe
if errorlevel 1 exit /b 1
if not exist "%BUILD_DIR%\QiewerThumbnail.dll" exit /b 1
if not exist "%BUILD_DIR%\QiewerThumbnailProviderProbe.exe" exit /b 1
echo [OK] Thumbnail/Icon Handler targets built.
exit /b 0

:do_cmykthumb
call :configure_if_needed
if errorlevel 1 exit /b 1
echo [INFO] Building target QiewerCmykThumbnail...
"%CMAKE_EXE%" --build "%BUILD_DIR%" --target QiewerCmykThumbnail
if errorlevel 1 exit /b 1
if not exist "%BUILD_DIR%\QiewerCmykThumbnail.dll" (
  echo [ERROR] Missing standalone thumbnail provider: %BUILD_DIR%\QiewerCmykThumbnail.dll
  exit /b 1
)
echo [OK] color-managed JPEG/TIFF/EXR thumbnail provider: %CD%\%BUILD_DIR%\QiewerCmykThumbnail.dll
exit /b 0

:do_run
if not exist "%BUILD_DIR%\Qiewer.exe" (
  call :do_fast_build
  if errorlevel 1 exit /b 1
)
if not exist "%BUILD_DIR%\QiewerPdfWorker.exe" (
  call :do_fast_build
  if errorlevel 1 exit /b 1
)
echo [INFO] Starting current build\Qiewer.exe
start "" "%CD%\%BUILD_DIR%\Qiewer.exe"
exit /b 0

:do_build_package
echo.
echo ============================================================
echo  Qiewer CLEAN BUILD + INSTALLER PACKAGE ^(NO TESTS^)
echo ============================================================
rem Do not clean a build executable that a user instance may own.
call :check_qiewer_artifact_conflict "%CD%\%BUILD_DIR%\Qiewer.exe"
if errorlevel 1 exit /b 1
rem Validate/bootstrap dependencies before deleting the existing clean-build tree.
rem This avoids destroying a usable build just because a local dependency was not initialized yet.
call :ensure_package_deps
if errorlevel 1 exit /b 1
call :remove_vscode_build_dir
if errorlevel 1 exit /b 1
call :do_package
if errorlevel 1 exit /b 1
echo [OK] Clean runtime build and installer packaging completed. Tests were not run.
exit /b 0

:do_package
set "TEST_HOOKS=OFF"
if not defined QIEWER_PACKAGE_DEPS_READY (
  call :ensure_package_deps
  if errorlevel 1 exit /b 1
)
call :ensure_pdfium_runtime
if errorlevel 1 exit /b 1
rem Reconfigure even when a cache exists so Qiewer picks up a runtime installed after an earlier optional build.
call :configure
if errorlevel 1 exit /b 1
for %%T in (Qiewer QiewerMediaWorker QiewerRestoreWorker QiewerPdfWorker QiewerShellDropHost QiewerStageRestoreForViewer QiewerStageLibRaw QiewerStagePdfium QiewerStageZstd QiewerStageOpenCV QiewerThumbnail QiewerCmykThumbnail QiewerAiPreviewHost QiewerModelPreviewHost QiewerModelWorker) do (
  echo [INFO] Building target %%T...
  "%CMAKE_EXE%" --build "%BUILD_DIR%" --target %%T
  if errorlevel 1 exit /b 1
)
for %%F in (Qiewer.exe QiewerMediaWorker.exe QiewerRestoreWorker.exe QiewerPdfWorker.exe QiewerShellDropHost.exe libraw.dll pdfium.dll libzstd.dll opencv_world4130.dll QiewerThumbnail.dll QiewerCmykThumbnail.dll QiewerAiPreviewHost.exe QiewerModelPreviewHost.exe QiewerModelWorker.exe) do (
  if not exist "%BUILD_DIR%\%%F" (
    echo [ERROR] Missing package artifact: %BUILD_DIR%\%%F
    exit /b 1
  )
)
if not exist "installer\Qiewer.iss" (
  echo [ERROR] installer\Qiewer.iss not found.
  exit /b 1
)
if not exist "resources\Qiewer.ico" (
  echo [ERROR] resources\Qiewer.ico not found. The installer icon cannot be generated.
  exit /b 1
)
call :find_iscc
if errorlevel 1 exit /b 1
call :sync_installer_version
if errorlevel 1 exit /b 1
if not exist "dist" mkdir "dist" >nul 2>&1
rem The installer must not read its input files from dist\. Users often launch
rem dist\Qiewer.exe directly while testing, and Explorer/AV may map or scan the
rem staged shell DLLs. Replacing those live files makes packaging fail even
rem though the actual build is already complete. Use a private package stage
rem that is recreated for every package run; dist\ is only the final output.
set "PACKAGE_STAGE=installer\_package_stage"
if exist "!PACKAGE_STAGE!" rmdir /s /q "!PACKAGE_STAGE!" >nul 2>&1
if exist "!PACKAGE_STAGE!" (
  echo [ERROR] Previous package stage is still in use: !PACKAGE_STAGE!
  echo [INFO] Close any process that opened files from that folder and retry.
  exit /b 1
)
mkdir "!PACKAGE_STAGE!" >nul 2>&1
if errorlevel 1 (
  echo [ERROR] Failed to create package stage: !PACKAGE_STAGE!
  exit /b 1
)
for %%F in (Qiewer.exe QiewerMediaWorker.exe QiewerRestoreWorker.exe QiewerPdfWorker.exe QiewerShellDropHost.exe libraw.dll pdfium.dll libzstd.dll opencv_world4130.dll QiewerThumbnail.dll QiewerCmykThumbnail.dll QiewerAiPreviewHost.exe QiewerModelPreviewHost.exe QiewerModelWorker.exe) do (
  echo [INFO] Staging %%F for installer...
  copy /y "%BUILD_DIR%\%%F" "!PACKAGE_STAGE!\%%F" >nul
  if errorlevel 1 (
    echo [ERROR] Failed to stage %%F from %BUILD_DIR%.
    exit /b 1
  )
  if not exist "!PACKAGE_STAGE!\%%F" (
    echo [ERROR] Package stage is missing %%F.
    exit /b 1
  )
)

if not exist "!PACKAGE_STAGE!\opencv_haarcascades" mkdir "!PACKAGE_STAGE!\opencv_haarcascades" >nul 2>&1
copy /y "%BUILD_DIR%\opencv_haarcascades\haarcascade_frontalface_alt2.xml" "!PACKAGE_STAGE!\opencv_haarcascades\haarcascade_frontalface_alt2.xml" >nul || exit /b 1
copy /y "%BUILD_DIR%\opencv_haarcascades\haarcascade_eye.xml" "!PACKAGE_STAGE!\opencv_haarcascades\haarcascade_eye.xml" >nul || exit /b 1

powershell.exe -NoProfile -ExecutionPolicy Bypass -File tools\copy_restore_runtime.ps1 -SourceDir "_deps\restore-sdk-runtime" -DestinationDir "!PACKAGE_STAGE!"
if errorlevel 1 exit /b 1
rem A running installer is left untouched; it is never force-closed. Stop packaging until it is closed.
powershell.exe -NoProfile -ExecutionPolicy Bypass -Command ^
  "if (Get-Process | Where-Object { $_.ProcessName -like 'Qiewer_Setup*' }) { Write-Host '[ERROR] Close the running installer and retry.'; exit 23 }"
if errorlevel 1 exit /b 23
del /q "dist\Qiewer_Setup_*.exe" >nul 2>&1
if exist "dist\Qiewer_Setup_*.exe" (
  echo [ERROR] Existing installer is still in use. Close Qiewer_Setup_*.exe and retry.
  exit /b 1
)
powershell.exe -NoProfile -ExecutionPolicy Bypass -File tools\test_installer_encoding.ps1
if errorlevel 1 exit /b 1
echo [INFO] Packaging Qiewer !QIEWER_VERSION! with Inno Setup...
python tools\generate_installer_registry_cleanup.py --output installer\_package_stage\qiewer-owned-registry-values.json
if errorlevel 1 exit /b 1
"%ISCC_EXE%" /Qp "installer\Qiewer.iss"
if errorlevel 1 (
  echo [ERROR] Inno Setup packaging failed.
  exit /b 1
)
rem GUI smoke is deliberately manual: production uses the real Windows profile.
rem Run tools\test_release_production_smoke.ps1 only from a disposable Windows account.
if not exist "dist\Qiewer_Setup_*.exe" (
  echo [ERROR] Installer was not generated in dist\.
  exit /b 1
)

rem A running dist copy is reported read-only; it is never force-closed.
call :check_qiewer_artifact_conflict "%CD%\dist\Qiewer.exe"
set "QIEWER_CONFLICT_ERROR=%ERRORLEVEL%"
if not "%QIEWER_CONFLICT_ERROR%"=="0" (
  echo [WARN] dist\Qiewer.exe is in use; installer packaging succeeded and raw dist artifacts were left untouched.
  goto :package_cleanup
)
rem Keep the traditional raw dist artifacts when possible, but do not let a
rem running dist\Qiewer.exe or a mapped DLL invalidate an otherwise valid
rem installer build. The installer has already consumed the private stage.
for %%F in (Qiewer.exe QiewerMediaWorker.exe QiewerRestoreWorker.exe QiewerPdfWorker.exe QiewerShellDropHost.exe libraw.dll pdfium.dll libzstd.dll opencv_world4130.dll QiewerThumbnail.dll QiewerCmykThumbnail.dll QiewerAiPreviewHost.exe QiewerModelPreviewHost.exe QiewerModelWorker.exe) do (
  copy /y "!PACKAGE_STAGE!\%%F" "dist\%%F" >nul 2>&1
  if errorlevel 1 echo [WARN] dist\%%F is in use; installer packaging still succeeded.
)
rem Raw dist must receive the same resource bytes as the compiled installer.
powershell.exe -NoProfile -ExecutionPolicy Bypass -File tools\copy_restore_runtime.ps1 -SourceDir "!PACKAGE_STAGE!" -DestinationDir "dist"
if errorlevel 1 (
  echo [ERROR] Installer was built, but Restore raw dist synchronization failed.
  exit /b 1
)
if not exist "dist\opencv_haarcascades" mkdir "dist\opencv_haarcascades" >nul 2>&1
copy /y "!PACKAGE_STAGE!\opencv_haarcascades\haarcascade_frontalface_alt2.xml" "dist\opencv_haarcascades\haarcascade_frontalface_alt2.xml" >nul || exit /b 1
copy /y "!PACKAGE_STAGE!\opencv_haarcascades\haarcascade_eye.xml" "dist\opencv_haarcascades\haarcascade_eye.xml" >nul || exit /b 1
:package_cleanup
rem 清理 build 目录里的链接产物；obj 保留供下次增量复用
for %%F in (Qiewer.exe QiewerMediaWorker.exe QiewerRestoreWorker.exe QiewerPdfWorker.exe QiewerShellDropHost.exe libraw.dll pdfium.dll libzstd.dll opencv_world4130.dll QiewerThumbnail.dll QiewerCmykThumbnail.dll QiewerThumbnail.lib QiewerThumbnail.exp QiewerCmykThumbnail.lib QiewerCmykThumbnail.exp QiewerAiPreviewHost.exe QiewerModelPreviewHost.exe QiewerModelWorker.exe) do (
  if exist "%BUILD_DIR%\%%F" del /q "%BUILD_DIR%\%%F" >nul 2>&1
)
rem 删除打包临时目录
if exist "!PACKAGE_STAGE!" rmdir /s /q "!PACKAGE_STAGE!" >nul 2>&1
set "SETUP_EXE="
for %%I in ("dist\Qiewer_Setup_*.exe") do if not defined SETUP_EXE set "SETUP_EXE=%%~fI"
echo [OK] dist\Qiewer.exe: %CD%\dist\Qiewer.exe
echo [OK] Installer: !SETUP_EXE!
exit /b 0

:do_release
if not exist "build_release.bat" (
  echo [ERROR] build_release.bat not found.
  exit /b 1
)
set "FASTICC_NO_PAUSE=1"
set "FASTICC_NO_OPEN=1"
call build_release.bat
set "RELEASE_EXIT=%ERRORLEVEL%"
if not "%RELEASE_EXIT%"=="0" (
  echo [ERROR] Full Release validation failed with exit code %RELEASE_EXIT%.
  exit /b %RELEASE_EXIT%
)
echo [OK] Full Release validation completed.
exit /b 0

:check_qiewer_artifact_conflict
set "QIEWER_CHECK_TARGET=%~1"
set "QIEWER_PYTHON_EXE="
for /f "delims=" %%I in ('where python.exe 2^>nul') do if not defined QIEWER_PYTHON_EXE set "QIEWER_PYTHON_EXE=%%I"
if not defined QIEWER_PYTHON_EXE (
  echo [ERROR] python.exe is required for read-only Qiewer conflict diagnostics.
  exit /b 1
)
"%QIEWER_PYTHON_EXE%" tools\check_qiewer_instance_preflight.py --target "%QIEWER_CHECK_TARGET%"
set "QIEWER_CHECK_ERROR=%ERRORLEVEL%"
set "QIEWER_CHECK_TARGET="
set "QIEWER_PYTHON_EXE="
exit /b %QIEWER_CHECK_ERROR%

:remove_vscode_build_dir
set "QIEWER_CLEAN_DIR=%CD%\%BUILD_DIR%"
set "QIEWER_CLEAN_EXE=%CD%\%BUILD_DIR%\Qiewer.exe"
set "QIEWER_PROJECT_ROOT=%CD%"
rem Resolve and validate the target before even checking whether it exists.
powershell.exe -NoProfile -ExecutionPolicy Bypass -Command ^
  "$root=[IO.Path]::GetFullPath($env:QIEWER_PROJECT_ROOT); $dir=[IO.Path]::GetFullPath($env:QIEWER_CLEAN_DIR); if ($dir.Equals($root,[StringComparison]::OrdinalIgnoreCase) -or -not $dir.StartsWith($root + [IO.Path]::DirectorySeparatorChar,[StringComparison]::OrdinalIgnoreCase)) { throw 'Refusing cleanup outside the current Qiewer project root.' }"
set "QIEWER_PATH_ERROR=%ERRORLEVEL%"
if not "%QIEWER_PATH_ERROR%"=="0" (
  echo [ERROR] Refusing to clean a path outside the current Qiewer project root.
  exit /b %QIEWER_PATH_ERROR%
)
if not exist "%BUILD_DIR%" (
  echo [INFO] Clean build: %BUILD_DIR% does not exist; starting from an empty build tree.
  exit /b 0
)

echo [INFO] Clean build: removing %QIEWER_CLEAN_DIR%
call :check_qiewer_artifact_conflict "%QIEWER_CLEAN_EXE%"
set "QIEWER_CONFLICT_ERROR=%ERRORLEVEL%"
if not "%QIEWER_CONFLICT_ERROR%"=="0" (
  echo [ERROR] A potentially conflicting Qiewer.exe instance is running.
  echo [ERROR] Close the affected instance and retry; no process was terminated.
  exit /b %QIEWER_CONFLICT_ERROR%
)
powershell.exe -NoProfile -ExecutionPolicy Bypass -Command ^
  "$ErrorActionPreference='Stop'; $root=[IO.Path]::GetFullPath($env:QIEWER_PROJECT_ROOT); $dir=[IO.Path]::GetFullPath($env:QIEWER_CLEAN_DIR); " ^
  "if ($dir.Equals($root,[StringComparison]::OrdinalIgnoreCase) -or -not $dir.StartsWith($root + [IO.Path]::DirectorySeparatorChar,[StringComparison]::OrdinalIgnoreCase)) { throw 'Refusing cleanup outside the current Qiewer project root.' }; " ^
  "1..5 | ForEach-Object { try { if (Test-Path -LiteralPath $dir) { $entry=Get-Item -LiteralPath $dir -Force -ErrorAction Stop; if (-not $entry.PSIsContainer) { throw 'Cleanup target is not a directory.' }; if ($entry.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw 'Refusing to remove a reparse-point cleanup target.' }; Remove-Item -LiteralPath $dir -Recurse -Force -ErrorAction Stop }; break } catch { if ($_ -eq 5) { throw }; Start-Sleep -Milliseconds 500 } }"
set "QIEWER_REMOVE_ERROR=%ERRORLEVEL%"
if not "%QIEWER_REMOVE_ERROR%"=="0" (
  echo [ERROR] Failed to remove %BUILD_DIR%.
  echo [INFO] Close any terminal/debugger/process using files under %BUILD_DIR%, then retry.
  exit /b %QIEWER_REMOVE_ERROR%
)
if exist "%BUILD_DIR%" (
  echo [ERROR] %BUILD_DIR% still exists after cleanup. Full rebuild is aborted.
  exit /b 1
)
echo [OK] Old VS Code build tree removed completely.
exit /b 0

:find_vs
set "VSROOT="
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if exist "%VSWHERE%" (
  for /f "usebackq tokens=*" %%I in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSROOT=%%I"
)
if not defined VSROOT if exist "%ProgramFiles%\Microsoft Visual Studio\2022\BuildTools\Common7\Tools\VsDevCmd.bat" set "VSROOT=%ProgramFiles%\Microsoft Visual Studio\2022\BuildTools"
if not defined VSROOT if exist "%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools\Common7\Tools\VsDevCmd.bat" set "VSROOT=%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools"
if not defined VSROOT (
  echo [ERROR] Visual Studio 2022 C++ Build Tools were not found.
  echo [INFO] Install "Desktop development with C++" in Visual Studio Installer.
  exit /b 1
)
exit /b 0

:find_cmake
set "CMAKE_EXE="
for /f "delims=" %%I in ('where cmake.exe 2^>nul') do if not defined CMAKE_EXE set "CMAKE_EXE=%%I"
if not defined CMAKE_EXE if exist "%VSROOT%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe" set "CMAKE_EXE=%VSROOT%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
if not defined CMAKE_EXE (
  echo [ERROR] cmake.exe was not found.
  echo [INFO] Install "C++ CMake tools for Windows" in Visual Studio Installer.
  exit /b 1
)
exit /b 0

:find_iscc
set "ISCC_EXE="
for /f "delims=" %%I in ('where ISCC.exe 2^>nul') do if not defined ISCC_EXE set "ISCC_EXE=%%I"
if not defined ISCC_EXE if exist "%ProgramFiles%\Inno Setup 6\ISCC.exe" set "ISCC_EXE=%ProgramFiles%\Inno Setup 6\ISCC.exe"
if not defined ISCC_EXE if exist "%ProgramFiles(x86)%\Inno Setup 6\ISCC.exe" set "ISCC_EXE=%ProgramFiles(x86)%\Inno Setup 6\ISCC.exe"
if not defined ISCC_EXE (
  echo [ERROR] Inno Setup 6 compiler ISCC.exe was not found.
  echo [INFO] Install Inno Setup 6, then rerun "Qiewer: Package Installer".
  exit /b 1
)
exit /b 0

:sync_installer_version
set "QIEWER_VERSION="
for /f "tokens=2" %%V in ('findstr /B /C:"set(QIEWER_VERSION " CMakeLists.txt') do if not defined QIEWER_VERSION set "QIEWER_VERSION=%%V"
if not defined QIEWER_VERSION (
  echo [ERROR] QIEWER_VERSION was not found in CMakeLists.txt.
  exit /b 1
)
set "QIEWER_VERSION=!QIEWER_VERSION:"=!"
set "QIEWER_VERSION=!QIEWER_VERSION:)=!"
>"version.iss" echo #define QiewerVersion "!QIEWER_VERSION!"
if not exist "version.iss" (
  echo [ERROR] Failed to generate version.iss.
  exit /b 1
)
echo [INFO] Installer version: !QIEWER_VERSION!
exit /b 0

