param(
    [Parameter(Mandatory=$true)][ValidateSet('Deploy','Rollback','Inspect','Verify','Enable','Disable')][string]$Mode,
    [string]$BuildDir
)

$ErrorActionPreference = 'Stop'
$root = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$commonGitDir = (& git -C $root rev-parse --path-format=absolute --git-common-dir 2>$null)
if ($LASTEXITCODE -ne 0 -or -not $commonGitDir) { throw "Cannot locate the primary Qiewer checkout from $root" }
$repoTop = [IO.Path]::GetFullPath((Split-Path ([IO.Path]::GetFullPath([string]$commonGitDir)) -Parent))

# Fixed development runtime location in standard per-user local app directory
$fixedRoot = [IO.Path]::GetFullPath((Join-Path $env:LOCALAPPDATA 'Programs\QiewerDev'))
$run = $fixedRoot
$good = Join-Path $run 'last_good'
$nextGood = Join-Path $run '.last_good.next'
$incoming = Join-Path $run '.incoming'
$switchScript = Join-Path $root 'installer\qiewer-dev-switch.ps1'

$shellTransportName = 'QiewerShellDropHost.exe'
$legacyOptionalRuntimeNames = @(
    $shellTransportName,
    'QiewerMediaWorker.exe',
    'QiewerRestoreWorker.exe',
    'opencv_haarcascades\haarcascade_frontalface_alt2.xml',
    'opencv_haarcascades\haarcascade_eye.xml'
)
$runtimeNames = @(
    $shellTransportName,
    'Qiewer.exe', 'QiewerAiPreviewHost.exe', 'QiewerMediaWorker.exe',
    'QiewerModelPreviewHost.exe', 'QiewerModelWorker.exe', 'QiewerPdfWorker.exe',
    'QiewerRestoreWorker.exe', 'pdfium.dll', 'libraw.dll',
    'libzstd.dll', 'opencv_world4130.dll', 'restore_sdk.dll',
    'restore_runtime_manifest.txt',
    'haarcascades\haarcascade_frontalface_alt2.xml',
    'haarcascades\haarcascade_eye.xml',
    'opencv_haarcascades\haarcascade_frontalface_alt2.xml',
    'opencv_haarcascades\haarcascade_eye.xml'
)

function Assert-LocalPath([string]$Path, [string]$Base) {
    $full = [IO.Path]::GetFullPath($Path)
    if (-not $full.StartsWith($Base + [IO.Path]::DirectorySeparatorChar,
            [StringComparison]::OrdinalIgnoreCase) -and -not $full.Equals($Base, [StringComparison]::OrdinalIgnoreCase)) {
        throw "Path must stay inside $Base`: $full"
    }
    return $full
}

function Assert-NotRunning {
    $transport = Join-Path $run $shellTransportName
    foreach ($process in @(Get-Process -Name QiewerShellDropHost -ErrorAction SilentlyContinue)) {
        if ($process.Path -and $process.Path.Equals($transport, [StringComparison]::OrdinalIgnoreCase)) {
            throw "DEV Shell transport is active (PID $($process.Id)). Retry after its request finishes; no process was stopped."
        }
    }
    foreach ($workerCheck in @(
        @{ Proc = 'QiewerMediaWorker'; Exe = 'QiewerMediaWorker.exe' },
        @{ Proc = 'QiewerRestoreWorker'; Exe = 'QiewerRestoreWorker.exe' }
    )) {
        $workerPath = Join-Path $run $workerCheck.Exe
        foreach ($process in @(Get-Process -Name $workerCheck.Proc -ErrorAction SilentlyContinue)) {
            try { $path = $process.Path } catch { $path = $null }
            if ($path -and $path.Equals($workerPath, [StringComparison]::OrdinalIgnoreCase)) {
                throw "Qiewer worker $($workerCheck.Exe) is running from fixed dev path (PID $($process.Id)). Close Qiewer and retry; no process was stopped."
            }
        }
    }
    $target = Join-Path $run 'Qiewer.exe'
    foreach ($process in @(Get-Process -Name Qiewer -ErrorAction SilentlyContinue)) {
        try { $path = $process.Path } catch { $path = $null }
        if ($path -and $path.Equals($target, [StringComparison]::OrdinalIgnoreCase)) {
            throw "Qiewer runtime is running from fixed dev path (PID $($process.Id)). Close it and retry; no process was stopped."
        }
    }
    if (Test-Path -LiteralPath $target) {
        try {
            $stream = [IO.File]::Open($target, [IO.FileMode]::Open,
                [IO.FileAccess]::ReadWrite, [IO.FileShare]::None)
            $stream.Dispose()
        } catch {
            $cause = $_.Exception.GetBaseException()
            $win32Code = $cause.HResult -band 0xffff
            if ($cause -is [UnauthorizedAccessException] -or $win32Code -eq 5) {
                throw "Write access denied for fixed runtime: $target. Allow this directory in the execution permissions; no files were changed."
            }
            if ($win32Code -eq 32 -or $win32Code -eq 33) {
                throw "$target is locked. Close Qiewer and retry; no files were changed."
            }
            throw "Cannot access fixed runtime: $target. $($cause.Message) No files were changed."
        }
    }
}

