# Dependency identity probes run only against project-local fixtures.  The
# PDFium production script is copied into the fixture and its network/archive
# commands are replaced by functions in a child PowerShell process.  No real
# archive, executable, network endpoint, or repository _deps tree is touched.
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '../..')).Path
$fixture = Join-Path $repo ('test_artifacts/dependency-inputs-' + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Force -Path $fixture | Out-Null
Write-Host "DEPENDENCY_INPUT_FIXTURE=$fixture"

function Assert-True([bool]$Condition, [string]$Message) {
    if (-not $Condition) { throw "ASSERT FAILED: $Message" }
}

function Get-AstFunctionText([string]$Path, [string]$Name, [switch]$Optional) {
    $tokens = $null
    $errors = $null
    $ast = [System.Management.Automation.Language.Parser]::ParseFile(
        $Path, [ref]$tokens, [ref]$errors)
    if ($errors.Count) { throw "Syntax errors in $Path`: $errors" }
    $definition = @($ast.FindAll({ param($node)
        $node -is [System.Management.Automation.Language.FunctionDefinitionAst] -and
            $node.Name -eq $Name
    }, $false)) | Select-Object -First 1
    if (-not $definition) {
        if ($Optional) { return $null }
        throw "Function $Name was not found in $Path"
    }
    return [string]$definition.Extent.Text
}

$setupPath = Join-Path $repo 'tools/setup_pdfium_runtime.ps1'
$bootstrapPath = Join-Path $repo 'tools/bootstrap_core_archives.ps1'
$depsBootstrapPath = Join-Path $repo 'tools/bootstrap_deps.ps1'
$fixtureTools = Join-Path $fixture 'tools'
New-Item -ItemType Directory -Force -Path $fixtureTools | Out-Null
$fixtureSetupPath = Join-Path $fixtureTools 'setup_pdfium_runtime.ps1'
Copy-Item -LiteralPath $setupPath -Destination $fixtureSetupPath -Force

# Exercise the existing helper definitions through their ASTs.  The full
# setup body below is also parsed from the copied production script.
$setupHelperText = Get-AstFunctionText $fixtureSetupPath 'Get-Sha256Hex'
$requiredPathsText = Get-AstFunctionText $bootstrapPath 'Test-RequiredPaths'
$copyLocalTreeText = Get-AstFunctionText $bootstrapPath 'Copy-LocalTree'
$pdfiumValidatorText = Get-AstFunctionText $bootstrapPath 'Test-PdfiumTree' -Optional
$installOpenCvText = Get-AstFunctionText $depsBootstrapPath 'Install-OpenCV'
$expandOpenCvText = Get-AstFunctionText $depsBootstrapPath 'Expand-OpenCvArchive'
Invoke-Expression $setupHelperText
Invoke-Expression $requiredPathsText
Invoke-Expression $copyLocalTreeText
if ($pdfiumValidatorText) { Invoke-Expression $pdfiumValidatorText }
Invoke-Expression $installOpenCvText
$hashProbe = Join-Path $fixture 'hash-probe.bin'
Set-Content -LiteralPath $hashProbe -Value 'fixture hash input' -Encoding ASCII
$hashProbeValue = [string](@(Get-Sha256Hex $hashProbe)[-1])
Assert-True ($hashProbeValue -match '^[0-9a-f]{64}$') 'Extracted PDFium hash helper did not run'

$setupSource = Get-Content -LiteralPath $fixtureSetupPath -Raw
$setupTokens = $null
$setupErrors = $null
$setupAst = [System.Management.Automation.Language.Parser]::ParseFile(
    $fixtureSetupPath, [ref]$setupTokens, [ref]$setupErrors)
if ($setupErrors.Count) { throw "Copied PDFium script has syntax errors: $setupErrors" }
if (-not $setupAst.ParamBlock) { throw 'Copied PDFium script has no parameter block' }
$setupBody = $setupSource.Substring($setupAst.ParamBlock.Extent.EndOffset)

$harnessPrefix = @'
param(
    [Parameter(Mandatory = $true)]
    [string]$FixtureRoot,
    [string]$Revision = '8009',
    [string]$Scenario = 'missing-digest',
    [switch]$Offline
)

$ErrorActionPreference = 'Stop'
$env:GITHUB_TOKEN = $null
$script:Scenario = $Scenario
$script:RemoveItemCalls = New-Object 'System.Collections.Generic.List[string]'

function Remove-Item {
    [CmdletBinding()]
    param(
        [Parameter(Position = 0)]
        [string[]]$Path,
        [switch]$Recurse,
        [switch]$Force
    )
    foreach ($item in @($Path)) {
        if ($item) {
            [void]$script:RemoveItemCalls.Add([string]$item)
            Write-Host "MOCK_REMOVE_ITEM=$item"
        }
    }
}

function Invoke-RestMethod {
    param([hashtable]$Headers, [string]$Uri)
    $digest = $null
    if ($script:Scenario -eq 'verified-download') {
        $bytes = [Text.Encoding]::ASCII.GetBytes('mock archive bytes')
        $sha = [Security.Cryptography.SHA256]::Create()
        try {
            $digest = 'sha256:' + ([BitConverter]::ToString($sha.ComputeHash($bytes))).Replace('-', '').ToLowerInvariant()
        } finally {
            $sha.Dispose()
        }
    }
    [pscustomobject]@{
        assets = @([pscustomobject]@{
            name = 'pdfium-win-x64.tgz'
            browser_download_url = 'mock://pdfium/browser-download'
            url = 'mock://pdfium/api-download'
            digest = $digest
        })
    }
}

function Invoke-WebRequest {
    param(
        [hashtable]$Headers,
        [string]$Uri,
        [string]$OutFile
    )
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $OutFile) | Out-Null
    [IO.File]::WriteAllBytes($OutFile, [Text.Encoding]::ASCII.GetBytes('mock archive bytes'))
}

