param(
    [string]$AuthoritySha = "f890af16dae6cee008c23e730e57a4d709ec0b2b",
    [string]$OutputDir = "",
    [string]$RestoreSource = ""
)
$ErrorActionPreference = "Stop"
$Root = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
if (-not $OutputDir) { $OutputDir = Join-Path $Root "_deps\restore-sdk-runtime" }
$OutputDir = [System.IO.Path]::GetFullPath($OutputDir)

function Get-Sha256Lower([string]$Path) {
    $sha = [System.Security.Cryptography.SHA256]::Create()
    try {
        $stream = [System.IO.File]::OpenRead($Path)
        try {
            $bytes = $sha.ComputeHash($stream)
        }
        finally {
            $stream.Dispose()
        }
    }
    finally {
        $sha.Dispose()
    }
    return ([System.BitConverter]::ToString($bytes)).Replace("-", "").ToLowerInvariant()
}

function Get-HeaderVersion([string]$HeaderPath, [string]$Prefix) {
    if (-not (Test-Path -LiteralPath $HeaderPath)) { return $null }
    $text = Get-Content -LiteralPath $HeaderPath -Raw -ErrorAction Stop
    $major = [regex]::Match($text, "#define\s+${Prefix}_VERSION_MAJOR\s+(\d+)")
    $minor = [regex]::Match($text, "#define\s+${Prefix}_VERSION_MINOR\s+(\d+)")
    $patch = [regex]::Match($text, "#define\s+${Prefix}_VERSION_PATCH\s+(\d+)")
    if (-not $major.Success -or -not $minor.Success -or -not $patch.Success) { return $null }
    return ("{0}.{1}.{2}" -f $major.Groups[1].Value, $minor.Groups[1].Value, $patch.Groups[1].Value)
}

