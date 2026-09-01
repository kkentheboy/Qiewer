param()

$ErrorActionPreference = "Stop"
$ProjectRoot = [IO.Path]::GetFullPath((Split-Path -Parent $PSScriptRoot))
$DepsRoot = Join-Path $ProjectRoot "_deps"
New-Item -ItemType Directory -Force -Path $DepsRoot | Out-Null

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

function Get-BoundedPinnedArchive(
    [string]$Url,
    [string]$Destination,
    [string]$Sha256 = "",
    [int]$MaxSeconds = 180) {
    if (Test-Path -LiteralPath $Destination) {
        if (-not $Sha256) { return }
        $actual = Get-Sha256Lower $Destination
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
                $actual = Get-Sha256Lower $partial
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

function Install-PrimedOpenCV {
    $archive = Join-Path $DepsRoot "opencv-4.13.0-windows.exe"
    $target = Join-Path $DepsRoot "opencv-4.13.0"
    $root = Join-Path $target "opencv"
    $required = @(
        (Join-Path $root "build\include\opencv2\core.hpp"),
        (Join-Path $root "build\x64\vc16\lib\OpenCVConfig.cmake"),
        (Join-Path $root "build\x64\vc16\bin\opencv_world4130.dll"),
        (Join-Path $root "sources\data\haarcascades\haarcascade_frontalface_alt2.xml"),
        (Join-Path $root "sources\data\haarcascades\haarcascade_eye.xml")
    )
    if (($required | Where-Object { -not (Test-Path -LiteralPath $_) }).Count -eq 0) { return }
    if (-not (Test-Path -LiteralPath $archive)) { throw "Pinned OpenCV archive is missing" }

    $sevenZip = (Get-Command 7z.exe -ErrorAction Stop).Source
    $stage = Join-Path $DepsRoot (".opencv-extract-" + [Guid]::NewGuid().ToString("N"))
    New-Item -ItemType Directory -Force -Path $stage | Out-Null
    try {
        Write-Host "[INFO] Extracting pinned OpenCV 4.13.0 with 7-Zip (hard timeout 300s)"
        $startInfo = New-Object System.Diagnostics.ProcessStartInfo
        $startInfo.FileName = $sevenZip
        $startInfo.Arguments = "x `"$archive`" -o`"$stage`" -y -bso0 -bsp0"
        $startInfo.UseShellExecute = $false
        $process = [System.Diagnostics.Process]::Start($startInfo)
        if (-not $process) { throw "Failed to start 7z.exe" }
        if (-not $process.WaitForExit(300000)) {
            try { $process.Kill() } catch {}
            try { $process.WaitForExit() } catch {}
            throw "OpenCV 4.13.0 extraction exceeded hard 300s wall timeout"
        }
        if ($process.ExitCode -ne 0) {
            throw "OpenCV 4.13.0 7-Zip extraction failed with exit code $($process.ExitCode)"
        }

        $stageRoot = Join-Path $stage "opencv"
        $stageRequired = @(
            (Join-Path $stageRoot "build\include\opencv2\core.hpp"),
            (Join-Path $stageRoot "build\x64\vc16\lib\OpenCVConfig.cmake"),
            (Join-Path $stageRoot "build\x64\vc16\bin\opencv_world4130.dll"),
            (Join-Path $stageRoot "sources\data\haarcascades\haarcascade_frontalface_alt2.xml"),
            (Join-Path $stageRoot "sources\data\haarcascades\haarcascade_eye.xml")
        )
        $missing = $stageRequired | Where-Object { -not (Test-Path -LiteralPath $_) }
        if ($missing) { throw "OpenCV archive layout is invalid after 7-Zip extraction" }

        if (Test-Path -LiteralPath $target) { Remove-Item -LiteralPath $target -Recurse -Force }
        Move-Item -LiteralPath $stage -Destination $target
        $stage = $null
        Write-Host "[OK] Pinned OpenCV 4.13.0 extracted without executing the self-extractor."
    }
    finally {
        if ($stage -and (Test-Path -LiteralPath $stage)) {
            Remove-Item -LiteralPath $stage -Recurse -Force
        }
    }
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
Install-PrimedOpenCV

Write-Host "[OK] Core pinned archives are locally primed."