function tar.exe {
    param([Parameter(ValueFromRemainingArguments = $true)][string[]]$TarArgs)
    $extractIndex = [Array]::IndexOf($TarArgs, '-C')
    if ($extractIndex -lt 0 -or $extractIndex + 1 -ge $TarArgs.Count) {
        throw 'mock tar received no extraction directory'
    }
    $extract = $TarArgs[$extractIndex + 1]
    $bin = Join-Path $extract 'package/bin'
    New-Item -ItemType Directory -Force -Path $bin | Out-Null
    $dllText = if ($script:Scenario -eq 'verified-download') { 'verified dll bytes' } else { 'mock dll bytes' }
    [IO.File]::WriteAllBytes((Join-Path $bin 'pdfium.dll'), [Text.Encoding]::ASCII.GetBytes($dllText))
    Set-Content -LiteralPath (Join-Path $extract 'package/LICENSE.txt') -Value 'mock license' -Encoding ASCII
    $global:LASTEXITCODE = 0
}

'@

function Invoke-PdfiumFixture(
    [string]$FixtureRoot,
    [string]$Scenario = 'missing-digest',
    [switch]$Offline) {
    $runTools = Join-Path $FixtureRoot 'tools'
    New-Item -ItemType Directory -Force -Path $runTools | Out-Null
    $harnessPath = Join-Path $runTools 'run_pdfium_fixture.ps1'
    ($harnessPrefix + "`r`n" + $setupBody) | Set-Content -LiteralPath $harnessPath -Encoding UTF8
    $childArgs = @(
        '-NoProfile',
        '-ExecutionPolicy', 'Bypass',
        '-File', $harnessPath,
        '-FixtureRoot', $FixtureRoot,
        '-Scenario', $Scenario
    )
    if ($Offline) { $childArgs += '-Offline' }
    $savedErrorAction = $ErrorActionPreference
    try {
        $ErrorActionPreference = 'Continue'
        $output = @(& powershell.exe @childArgs 2>&1)
        $exitCode = $LASTEXITCODE
    } finally {
        $ErrorActionPreference = $savedErrorAction
    }
    [pscustomobject]@{
        ExitCode = [int]$exitCode
        Output = ($output | ForEach-Object { [string]$_ }) -join "`n"
    }
}

