param(
    [string]$CacheRoot = $env:QIEWER_DEP_CACHE_ROOT
)

$ErrorActionPreference = "Stop"
$ProjectRoot = [IO.Path]::GetFullPath((Split-Path -Parent $PSScriptRoot))
$DepsRoot = Join-Path $ProjectRoot "_deps"
New-Item -ItemType Directory -Force -Path $DepsRoot | Out-Null

function Get-Sha256Lower([string]$Path) {
    $sha = [System.Security.Cryptography.SHA256]::Create()
    try {
        $stream = [System.IO.File]::OpenRead($Path)
        try { $bytes = $sha.ComputeHash($stream) }
        finally { $stream.Dispose() }
    }
    finally { $sha.Dispose() }
    return ([System.BitConverter]::ToString($bytes)).Replace("-", "").ToLowerInvariant()
}

function Test-RequiredPaths([string]$Root, [string[]]$Required) {
    if (-not (Test-Path -LiteralPath $Root)) { return $false }
    foreach ($relative in $Required) {
        if (-not (Test-Path -LiteralPath (Join-Path $Root $relative))) { return $false }
    }
    return $true
}

function Add-SourceRoot([System.Collections.Generic.List[string]]$Roots, [string]$Path) {
    if ([string]::IsNullOrWhiteSpace($Path)) { return }
    try { $resolved = [IO.Path]::GetFullPath($Path) } catch { return }
    if ($resolved.TrimEnd('\') -ieq $ProjectRoot.TrimEnd('\')) { return }
    if (-not (Test-Path -LiteralPath $resolved)) { return }
    foreach ($existing in $Roots) {
        if ($existing.TrimEnd('\') -ieq $resolved.TrimEnd('\')) { return }
    }
    $Roots.Add($resolved)
}

function Get-LocalQiewerSourceRoots {
    $roots = New-Object 'System.Collections.Generic.List[string]'

    if (-not [string]::IsNullOrWhiteSpace($CacheRoot)) {
        $explicit = [IO.Path]::GetFullPath($CacheRoot)
        if ((Split-Path -Leaf $explicit) -ieq '_deps') {
            Add-SourceRoot $roots (Split-Path -Parent $explicit)
        } else {
            Add-SourceRoot $roots $explicit
        }
    }

    # The validation package normally lives under <Qiewer>\test_artifacts\<task>\source.
    # Walk only its ancestors and sibling source packages; never scan the whole drive.
    $cursor = [IO.DirectoryInfo]$ProjectRoot
    $visitedArtifacts = @{}
    while ($cursor) {
        Add-SourceRoot $roots $cursor.FullName
        $artifacts = Join-Path $cursor.FullName 'test_artifacts'
        if ((Test-Path -LiteralPath $artifacts) -and -not $visitedArtifacts.ContainsKey($artifacts.ToLowerInvariant())) {
            $visitedArtifacts[$artifacts.ToLowerInvariant()] = $true
            foreach ($taskDir in @(Get-ChildItem -LiteralPath $artifacts -Directory -ErrorAction SilentlyContinue)) {
                Add-SourceRoot $roots (Join-Path $taskDir.FullName 'source')
            }
        }
        if ($cursor.Name -ieq 'test_artifacts') {
            $artifacts = $cursor.FullName
            if (-not $visitedArtifacts.ContainsKey($artifacts.ToLowerInvariant())) {
                $visitedArtifacts[$artifacts.ToLowerInvariant()] = $true
                foreach ($taskDir in @(Get-ChildItem -LiteralPath $artifacts -Directory -ErrorAction SilentlyContinue)) {
                    Add-SourceRoot $roots (Join-Path $taskDir.FullName 'source')
                }
            }
        }
        $cursor = $cursor.Parent
    }
    return @($roots)
}

$SourceRoots = @(Get-LocalQiewerSourceRoots)
Write-Host "[INFO] Offline dependency cache roots: $($SourceRoots.Count)"
foreach ($root in $SourceRoots) { Write-Host "[INFO]   $root" }

function Copy-LocalTree(
    [string]$RelativePath,
    [string[]]$Required,
    [scriptblock]$Validator = $null) {
    $destination = Join-Path $ProjectRoot $RelativePath
    if (Test-RequiredPaths $destination $Required) {
        if (-not $Validator -or [bool](& $Validator $destination)) { return $true }
        Write-Warning "Rejecting invalid local dependency tree: $destination"
    }

    foreach ($root in $SourceRoots) {
        $candidate = Join-Path $root $RelativePath
        if (-not (Test-RequiredPaths $candidate $Required)) { continue }
        if ($Validator -and -not [bool](& $Validator $candidate)) {
            Write-Warning "Skipping invalid local dependency source: $candidate"
            continue
        }
        Write-Host "[INFO] Reusing local pinned dependency tree: $candidate"
        $parent = Split-Path -Parent $destination
        if ($parent) { New-Item -ItemType Directory -Force -Path $parent | Out-Null }
        if (Test-Path -LiteralPath $destination) { Remove-Item -LiteralPath $destination -Recurse -Force }
        Copy-Item -LiteralPath $candidate -Destination $destination -Recurse -Force
        if (-not (Test-RequiredPaths $destination $Required)) {
            throw "Local dependency copy was incomplete: $RelativePath"
        }
        if ($Validator -and -not [bool](& $Validator $destination)) {
            throw "Local dependency identity validation failed after copy: $RelativePath"
        }
        return $true
    }
    return $false
}

function Test-PdfiumTree([string]$Root) {
    $required = @('bin\pdfium.dll', 'REVISION.txt')
    if (-not (Test-RequiredPaths $Root $required)) { return $false }
    try {
        $marker = Get-Content -LiteralPath (Join-Path $Root 'REVISION.txt') -Raw -ErrorAction Stop
        if ($marker -notmatch '(?im)^tag=chromium/8009\r?$') { return $false }
        if ($marker -notmatch '(?im)^digest=sha256:[0-9a-f]{64}\r?$') { return $false }
        $stored = [regex]::Match($marker, '(?im)^dll_sha256=([0-9a-f]{64})\r?$')
        if (-not $stored.Success) { return $false }
        $dll = Join-Path $Root 'bin\pdfium.dll'
        return ((Get-Sha256Lower $dll) -eq $stored.Groups[1].Value.ToLowerInvariant())
    } catch {
        return $false
    }
}

function Copy-LocalArchive(
    [string]$FileName,
    [string]$Sha256 = "") {
    $destination = Join-Path $DepsRoot $FileName
    if (Test-Path -LiteralPath $destination) {
        if (-not $Sha256 -or (Get-Sha256Lower $destination) -eq $Sha256.ToLowerInvariant()) { return $true }
        Write-Warning "Discarding invalid local archive: $destination"
        Remove-Item -LiteralPath $destination -Force
    }

    foreach ($root in $SourceRoots) {
        $candidate = Join-Path (Join-Path $root '_deps') $FileName
        if (-not (Test-Path -LiteralPath $candidate)) { continue }
        if ($Sha256) {
            $actual = Get-Sha256Lower $candidate
            if ($actual -ne $Sha256.ToLowerInvariant()) { continue }
        }
        Write-Host "[INFO] Reusing local pinned archive: $candidate"
        Copy-Item -LiteralPath $candidate -Destination $destination -Force
        return $true
    }
    return $false
}

# Prefer already-installed exact dependency trees from prior validated Qiewer builds.
$tinyReady = Copy-LocalTree '_deps\tinyexr-v1.0.13' @(
    'tinyexr-1.0.13\tinyexr.h', 'tinyexr-1.0.13\deps\miniz\miniz.c', 'tinyexr-1.0.13\deps\miniz\miniz.h')
$rawReady = Copy-LocalTree '_deps\libraw-0.22.2-win64' @('LibRaw-0.22.2\bin\libraw.dll')
$jpegInstalled = Copy-LocalTree '_deps\libjpeg-turbo-install' @('include\jpeglib.h', 'lib\jpeg-static.lib')
$nasmInstalled = Copy-LocalTree '_deps\nasm' @('src\fasticc_nasm_external\nasm.exe')
$zstdReady = Copy-LocalTree '_deps\zstd-1.5.7-win64' @('include\zstd.h', 'lib\libzstd_static.lib', 'libzstd.dll')
$opencvReady = $false
$pdfiumValidator = { param([string]$Root) Test-PdfiumTree $Root }
$pdfiumReady = Copy-LocalTree '_deps\pdfium' @('bin\pdfium.dll', 'REVISION.txt') $pdfiumValidator
$previewReady = Copy-LocalTree 'external\QiewerAdvancedPreview\_deps\openexr-install' @(
    'lib\cmake\OpenEXR\OpenEXRConfig.cmake', 'lib\cmake\Imath\ImathConfig.cmake',
    '.qiewer-preview-openexr-3.3.12-imath-3.1.12-deflate-1.18')

# If an installed tree was not available, a byte-verified local archive is acceptable.
if (-not $tinyReady) {
    $tinyReady = Copy-LocalArchive 'tinyexr-v1.0.13.zip' 'a11ef9f9a06cd9ff1b85fa4b23a5b8907bb103b63c9bfc6ffbed714f414dc64f'
}
if (-not $rawReady) {
    $rawReady = Copy-LocalArchive 'LibRaw-0.22.2-Win64.zip' 'ac64fa12bb00a7581332d4c6ab918c0533fb3f119d6b668d47a6875410dca948'
}
$jpegReady = $jpegInstalled
$nasmReady = $nasmInstalled
if (-not $jpegInstalled) {
    $jpegArchiveReady = Copy-LocalArchive 'libjpeg-turbo-3.2.0.tar.gz' '6f30092cef9fb839779646608f4ee14ae3cbac989c47fa05e841b0841f09878e'
    $nasmArchiveReady = $false
    if (-not $nasmInstalled) { $nasmArchiveReady = Copy-LocalArchive 'nasm-3.02-win64.zip' }
    $nasmReady = $nasmInstalled -or $nasmArchiveReady
    $jpegReady = $jpegArchiveReady -and $nasmReady
}
if (-not $zstdReady) {
    $zstdReady = Copy-LocalArchive 'zstd-v1.5.7-win64.zip' 'acb4e8111511749dc7a3ebedca9b04190e37a17afeb73f55d4425dbf0b90fad9'
}
if (-not $opencvReady) {
    $opencvReady = Copy-LocalArchive 'opencv-4.13.0-windows.exe' 'f0e98c302464d6860777a7015065e11b9b271b5394e6ba92663f0cf1fc303f2c'
}

if ($pdfiumReady) {
    $pdfiumReady = Test-PdfiumTree (Join-Path $DepsRoot 'pdfium')
}

$missing = New-Object 'System.Collections.Generic.List[string]'
if (-not $tinyReady) { $missing.Add('tinyexr v1.0.13') }
if (-not $rawReady) { $missing.Add('LibRaw 0.22.2 Win64') }
if (-not $jpegReady) { $missing.Add('libjpeg-turbo 3.2.0') }
if (-not $jpegReady -and -not $nasmReady) { $missing.Add('NASM 3.02 Win64') }
if (-not $zstdReady) { $missing.Add('zstd 1.5.7 Win64') }
if (-not $opencvReady) { $missing.Add('OpenCV 4.13.0 Windows') }
if (-not $pdfiumReady) { $missing.Add('PDFium chromium/8009 runtime') }
if (-not $previewReady) { $missing.Add('AdvancedPreview OpenEXR 3.3.12 / Imath 3.1.12 / libdeflate 1.18 cache') }

if ($missing.Count -gt 0) {
    throw ("Formal Release is offline and exact local dependency assets are missing: " + ($missing -join '; ') +
        ". Set QIEWER_DEP_CACHE_ROOT to a prior Qiewer source root containing validated _deps, or restore the existing test_artifacts cache. No network download was attempted.")
}

Write-Host "[OK] Core/preview pinned dependencies are locally primed without network access."
