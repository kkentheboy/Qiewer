param([switch]$Offline, [switch]$QuadWild)

$ErrorActionPreference = 'Stop'
$Root = Split-Path -Parent $PSScriptRoot
Set-Location $Root

$OpenExrVersion = '3.3.12'
$ImathVersion = '3.1.12'
$DeflateVersion = '1.18'
$UfbxRevision = 'fcc5d6ba444cfd3eb80677dba5e37e493941abe5' # ufbx v0.23.0 integration
$CgltfRevision = '85cd62382dfea638278962690cf515023f33ed00'
$MeshoptTag = 'v0.22'
$XatlasRevision = 'f700c7790aaa030e794b52ba7791a05c085faf0c'
$DepsRoot = Join-Path $Root '_deps'
$ArchiveRoot = Join-Path $DepsRoot 'archives'
$SourceRoot = Join-Path $DepsRoot 'src'
$BuildRoot = Join-Path $DepsRoot 'build'
$InstallRoot = Join-Path $DepsRoot 'openexr-install'
$Marker = Join-Path $InstallRoot ".qiewer-preview-openexr-$OpenExrVersion-imath-$ImathVersion-deflate-$DeflateVersion"

New-Item -ItemType Directory -Force -Path $ArchiveRoot, $SourceRoot, $BuildRoot | Out-Null

function Get-Dep([string]$Url, [string]$Dest) {
    if (Test-Path -LiteralPath $Dest) { return }
    if ($Offline) { throw "AdvancedPreview dependency is missing in offline mode: $Dest" }
    $dir = Split-Path -Parent $Dest
    if ($dir) { New-Item -ItemType Directory -Force -Path $dir | Out-Null }

    $lastError = $null
    for ($attempt = 1; $attempt -le 3; ++$attempt) {
        if (Test-Path -LiteralPath $Dest) { Remove-Item -LiteralPath $Dest -Force -ErrorAction SilentlyContinue }
        Write-Host "[INFO] Downloading $Dest (attempt $attempt/3)"
        try {
            Invoke-WebRequest -UseBasicParsing -Uri $Url -OutFile $Dest
            return
        } catch {
            $lastError = $_.Exception.Message
            if (Test-Path -LiteralPath $Dest) { Remove-Item -LiteralPath $Dest -Force -ErrorAction SilentlyContinue }
            if ($attempt -lt 3) {
                Start-Sleep -Seconds (2 * $attempt)
            }
        }
    }
    throw "Failed to download $Url after 3 attempts`n$lastError"
}