$pdfiumMissingRoot = Join-Path $fixture 'pdfium-missing-digest'
New-Item -ItemType Directory -Force -Path $pdfiumMissingRoot | Out-Null
$missingDigestResult = Invoke-PdfiumFixture $pdfiumMissingRoot
$missingDigestAccepted = ($missingDigestResult.ExitCode -eq 0)
if ($missingDigestAccepted) {
    Write-Host '[RED] PDFium asset with digest=null was downloaded, extracted, and accepted'
} else {
    Write-Host '[PASS] PDFium asset without a digest was rejected'
}

$pdfiumCacheRoot = Join-Path $fixture 'pdfium-cache-without-revision'
$pdfiumCacheBin = Join-Path $pdfiumCacheRoot '_deps/pdfium/bin'
New-Item -ItemType Directory -Force -Path $pdfiumCacheBin | Out-Null
Set-Content -LiteralPath (Join-Path $pdfiumCacheBin 'pdfium.dll') -Value 'pre-existing dll' -Encoding ASCII
$missingRevisionResult = Invoke-PdfiumFixture $pdfiumCacheRoot -Offline
$missingRevisionAccepted = ($missingRevisionResult.ExitCode -eq 0)
if ($missingRevisionAccepted) {
    Write-Host '[RED] Existing PDFium DLL without REVISION.txt was accepted in offline mode'
} else {
    Write-Host '[PASS] Existing PDFium DLL without REVISION.txt was rejected'
}

$pdfiumVerifiedRoot = Join-Path $fixture 'pdfium-verified-download'
New-Item -ItemType Directory -Force -Path $pdfiumVerifiedRoot | Out-Null
$verifiedInstallResult = Invoke-PdfiumFixture $pdfiumVerifiedRoot -Scenario 'verified-download'
Assert-True ($verifiedInstallResult.ExitCode -eq 0) `
    "Verified PDFium fixture did not install: $($verifiedInstallResult.Output)"
$verifiedCleanupRecorded = $verifiedInstallResult.Output -match 'MOCK_REMOVE_ITEM=.*[\\/]_deps[\\/]pdfium[\\/]\.pdfium-[0-9a-f]{32}'
Assert-True $verifiedCleanupRecorded `
    "PDFium runner did not record its cleanup attempt: $($verifiedInstallResult.Output)"
$verifiedDllPath = Join-Path $pdfiumVerifiedRoot '_deps/pdfium/bin/pdfium.dll'
$verifiedMarkerPath = Join-Path $pdfiumVerifiedRoot '_deps/pdfium/REVISION.txt'
$verifiedDllDigest = Get-Sha256Hex $verifiedDllPath
$verifiedMarker = Get-Content -LiteralPath $verifiedMarkerPath -Raw
$markerHasDllDigest = $verifiedMarker -match "(?im)^dll_sha256=$verifiedDllDigest\r?$"
if (-not $markerHasDllDigest) {
    Write-Host '[RED] Verified PDFium install did not bind REVISION.txt to the extracted DLL bytes'
} else {
    Write-Host '[PASS] Verified PDFium install recorded the extracted DLL digest'
}
Set-Content -LiteralPath $verifiedDllPath -Value 'tampered dll bytes' -Encoding ASCII
$tamperedOfflineResult = Invoke-PdfiumFixture $pdfiumVerifiedRoot -Offline
$tamperedOfflineAccepted = ($tamperedOfflineResult.ExitCode -eq 0)
if ($tamperedOfflineAccepted) {
    Write-Host '[RED] Tampered PDFium DLL with preserved REVISION.txt was accepted offline'
} else {
    Write-Host '[PASS] Tampered PDFium DLL was rejected offline'
}
$tamperedBytesBeforeOnline = [IO.File]::ReadAllBytes($verifiedDllPath)
$tamperedOnlineResult = Invoke-PdfiumFixture $pdfiumVerifiedRoot
$tamperedOnlineAccepted = ($tamperedOnlineResult.ExitCode -eq 0)
$tamperedBytesAfterOnline = [IO.File]::ReadAllBytes($verifiedDllPath)
$tamperedOnlineOverwrote = -not [System.Linq.Enumerable]::SequenceEqual(
    [byte[]]$tamperedBytesBeforeOnline, [byte[]]$tamperedBytesAfterOnline)
