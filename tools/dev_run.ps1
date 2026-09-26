param(
    [Parameter(Mandatory=$true)][ValidateSet('Deploy','Rollback','Inspect','Verify')][string]$Mode,
    [string]$BuildDir
)

$ErrorActionPreference = 'Stop'
$root = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
# A managed Git worktree shares the primary checkout's .git directory. Always
# deploy into that checkout, even when this script/build lives in another tree.
$commonGitDir = (& git -C $root rev-parse --path-format=absolute --git-common-dir 2>$null)
if ($LASTEXITCODE -ne 0 -or -not $commonGitDir) { throw "Cannot locate the primary Qiewer checkout from $root" }
$fixedRoot = [IO.Path]::GetFullPath((Split-Path ([IO.Path]::GetFullPath([string]$commonGitDir)) -Parent))
$primary = (& git -C $fixedRoot rev-parse --show-toplevel 2>$null)
if ($LASTEXITCODE -ne 0 -or
    -not ([IO.Path]::GetFullPath([string]$primary)).Equals($fixedRoot, [StringComparison]::OrdinalIgnoreCase)) {
    throw "Git common directory does not identify a Qiewer checkout: $commonGitDir"
}
$run = Join-Path $fixedRoot 'dev_run'
$good = Join-Path $run 'last_good'
$nextGood = Join-Path $run '.last_good.next'
$incoming = Join-Path $run '.incoming'
$runtimeNames = @(
    'Qiewer.exe', 'QiewerAiPreviewHost.exe', 'QiewerModelPreviewHost.exe',
    'QiewerModelWorker.exe', 'QiewerPdfWorker.exe', 'pdfium.dll', 'libraw.dll',
    'libzstd.dll', 'opencv_world4130.dll', 'restore_sdk.dll',
    'restore_runtime_manifest.txt',
    'haarcascades\haarcascade_frontalface_alt2.xml',
    'haarcascades\haarcascade_eye.xml'
)

function Assert-LocalPath([string]$Path, [string]$Base) {
    $full = [IO.Path]::GetFullPath($Path)
    if (-not $full.StartsWith($Base + [IO.Path]::DirectorySeparatorChar,
            [StringComparison]::OrdinalIgnoreCase)) {
        throw "Path must stay inside $Base`: $full"
    }
    return $full
}

function Assert-NotRunning {
    $target = Join-Path $run 'Qiewer.exe'
    foreach ($process in @(Get-Process -Name Qiewer -ErrorAction SilentlyContinue)) {
        try { $path = $process.Path } catch { $path = $null }
        if ($path -and $path.Equals($target, [StringComparison]::OrdinalIgnoreCase)) {
            throw "Qiewer is running from dev_run (PID $($process.Id)). Close it and retry; no process was stopped."
        }
    }
    if (Test-Path -LiteralPath $target) {
        try {
            $stream = [IO.File]::Open($target, [IO.FileMode]::Open,
                [IO.FileAccess]::ReadWrite, [IO.FileShare]::None)
            $stream.Dispose()
        } catch {
            throw "dev_run\Qiewer.exe is locked. Close Qiewer and retry; no files were changed."
        }
    }
}

function Copy-Bundle([string]$From, [string]$To) {
    foreach ($name in $runtimeNames) {
        $source = Join-Path $From $name
        if (-not (Test-Path -LiteralPath $source -PathType Leaf)) {
            throw "Missing runtime file: $source"
        }
        $destination = Join-Path $To $name
        New-Item -ItemType Directory -Force -Path (Split-Path $destination -Parent) | Out-Null
        Copy-Item -LiteralPath $source -Destination $destination -Force -ErrorAction Stop
        if ((Get-FileHash -Algorithm SHA256 -LiteralPath $source).Hash -ne
            (Get-FileHash -Algorithm SHA256 -LiteralPath $destination).Hash) {
            throw "Copy verification failed: $destination"
        }
    }
}

function Copy-ActiveBundle([string]$To) {
    foreach ($name in $runtimeNames) {
        $source = Join-Path $run $name
        if (-not (Test-Path -LiteralPath $source -PathType Leaf)) {
            throw "Current dev_run bundle is incomplete: $source"
        }
    }
    Copy-Bundle $run $To
}

function Remove-ControlledDirectory([string]$Path) {
    $full = Assert-LocalPath $Path $fixedRoot
    $cursor = $full
    while (-not $cursor.Equals($fixedRoot, [StringComparison]::OrdinalIgnoreCase)) {
        if ((Test-Path -LiteralPath $cursor) -and
            ((Get-Item -LiteralPath $cursor -Force).Attributes -band [IO.FileAttributes]::ReparsePoint)) {
            throw "Refusing to remove a linked directory: $cursor"
        }
        $cursor = Split-Path $cursor -Parent
    }
    if (Test-Path -LiteralPath $full) { Remove-Item -LiteralPath $full -Recurse -Force }
}

if ($Mode -eq 'Inspect') {
    Write-Output "SourceRoot=$root"
    Write-Output "FixedRoot=$fixedRoot"
    Write-Output "RunDir=$run"
    foreach ($name in @('Qiewer.exe','Qiewer.last_good.exe')) {
        $path = Join-Path $run $name
        if (Test-Path -LiteralPath $path) {
            Write-Output "$name SHA256=$((Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash)"
        } else { Write-Output "$name absent" }
    }
    exit 0
}

