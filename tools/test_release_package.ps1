param([Parameter(Mandatory=$true)][string]$BuildDir)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location -LiteralPath $root
$cache = Get-Content -Raw -LiteralPath (Join-Path $BuildDir 'CMakeCache.txt')
if ($cache -notmatch '(?m)^QIEWER_ENABLE_TEST_HOOKS:BOOL=OFF\r?$') { throw 'Production cache must disable test hooks' }
$stage = Join-Path $root 'installer\_package_stage'
if (Test-Path -LiteralPath $stage) { Remove-Item -LiteralPath $stage -Recurse -Force }
New-Item -ItemType Directory -Path $stage | Out-Null
$names = @('Qiewer.exe','QiewerMediaWorker.exe','QiewerRestoreWorker.exe','QiewerPdfWorker.exe',
 'QiewerShellDropHost.exe','libraw.dll','pdfium.dll','libzstd.dll','opencv_world4130.dll',
 'QiewerThumbnail.dll','QiewerCmykThumbnail.dll','QiewerAiPreviewHost.exe','QiewerModelPreviewHost.exe','QiewerModelWorker.exe')
foreach ($name in $names) {
    Copy-Item -LiteralPath (Join-Path $BuildDir $name) -Destination (Join-Path $stage $name)
}
$cv = Join-Path $stage 'opencv_haarcascades'
New-Item -ItemType Directory -Path $cv | Out-Null
foreach ($name in @('haarcascade_frontalface_alt2.xml','haarcascade_eye.xml')) {
    Copy-Item -LiteralPath (Join-Path $BuildDir ('opencv_haarcascades\' + $name)) -Destination $cv
}
& (Join-Path $PSScriptRoot 'copy_restore_runtime.ps1') -SourceDir (Join-Path $root '_deps\restore-sdk-runtime') -DestinationDir $stage
& (Join-Path $PSScriptRoot 'test_installer_encoding.ps1')
python tools\generate_installer_registry_cleanup.py --output installer\_package_stage\qiewer-owned-registry-values.json
if ($LASTEXITCODE -ne 0) { throw 'Registry ownership manifest generation failed' }
$cmd = Get-Command ISCC.exe -ErrorAction SilentlyContinue
$iscc = if ($cmd) { $cmd.Source } else {
    @((Join-Path ${env:ProgramFiles(x86)} 'Inno Setup 6\ISCC.exe'),
      (Join-Path $env:ProgramFiles 'Inno Setup 6\ISCC.exe'),
      (Join-Path $env:LOCALAPPDATA 'Programs\Antigravity IDE\resources\app\node_modules\innosetup\bin\ISCC.exe')) |
      Where-Object { Test-Path -LiteralPath $_ -PathType Leaf } | Select-Object -First 1
}
if (-not $iscc) { throw 'Inno Setup 6 compiler is required for production package validation' }
& $iscc /Q installer\Qiewer.iss
if ($LASTEXITCODE -ne 0) { throw 'Inno Setup compile failed' }
Write-Host '[PASS] Production Inno Setup compilation (installer not executed)'