if ($tamperedOnlineAccepted -or $tamperedOnlineOverwrote) {
    Write-Host '[RED] Tampered PDFium DLL was accepted online instead of failing before overwrite'
} else {
    Write-Host '[PASS] Tampered PDFium DLL caused an explicit online cache failure'
}

$pdfiumValidRoot = Join-Path $fixture 'pdfium-cache-with-valid-revision'
$pdfiumValidDeps = Join-Path $pdfiumValidRoot '_deps/pdfium'
$pdfiumValidBin = Join-Path $pdfiumValidDeps 'bin'
New-Item -ItemType Directory -Force -Path $pdfiumValidBin | Out-Null
Set-Content -LiteralPath (Join-Path $pdfiumValidBin 'pdfium.dll') -Value 'validated dll' -Encoding ASCII
$validDllDigest = Get-Sha256Hex (Join-Path $pdfiumValidBin 'pdfium.dll')
@(
    'source=https://github.com/bblanchon/pdfium-binaries',
    'tag=chromium/8009',
    'asset=pdfium-win-x64.tgz',
    ('digest=sha256:' + ('0' * 64)),
    "dll_sha256=$validDllDigest"
) | Set-Content -LiteralPath (Join-Path $pdfiumValidDeps 'REVISION.txt') -Encoding UTF8
$validRevisionResult = Invoke-PdfiumFixture $pdfiumValidRoot -Offline
Assert-True ($validRevisionResult.ExitCode -eq 0) `
    "Valid PDFium revision marker was rejected: $($validRevisionResult.Output)"
Write-Host '[PASS] Existing PDFium DLL with matching tag and digest marker was reused'

# A PDFium source tree with an invalid DLL digest must not replace an existing
# project-local dependency destination.  The destination keeps a sentinel so
# the test also detects destructive import before the validator rejects it.
$pdfiumImportSourceRoot = Join-Path $fixture 'pdfium-import-source'
$pdfiumImportProjectRoot = Join-Path $fixture 'pdfium-import-project'
$pdfiumImportRelative = '_deps\pdfium'
$pdfiumImportRequired = @('bin\pdfium.dll', 'REVISION.txt')
$pdfiumImportCandidate = Join-Path $pdfiumImportSourceRoot $pdfiumImportRelative
$pdfiumImportDestination = Join-Path $pdfiumImportProjectRoot $pdfiumImportRelative
New-Item -ItemType Directory -Force -Path (Join-Path $pdfiumImportCandidate 'bin') | Out-Null
Set-Content -LiteralPath (Join-Path $pdfiumImportCandidate 'bin\pdfium.dll') -Value 'invalid source dll' -Encoding ASCII
@(
    'source=https://github.com/bblanchon/pdfium-binaries',
    'tag=chromium/8009',
    'asset=pdfium-win-x64.tgz',
    ('digest=sha256:' + ('1' * 64)),
    ('dll_sha256=' + ('2' * 64))
) | Set-Content -LiteralPath (Join-Path $pdfiumImportCandidate 'REVISION.txt') -Encoding UTF8
New-Item -ItemType Directory -Force -Path $pdfiumImportDestination | Out-Null
Set-Content -LiteralPath (Join-Path $pdfiumImportDestination 'keep.txt') -Value 'preserve me' -Encoding ASCII
$SourceRoots = New-Object 'System.Collections.Generic.List[string]'
[void]$SourceRoots.Add($pdfiumImportSourceRoot)
$ProjectRoot = $pdfiumImportProjectRoot
$pdfiumImportValidator = $null
if ($pdfiumValidatorText) {
    $pdfiumImportValidator = { param([string]$Root) Test-PdfiumTree $Root }
}
$pdfiumImportResult = if ($pdfiumImportValidator) {
    [bool](Copy-LocalTree $pdfiumImportRelative $pdfiumImportRequired $pdfiumImportValidator)
} else {
    [bool](Copy-LocalTree $pdfiumImportRelative $pdfiumImportRequired)
}
$pdfiumImportPreserved = (Test-Path -LiteralPath (Join-Path $pdfiumImportDestination 'keep.txt'))
if (-not $pdfiumValidatorText -or $pdfiumImportResult -or -not $pdfiumImportPreserved) {
    Write-Host '[RED] bootstrap_core PDFium import accepted or overwrote an invalid source tree'
    $bootstrapPdfiumImportFailed = $true
} else {
    Write-Host '[PASS] bootstrap_core PDFium import rejected invalid source without overwriting destination'
    $bootstrapPdfiumImportFailed = $false
}

# Install-OpenCV must request the existing pinned archive SHA even when a
# same-named tree already exists.  The mock throws before any archive or
# executable operation, so this proves the control path without installation.
$opencvProjectRoot = Join-Path $fixture 'opencv-project'
$DepsRoot = Join-Path $opencvProjectRoot '_deps'
$WorkRoot = Join-Path $fixture 'opencv-work'
$opencvTargetRoot = Join-Path $DepsRoot 'opencv-4.13.0\opencv'
$opencvRelative = 'opencv-4.13.0\opencv'
$opencvRequired = @(
    'build\include\opencv2\core.hpp',
    'build\x64\vc16\lib\OpenCVConfig.cmake',
    'build\x64\vc16\bin\opencv_world4130.dll',
    'sources\data\haarcascades\haarcascade_frontalface_alt2.xml',
    'sources\data\haarcascades\haarcascade_eye.xml'
)
foreach ($relative in $opencvRequired) {
    $path = Join-Path $opencvTargetRoot $relative
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $path) | Out-Null
    if ($relative -like '*OpenCVConfig.cmake') {
        Set-Content -LiteralPath $path -Value 'OpenCV_VERSION 9.99.0' -Encoding ASCII
    } else {
        Set-Content -LiteralPath $path -Value 'wrong-version placeholder; do not execute' -Encoding ASCII
    }
}
function Get-PinnedLargeArchive {
    throw 'MOCK_PINNED_ARCHIVE_REQUIRED'
}
$opencvArchiveRequested = $false
try {
    Install-OpenCV
} catch {
    if ($_.Exception.Message -eq 'MOCK_PINNED_ARCHIVE_REQUIRED') {
        $opencvArchiveRequested = $true
    } else {
        throw
    }
}
if ($opencvArchiveRequested) {
    Write-Host '[PASS] Install-OpenCV requested the pinned archive despite an existing tree'
} else {
    Write-Host '[RED] Install-OpenCV accepted a wrong-version path-only tree without pinned archive validation'
}

$bootstrapSource = Get-Content -LiteralPath $bootstrapPath -Raw
$opencvTreeImport = $bootstrapSource -match "Copy-LocalTree\s+'_deps\\opencv-4\.13\.0'"
$opencvPinnedArchiveRoute = $bootstrapSource -match (
    "Copy-LocalArchive\s+'opencv-4\.13\.0-windows\.exe'\s+" +
    "'[0-9a-fA-F]{64}'")
if ($opencvTreeImport -or -not $opencvPinnedArchiveRoute) {
    Write-Host '[RED] bootstrap_core OpenCV route still permits an unverified tree or lacks the pinned archive SHA'
    $bootstrapOpenCvRouteFailed = $true
} else {
    Write-Host '[PASS] bootstrap_core OpenCV route uses the existing pinned archive SHA'
    $bootstrapOpenCvRouteFailed = $false
}

if ($missingDigestAccepted -or $missingRevisionAccepted -or -not $markerHasDllDigest -or
    $tamperedOfflineAccepted -or $tamperedOnlineAccepted -or $bootstrapPdfiumImportFailed -or
    $tamperedOnlineOverwrote -or -not $opencvArchiveRequested -or $bootstrapOpenCvRouteFailed) {
    throw 'Dependency identity regression: an unverified input bypassed the existing validation authority'
}
Write-Host 'DEPENDENCY INPUTS: PASS (PDFium cache identity and OpenCV pinned archive routing)'

# Keep both production callers on the exercised dependency entry points.
$dependencySource = Get-Content -LiteralPath (Join-Path $repo 'tools/bootstrap_deps.ps1') -Raw
Assert-True ($dependencySource.Contains('if (-not $SkipPdfium) {')) 'PDFium caller must validate existing caches too'
Assert-True (-not $dependencySource.Contains('if (-not $SkipPdfium -and -not (Test-Path')) `
    'PDFium caller bypasses validation when a DLL exists'