function Copy-Bundle([string]$From, [string]$To, [switch]$AllowLegacyTransport) {
    foreach ($name in $runtimeNames) {
        $source = Join-Path $From $name
        if (-not (Test-Path -LiteralPath $source -PathType Leaf)) {
            # Bundles created before the independent DEV transport retain their
            # exact old files. Missing transport is allowed only when backing up
            # or restoring such an old bundle, never for a new deployment.
            if ($AllowLegacyTransport -and ($legacyOptionalRuntimeNames -contains $name)) { continue }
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
            if ($legacyOptionalRuntimeNames -contains $name) { continue }
            throw "Current bundle is incomplete: $source"
        }
    }
    Copy-Bundle $run $To -AllowLegacyTransport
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

if ($Mode -in @('Enable', 'Disable')) {
    if (-not (Test-Path -LiteralPath $switchScript -PathType Leaf)) {
        throw "Missing switch helper: $switchScript"
    }
    & $switchScript -Mode $Mode
    exit $LASTEXITCODE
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
    if (Test-Path -LiteralPath $switchScript -PathType Leaf) {
        Write-Output "`n[ProgID Association Status]:"
        & $switchScript -Mode Status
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
    Copy-Bundle $good $run -AllowLegacyTransport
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
$generatorName = $generator.Groups[1].Value.Trim()
if (-not $cmakeHome.Success -or
    $generatorName -notin @('NMake Makefiles', 'Ninja') -or $config.Groups[1].Value.Trim() -ne 'Release') {
    throw "$Mode requires a validated Release NMake or Ninja build directory."
}
$sourceRoot = [IO.Path]::GetFullPath($cmakeHome.Groups[1].Value.Trim())
$build = Assert-LocalPath $build $sourceRoot
$sourceCommon = (& git -C $sourceRoot rev-parse --path-format=absolute --git-common-dir 2>$null)
$sourceTop = (& git -C $sourceRoot rev-parse --show-toplevel 2>$null)
$registeredSource = $false
if ($LASTEXITCODE -eq 0 -and $sourceCommon -and $sourceTop) {
    $registeredSource = ([IO.Path]::GetFullPath([string]$sourceCommon)).Equals(
        [IO.Path]::GetFullPath([string]$commonGitDir), [StringComparison]::OrdinalIgnoreCase) -and
        ([IO.Path]::GetFullPath([string]$sourceTop)).Equals($sourceRoot, [StringComparison]::OrdinalIgnoreCase)
}
# A validated ZIP Candidate has no Git worktree of its own. Bind that exception
# to its persisted source archive and cumulative-patch authority before copying.
$candidateSource = $false
if (-not $registeredSource) {
    $persistRoot = [IO.Path]::GetFullPath((Split-Path (Split-Path $sourceRoot -Parent) -Parent))
    $statePath = Join-Path $persistRoot 'TASK_STATE.json'
    $outRoot = Join-Path $repoTop 'out'
    if ((Test-Path -LiteralPath $statePath -PathType Leaf) -and
        $persistRoot.StartsWith($outRoot + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase)) {
        $state = Get-Content -LiteralPath $statePath -Raw | ConvertFrom-Json
        $candidateSource = $sourceRoot.Equals(
            [IO.Path]::GetFullPath((Join-Path $persistRoot 'candidate\Qiewer')),
            [StringComparison]::OrdinalIgnoreCase) -and
            $sourceRoot.Equals([IO.Path]::GetFullPath([string]$state.CANDIDATE_PATH),
                [StringComparison]::OrdinalIgnoreCase) -and
            $persistRoot.Equals([IO.Path]::GetFullPath([string]$state.PERSIST_ROOT),
                [StringComparison]::OrdinalIgnoreCase) -and
            (Test-Path -LiteralPath ([string]$state.SOURCE_ARCHIVE) -PathType Leaf) -and
            (Test-Path -LiteralPath ([string]$state.FINAL_CUMULATIVE_PATCH_PATH) -PathType Leaf)
        if ($candidateSource) {
            $candidateSource = (Get-FileHash -LiteralPath ([string]$state.SOURCE_ARCHIVE) -Algorithm SHA256).Hash -eq
                    [string]$state.SOURCE_ARCHIVE_SHA256 -and
                (Get-FileHash -LiteralPath ([string]$state.FINAL_CUMULATIVE_PATCH_PATH) -Algorithm SHA256).Hash -eq
                    [string]$state.FINAL_CUMULATIVE_PATCH_SHA256
        }
    }
}
if (-not $registeredSource -and -not $candidateSource) {
    throw "Build directory is not from this Qiewer repository's primary checkout or a registered worktree: $build"
}

# NMake may keep runnable outputs in a child directory when another build is
# still open. Resolve that declared output without weakening source ownership.
$runtimeOutput = [regex]::Match($cacheText, '(?m)^CMAKE_RUNTIME_OUTPUT_DIRECTORY:(?:PATH|STRING|UNINITIALIZED)=(.+)$')
$runtimeBuild = $build
if ($runtimeOutput.Success -and $runtimeOutput.Groups[1].Value.Trim()) {
    $outputPath = $runtimeOutput.Groups[1].Value.Trim()
    if (-not [IO.Path]::IsPathRooted($outputPath)) { $outputPath = Join-Path $build $outputPath }
    $runtimeBuild = Assert-LocalPath $outputPath $build
}
$exe = Join-Path $runtimeBuild 'Qiewer.exe'
if (-not (Test-Path -LiteralPath $exe -PathType Leaf)) { throw "Qiewer target output missing: $exe" }

$restoreAuthority = Join-Path $sourceRoot '_deps\restore-sdk-runtime'
if ($Mode -eq 'Verify') {
    & (Join-Path $sourceRoot 'tools\copy_restore_runtime.ps1') -SourceDir $restoreAuthority -DestinationDir $run -VerifyOnly
    foreach ($name in $runtimeNames | Where-Object { $_.StartsWith('opencv_haarcascades\') }) {
        if ((Get-FileHash -LiteralPath (Join-Path $runtimeBuild $name) -Algorithm SHA256).Hash -ne
            (Get-FileHash -LiteralPath (Join-Path $run $name) -Algorithm SHA256).Hash) {
            throw "Fixed DEV OpenCV resource differs from this build: $name"
        }
    }
    $fixedExe = Join-Path $run 'Qiewer.exe'
    if (-not (Test-Path -LiteralPath $fixedExe -PathType Leaf)) { throw "Fixed runtime missing: $fixedExe" }
    $sourceHash = (Get-FileHash -Algorithm SHA256 -LiteralPath $exe).Hash
    $fixedHash = (Get-FileHash -Algorithm SHA256 -LiteralPath $fixedExe).Hash
    if ($sourceHash -ne $fixedHash) { throw "Fixed runtime differs from this build: source=$sourceHash fixed=$fixedHash" }
    $sourceTransport = Join-Path $runtimeBuild $shellTransportName
    $fixedTransport = Join-Path $run $shellTransportName
    if (-not (Test-Path -LiteralPath $fixedTransport -PathType Leaf) -or
        (Get-FileHash -LiteralPath $sourceTransport -Algorithm SHA256).Hash -ne
        (Get-FileHash -LiteralPath $fixedTransport -Algorithm SHA256).Hash) {
        throw 'Fixed DEV Shell transport differs from this build.'
    }
    foreach ($workerExe in @(
        'QiewerMediaWorker.exe',
        'QiewerRestoreWorker.exe',
        'QiewerPdfWorker.exe',
        'QiewerModelWorker.exe'
    )) {
        $sourceWorker = Join-Path $runtimeBuild $workerExe
        $fixedWorker = Join-Path $run $workerExe
        if (-not (Test-Path -LiteralPath $sourceWorker -PathType Leaf) -or
            -not (Test-Path -LiteralPath $fixedWorker -PathType Leaf) -or
            (Get-FileHash -LiteralPath $sourceWorker -Algorithm SHA256).Hash -ne
            (Get-FileHash -LiteralPath $fixedWorker -Algorithm SHA256).Hash) {
            throw "Fixed DEV worker differs from this build: $workerExe"
        }
    }
    Write-Output "Verified=$fixedExe"
    Write-Output "Source=$exe"
    Write-Output "SHA256=$sourceHash"
    exit 0
}

Remove-ControlledDirectory $incoming
New-Item -ItemType Directory -Force -Path $incoming | Out-Null
try {
    & (Join-Path $sourceRoot 'tools\copy_restore_runtime.ps1') -SourceDir $restoreAuthority -DestinationDir $incoming
    foreach ($name in $runtimeNames) {
        if ($name -in @('restore_sdk.dll','restore_runtime_manifest.txt') -or $name.StartsWith('haarcascades\')) { continue }
        $source = Join-Path $runtimeBuild $name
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
        try { Copy-Bundle $good $run -AllowLegacyTransport } catch { Write-Warning "Automatic restore failed: $_" }
    }
    throw
} finally {
    Remove-ControlledDirectory $incoming
    Remove-ControlledDirectory $nextGood
}
