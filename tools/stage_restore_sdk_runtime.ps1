param(
    [string]$AuthoritySha = "f890af16dae6cee008c23e730e57a4d709ec0b2b",
    [string]$OutputDir = ""
)

$ErrorActionPreference = "Stop"
$Root = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
if (-not $OutputDir) { $OutputDir = Join-Path $Root "_deps\restore-sdk-runtime" }
$OutputDir = [System.IO.Path]::GetFullPath($OutputDir)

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

function Get-HeaderVersion([string]$HeaderPath, [string]$Prefix) {
    if (-not (Test-Path -LiteralPath $HeaderPath)) { return $null }
    $text = Get-Content -LiteralPath $HeaderPath -Raw -ErrorAction Stop
    $major = [regex]::Match($text, "#define\s+${Prefix}_VERSION_MAJOR\s+(\d+)")
    $minor = [regex]::Match($text, "#define\s+${Prefix}_VERSION_MINOR\s+(\d+)")
    $patch = [regex]::Match($text, "#define\s+${Prefix}_VERSION_PATCH\s+(\d+)")
    if (-not $major.Success -or -not $minor.Success -or -not $patch.Success) { return $null }
    return ("{0}.{1}.{2}" -f $major.Groups[1].Value, $minor.Groups[1].Value, $patch.Groups[1].Value)
}

$restoreSource = Join-Path $Root "third_party\restore_sdk"
$xtlSource = Join-Path $Root "third_party\xtl-0.8.0"
$xtensorSource = Join-Path $Root "third_party\xtensor-0.26.0"
$authorityFile = Join-Path $restoreSource "UPSTREAM_AUTHORITY.txt"
foreach ($requiredPath in @(
    (Join-Path $restoreSource "CMakeLists.txt"),
    (Join-Path $restoreSource "src"),
    (Join-Path $restoreSource "include"),
    (Join-Path $restoreSource "resources\haarcascades\haarcascade_frontalface_alt2.xml"),
    (Join-Path $restoreSource "resources\haarcascades\haarcascade_eye.xml"),
    $authorityFile
)) {
    if (-not (Test-Path -LiteralPath $requiredPath)) { throw "Required Qiewer Restore vendor path is missing: $requiredPath" }
}

$authorityValues = @{}
foreach ($line in Get-Content -LiteralPath $authorityFile -Encoding UTF8) {
    if ($line -match "^([^=]+)=(.*)$") { $authorityValues[$matches[1]] = $matches[2] }
}
if ($authorityValues["repository"] -ne "kkentheboy/restorecolor" -or $authorityValues["commit"] -ne $AuthoritySha) {
    throw "Qiewer Restore vendor authority mismatch: expected repository=kkentheboy/restorecolor and commit=$AuthoritySha"
}

if ((Get-HeaderVersion (Join-Path $xtlSource "include\xtl\xtl_config.hpp") "XTL") -ne "0.8.0") {
    throw "Qiewer bundled xtl version is not 0.8.0: $xtlSource"
}
if ((Get-HeaderVersion (Join-Path $xtensorSource "include\xtensor\core\xtensor_config.hpp") "XTENSOR") -ne "0.26.0") {
    throw "Qiewer bundled xtensor version is not 0.26.0: $xtensorSource"
}
foreach ($sourceRoot in @($xtlSource, $xtensorSource)) {
    if (-not (Test-Path -LiteralPath (Join-Path $sourceRoot "CMakeLists.txt"))) {
        throw "Qiewer bundled header dependency is missing CMake source: $sourceRoot"
    }
}

$env:OpenCV_DIR = Join-Path $Root "_deps\opencv-4.13.0\opencv\build\x64\vc16\lib"
if (-not (Test-Path -LiteralPath (Join-Path $env:OpenCV_DIR "OpenCVConfig.cmake"))) {
    throw "Qiewer prepared OpenCV 4.13.0 package is unavailable: $env:OpenCV_DIR"
}