if ($Mode -ne 'Verify') {
    if ((Test-Path -LiteralPath $run) -and
        ((Get-Item -LiteralPath $run -Force).Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw "Fixed run directory must not be a link: $run"
    }
    Assert-NotRunning
    New-Item -ItemType Directory -Force -Path $run | Out-Null
}

if ($Mode -eq 'Rollback') {
    if (-not (Test-Path -LiteralPath (Join-Path $good 'Qiewer.exe'))) {
        throw 'No last_good bundle is available.'
    }
    # Keep the last_good bundle available for another retry. The registered path stays fixed.
    Copy-Bundle $good $run
    Write-Output "Rolled back to $run\Qiewer.exe"
    exit 0
}

if (-not $BuildDir) { throw "$Mode requires -BuildDir from the validated CMake Qiewer target." }
$build = [IO.Path]::GetFullPath($BuildDir)
$cache = Join-Path $build 'CMakeCache.txt'
if (-not (Test-Path -LiteralPath $cache)) { throw "Not a CMake build directory: $build" }
$cacheText = Get-Content -LiteralPath $cache -Raw
$cmakeHome = [regex]::Match($cacheText, '(?m)^CMAKE_HOME_DIRECTORY:INTERNAL=(.+)$')
$generator = [regex]::Match($cacheText, '(?m)^CMAKE_GENERATOR:INTERNAL=(.+)$')
$config = [regex]::Match($cacheText, '(?m)^CMAKE_BUILD_TYPE:STRING=(.+)$')
if (-not $cmakeHome.Success -or
    $generator.Groups[1].Value.Trim() -ne 'NMake Makefiles' -or $config.Groups[1].Value.Trim() -ne 'Release') {
    throw "$Mode requires a validated Release NMake build directory."
}
$sourceRoot = [IO.Path]::GetFullPath($cmakeHome.Groups[1].Value.Trim())
$build = Assert-LocalPath $build $sourceRoot
$sourceCommon = (& git -C $sourceRoot rev-parse --path-format=absolute --git-common-dir 2>$null)
$sourceTop = (& git -C $sourceRoot rev-parse --show-toplevel 2>$null)
if ($LASTEXITCODE -ne 0 -or -not $sourceCommon -or -not $sourceTop -or
    -not ([IO.Path]::GetFullPath([string]$sourceCommon)).Equals([IO.Path]::GetFullPath([string]$commonGitDir), [StringComparison]::OrdinalIgnoreCase) -or
    -not ([IO.Path]::GetFullPath([string]$sourceTop)).Equals($sourceRoot, [StringComparison]::OrdinalIgnoreCase)) {
    throw "Build directory is not from this Qiewer repository's primary checkout or a registered worktree: $build"
}
# NMake's Qiewer target is defined at the CMake root with OUTPUT_NAME Qiewer.
# The explicit build directory, never a filesystem search, determines this path.
$exe = Join-Path $build 'Qiewer.exe'
if (-not (Test-Path -LiteralPath $exe -PathType Leaf)) { throw "Qiewer target output missing: $exe" }
if ($Mode -eq 'Verify') {
    $fixedExe = Join-Path $run 'Qiewer.exe'
    if (-not (Test-Path -LiteralPath $fixedExe -PathType Leaf)) { throw "Fixed runtime missing: $fixedExe" }
    $sourceHash = (Get-FileHash -Algorithm SHA256 -LiteralPath $exe).Hash
    $fixedHash = (Get-FileHash -Algorithm SHA256 -LiteralPath $fixedExe).Hash
    if ($sourceHash -ne $fixedHash) { throw "Fixed runtime differs from this build: source=$sourceHash fixed=$fixedHash" }
    Write-Output "Verified=$fixedExe"
    Write-Output "Source=$exe"
    Write-Output "SHA256=$sourceHash"
    exit 0
}

Remove-ControlledDirectory $incoming
New-Item -ItemType Directory -Force -Path $incoming | Out-Null
try {
    foreach ($name in $runtimeNames) {
        $source = if ($name -in @('restore_sdk.dll','restore_runtime_manifest.txt')) {
            Join-Path $sourceRoot "_deps\restore-sdk-runtime\$name"
        } else { Join-Path $build $name }
        if (-not (Test-Path -LiteralPath $source -PathType Leaf)) { throw "Missing validated runtime: $source" }
        $destination = Join-Path $incoming $name
        New-Item -ItemType Directory -Force -Path (Split-Path $destination -Parent) | Out-Null
        Copy-Item -LiteralPath $source -Destination $destination -Force
    }
    if (Test-Path -LiteralPath (Join-Path $run 'Qiewer.exe')) {
        Remove-ControlledDirectory $nextGood
        New-Item -ItemType Directory -Force -Path $nextGood | Out-Null
        Copy-ActiveBundle $nextGood
        Remove-ControlledDirectory $good
        Move-Item -LiteralPath $nextGood -Destination $good
        Copy-Item -LiteralPath (Join-Path $good 'Qiewer.exe') -Destination (Join-Path $run 'Qiewer.last_good.exe') -Force
    }
    Copy-Bundle $incoming $run
    Write-Output "Deployed=$run\Qiewer.exe"
    Write-Output "Source=$exe"
    Write-Output "SHA256=$((Get-FileHash -LiteralPath $exe -Algorithm SHA256).Hash)"
    Write-Output "Files=$($runtimeNames -join ', ')"
} catch {
    if (Test-Path -LiteralPath (Join-Path $good 'Qiewer.exe')) {
        try { Copy-Bundle $good $run } catch { Write-Warning "Automatic restore failed: $_" }
    }
    throw
} finally {
    Remove-ControlledDirectory $incoming
    Remove-ControlledDirectory $nextGood
}
