param(
    [string]$Revision = "8009",
    [switch]$Offline
)

$ErrorActionPreference = "Stop"

function Get-Sha256Hex([string]$Path) {
    $stream = [System.IO.File]::OpenRead($Path)
    try {
        $sha256 = [System.Security.Cryptography.SHA256]::Create()
        try {
            $hash = $sha256.ComputeHash($stream)
            return ([System.BitConverter]::ToString($hash)).Replace("-", "").ToLowerInvariant()
        }
        finally {
            $sha256.Dispose()
        }
    }
    finally {
        $stream.Dispose()
    }
}
$root = Split-Path -Parent $PSScriptRoot
$deps = Join-Path $root "_deps\pdfium"
$bin = Join-Path $deps "bin"
$work = Join-Path ([IO.Path]::GetTempPath()) ("QiewerPdfium_" + [Guid]::NewGuid().ToString("N"))
$archive = Join-Path $work "pdfium-win-x64.tgz"
$extract = Join-Path $work "extract"
$tag = "chromium/$Revision"
$encodedTag = [Uri]::EscapeDataString($tag)
$api = "https://api.github.com/repos/bblanchon/pdfium-binaries/releases/tags/$encodedTag"

Write-Host "[Qiewer] PDFium runtime revision: $tag"
if ($Offline -and -not (Test-Path -LiteralPath (Join-Path $bin "pdfium.dll"))) {
    throw "PDFium chromium/$Revision runtime is missing in offline mode; bootstrap_core_archives.ps1 must import a validated local cache first."
}
if ($Offline -or (Test-Path -LiteralPath (Join-Path $bin "pdfium.dll"))) {
    Write-Host "[OK] PDFium runtime already present: $(Join-Path $bin 'pdfium.dll')"
    exit 0
}
New-Item -ItemType Directory -Force -Path $work, $extract, $bin | Out-Null
try {
    $headers = @{ "User-Agent" = "Qiewer-PDFium-Setup" }
    if ($env:GITHUB_TOKEN) {
        $headers["Authorization"] = "Bearer $env:GITHUB_TOKEN"
    }
    $release = $null
    for ($attempt = 1; $attempt -le 3; ++$attempt) {
        try {
            $release = Invoke-RestMethod -Headers $headers -Uri $api
            break
        }
        catch {
            if ($attempt -eq 3) { throw }
            Start-Sleep -Seconds ($attempt * 2)
        }
    }
    $asset = $release.assets | Where-Object { $_.name -eq "pdfium-win-x64.tgz" } | Select-Object -First 1
    if (-not $asset) { throw "Release $tag does not contain pdfium-win-x64.tgz" }
    try {
        Invoke-WebRequest -Headers $headers -Uri $asset.browser_download_url -OutFile $archive
    }
    catch {
        # Some runner networks can reach the API but not github.com release URLs.
        # Use the same release asset's official binary endpoint; both routes must
        # pass the existing digest validation below before anything is extracted.
        Write-Warning "PDFium release URL download failed; retrying the official asset API."
        $binaryHeaders = @{ "User-Agent" = "Qiewer-PDFium-Setup"; "Accept" = "application/octet-stream" }
        Invoke-WebRequest -Headers $binaryHeaders -Uri $asset.url -OutFile $archive
    }

    if ($asset.digest -and $asset.digest.StartsWith("sha256:")) {
        $expected = $asset.digest.Substring(7).ToLowerInvariant()
        $actual = Get-Sha256Hex $archive
        if ($actual -ne $expected) { throw "PDFium archive SHA256 mismatch" }
        Write-Host "[Qiewer] SHA256 verified: $actual"
    }

    & tar.exe -xf $archive -C $extract
    if ($LASTEXITCODE -ne 0) { throw "tar.exe failed to extract PDFium" }
    $dll = Get-ChildItem -Path $extract -Recurse -File -Filter "pdfium.dll" |
        Sort-Object { if ($_.DirectoryName -match "[\\/]bin$") { 0 } else { 1 } } |
        Select-Object -First 1
    if (-not $dll) { throw "pdfium.dll was not found in the extracted package" }
    Copy-Item -Force $dll.FullName (Join-Path $bin "pdfium.dll")

    $license = Get-ChildItem -Path $extract -Recurse -File |
        Where-Object { $_.Name -match '^LICENSE(\.txt)?$' } | Select-Object -First 1
    if ($license) { Copy-Item -Force $license.FullName (Join-Path $deps "LICENSE") }
    @(
        "source=https://github.com/bblanchon/pdfium-binaries",
        "tag=$tag",
        "asset=pdfium-win-x64.tgz",
        "installed_utc=$([DateTime]::UtcNow.ToString('o'))"
    ) | Set-Content -Encoding UTF8 (Join-Path $deps "REVISION.txt")
    Write-Host "[OK] PDFium installed: $(Join-Path $bin 'pdfium.dll')"
}
finally {
    Remove-Item -Recurse -Force -ErrorAction SilentlyContinue $work
}
