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
Write-Host "[INFO] Selected restore source: $sourceRepo"
Write-Host "[INFO] Authority temp root: $tempRoot"
Write-Host "[INFO] Authority clone destination: $authoritySource"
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
Remove-Item -Recurse -Force $authoritySource,$authorityBuild -ErrorAction SilentlyContinue

& git clone --quiet --no-checkout --no-hardlinks $sourceRepo $authoritySource
$cloneExit = $LASTEXITCODE
if ($cloneExit -ne 0) {
    throw "Failed to clone verified restorecolor source; source='$sourceRepo'; destination='$authoritySource'; exit=$cloneExit"
}
& git -C $authoritySource checkout --quiet --detach $AuthoritySha
if ($LASTEXITCODE -ne 0) { throw "Failed to checkout restorecolor authority $AuthoritySha" }
$actualSha = ([string](& git -C $authoritySource rev-parse HEAD)).Trim()
if ($LASTEXITCODE -ne 0 -or $actualSha -ne $AuthoritySha) {
    throw "restorecolor authority mismatch: expected $AuthoritySha, got $actualSha"
}

$cmake = (Get-Command cmake -ErrorAction Stop).Source
& $cmake -S $authoritySource -B $authorityBuild -G "Visual Studio 17 2022" -A x64 `
    "-DOpenCV_DIR=$env:OpenCV_DIR" -DBUILD_TESTING=OFF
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
