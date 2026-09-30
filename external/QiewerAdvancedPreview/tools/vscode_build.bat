@echo off
setlocal EnableExtensions EnableDelayedExpansion
cd /d "%~dp0\.."

set "ACTION=%~1"
if not defined ACTION set "ACTION=build"
set "BUILD_DIR=build\vscode"
set "CONFIG=Release"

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
if /I "%ACTION%"=="rebuild" goto :do_clean_build
if /I "%ACTION%"=="fast" goto :do_fast_build
if /I "%ACTION%"=="run" goto :do_run
if /I "%ACTION%"=="clean" goto :do_clean_only

echo [ERROR] Unknown action: %ACTION%
echo [INFO] Supported actions: configure, build, rebuild, fast, run, clean
exit /b 2

:prepare_deps
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%CD%\tools\prepare_deps.ps1"
if errorlevel 1 (
  echo [ERROR] Dependency preparation failed.
  exit /b 1
)
exit /b 0

:configure
call :prepare_deps
if errorlevel 1 exit /b 1
if not exist "%BUILD_DIR%" mkdir "%BUILD_DIR%" >nul 2>&1
echo [INFO] Configuring Qiewer PreviewCore PR for VS Code: x64 %CONFIG% / NMake Makefiles
"%CMAKE_EXE%" -S . -B "%BUILD_DIR%" -G "NMake Makefiles" -DCMAKE_BUILD_TYPE=%CONFIG%
exit /b %ERRORLEVEL%

:configure_if_needed
if exist "%BUILD_DIR%\CMakeCache.txt" exit /b 0
call :configure
exit /b %ERRORLEVEL%

:do_configure_only
call :configure
exit /b %ERRORLEVEL%

:do_fast_build
echo [INFO] FAST incremental build - unchanged object files may be reused.
call :prepare_deps
if errorlevel 1 exit /b 1
call :configure_if_needed
if errorlevel 1 exit /b 1
echo [INFO] Building target ModelPeekHarness...
"%CMAKE_EXE%" --build "%BUILD_DIR%" --target ModelPeekHarness
if errorlevel 1 exit /b 1
if not exist "%BUILD_DIR%\ModelPeekHarness.exe" (
  echo [ERROR] Build finished without %BUILD_DIR%\ModelPeekHarness.exe
  exit /b 1
)
echo [OK] ModelPeekHarness.exe: %CD%\%BUILD_DIR%\ModelPeekHarness.exe
exit /b 0

:do_clean_build
echo.
echo ============================================================
echo  Qiewer PreviewCore PR FULL CLEAN BUILD - every C/C++ source is rebuilt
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
"%CMAKE_EXE%" --build "%BUILD_DIR%" --target ModelPeekHarness --verbose
if errorlevel 1 exit /b 1
if not exist "%BUILD_DIR%\ModelPeekHarness.exe" (
  echo [ERROR] Full build finished without %BUILD_DIR%\ModelPeekHarness.exe
  exit /b 1
)
set "OBJ_COUNT=0"
for /f %%N in ('dir /s /b "%BUILD_DIR%\CMakeFiles\QiewerPreviewCore.dir\*.obj" 2^>nul ^| find /c /v ""') do set "OBJ_COUNT=%%N"
if !OBJ_COUNT! LSS 6 (
  echo [ERROR] Full-build verification failed: only !OBJ_COUNT! PreviewCore object files were found.
  exit /b 1
)
echo [OK] Full MSVC compile verified: !OBJ_COUNT! object files rebuilt.
echo [OK] ModelPeekHarness.exe: %CD%\%BUILD_DIR%\ModelPeekHarness.exe
exit /b 0

:do_run
if not exist "%BUILD_DIR%\ModelPeekHarness.exe" (
  call :do_fast_build
  if errorlevel 1 exit /b 1
)
echo [INFO] Starting current build\vscode\ModelPeekHarness.exe
start "" "%CD%\%BUILD_DIR%\ModelPeekHarness.exe"
exit /b 0

:do_clean_only
call :remove_vscode_build_dir
exit /b %ERRORLEVEL%

:remove_vscode_build_dir
if not exist "%BUILD_DIR%" (
  echo [INFO] %BUILD_DIR% does not exist; nothing to clean.
  exit /b 0
)
set "PREVIEW_CLEAN_DIR=%CD%\%BUILD_DIR%"
set "PREVIEW_CLEAN_EXE=%CD%\%BUILD_DIR%\ModelPeekHarness.exe"
echo [INFO] Removing %PREVIEW_CLEAN_DIR%
powershell.exe -NoProfile -ExecutionPolicy Bypass -Command ^
  "$ErrorActionPreference='Stop'; $dir=$env:PREVIEW_CLEAN_DIR; $target=$env:PREVIEW_CLEAN_EXE; " ^
  "Get-Process -Name ModelPeekHarness -ErrorAction SilentlyContinue | ForEach-Object { try { if ($_.Path -and ([IO.Path]::GetFullPath($_.Path) -ieq [IO.Path]::GetFullPath($target))) { Stop-Process -Id $_.Id -Force -ErrorAction Stop } } catch {} }; " ^
  "Start-Sleep -Milliseconds 100; if (Test-Path -LiteralPath $dir) { Remove-Item -LiteralPath $dir -Recurse -Force -ErrorAction Stop }"
if errorlevel 1 (
  echo [ERROR] Failed to remove %BUILD_DIR%.
  exit /b 1
)
if exist "%BUILD_DIR%" (
  echo [ERROR] %BUILD_DIR% still exists after cleanup.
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
if not defined VSROOT if exist "%ProgramFiles%\Microsoft Visual Studio\2022\Community\Common7\Tools\VsDevCmd.bat" set "VSROOT=%ProgramFiles%\Microsoft Visual Studio\2022\Community"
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
