param()

$ErrorActionPreference = "Stop"
$ProjectRoot = [IO.Path]::GetFullPath((Split-Path -Parent $PSScriptRoot))
$DepsRoot = Join-Path $ProjectRoot "_deps"
New-Item -ItemType Directory -Force -Path $DepsRoot | Out-Null

function Get-BoundedPinnedArchive(
    [string]$Url,
    [string]$Destination,
    [string]$Sha256 = "",
    [int]$MaxSeconds = 180) {
    if (Test-Path -LiteralPath $Destination) {
        if (-not $Sha256) { return }
        $actual = (Get-FileHash -LiteralPath $Destination -Algorithm SHA256).Hash.ToLowerInvariant()
        if ($actual -eq $Sha256.ToLowerInvariant()) { return }
        Write-Warning "Discarding invalid cached archive: $Destination"
        Remove-Item -LiteralPath $Destination -Force
    }

    $curl = (Get-Command curl.exe -ErrorAction Stop).Source
    $partial = "$Destination.part"
    for ($attempt = 1; $attempt -le 3; ++$attempt) {
        if (Test-Path -LiteralPath $partial) { Remove-Item -LiteralPath $partial -Force }
        Write-Host "[INFO] Priming $Url (attempt $attempt/3; max ${MaxSeconds}s)"
        $arguments = @(
            '--fail', '--location', '--silent', '--show-error',
            '--retry', '1', '--retry-delay', '5',
            '--connect-timeout', '30', '--max-time', [string]$MaxSeconds,
            '--output', $partial, $Url
        )
        & $curl @arguments
        $exitCode = $LASTEXITCODE
        if ($exitCode -eq 0 -and (Test-Path -LiteralPath $partial)) {
            if ($Sha256) {
                $actual = (Get-FileHash -LiteralPath $partial -Algorithm SHA256).Hash.ToLowerInvariant()
                if ($actual -ne $Sha256.ToLowerInvariant()) {
                    Write-Warning "SHA256 mismatch for $partial (actual $actual)"
                    Remove-Item -LiteralPath $partial -Force
                } else {
                    Move-Item -LiteralPath $partial -Destination $Destination -Force
                    return
                }
            } else {
                Move-Item -LiteralPath $partial -Destination $Destination -Force
                return
            }
        } else {
            Write-Warning "curl.exe failed with exit code $exitCode for $Url"
            if (Test-Path -LiteralPath $partial) { Remove-Item -LiteralPath $partial -Force }
        }
        if ($attempt -lt 3) { Start-Sleep -Seconds (5 * $attempt) }
    }
    throw "Pinned archive download failed after 3 bounded attempts: $Url"
}

Get-BoundedPinnedArchive `
    "https://github.com/syoyo/tinyexr/archive/refs/tags/v1.0.13.zip" `
    (Join-Path $DepsRoot "tinyexr-v1.0.13.zip") `
    "a11ef9f9a06cd9ff1b85fa4b23a5b8907bb103b63c9bfc6ffbed714f414dc64f"
Get-BoundedPinnedArchive `
    "https://www.libraw.org/data/LibRaw-0.22.2-Win64.zip" `
    (Join-Path $DepsRoot "LibRaw-0.22.2-Win64.zip") `
    "ac64fa12bb00a7581332d4c6ab918c0533fb3f119d6b668d47a6875410dca948"
Get-BoundedPinnedArchive `
    "https://www.nasm.us/pub/nasm/releasebuilds/3.02/win64/nasm-3.02-win64.zip" `
    (Join-Path $DepsRoot "nasm-3.02-win64.zip")
Get-BoundedPinnedArchive `
    "https://github.com/libjpeg-turbo/libjpeg-turbo/releases/download/3.2.0/libjpeg-turbo-3.2.0.tar.gz" `
    (Join-Path $DepsRoot "libjpeg-turbo-3.2.0.tar.gz") `
    "6f30092cef9fb839779646608f4ee14ae3cbac989c47fa05e841b0841f09878e"
Get-BoundedPinnedArchive `
    "https://github.com/facebook/zstd/releases/download/v1.5.7/zstd-v1.5.7-win64.zip" `
    (Join-Path $DepsRoot "zstd-v1.5.7-win64.zip") `
    "acb4e8111511749dc7a3ebedca9b04190e37a17afeb73f55d4425dbf0b90fad9"
Get-BoundedPinnedArchive `
    "https://github.com/opencv/opencv/releases/download/4.13.0/opencv-4.13.0-windows.exe" `
    (Join-Path $DepsRoot "opencv-4.13.0-windows.exe") `
    "f0e98c302464d6860777a7015065e11b9b271b5394e6ba92663f0cf1fc303f2c" `
    300

Write-Host "[OK] Core pinned archives are locally primed."