function Get-ArchiveProject([string]$Url, [string]$ArchiveName, [string]$Destination, [string]$ExpectedFile) {
    $expected = Join-Path $Destination $ExpectedFile
    if (Test-Path -LiteralPath $expected) { return }

    $archive = Join-Path $ArchiveRoot $ArchiveName
    try {
        Get-Dep $Url $archive
    } catch {
        if ($Offline) { throw }
        $githubArchive = [regex]::Match($Url, '^https://github\.com/(?<repo>[^/]+/[^/]+)/archive/refs/tags/(?<tag>[^/]+)\.zip$')
        if (-not $githubArchive.Success) { throw }

        $repo = $githubArchive.Groups['repo'].Value
        $tag = $githubArchive.Groups['tag'].Value
        Write-Host "[WARN] GitHub archive download failed after bounded retries; cloning the same tag from github.com instead: $repo@$tag"
        New-Item -ItemType Directory -Force -Path (Split-Path -Parent $Destination) | Out-Null

        $cloneSucceeded = $false
        for ($attempt = 1; $attempt -le 3; ++$attempt) {
            if (Test-Path -LiteralPath $Destination) { Remove-Item -LiteralPath $Destination -Recurse -Force -ErrorAction SilentlyContinue }
            Write-Host "[INFO] Fallback clone $repo@$tag (attempt $attempt/3)"
            & git clone --quiet --depth 1 --branch $tag --single-branch "https://github.com/$repo.git" $Destination
            $cloneExit = $LASTEXITCODE
            if ($cloneExit -eq 0) {
                $cloneSucceeded = $true
                break
            }
            if (Test-Path -LiteralPath $Destination) { Remove-Item -LiteralPath $Destination -Recurse -Force -ErrorAction SilentlyContinue }
            if ($attempt -lt 3) {
                Start-Sleep -Seconds (2 * $attempt)
            }
        }
        if (-not $cloneSucceeded) {
            throw "Fallback clone failed for $repo@$tag after 3 attempts (last exit code $cloneExit)"
        }

        $resolvedTag = (& git -C $Destination describe --tags --exact-match 2>$null).Trim()
        if ($LASTEXITCODE -ne 0 -or $resolvedTag -ne $tag) {
            if (Test-Path -LiteralPath $Destination) { Remove-Item -LiteralPath $Destination -Recurse -Force -ErrorAction SilentlyContinue }
            throw "Fallback clone did not resolve the requested tag $repo@$tag"
        }
        $gitDir = Join-Path $Destination '.git'
        if (Test-Path -LiteralPath $gitDir) { Remove-Item -LiteralPath $gitDir -Recurse -Force }
        if (!(Test-Path -LiteralPath $expected)) { throw "Fallback clone $repo@$tag did not contain $ExpectedFile" }
        return
    }

    Write-Host "[INFO] Extracting $ArchiveName"
    $temp = "$Destination.extracting"
    if (Test-Path -LiteralPath $temp) { Remove-Item -LiteralPath $temp -Recurse -Force }
    if (Test-Path -LiteralPath $Destination) { Remove-Item -LiteralPath $Destination -Recurse -Force }
    New-Item -ItemType Directory -Force -Path $temp | Out-Null
    Expand-Archive -LiteralPath $archive -DestinationPath $temp -Force
    $roots = @(Get-ChildItem -LiteralPath $temp -Directory)
    if ($roots.Count -ne 1) { throw "Unexpected archive layout in $ArchiveName" }
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $Destination) | Out-Null
    Move-Item -LiteralPath $roots[0].FullName -Destination $Destination
    Remove-Item -LiteralPath $temp -Recurse -Force
    if (!(Test-Path -LiteralPath $expected)) { throw "Archive $ArchiveName did not contain $ExpectedFile" }
}

function Invoke-CMake {
    param(
        [Parameter(Mandatory = $true)]
        [string[]]$CMakeArgs
    )

    if ($CMakeArgs.Count -eq 0) {
        throw 'Invoke-CMake was called without arguments.'
    }

    Write-Host ("[CMD] `"{0}`" {1}" -f $script:CMakeExe, ($CMakeArgs -join ' '))
    & $script:CMakeExe @CMakeArgs
    $exitCode = $LASTEXITCODE
    if ($exitCode -ne 0) {
        throw "cmake failed with exit code $exitCode`n$($CMakeArgs -join ' ')"
    }
}


# Lightweight source loaders. No Assimp.
Get-Dep "https://raw.githubusercontent.com/ufbx/ufbx/$UfbxRevision/ufbx.h" 'third_party/ufbx/ufbx.h'
Get-Dep "https://raw.githubusercontent.com/ufbx/ufbx/$UfbxRevision/ufbx.c" 'third_party/ufbx/ufbx.c'
Get-Dep "https://raw.githubusercontent.com/ufbx/ufbx/$UfbxRevision/LICENSE" 'licenses/ufbx-LICENSE.txt'
Get-Dep "https://raw.githubusercontent.com/jkuhlmann/cgltf/$CgltfRevision/cgltf.h" 'third_party/cgltf/cgltf.h'
Get-Dep "https://raw.githubusercontent.com/jkuhlmann/cgltf/$CgltfRevision/LICENSE" 'licenses/cgltf-LICENSE.txt'
foreach ($mfile in @('meshoptimizer.h', 'simplifier.cpp', 'allocator.cpp', 'indexgenerator.cpp', 'vcacheoptimizer.cpp', 'vfetchoptimizer.cpp')) {
    Get-Dep "https://raw.githubusercontent.com/zeux/meshoptimizer/$MeshoptTag/src/$mfile" "third_party/meshoptimizer/$mfile"
}
Get-Dep "https://raw.githubusercontent.com/zeux/meshoptimizer/$MeshoptTag/LICENSE.md" 'licenses/meshoptimizer-LICENSE.txt'
Get-Dep "https://raw.githubusercontent.com/jpcy/xatlas/$XatlasRevision/source/xatlas/xatlas.h" 'third_party/xatlas/xatlas.h'
Get-Dep "https://raw.githubusercontent.com/jpcy/xatlas/$XatlasRevision/source/xatlas/xatlas.cpp" 'third_party/xatlas/xatlas.cpp'
Get-Dep "https://raw.githubusercontent.com/jpcy/xatlas/$XatlasRevision/LICENSE" 'licenses/xatlas-LICENSE.txt'

