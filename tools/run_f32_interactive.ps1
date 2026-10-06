param(
    [string]$Exe = "",
    [string]$OutputDir = "",
    [string]$JpegSample = "",
    [string]$IccSample = "",
    [int]$Repeat = 3,
    [int]$Steps = 12
)

$ErrorActionPreference = "Stop"
$root = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$sessionId = (Get-Process -Id $PID).SessionId
if ($sessionId -eq 0 -or -not [Environment]::UserInteractive) {
    throw "F3.2 requires an interactive Windows desktop session. Do not run it from the Session-0 GitHub runner service."
}

if (-not $Exe) {
    $candidate = Get-ChildItem -LiteralPath (Join-Path $root "build") -Filter Qiewer.exe -File -Recurse -ErrorAction SilentlyContinue |
        Select-Object -First 1 -ExpandProperty FullName
    if (-not $candidate) {
        throw "Built Qiewer.exe not found under $root\build. Pass -Exe explicitly."
    }
    $Exe = $candidate
}
$Exe = (Resolve-Path -LiteralPath $Exe).Path

if (-not $OutputDir) {
    $OutputDir = Join-Path $root "out\validation\f32-interactive"
}
New-Item -ItemType Directory -Force -Path $OutputDir | Out-Null
$OutputDir = (Resolve-Path -LiteralPath $OutputDir).Path

$corpus = Join-Path $OutputDir "corpus"
New-Item -ItemType Directory -Force -Path $corpus | Out-Null
& python (Join-Path $root "tools\generate_f32_corpus.py") --output-dir $corpus
if ($LASTEXITCODE -ne 0) { throw "Failed to generate the repeatable F3.2 corpus." }

$generatedJpeg = Join-Path $corpus "00_start.jpg"
$generatedIcc = Join-Path $corpus "04_icc.tif"

function Find-ExactFixture([string]$Name) {
    $roots = @(
        (Join-Path $env:USERPROFILE "Desktop"),
        (Join-Path $env:USERPROFILE "OneDrive\Desktop"),
        (Join-Path $env:USERPROFILE "Pictures"),
        (Join-Path $env:USERPROFILE "Downloads"),
        (Join-Path $env:USERPROFILE "Documents")
    ) | Select-Object -Unique
    foreach ($scanRoot in $roots) {
        if (-not (Test-Path -LiteralPath $scanRoot -PathType Container)) { continue }
        $expected = Join-Path $scanRoot ("testfile\" + $Name)
        if (Test-Path -LiteralPath $expected -PathType Leaf) {
            return (Resolve-Path -LiteralPath $expected).Path
        }
        $match = Get-ChildItem -LiteralPath $scanRoot -Filter $Name -File -Recurse -ErrorAction SilentlyContinue |
            Select-Object -First 1
        if ($match) { return $match.FullName }
    }
    return $null
}

if (-not $JpegSample) {
    $JpegSample = Find-ExactFixture "115x75cm 拷贝.jpg"
}
if (-not $IccSample) {
    $IccSample = Find-ExactFixture "blue__01_icc_perceptual_cmyk - 副本 - 副本 - 副本.tif"
}
if (-not $JpegSample) { $JpegSample = $generatedJpeg }
if (-not $IccSample) { $IccSample = $generatedIcc }

$JpegSample = (Resolve-Path -LiteralPath $JpegSample).Path
$IccSample = (Resolve-Path -LiteralPath $IccSample).Path

Write-Host "QIEWER_F32_SESSION_ID=$sessionId"
Write-Host "QIEWER_F32_EXE=$Exe"
Write-Host "QIEWER_F32_JPEG=$JpegSample"
Write-Host "QIEWER_F32_ICC=$IccSample"
Write-Host "QIEWER_F32_NAV_CORPUS=$corpus"

$directOut = Join-Path $OutputDir "f32-direct-ab.json"
$directArgs = @(
    (Join-Path $root "tools\benchmark_direct_ab.py"),
    "--exe", $Exe,
    "--repeat", [string]$Repeat,
    "--settle-seconds", "4.0",
    "--ready-timeout", "30",
    "--output", $directOut,
    $JpegSample,
    $IccSample
)
& python @directArgs
if ($LASTEXITCODE -ne 0) { throw "F3.2 Direct-Native A/B failed. See $directOut" }

$navWarmOut = Join-Path $OutputDir "f32-navigation-sla.json"
$navWarmArgs = @(
    (Join-Path $root "tools\benchmark_navigation_sla.py"),
    "--exe", $Exe,
    "--start-image", $generatedJpeg,
    "--steps", [string]$Steps,
    "--settle-seconds", "3.0",
    "--step-timeout", "4.0",
    "--output", $navWarmOut
)
& python @navWarmArgs
if ($LASTEXITCODE -ne 0) { throw "F3.2 navigation SLA failed. See $navWarmOut" }

# A second fresh-process pass starts navigating almost immediately after the
# initial frame. This increases pressure on the large PNG path before deep
# settled prefetch has time to complete; manual cold-miss visual acceptance is
# still authoritative for the true user-facing no-blank requirement.
$navRapidOut = Join-Path $OutputDir "f32-navigation-sla-rapid.json"
$navRapidArgs = @(
    (Join-Path $root "tools\benchmark_navigation_sla.py"),
    "--exe", $Exe,
    "--start-image", $generatedJpeg,
    "--steps", [string]$Steps,
    "--settle-seconds", "0.1",
    "--step-timeout", "4.0",
    "--output", $navRapidOut
)
& python @navRapidArgs
if ($LASTEXITCODE -ne 0) { throw "F3.2 rapid navigation SLA failed. See $navRapidOut" }

$summary = [ordered]@{
    schema = 1
    session_id = $sessionId
    executable = $Exe
    jpeg_sample = $JpegSample
    icc_sample = $IccSample
    generated_navigation_corpus = $corpus
    direct_ab = $directOut
    navigation_warm = $navWarmOut
    navigation_rapid = $navRapidOut
    note = "Interactive real-machine evidence. Manual visual acceptance remains required."
}
$summaryPath = Join-Path $OutputDir "f32-interactive-summary.json"
$summary | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath $summaryPath -Encoding UTF8

Write-Host ""
Write-Host "F3.2 interactive profile PASS"
Write-Host "Evidence:"
Write-Host "  $directOut"
Write-Host "  $navWarmOut"
Write-Host "  $navRapidOut"
Write-Host "  $summaryPath"