$buildRoot = Join-Path $Root "out\tmp\qiewer-restore-vendor-build"
Remove-Item -LiteralPath $buildRoot -Recurse -Force -ErrorAction SilentlyContinue

$cmake = (Get-Command cmake -ErrorAction Stop).Source
& $cmake -S $restoreSource -B $buildRoot -G "NMake Makefiles" -DCMAKE_BUILD_TYPE=Release -DCMAKE_TRY_COMPILE_CONFIGURATION=Release `
    "-DOpenCV_DIR=$env:OpenCV_DIR" `
    "-DRESTORE_XTL_LOCAL_ROOT=$xtlSource" `
    "-DRESTORE_XTENSOR_LOCAL_ROOT=$xtensorSource" `
    -DFETCHCONTENT_FULLY_DISCONNECTED=ON -DBUILD_TESTING=OFF
if ($LASTEXITCODE -ne 0) { throw "Qiewer bundled Restore SDK configure failed" }

& $cmake --build $buildRoot --target restore_sdk_shared --parallel
if ($LASTEXITCODE -ne 0) { throw "Qiewer bundled Restore SDK restore_sdk_shared build failed" }

$dll = Get-ChildItem -LiteralPath $buildRoot -Recurse -File -Filter "restore_sdk.dll" | Select-Object -First 1
if (-not $dll) { throw "restore_sdk.dll was not produced from Qiewer bundled Restore source" }

Remove-Item -LiteralPath $OutputDir -Recurse -Force -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force -Path $OutputDir,(Join-Path $OutputDir "haarcascades") | Out-Null
Copy-Item -LiteralPath $dll.FullName -Destination (Join-Path $OutputDir "restore_sdk.dll") -Force
Copy-Item -LiteralPath (Join-Path $restoreSource "resources\haarcascades\haarcascade_frontalface_alt2.xml") -Destination (Join-Path $OutputDir "haarcascades\haarcascade_frontalface_alt2.xml") -Force
Copy-Item -LiteralPath (Join-Path $restoreSource "resources\haarcascades\haarcascade_eye.xml") -Destination (Join-Path $OutputDir "haarcascades\haarcascade_eye.xml") -Force

$opencvBin = Join-Path (Split-Path $env:OpenCV_DIR -Parent) "bin"
$worldDlls = @(Get-ChildItem -LiteralPath $opencvBin -File -Filter "opencv_world*.dll" | Where-Object { $_.Name -notmatch 'd\.dll$' })
if ($worldDlls.Count -eq 0) { throw "Release OpenCV world runtime was not found in $opencvBin" }
foreach ($runtimeDll in $worldDlls) {
    Copy-Item -LiteralPath $runtimeDll.FullName -Destination (Join-Path $OutputDir $runtimeDll.Name) -Force
}

$dllHash = Get-Sha256Lower (Join-Path $OutputDir "restore_sdk.dll")
$manifest = @(
    "restorecolor_authority_sha=$AuthoritySha",
    "restore_sdk_abi=1.1",
    "restore_sdk_sha256=$dllHash",
    "restore_source=qiewer_third_party_vendor_build",
    "host=Qiewer",
    "resources=haarcascade_frontalface_alt2.xml;haarcascade_eye.xml"
)
foreach ($name in @("haarcascade_frontalface_alt2.xml","haarcascade_eye.xml")) {
    $original = Join-Path $restoreSource ("resources\haarcascades\" + $name)
    $hash = Get-Sha256Lower $original
    if ((Get-Sha256Lower (Join-Path $OutputDir ("haarcascades\" + $name))) -ne $hash) { throw "Restore resource copy mismatch: $name" }
    $manifest += "resource_sha256.$name=$hash"
}
$manifest = $manifest -join "`r`n"
Set-Content -LiteralPath (Join-Path $OutputDir "restore_runtime_manifest.txt") -Value ($manifest + "`r`n") -Encoding ascii

Write-Host "[PASS] Qiewer Restore SDK runtime staged from bundled authority $AuthoritySha"
Write-Host "[PASS] Runtime directory: $OutputDir"