$OpenExrSource = Join-Path $SourceRoot "openexr-$OpenExrVersion"
$ImathSource = Join-Path $SourceRoot "Imath-$ImathVersion"
$DeflateSource = Join-Path $SourceRoot "libdeflate-$DeflateVersion"

Get-ArchiveProject "https://github.com/AcademySoftwareFoundation/openexr/archive/refs/tags/v$OpenExrVersion.zip" "openexr-v$OpenExrVersion.zip" $OpenExrSource 'CMakeLists.txt'
Get-ArchiveProject "https://github.com/AcademySoftwareFoundation/Imath/archive/refs/tags/v$ImathVersion.zip" "Imath-v$ImathVersion.zip" $ImathSource 'CMakeLists.txt'
Get-ArchiveProject "https://github.com/ebiggers/libdeflate/archive/refs/tags/v$DeflateVersion.zip" "libdeflate-v$DeflateVersion.zip" $DeflateSource 'CMakeLists.txt'

New-Item -ItemType Directory -Force -Path 'licenses' | Out-Null
$licenseCopies = @(
    @{ Source = (Join-Path $OpenExrSource 'LICENSE.md'); Dest = 'licenses/OpenEXR-LICENSE.txt' },
    @{ Source = (Join-Path $ImathSource 'LICENSE.md'); Dest = 'licenses/Imath-LICENSE.txt' },
    @{ Source = (Join-Path $DeflateSource 'COPYING'); Dest = 'licenses/libdeflate-LICENSE.txt' }
)
foreach ($item in $licenseCopies) {
    if ((Test-Path -LiteralPath $item.Source) -and !(Test-Path -LiteralPath $item.Dest)) {
        Copy-Item -LiteralPath $item.Source -Destination $item.Dest
    }
}

$script:CMakeExe = $env:CMAKE_EXE
if ([string]::IsNullOrWhiteSpace($script:CMakeExe) -or !(Test-Path -LiteralPath $script:CMakeExe)) {
    $cmd = Get-Command cmake.exe -ErrorAction SilentlyContinue
    if ($cmd) { $script:CMakeExe = $cmd.Source }
}
if ([string]::IsNullOrWhiteSpace($script:CMakeExe) -or !(Test-Path -LiteralPath $script:CMakeExe)) {
    throw 'cmake.exe was not found for OpenEXR dependency build.'
}

