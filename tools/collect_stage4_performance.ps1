param(
    [Parameter(Mandatory = $true)]
    [string]$ExePath,

    [Parameter(Mandatory = $false)]
    [string]$ImagePath,

    [Parameter(Mandatory = $false)]
    [string]$LogPath = (Join-Path $env:LOCALAPPDATA "Qiewer\Logs\Qiewer.log"),

    [Parameter(Mandatory = $false)]
    [string]$OutputPath
)

$ErrorActionPreference = "Stop"

$resolvedExe = (Resolve-Path -LiteralPath $ExePath).Path
if (-not (Test-Path -LiteralPath $resolvedExe -PathType Leaf)) {
    throw "Qiewer executable not found: $ExePath"
}

$resolvedImage = $null
if ($ImagePath) {
    $resolvedImage = (Resolve-Path -LiteralPath $ImagePath).Path
    if (-not (Test-Path -LiteralPath $resolvedImage -PathType Leaf)) {
        throw "Image not found: $ImagePath"
    }
}

$startedAt = Get-Date
$baselineLineCount = 0
if (Test-Path -LiteralPath $LogPath -PathType Leaf) {
    $baselineLineCount = @(Get-Content -LiteralPath $LogPath -Encoding UTF8).Count
}
$oldVerbose = $env:QIEWER_VERBOSE_DIAGNOSTICS
try {
    $env:QIEWER_VERBOSE_DIAGNOSTICS = "1"

    $arguments = @()
    if ($resolvedImage) {
        # Windows PowerShell 5.1 Start-Process joins ArgumentList entries into a
        # command line. Quote the image explicitly so spaces are preserved.
        $arguments += ('"' + $resolvedImage.Replace('"', '""') + '"')
    }

    Write-Host "Stage 4 performance capture started."
    Write-Host "EXE: $resolvedExe"
    if ($resolvedImage) { Write-Host "Image: $resolvedImage" }
    Write-Host "Browse representative 4K images in Fit mode, including an embedded-ICC image if available."
    Write-Host "Close Qiewer when finished; this script will then extract the relevant metrics."

    $process = Start-Process -FilePath $resolvedExe -ArgumentList $arguments -PassThru
    $capturePid = $process.Id
    $process.WaitForExit()
}
finally {
    $env:QIEWER_VERBOSE_DIAGNOSTICS = $oldVerbose
}

if (-not (Test-Path -LiteralPath $LogPath -PathType Leaf)) {
    throw "Qiewer diagnostic log not found: $LogPath"
}

$patterns = @(
    "\[VIEWPORT_METRICS\]",
    "\[PERF_SUMMARY\]",
    "\[FILE_IDENTITY_METRICS\]",
    "\[VIEWPORT_PREFETCH_QUEUED\]",
    "\[VIEWPORT_PREFETCH_READY\]",
    "\[NEIGHBOUR_READY\]"
)

$allLines = @(Get-Content -LiteralPath $LogPath -Encoding UTF8)
if ($baselineLineCount -gt $allLines.Count) {
    # The log was rotated/truncated while Qiewer ran; treat the current file as
    # the complete capture instead of skipping into the new file.
    $baselineLineCount = 0
}
$lines = @($allLines | Select-Object -Skip $baselineLineCount)
$selected = foreach ($line in $lines) {
    if ($capturePid -and $line -notmatch ("\[pid=" + [regex]::Escape([string]$capturePid) + "\]")) {
        continue
    }
    $matched = $false
    foreach ($pattern in $patterns) {
        if ($line -match $pattern) {
            $matched = $true
            break
        }
    }
    if ($matched) { $line }
}

if (-not $selected) {
    Write-Warning "No Stage 4 metric lines were found. Confirm that this build includes PR #56 and that QIEWER_VERBOSE_DIAGNOSTICS was inherited by Qiewer."
    exit 2
}

$report = @()
$report += "Qiewer Stage 4 local performance capture"
$report += "Started: $($startedAt.ToString('o'))"
$report += "Executable: $resolvedExe"
if ($resolvedImage) { $report += "Initial image: $resolvedImage" }
$report += "Log: $LogPath"
$report += "PID: $capturePid"
$report += "New log lines inspected: $($lines.Count)"
$report += ""
$report += "Relevant diagnostic lines:"
$report += $selected
$queuedViewport = @($selected | Where-Object { $_ -match "\[VIEWPORT_PREFETCH_QUEUED\]" }).Count
$readyViewport = @($selected | Where-Object { $_ -match "\[VIEWPORT_PREFETCH_READY\]" }).Count
$completionRate = if ($queuedViewport -gt 0) {
    [math]::Round(($readyViewport * 100.0) / $queuedViewport, 1)
} else {
    0.0
}
$report += ""
$report += "Viewport prefetch completion:"
$report += "- queued=$queuedViewport"
$report += "- ready=$readyViewport"
$report += "- completion_percent=$completionRate"

$report += ""
$report += "Decision fields to inspect:"
$report += "- monitor_icc p50/p95"
$report += "- icc_thread_cpu p50/p95"
$report += "- large_raster_viewport_ready p50/p95"
$report += "- navigation_visual_ack p50/p95 (input -> first visible navigation acknowledgement)"
$report += "- navigation_first_target p50/p95 (input -> first pixels belonging to target)"
$report += "- navigation_viewport_ready p50/p95 (input -> viewport-quality target ready)"
$report += "- navigation_display_latency p50/p95 (legacy/full painted target timing)"
$report += "- FILE_IDENTITY_METRICS ui/decode_before/decode_after/write/background/other"
$report += "- VIEWPORT_PREFETCH_QUEUED / VIEWPORT_PREFETCH_READY completion ratio"
$report += "- NEIGHBOUR_READY srgbBytes/displayBytes"

$reportText = $report -join [Environment]::NewLine
Write-Output $reportText

if ($OutputPath) {
    $parent = Split-Path -Parent $OutputPath
    if ($parent -and -not (Test-Path -LiteralPath $parent)) {
        New-Item -ItemType Directory -Path $parent -Force | Out-Null
    }
    Set-Content -LiteralPath $OutputPath -Value $reportText -Encoding UTF8
    Write-Host "Saved report: $OutputPath"
}
