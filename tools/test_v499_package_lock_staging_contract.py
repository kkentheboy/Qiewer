#!/usr/bin/env python3
from pathlib import Path
from contract_effective_sources import read_effective_installer, read_effective_release

root = Path(__file__).resolve().parents[1]
batch = (root / 'tools/vscode_build.bat').read_text(encoding='utf-8-sig')
installer = read_effective_installer(root)
release = read_effective_release(root)

start = batch.index('\n:do_package\n')
end = batch.index('\n:do_release\n', start)
package = batch[start:end]

assert 'set "PACKAGE_STAGE=installer\\_package_stage"' in package
assert 'rmdir /s /q "!PACKAGE_STAGE!"' in package
for name in ('Qiewer.exe', 'libraw.dll', 'QiewerThumbnail.dll', 'QiewerCmykThumbnail.dll', 'QiewerAiPreviewHost.exe', 'QiewerModelPreviewHost.exe'):
    assert name in package
assert 'copy /y "%BUILD_DIR%\\%%F" "!PACKAGE_STAGE!\\%%F"' in package
assert 'echo [INFO] Packaging Qiewer !QIEWER_VERSION! with Inno Setup...' in package
assert '"%ISCC_EXE%" /Qp "installer\\Qiewer.iss"' in package
# Raw dist artifacts are compatibility mirrors only; a locked one must not fail the installer build.
assert 'copy /y "!PACKAGE_STAGE!\\%%F" "dist\\%%F"' in package
assert '[WARN] dist\\%%F is in use; installer packaging still succeeded.' in package
assert 'copy /y "%BUILD_DIR%\\Qiewer.exe" "dist\\Qiewer.exe" >nul || exit /b 1' not in package

assert '#define PackageStageDir "_package_stage"' in installer
assert 'GetMD5OfFile(PackageStageDir + "\\QiewerThumbnail.dll")' in installer
assert 'OutputDir=..\\dist' in installer
for source in (
    'Source: "{#PackageStageDir}\\{#MyAppExeName}"',
    'Source: "{#PackageStageDir}\\libraw.dll"',
    'Source: "{#PackageStageDir}\\QiewerThumbnail.dll"',
    'Source: "{#PackageStageDir}\\QiewerCmykThumbnail.dll"',
    'Source: "{#PackageStageDir}\\QiewerAiPreviewHost.exe"',
    'Source: "{#PackageStageDir}\\QiewerModelPreviewHost.exe"',
    'Source: "{#PackageStageDir}\\QiewerModelWorker.exe"',
):
    assert source in installer
assert 'Source: "..\\dist\\{#MyAppExeName}"' not in installer
assert 'GetMD5OfFile("..\\dist\\QiewerThumbnail.dll")' not in installer

assert 'set "PACKAGE_STAGE=installer\\_package_stage"' in release
for line in (
    'copy /y "%QIEWER_EXE%" "%PACKAGE_STAGE%\\Qiewer.exe"',
    'copy /y "build\\libraw.dll" "%PACKAGE_STAGE%\\libraw.dll"',
    'copy /y "build\\QiewerThumbnail.dll" "%PACKAGE_STAGE%\\QiewerThumbnail.dll"',
    'copy /y "build\\QiewerCmykThumbnail.dll" "%PACKAGE_STAGE%\\QiewerCmykThumbnail.dll"',
    'copy /y "build\\QiewerAiPreviewHost.exe" "%PACKAGE_STAGE%\\QiewerAiPreviewHost.exe"',
    'copy /y "build\\QiewerModelPreviewHost.exe" "%PACKAGE_STAGE%\\QiewerModelPreviewHost.exe"',
    'copy /y "build\\QiewerModelWorker.exe" "%PACKAGE_STAGE%\\QiewerModelWorker.exe"',
):
    assert line in release

print('PASS: package input uses private installer stage; locked raw dist artifacts no longer block installer packaging')