$OpenExrConfig = Join-Path $InstallRoot 'lib/cmake/OpenEXR/OpenEXRConfig.cmake'
$ImathConfig = Join-Path $InstallRoot 'lib/cmake/Imath/ImathConfig.cmake'
if (!(Test-Path -LiteralPath $Marker) -or !(Test-Path -LiteralPath $OpenExrConfig) -or !(Test-Path -LiteralPath $ImathConfig)) {
    Write-Host '[INFO] Building cached OpenEXR stack once (static /MT, no tools/tests)...'
    if (Test-Path -LiteralPath $InstallRoot) { Remove-Item -LiteralPath $InstallRoot -Recurse -Force }
    foreach ($d in @('libdeflate', 'imath', 'openexr')) {
        $bd = Join-Path $BuildRoot $d
        if (Test-Path -LiteralPath $bd) { Remove-Item -LiteralPath $bd -Recurse -Force }
    }
    New-Item -ItemType Directory -Force -Path $InstallRoot | Out-Null

    $common = @(
        '-G', 'NMake Makefiles',
        '-DCMAKE_BUILD_TYPE=Release',
        "-DCMAKE_INSTALL_PREFIX=$InstallRoot",
        '-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded',
        '-DCMAKE_POLICY_DEFAULT_CMP0091=NEW'
    )

    $DeflateBuild = Join-Path $BuildRoot 'libdeflate'
    $DeflateConfigureArgs = @('-S', $DeflateSource, '-B', $DeflateBuild) + $common + @(
        '-DLIBDEFLATE_BUILD_STATIC_LIB=ON',
        '-DLIBDEFLATE_BUILD_SHARED_LIB=OFF',
        '-DLIBDEFLATE_BUILD_GZIP=OFF',
        '-DLIBDEFLATE_BUILD_TESTS=OFF',
        '-DLIBDEFLATE_GZIP_SUPPORT=OFF'
    )
    $DeflateBuildArgs = @('--build', $DeflateBuild, '--target', 'install')
    Invoke-CMake -CMakeArgs $DeflateConfigureArgs
    Invoke-CMake -CMakeArgs $DeflateBuildArgs

    $ImathBuild = Join-Path $BuildRoot 'imath'
    $ImathConfigureArgs = @('-S', $ImathSource, '-B', $ImathBuild) + $common + @(
        '-DBUILD_SHARED_LIBS=OFF',
        '-DBUILD_TESTING=OFF',
        '-DIMATH_INSTALL=ON',
        '-DIMATH_INSTALL_PKG_CONFIG=OFF',
        '-DPYTHON=OFF'
    )
    $ImathBuildArgs = @('--build', $ImathBuild, '--target', 'install')
    Invoke-CMake -CMakeArgs $ImathConfigureArgs
    Invoke-CMake -CMakeArgs $ImathBuildArgs

    $OpenExrBuild = Join-Path $BuildRoot 'openexr'
    $OpenExrConfigureArgs = @('-S', $OpenExrSource, '-B', $OpenExrBuild) + $common + @(
        "-DCMAKE_PREFIX_PATH=$InstallRoot",
        '-DBUILD_SHARED_LIBS=OFF',
        '-DBUILD_TESTING=OFF',
        '-DOPENEXR_INSTALL=ON',
        '-DOPENEXR_INSTALL_PKG_CONFIG=OFF',
        '-DOPENEXR_BUILD_TOOLS=OFF',
        '-DOPENEXR_INSTALL_TOOLS=OFF',
        '-DOPENEXR_BUILD_EXAMPLES=OFF',
        '-DOPENEXR_BUILD_PYTHON=OFF',
        '-DOPENEXR_ENABLE_THREADING=OFF',
        '-DOPENEXR_FORCE_INTERNAL_IMATH=OFF',
        '-DOPENEXR_FORCE_INTERNAL_DEFLATE=OFF'
    )
    $OpenExrBuildArgs = @('--build', $OpenExrBuild, '--target', 'install')
    Invoke-CMake -CMakeArgs $OpenExrConfigureArgs
    Invoke-CMake -CMakeArgs $OpenExrBuildArgs

    if (!(Test-Path -LiteralPath $OpenExrConfig) -or !(Test-Path -LiteralPath $ImathConfig)) {
        throw 'OpenEXR dependency install completed without expected CMake package files.'
    }
    Set-Content -LiteralPath $Marker -Value 'Qiewer PreviewCore cached OpenEXR dependency stack' -Encoding ASCII
    Write-Host '[OK] Cached OpenEXR stack built successfully.'
} else {
    Write-Host '[OK] Cached OpenEXR stack already exists; skipping dependency rebuild.'
}

$required = @(
    'third_party/ufbx/ufbx.h',
    'third_party/ufbx/ufbx.c',
    'third_party/cgltf/cgltf.h',
    'third_party/meshoptimizer/meshoptimizer.h',
    'third_party/meshoptimizer/simplifier.cpp',
    'third_party/xatlas/xatlas.h',
    'third_party/xatlas/xatlas.cpp',
    $OpenExrConfig,
    $ImathConfig
)
foreach ($file in $required) {
    if (!(Test-Path -LiteralPath $file)) { throw "Missing dependency after preparation: $file" }
}
Write-Host '[OK] Qiewer PreviewCore dependencies are ready.'
if ($QuadWild) {
    & (Join-Path $PSScriptRoot 'prepare_quadwild_deps.ps1') -Offline:$Offline
}
