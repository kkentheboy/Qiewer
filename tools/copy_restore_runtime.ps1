param(
    [Parameter(Mandatory=$true)][string]$SourceDir,
    [string]$DestinationDir,
    [switch]$VerifyOnly
)
$ErrorActionPreference = 'Stop'
$manifestPath = Join-Path $SourceDir 'restore_runtime_manifest.txt'
$manifest = @{}
foreach ($line in [IO.File]::ReadAllLines($manifestPath)) {
    if (-not $line.Trim()) { continue }
    if ($line -notmatch '^([^=]+)=(.*)$') { throw "Invalid Restore manifest line: $line" }
    if ($manifest.ContainsKey($Matches[1])) { throw 'Duplicate Restore manifest key' }
    $manifest[$Matches[1]] = $Matches[2]
}
if ($manifest['restore_sdk_abi'] -ne '1.1' -or -not $manifest['resources']) {
    throw 'Invalid Restore SDK manifest'
}
$files = @{'restore_sdk.dll' = $manifest['restore_sdk_sha256']}
foreach ($name in $manifest['resources'].Split(';')) {
    if ($name -notmatch '^haarcascade_[a-z0-9_]+\.xml$') { throw "Invalid Restore resource: $name" }
    $path = 'haarcascades\' + $name
    if ($files.ContainsKey($path)) { throw "Duplicate Restore resource: $name" }
    $files[$path] = $manifest['resource_sha256.' + $name]
}
foreach ($required in @('haarcascades\haarcascade_frontalface_alt2.xml','haarcascades\haarcascade_eye.xml')) {
    if (-not $files.ContainsKey($required)) { throw "Missing required Restore resource: $required" }
}
function Assert-Hash($Path, $Expected) {
    if ($Expected -notmatch '^[0-9a-fA-F]{64}$' -or
        -not (Test-Path -LiteralPath $Path -PathType Leaf) -or
        (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash -ne $Expected) {
        throw "Restore SDK SHA256 mismatch or missing file: $Path"
    }
}
foreach ($path in $files.Keys) { Assert-Hash (Join-Path $SourceDir $path) $files[$path] }
if ($VerifyOnly -and -not $DestinationDir) { throw 'VerifyOnly requires DestinationDir' }
if ($DestinationDir) {
    $files['restore_runtime_manifest.txt'] = (Get-FileHash -LiteralPath $manifestPath -Algorithm SHA256).Hash
    foreach ($path in $files.Keys) {
        $target = Join-Path $DestinationDir $path
        if (-not $VerifyOnly) {
            New-Item -ItemType Directory -Force -Path (Split-Path -Parent $target) | Out-Null
            Copy-Item -LiteralPath (Join-Path $SourceDir $path) -Destination $target -Force
        }
        Assert-Hash $target $files[$path]
    }
}