function Resolve-ExactHeaderOnlySource(
    [string]$Name,
    [string]$ExpectedVersion,
    [string]$VersionHeaderRelative,
    [string]$VersionPrefix,
    [string[]]$Candidates
) {
    foreach ($candidate in @($Candidates | Where-Object { $_ } | Select-Object -Unique)) {
        $candidatePath = [System.IO.Path]::GetFullPath($candidate)
        $header = Join-Path $candidatePath $VersionHeaderRelative
        $actualVersion = Get-HeaderVersion $header $VersionPrefix
        if ($actualVersion -ne $ExpectedVersion) { continue }

        if (Test-Path -LiteralPath (Join-Path $candidatePath "CMakeLists.txt")) {
            Write-Host "[INFO] Using local $Name $ExpectedVersion source: $candidatePath"
            return $candidatePath
        }

        # xtl/xtensor are header-only. An exact installed include tree is sufficient
        # for the product compile even when its package manager omitted source CMake
        # files. Materialize a tiny interface-only wrapper in the validation temp root.
        if (-not $script:DependencyWrapperRoot) { continue }
        $lower = $Name.ToLowerInvariant()
        $wrapper = Join-Path $script:DependencyWrapperRoot ("{0}-{1}" -f $lower, $ExpectedVersion)
        $sourceInclude = Join-Path $candidatePath "include\$lower"
        if (-not (Test-Path -LiteralPath $sourceInclude)) { continue }
        Remove-Item -Recurse -Force $wrapper -ErrorAction SilentlyContinue
        New-Item -ItemType Directory -Force -Path (Join-Path $wrapper "include") | Out-Null
        Copy-Item -Recurse -Force $sourceInclude (Join-Path $wrapper "include\$lower")
        if ($lower -eq "xtl") {
            $cmakeText = @"
cmake_minimum_required(VERSION 3.20)
project(xtl LANGUAGES CXX)
add_library(xtl INTERFACE)
add_library(xtl::xtl ALIAS xtl)
target_include_directories(xtl INTERFACE "`${CMAKE_CURRENT_SOURCE_DIR}/include")
"@
        }
        else {
            $cmakeText = @"
cmake_minimum_required(VERSION 3.20)
project(xtensor LANGUAGES CXX)
if(NOT TARGET xtl)
  message(FATAL_ERROR "exact local xtl target must be prepared before xtensor")
endif()
add_library(xtensor INTERFACE)
add_library(xtensor::xtensor ALIAS xtensor)
target_include_directories(xtensor INTERFACE "`${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(xtensor INTERFACE xtl)
"@
        }
        Set-Content -LiteralPath (Join-Path $wrapper "CMakeLists.txt") -Value $cmakeText -Encoding ascii
        Write-Host "[INFO] Using exact installed $Name $ExpectedVersion headers via local wrapper: $candidatePath"
        return $wrapper
    }
    throw "Exact local $Name $ExpectedVersion source/headers were not found. Set the corresponding QIEWER_${Name}_SOURCE environment variable or keep a verified local package/cache. Formal Restore staging does not use network FetchContent."
}

$candidates = @()
if ($RestoreSource) { $candidates += $RestoreSource }
if ($env:QIEWER_RESTORECOLOR_SOURCE) { $candidates += $env:QIEWER_RESTORECOLOR_SOURCE }
$candidates += @(
    "C:\actions-runner-restorecolor\_work\restorecolor\restorecolor",
    "C:\actions-runner\_work\restorecolor\restorecolor",
    (Join-Path $env:USERPROFILE "Desktop\restorecolor"),
    (Join-Path $env:USERPROFILE "Desktop\RestoreCpp")
)

$sourceRepo = $null
foreach ($candidate in $candidates | Select-Object -Unique) {
    if (-not $candidate -or -not (Test-Path (Join-Path $candidate ".git"))) { continue }
    & git -C $candidate cat-file -e "$AuthoritySha^{commit}" 2>$null
    if ($LASTEXITCODE -eq 0) {
        $sourceRepo = (Resolve-Path $candidate).Path
        break
    }
}
if (-not $sourceRepo) {
    throw "Verified restorecolor source containing authority $AuthoritySha was not found. Set QIEWER_RESTORECOLOR_SOURCE to a local checkout containing that commit."
}

# Restore staging is part of Qiewer's pinned dependency chain. Never let an
# inherited machine/user OpenCV_DIR redirect this exact-authority build away
# from the OpenCV 4.13.0 package that Qiewer just bootstrapped and verified.
$env:OpenCV_DIR = Join-Path $Root "_deps\opencv-4.13.0\opencv\build\x64\vc16\lib"
if (-not (Test-Path (Join-Path $env:OpenCV_DIR "OpenCVConfig.cmake"))) {
    throw "Qiewer's prepared OpenCV 4.13.0 package is unavailable"
}

$tempRoot = if ($env:RUNNER_TEMP) { $env:RUNNER_TEMP } else { Join-Path $Root "out\tmp" }
$authoritySource = Join-Path $tempRoot "qiewer-restore-authority"
$authorityBuild = Join-Path $tempRoot "qiewer-restore-authority-build"
$script:DependencyWrapperRoot = Join-Path $tempRoot "qiewer-restore-header-deps"
Write-Host "[INFO] Selected restore source: $sourceRepo"
Write-Host "[INFO] Authority temp root: $tempRoot"
Write-Host "[INFO] Authority snapshot destination: $authoritySource"
New-Item -ItemType Directory -Force -Path $tempRoot | Out-Null
$writeProbe = Join-Path $tempRoot ("qiewer-staging-write-test-{0}.tmp" -f $PID)
try {
    Set-Content -LiteralPath $writeProbe -Value "qiewer-staging-write-test" -Encoding ascii
    $writeProbeValue = (Get-Content -LiteralPath $writeProbe -Raw).TrimEnd("`r", "`n")
    if ($writeProbeValue -ne "qiewer-staging-write-test") {
        throw "Staging temp write probe readback mismatch: $writeProbe"
    }
}
finally {
    Remove-Item -LiteralPath $writeProbe -Force -ErrorAction SilentlyContinue
}
Remove-Item -Recurse -Force $authoritySource,$authorityBuild,$script:DependencyWrapperRoot -ErrorAction SilentlyContinue

# Materialize the exact pinned commit without `git clone`. Git for Windows clone can
# route through sh.exe even for a local source repository; on locked-down Windows
# hosts that can fail before Git itself runs (signal-pipe Win32 error 5). `git archive`
# reads the already-verified local object database directly and emits only tracked
# bytes from the pinned commit, so it is both narrower and more robust.
$authorityArchive = Join-Path $tempRoot ("qiewer-restore-authority-{0}.zip" -f $PID)
Remove-Item -Force $authorityArchive -ErrorAction SilentlyContinue
try {
    & git -C $sourceRepo archive --format=zip --output=$authorityArchive $AuthoritySha
    $archiveExit = $LASTEXITCODE
    if ($archiveExit -ne 0 -or -not (Test-Path $authorityArchive)) {
        throw "Failed to archive verified restorecolor authority; source='$sourceRepo'; authority=$AuthoritySha; exit=$archiveExit"
    }
    New-Item -ItemType Directory -Force -Path $authoritySource | Out-Null
    Expand-Archive -LiteralPath $authorityArchive -DestinationPath $authoritySource -Force
}
finally {
    Remove-Item -Force $authorityArchive -ErrorAction SilentlyContinue
}

$actualSha = ([string](& git -C $sourceRepo rev-parse "$AuthoritySha^{commit}")).Trim()
if ($LASTEXITCODE -ne 0 -or $actualSha -ne $AuthoritySha) {
    throw "restorecolor authority mismatch: expected $AuthoritySha, got $actualSha"
}

# The pinned Restore authority already exposes RESTORE_XTL_LOCAL_ROOT and
# RESTORE_XTENSOR_LOCAL_ROOT. Formal Qiewer Release staging must use exact local
# header-only dependency sources instead of falling back to FetchContent. This
# keeps TLS / credential state outside the product build's correctness boundary.
$xtlCandidates = @()
if ($env:QIEWER_XTL_SOURCE) { $xtlCandidates += $env:QIEWER_XTL_SOURCE }
$xtensorCandidates = @()
if ($env:QIEWER_XTENSOR_SOURCE) { $xtensorCandidates += $env:QIEWER_XTENSOR_SOURCE }
foreach ($base in @($sourceRepo, $Root) + $candidates) {
    if (-not $base -or -not (Test-Path -LiteralPath $base)) { continue }
    $xtlCandidates += @(
        (Join-Path $base "build\_deps\xtl-src"),
        (Join-Path $base "_deps\xtl-src"),
        (Join-Path $base "out\build\_deps\xtl-src")
    )
    $xtensorCandidates += @(
        (Join-Path $base "build\_deps\xtensor-src"),
        (Join-Path $base "_deps\xtensor-src"),
        (Join-Path $base "out\build\_deps\xtensor-src")
    )
    foreach ($buildDir in @(Get-ChildItem -LiteralPath $base -Directory -Filter "build*" -ErrorAction SilentlyContinue)) {
        $xtlCandidates += (Join-Path $buildDir.FullName "_deps\xtl-src")
        $xtensorCandidates += (Join-Path $buildDir.FullName "_deps\xtensor-src")
    }
}
$packagePrefixes = @()
if ($env:CONDA_PREFIX) { $packagePrefixes += (Join-Path $env:CONDA_PREFIX "Library") }
if ($env:VCPKG_ROOT) { $packagePrefixes += (Join-Path $env:VCPKG_ROOT "installed\x64-windows") }
$packagePrefixes += @(
    (Join-Path $env:USERPROFILE "miniconda3\Library"),
    (Join-Path $env:USERPROFILE "anaconda3\Library")
)
$xtlCandidates += $packagePrefixes
$xtensorCandidates += $packagePrefixes

$xtlSource = Resolve-ExactHeaderOnlySource `
    "XTL" "0.8.0" "include\xtl\xtl_config.hpp" "XTL" $xtlCandidates
$xtensorSource = Resolve-ExactHeaderOnlySource `
    "XTENSOR" "0.26.0" "include\xtensor\core\xtensor_config.hpp" "XTENSOR" $xtensorCandidates

$cmake = (Get-Command cmake -ErrorAction Stop).Source
& $cmake -S $authoritySource -B $authorityBuild -G "Visual Studio 17 2022" -A x64 `
    "-DOpenCV_DIR=$env:OpenCV_DIR" `
    "-DRESTORE_XTL_LOCAL_ROOT=$xtlSource" `
    "-DRESTORE_XTENSOR_LOCAL_ROOT=$xtensorSource" `
    -DFETCHCONTENT_FULLY_DISCONNECTED=ON -DBUILD_TESTING=OFF
if ($LASTEXITCODE -ne 0) { throw "Restore authority configure failed" }
& $cmake --build $authorityBuild --config Release --target restore_sdk_shared --parallel
if ($LASTEXITCODE -ne 0) { throw "Restore authority restore_sdk_shared build failed" }

$dll = Get-ChildItem -Path $authorityBuild -Recurse -File -Filter restore_sdk.dll | Select-Object -First 1
if (-not $dll) { throw "restore_sdk.dll was not produced from authority source" }
$face = Join-Path $authoritySource "resources\haarcascades\haarcascade_frontalface_alt2.xml"
$eye = Join-Path $authoritySource "resources\haarcascades\haarcascade_eye.xml"
if (-not (Test-Path $face) -or -not (Test-Path $eye)) {
    throw "Restore authority Haar resources are missing"
}

Remove-Item -Recurse -Force $OutputDir -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force -Path $OutputDir,(Join-Path $OutputDir "haarcascades") | Out-Null
Copy-Item -Force $dll.FullName (Join-Path $OutputDir "restore_sdk.dll")
Copy-Item -Force $face (Join-Path $OutputDir "haarcascades\haarcascade_frontalface_alt2.xml")
Copy-Item -Force $eye (Join-Path $OutputDir "haarcascades\haarcascade_eye.xml")

$opencvBin = Join-Path (Split-Path $env:OpenCV_DIR -Parent) "bin"
$worldDlls = @(Get-ChildItem -Path $opencvBin -File -Filter "opencv_world*.dll" |
    Where-Object { $_.Name -notmatch 'd\.dll$' })
if ($worldDlls.Count -eq 0) {
    throw "Release OpenCV world runtime was not found in $opencvBin"
}
foreach ($runtimeDll in $worldDlls) {
    Copy-Item -Force $runtimeDll.FullName (Join-Path $OutputDir $runtimeDll.Name)
}

$dllHash = Get-Sha256Lower (Join-Path $OutputDir "restore_sdk.dll")
$manifest = @(
    "restorecolor_authority_sha=$AuthoritySha",
    "restore_sdk_abi=1.1",
    "restore_sdk_sha256=$dllHash",
    "restore_source=exact_authority_source_build",
    "host=Qiewer",
    "resources=haarcascade_frontalface_alt2.xml;haarcascade_eye.xml"
) -join "`r`n"
Set-Content -Path (Join-Path $OutputDir "restore_runtime_manifest.txt") -Value ($manifest + "`r`n") -Encoding ascii

Write-Host "[PASS] Qiewer Restore SDK runtime staged from exact authority $AuthoritySha"
Write-Host "[PASS] Runtime directory: $OutputDir"
