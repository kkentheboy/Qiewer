param(
    [switch]$SkipPdfium,
    [switch]$SkipAdvancedPreview,
    [switch]$Offline
)

$ErrorActionPreference = "Stop"
$ProjectRoot = [IO.Path]::GetFullPath((Split-Path -Parent $PSScriptRoot))
$DepsRoot = [IO.Path]::GetFullPath((Join-Path $ProjectRoot "_deps"))
$WorkRoot = Join-Path $DepsRoot (".bootstrap-" + [Guid]::NewGuid().ToString("N"))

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

function Assert-ProjectDependencyPath([string]$Path) {
    $resolved = [IO.Path]::GetFullPath($Path)
    $prefix = $DepsRoot.TrimEnd('\') + '\'
    if (-not $resolved.StartsWith($prefix, [StringComparison]::OrdinalIgnoreCase)) {
        throw "Refusing to modify a path outside project/_deps: $resolved"
    }
    return $resolved
}

function Remove-DependencyPath([string]$Path) {
    $resolved = Assert-ProjectDependencyPath $Path
    if (Test-Path -LiteralPath $resolved) {
        Remove-Item -LiteralPath $resolved -Recurse -Force
    }
}

function Get-PinnedArchive(
    [string]$Url,
    [string]$Destination,
    [string]$Sha256 = "") {
    if (-not (Test-Path -LiteralPath $Destination)) {
        if ($Offline) {
            throw "Pinned archive is missing in offline mode: $Destination"
        }
        Write-Host "[INFO] Downloading $Url"
        Invoke-WebRequest -UseBasicParsing -Uri $Url -OutFile $Destination
    }
    if ($Sha256) {
        $actual = Get-Sha256Lower $Destination
        if ($actual -ne $Sha256.ToLowerInvariant()) {
            throw "SHA256 mismatch for $Destination (actual $actual)"
        }
    }
}

function Get-PinnedLargeArchive(
    [string]$Url,
    [string]$Destination,
    [string]$Sha256) {
    if (Test-Path -LiteralPath $Destination) {
        $actual = Get-Sha256Lower $Destination
        if ($actual -eq $Sha256.ToLowerInvariant()) { return }
        Write-Warning "Discarding invalid cached archive: $Destination"
        Remove-Item -LiteralPath $Destination -Force
    }

    if ($Offline) {
        throw "Pinned large archive is missing in offline mode: $Destination"
    }

    $curl = (Get-Command curl.exe -ErrorAction Stop).Source
    $partial = "$Destination.part"
    for ($attempt = 1; $attempt -le 3; $attempt++) {
        if (Test-Path -LiteralPath $partial) {
            Remove-Item -LiteralPath $partial -Force
        }
        try {
            Write-Host "[INFO] Downloading $Url (attempt $attempt/3; hard timeout 300s)"
            $startInfo = New-Object System.Diagnostics.ProcessStartInfo
            $startInfo.FileName = $curl
            $startInfo.Arguments = "--fail --location --silent --show-error --retry 2 --retry-delay 5 --connect-timeout 30 --output `"$partial`" `"$Url`""
            $startInfo.UseShellExecute = $false
            $process = [System.Diagnostics.Process]::Start($startInfo)
            if (-not $process) {
                throw "Failed to start curl.exe"
            }
            if (-not $process.WaitForExit(300000)) {
                try { $process.Kill() } catch {}
                try { $process.WaitForExit() } catch {}
                throw "OpenCV archive download exceeded hard 300s wall timeout"
            }
            if ($process.ExitCode -ne 0) {
                throw "curl.exe failed with exit code $($process.ExitCode)"
            }
            $actual = Get-Sha256Lower $partial
            if ($actual -ne $Sha256.ToLowerInvariant()) {
                throw "SHA256 mismatch for $partial (actual $actual)"
            }
            Move-Item -LiteralPath $partial -Destination $Destination -Force
            return
        }
        catch {
            if (Test-Path -LiteralPath $partial) {
                Remove-Item -LiteralPath $partial -Force
            }
            if ($attempt -ge 3) {
                throw "Pinned large archive download failed after 3 attempts: $Url`n$($_.Exception.Message)"
            }
            Write-Warning "Pinned large archive download attempt $attempt failed: $($_.Exception.Message)"
            Start-Sleep -Seconds (5 * $attempt)
        }
    }
}

function Install-ZipDependency(
    [string]$Archive,
    [string]$Target,
    [string]$RequiredRelativePath) {
    if (Test-Path -LiteralPath (Join-Path $Target $RequiredRelativePath)) { return }
    $stage = Join-Path $WorkRoot ([IO.Path]::GetFileName($Target))
    New-Item -ItemType Directory -Force -Path $stage | Out-Null
    Expand-Archive -LiteralPath $Archive -DestinationPath $stage -Force
    if (-not (Test-Path -LiteralPath (Join-Path $stage $RequiredRelativePath))) {
        throw "Archive did not contain $RequiredRelativePath"
    }
    Remove-DependencyPath $Target
    Move-Item -LiteralPath $stage -Destination $Target
}

function Import-VsDeveloperEnvironment {
    if (Get-Command cl.exe -ErrorAction SilentlyContinue) { return }
    $vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
    if (-not (Test-Path -LiteralPath $vswhere)) {
        throw "Visual Studio 2022 C++ Build Tools are required to bootstrap libjpeg-turbo"
    }
    $vsRoot = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (-not $vsRoot) { throw "Visual Studio 2022 C++ Build Tools were not found" }
    $devCmd = Join-Path $vsRoot "Common7\Tools\VsDevCmd.bat"
    $environment = & cmd.exe /d /c "call `"$devCmd`" -no_logo -arch=x64 -host_arch=x64 && set"
    if ($LASTEXITCODE -ne 0) { throw "VsDevCmd.bat failed" }
    foreach ($line in $environment) {
        $separator = $line.IndexOf('=')
        if ($separator -gt 0) {
            [Environment]::SetEnvironmentVariable(
                $line.Substring(0, $separator), $line.Substring($separator + 1), "Process")
        }
    }
}

function Install-LibJpegTurbo {
    $install = Join-Path $DepsRoot "libjpeg-turbo-install"
    if ((Test-Path (Join-Path $install "include\jpeglib.h")) -and
        (Test-Path (Join-Path $install "lib\jpeg-static.lib"))) { return }

    Import-VsDeveloperEnvironment
    if (-not $env:PROCESSOR_ARCHITECTURE) {
        $env:PROCESSOR_ARCHITECTURE = "AMD64"
    }
    $cmake = (Get-Command cmake.exe -ErrorAction Stop).Source
    $nasmTarget = Join-Path $DepsRoot "nasm\src\fasticc_nasm_external"
    if (-not (Test-Path (Join-Path $nasmTarget "nasm.exe"))) {
        $nasmArchive = Join-Path $DepsRoot "nasm-3.02-win64.zip"
        Get-PinnedArchive "https://www.nasm.us/pub/nasm/releasebuilds/3.02/win64/nasm-3.02-win64.zip" $nasmArchive
        $nasmExtract = Join-Path $WorkRoot "nasm-extract"
        Expand-Archive -LiteralPath $nasmArchive -DestinationPath $nasmExtract -Force
        $nasmExe = Get-ChildItem -LiteralPath $nasmExtract -Recurse -File -Filter nasm.exe | Select-Object -First 1
        if (-not $nasmExe) { throw "NASM archive did not contain nasm.exe" }
        $nasmStage = Join-Path $WorkRoot "nasm-stage"
        New-Item -ItemType Directory -Force -Path $nasmStage | Out-Null
        Copy-Item -Path (Join-Path $nasmExe.DirectoryName "*") -Destination $nasmStage -Recurse -Force
        Remove-DependencyPath $nasmTarget
        New-Item -ItemType Directory -Force -Path (Split-Path -Parent $nasmTarget) | Out-Null
        Move-Item -LiteralPath $nasmStage -Destination $nasmTarget
    }

    $nasmVersion = (& (Join-Path $nasmTarget 'nasm.exe') -v 2>&1 | Out-String).Trim()
    if ($LASTEXITCODE -ne 0 -or $nasmVersion -notmatch 'NASM version 3\.02(?:\s|$)') {
        throw "Pinned NASM 3.02 validation failed: $nasmVersion"
    }

    $jpegArchive = Join-Path $DepsRoot "libjpeg-turbo-3.2.0.tar.gz"
    Get-PinnedArchive `
        "https://github.com/libjpeg-turbo/libjpeg-turbo/releases/download/3.2.0/libjpeg-turbo-3.2.0.tar.gz" `
        $jpegArchive `
        "6f30092cef9fb839779646608f4ee14ae3cbac989c47fa05e841b0841f09878e"
    $sourceParent = Join-Path $WorkRoot "jpeg-source"
    New-Item -ItemType Directory -Force -Path $sourceParent | Out-Null
    & tar.exe -xf $jpegArchive -C $sourceParent
    if ($LASTEXITCODE -ne 0) { throw "Failed to extract libjpeg-turbo" }
    $source = Join-Path $sourceParent "libjpeg-turbo-3.2.0"
    $build = Join-Path $WorkRoot "jpeg-build"
    $installStage = Join-Path $WorkRoot "jpeg-install"
    & $cmake -S $source -B $build -G "NMake Makefiles" `
        -DCMAKE_BUILD_TYPE=Release `
        "-DCMAKE_INSTALL_PREFIX=$installStage" `
        -DENABLE_SHARED=OFF -DENABLE_STATIC=ON -DWITH_TURBOJPEG=OFF -DREQUIRE_SIMD=ON `
        "-DCMAKE_ASM_NASM_COMPILER=$(Join-Path $nasmTarget 'nasm.exe')"
    if ($LASTEXITCODE -ne 0) { throw "libjpeg-turbo configure failed" }
    & $cmake --build $build --target install
    if ($LASTEXITCODE -ne 0) { throw "libjpeg-turbo build failed" }
    if (-not (Test-Path (Join-Path $installStage "lib\jpeg-static.lib"))) {
        throw "libjpeg-turbo install is incomplete"
    }
    Remove-DependencyPath $install
    Move-Item -LiteralPath $installStage -Destination $install
}

function Expand-OpenCvArchive([string]$Archive, [string]$Destination) {
    # The release asset is a 7z SFX. Its GUI stub can wait indefinitely in a
    # service/session-0 runner, even with -y. Read the verified payload through
    # the installed console extractor instead of executing that stub.
    $extractor = (Get-Command 7z.exe -ErrorAction Stop).Source
    Write-Host '[INFO] Extracting verified OpenCV archive with 7-Zip console'
    & $extractor x $Archive "-o$Destination" -y -bd
    if ($LASTEXITCODE -ne 0) { throw "OpenCV 4.13.0 extraction failed (7-Zip exit $LASTEXITCODE)" }
}

function Install-OpenCV {
    $target = Join-Path $DepsRoot "opencv-4.13.0"
    $root = Join-Path $target "opencv"
    $header = Join-Path $root "build\include\opencv2\core.hpp"
    $runtime = Join-Path $root "build\x64\vc16\bin\opencv_world4130.dll"
    $face = Join-Path $root "sources\data\haarcascades\haarcascade_frontalface_alt2.xml"
    $eye = Join-Path $root "sources\data\haarcascades\haarcascade_eye.xml"

    $archive = Join-Path $DepsRoot "opencv-4.13.0-windows.exe"
    Get-PinnedLargeArchive `
        "https://github.com/opencv/opencv/releases/download/4.13.0/opencv-4.13.0-windows.exe" `
        $archive `
        "f0e98c302464d6860777a7015065e11b9b271b5394e6ba92663f0cf1fc303f2c"
    $extract = Join-Path $WorkRoot "opencv-extract"
    New-Item -ItemType Directory -Force -Path $extract | Out-Null
    Expand-OpenCvArchive $archive $extract
    if (-not (Test-Path (Join-Path $extract "opencv\build\include\opencv2\core.hpp"))) {
        throw "OpenCV archive layout is invalid"
    }
    Remove-DependencyPath $target
    Move-Item -LiteralPath $extract -Destination $target
}

function Install-Zstd {
    $target = Join-Path $DepsRoot "zstd-1.5.7-win64"
    if (Test-Path (Join-Path $target "libzstd.dll")) { return }
    $archive = Join-Path $DepsRoot "zstd-v1.5.7-win64.zip"
    Get-PinnedArchive `
        "https://github.com/facebook/zstd/releases/download/v1.5.7/zstd-v1.5.7-win64.zip" `
        $archive "acb4e8111511749dc7a3ebedca9b04190e37a17afeb73f55d4425dbf0b90fad9"
    $extract = Join-Path $WorkRoot "zstd-extract"
    Remove-DependencyPath $extract
    Expand-Archive -LiteralPath $archive -DestinationPath $extract -Force
    $header = Get-ChildItem -LiteralPath $extract -Recurse -File -Filter zstd.h | Select-Object -First 1
    # The v1.5.7 Windows asset was briefly published as ZIP-inside-ZIP.  Keep the
    # bootstrap tolerant of both that layout and the current flat release asset.
    if (-not $header) {
        $nestedArchive = Get-ChildItem -LiteralPath $extract -Recurse -File -Filter *.zip | Select-Object -First 1
        if ($nestedArchive) {
            $nestedExtract = Join-Path $WorkRoot "zstd-nested-extract"
            Remove-DependencyPath $nestedExtract
            Expand-Archive -LiteralPath $nestedArchive.FullName -DestinationPath $nestedExtract -Force
            $header = Get-ChildItem -LiteralPath $nestedExtract -Recurse -File -Filter zstd.h | Select-Object -First 1
        }
    }
    $root = if ($header) { Split-Path -Parent $header.DirectoryName } else { $null }
    if (-not $root -or -not (Test-Path (Join-Path $root "static\libzstd_static.lib"))) {
        throw "Zstandard archive layout is invalid"
    }
    $stage = Join-Path $WorkRoot "zstd-stage"
    New-Item -ItemType Directory -Force -Path (Join-Path $stage "include"), (Join-Path $stage "lib") | Out-Null
    Copy-Item -LiteralPath (Join-Path $root "include\zstd.h") -Destination (Join-Path $stage "include\zstd.h")
    Copy-Item -LiteralPath (Join-Path $root "include\zstd_errors.h") -Destination (Join-Path $stage "include\zstd_errors.h")
    Copy-Item -LiteralPath (Join-Path $root "static\libzstd_static.lib") -Destination (Join-Path $stage "lib\libzstd_static.lib")
    Copy-Item -LiteralPath (Join-Path $root "dll\libzstd.dll") -Destination (Join-Path $stage "libzstd.dll")
    Copy-Item -LiteralPath (Join-Path $root "README.md") -Destination (Join-Path $stage "README.md")
    Remove-DependencyPath $target
    Move-Item -LiteralPath $stage -Destination $target
}

Set-Location $ProjectRoot
New-Item -ItemType Directory -Force -Path $DepsRoot, $WorkRoot | Out-Null
try {
    $tinyTarget = Join-Path $DepsRoot "tinyexr-v1.0.13"
    $tinyRequired = Join-Path $tinyTarget "tinyexr-1.0.13\deps\miniz\miniz.c"
    if (-not (Test-Path -LiteralPath $tinyRequired)) {
        $tinyArchive = Join-Path $DepsRoot "tinyexr-v1.0.13.zip"
        Get-PinnedArchive "https://github.com/syoyo/tinyexr/archive/refs/tags/v1.0.13.zip" `
            $tinyArchive "a11ef9f9a06cd9ff1b85fa4b23a5b8907bb103b63c9bfc6ffbed714f414dc64f"
        Install-ZipDependency $tinyArchive $tinyTarget "tinyexr-1.0.13\deps\miniz\miniz.c"
    }

    $rawTarget = Join-Path $DepsRoot "libraw-0.22.2-win64"
    $rawRequired = Join-Path $rawTarget "LibRaw-0.22.2\bin\libraw.dll"
    if (-not (Test-Path -LiteralPath $rawRequired)) {
        $rawArchive = Join-Path $DepsRoot "LibRaw-0.22.2-Win64.zip"
        Get-PinnedArchive "https://www.libraw.org/data/LibRaw-0.22.2-Win64.zip" `
            $rawArchive "ac64fa12bb00a7581332d4c6ab918c0533fb3f119d6b668d47a6875410dca948"
        Install-ZipDependency $rawArchive $rawTarget "LibRaw-0.22.2\bin\libraw.dll"
    }

    Install-LibJpegTurbo
    Install-Zstd
    Install-OpenCV

    if (-not $SkipPdfium) {
        if ($Offline) {
            & (Join-Path $PSScriptRoot "setup_pdfium_runtime.ps1") -Offline
        } else {
            & (Join-Path $PSScriptRoot "setup_pdfium_runtime.ps1")
        }
        if ($LASTEXITCODE -ne 0) { throw "PDFium bootstrap failed" }
    }
    $previewRoot = Join-Path $ProjectRoot "external\QiewerAdvancedPreview"
    $previewReady = (Test-Path (Join-Path $previewRoot "_deps\openexr-install\lib\cmake\OpenEXR\OpenEXRConfig.cmake")) -and
        (Test-Path (Join-Path $previewRoot "third_party\ufbx\ufbx.c")) -and
        (Test-Path (Join-Path $previewRoot "third_party\cgltf\cgltf.h"))
    if (-not $SkipAdvancedPreview -and -not $previewReady) {
        if ($Offline) {
            & (Join-Path $ProjectRoot "external\QiewerAdvancedPreview\tools\prepare_deps.ps1") -Offline
        } else {
            & (Join-Path $ProjectRoot "external\QiewerAdvancedPreview\tools\prepare_deps.ps1")
        }
        if ($LASTEXITCODE -ne 0) { throw "AdvancedPreview bootstrap failed" }
    }
    Write-Host "[OK] Qiewer pinned dependencies are ready."
}
finally {
    if (Test-Path -LiteralPath $WorkRoot) {
        Remove-Item -LiteralPath $WorkRoot -Recurse -Force
    }
}
