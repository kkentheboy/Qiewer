[CmdletBinding()]
param(
    [Parameter(Mandatory = $true, Position = 0)]
    [string]$TestPath,

    [Parameter(ValueFromRemainingArguments = $true)]
    [string[]]$Argument
)

$ErrorActionPreference = "Stop"
$root = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$runtime = Join-Path $root "_deps\restore-sdk-runtime"
$dll = Join-Path $runtime "restore_sdk.dll"
$cascade = Join-Path $runtime "haarcascades"
$manifest = Join-Path $runtime "restore_runtime_manifest.txt"

foreach ($required in @(
        $dll,
        $manifest,
        (Join-Path $cascade "haarcascade_frontalface_alt2.xml"),
        (Join-Path $cascade "haarcascade_eye.xml"))) {
    if (-not (Test-Path -LiteralPath $required -PathType Leaf)) {
        throw "Restore runtime is incomplete: $required"
    }
}

$manifestText = Get-Content -LiteralPath $manifest -Raw
$manifestEntries = $manifestText -split "`r?`n"
foreach ($requiredEntry in @(
        "restorecolor_authority_sha=f890af16dae6cee008c23e730e57a4d709ec0b2b",
        "restore_sdk_abi=1.1")) {
    if ($manifestEntries -cnotcontains $requiredEntry) {
        throw "Restore runtime authority mismatch: expected '$requiredEntry' in $manifest"
    }
}

$env:QIEWER_RESTORE_SDK_DLL = $dll
$env:QIEWER_RESTORE_CASCADE_ROOT = $cascade
$env:PATH = "$runtime;$env:PATH"
Set-Location $root

$resolvedTest = $TestPath
if (-not [IO.Path]::IsPathRooted($resolvedTest)) {
    $resolvedTest = Join-Path $root $resolvedTest
}
if (-not (Test-Path -LiteralPath $resolvedTest -PathType Leaf)) {
    $candidate = Join-Path $root "build\$TestPath"
    if (Test-Path -LiteralPath $candidate -PathType Leaf) {
        $resolvedTest = $candidate
    } elseif (-not [IO.Path]::GetExtension($TestPath)) {
        $candidate = Join-Path $root "build\$TestPath.exe"
        if (Test-Path -LiteralPath $candidate -PathType Leaf) {
            $resolvedTest = $candidate
        }
    }
}
if (-not (Test-Path -LiteralPath $resolvedTest -PathType Leaf)) {
    throw "Targeted test executable was not found: $TestPath"
}

Write-Host "[INFO] Restore runtime: $runtime"
Write-Host "[INFO] Targeted test: $resolvedTest"
& $resolvedTest @Argument
exit $LASTEXITCODE