$windowsWorkflow = Get-Content -LiteralPath (Join-Path $repo '.github/workflows/qiewer-windows-gate.yml') -Raw
Assert-True ($windowsWorkflow.Contains("hashFiles('tools/bootstrap_core_archives.ps1'")) 'Cache key omits the import authority'
Assert-True ($windowsWorkflow.IndexOf('-Mode Preflight') -lt $windowsWorkflow.IndexOf('- name: Configure Release')) `
    'Windows build must execute existing preflight before configure/compile'
Assert-True (-not $windowsWorkflow.Contains('Seed OpenCV 4.13.0 from verified persistent cache')) `
    'Windows workflow still imports an unverified OpenCV tree'
$restoreWorkflow = Get-Content -LiteralPath (Join-Path $repo '.github/workflows/restore-sdk-auto-optimize.yml') -Raw
Assert-True ($restoreWorkflow.Contains('-File tools/bootstrap_deps.ps1 -SkipPdfium -SkipAdvancedPreview')) `
    'Restore workflow must reuse the pinned preparation entry'
Assert-True (-not $restoreWorkflow.Contains('opencv_prebuilt')) 'Restore workflow still bypasses archive validation'
Write-Host 'DEPENDENCY CALLERS: PASS (entry-point and workflow wiring; remote workflow execution not simulated)'

# Exercise the console extraction boundary without launching the SFX or
# changing any dependency tree. A failing native exit must remain a failure.
& {
    $nativeProbe = Join-Path $fixture 'console-extractor.cmd'
    $probeArgs = Join-Path $fixture 'console-extractor-args.txt'
    function Get-Command {
        param([string]$Name, [string]$ErrorAction)
        Assert-True ($Name -eq '7z.exe') 'OpenCV must select the console extractor'
        return [pscustomobject]@{ Source = $nativeProbe }
    }
    Invoke-Expression $expandOpenCvText
    $probeLines = @('@echo off', ('echo %* > "' + $probeArgs + '"'))
    ($probeLines + 'exit /b 7') | Set-Content -LiteralPath $nativeProbe -Encoding ASCII
    $nativeFailureRejected = $false
    try { Expand-OpenCvArchive 'fixture.exe' 'fixture-output' } catch {
        $nativeFailureRejected = $_.Exception.Message -like '*7-Zip exit 7*'
    }
    Assert-True $nativeFailureRejected 'OpenCV console extraction swallowed native failure'
    $arguments = Get-Content -LiteralPath $probeArgs -Raw
    Assert-True ($arguments -match '^x fixture\.exe -ofixture-output -y -bd') `
        'OpenCV extraction must use console x/output/noninteractive flags'
    ($probeLines + 'exit /b 0') | Set-Content -LiteralPath $nativeProbe -Encoding ASCII
    Expand-OpenCvArchive 'fixture.exe' 'fixture-output'
    Assert-True ($LASTEXITCODE -eq 0) 'OpenCV successful console extraction did not complete'
}
Write-Host 'OPENCV CONSOLE EXTRACTION: PASS (native success/failure and noninteractive arguments)'
