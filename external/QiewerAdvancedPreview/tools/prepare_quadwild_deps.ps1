param([switch]$Offline, [ValidateRange(1, 16)][int]$Parallel = 2)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$PreviewRoot = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
# Versions live here; consumers use the installed CMake package metadata.
$EigenVersion = '3.4.0'
$HighsVersion = '1.12.0'
$DependencyRoot = Join-Path $PreviewRoot '_deps/quadwild'
$Prefix = Join-Path $DependencyRoot 'install'
$ArchiveRoot = Join-Path $DependencyRoot 'archives'
$SourceRoot = Join-Path $DependencyRoot 'sources'
$BuildRoot = Join-Path $DependencyRoot 'build'
New-Item -ItemType Directory -Force -Path $Prefix, $ArchiveRoot, $SourceRoot, $BuildRoot | Out-Null

function Invoke-DependencyCMake([string[]]$Arguments) {
    & cmake.exe @Arguments
    if ($LASTEXITCODE -ne 0) { throw "QuadWild dependency CMake failed: $($Arguments -join ' ')" }
}

function Get-DependencySource([string]$Url, [string]$Archive, [string]$ExpectedFile) {
    if (Test-Path -LiteralPath $ExpectedFile) { return }
    if (-not (Test-Path -LiteralPath $Archive)) {
        if ($Offline) { throw "Missing offline QuadWild dependency archive: $Archive" }
        Write-Host "[INFO] Downloading pinned source: $Url"
        $partial = "$Archive.download"
        Invoke-WebRequest -UseBasicParsing -Uri $Url -OutFile $partial
        Move-Item -LiteralPath $partial -Destination $Archive
    }
    Expand-Archive -LiteralPath $Archive -DestinationPath $SourceRoot -Force
    if (-not (Test-Path -LiteralPath $ExpectedFile)) { throw "Incomplete dependency source: $ExpectedFile" }
}

$EigenSource = Join-Path $SourceRoot "eigen-$EigenVersion"
$HighsSource = Join-Path $SourceRoot "HiGHS-$HighsVersion"
Get-DependencySource "https://gitlab.com/libeigen/eigen/-/archive/$EigenVersion/eigen-$EigenVersion.zip" `
    (Join-Path $ArchiveRoot "eigen-$EigenVersion.zip") (Join-Path $EigenSource 'Eigen/Core')
Get-DependencySource "https://github.com/ERGO-Code/HiGHS/archive/refs/tags/v$HighsVersion.zip" `
    (Join-Path $ArchiveRoot "highs-$HighsVersion.zip") (Join-Path $HighsSource 'CMakeLists.txt')

$eigenMacros = Get-Content -LiteralPath (Join-Path $EigenSource 'Eigen/src/Core/util/Macros.h') -Raw
$actualEigen = (@('WORLD', 'MAJOR', 'MINOR') | ForEach-Object {
    $match = [regex]::Match($eigenMacros, "(?m)^#define EIGEN_$($_)_VERSION\s+(\d+)")
    if (-not $match.Success) { throw 'Eigen source version is missing' }
    $match.Groups[1].Value
}) -join '.'
$highsVersionText = Get-Content -LiteralPath (Join-Path $HighsSource 'Version.txt') -Raw
$actualHighs = (@('MAJOR', 'MINOR', 'PATCH') | ForEach-Object {
    $match = [regex]::Match($highsVersionText, "(?m)^HIGHS_$($_)=(\d+)")
    if (-not $match.Success) { throw 'HiGHS source version is missing' }
    $match.Groups[1].Value
}) -join '.'
if ($actualEigen -ne $EigenVersion -or $actualHighs -ne $HighsVersion) {
    throw "Unexpected QuadWild dependency source versions: Eigen $actualEigen / HiGHS $actualHighs"
}
foreach ($license in @((Join-Path $EigenSource 'COPYING.MPL2'), (Join-Path $HighsSource 'LICENSE.txt'))) {
    if (-not (Test-Path -LiteralPath $license)) { throw "Missing dependency license: $license" }
}

$cmakeCommand = Get-Command cmake.exe -ErrorAction Stop
$ninjaCommand = Get-Command ninja.exe -ErrorAction SilentlyContinue
$ninjaPath = if ($ninjaCommand) { $ninjaCommand.Source } else {
    Join-Path (Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $cmakeCommand.Source))) 'Ninja/ninja.exe'
}
$generator = if (Test-Path -LiteralPath $ninjaPath) { 'Ninja' } else { 'NMake Makefiles' }
$Common = @('-G', $generator, '-DCMAKE_BUILD_TYPE=Release', '-DCMAKE_TRY_COMPILE_CONFIGURATION=Release',
    "-DCMAKE_INSTALL_PREFIX=$Prefix", '-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded',
    '-DCMAKE_POLICY_DEFAULT_CMP0091=NEW', '-DCMAKE_EXPORT_NO_PACKAGE_REGISTRY=ON',
    '-DCMAKE_EXPORT_PACKAGE_REGISTRY=OFF', '-DBUILD_TESTING=OFF')
if ($generator -eq 'Ninja') { $Common += "-DCMAKE_MAKE_PROGRAM=$ninjaPath" }
Invoke-DependencyCMake (@('-S', $EigenSource, '-B', (Join-Path $BuildRoot 'eigen')) + $Common +
    @('-DEIGEN_BUILD_DOC=OFF', '-DEIGEN_BUILD_PKGCONFIG=OFF'))
Invoke-DependencyCMake -Arguments @('--build', (Join-Path $BuildRoot 'eigen'), '--target', 'install', '--parallel', "$Parallel")
Invoke-DependencyCMake (@('-S', $HighsSource, '-B', (Join-Path $BuildRoot 'highs')) + $Common +
    @('-DBUILD_SHARED_LIBS=OFF', '-DBUILD_CXX_EXE=OFF', '-DZLIB=OFF', '-DHIPO=OFF',
      '-DCUPDLP_GPU=OFF', '-DCMAKE_INTERPROCEDURAL_OPTIMIZATION=OFF'))
Invoke-DependencyCMake -Arguments @('--build', (Join-Path $BuildRoot 'highs'), '--target', 'install', '--parallel', "$Parallel")

$Licenses = Join-Path $Prefix 'share/quadwild-licenses'
New-Item -ItemType Directory -Force -Path (Join-Path $Licenses 'eigen'), (Join-Path $Licenses 'highs') | Out-Null
Get-ChildItem -LiteralPath $EigenSource -Filter 'COPYING*' -File | ForEach-Object {
    Copy-Item -LiteralPath $_.FullName -Destination (Join-Path $Licenses 'eigen')
}
Copy-Item -LiteralPath (Join-Path $HighsSource 'LICENSE.txt') -Destination (Join-Path $Licenses 'highs')
Copy-Item -LiteralPath (Join-Path $EigenSource 'COPYING.MPL2') -Destination (Join-Path $PreviewRoot 'licenses/Eigen-COPYING.MPL2')
Copy-Item -LiteralPath (Join-Path $HighsSource 'LICENSE.txt') -Destination (Join-Path $PreviewRoot 'licenses/HiGHS-LICENSE.txt')
Write-Host "[OK] Optional QuadWild numerical dependencies installed inside project: $Prefix"
