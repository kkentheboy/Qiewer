param(
    [Parameter(Mandatory=$true)][string]$BuildDir,
    [switch]$DisposableWindowsProfile
)
$ErrorActionPreference = 'Stop'
# A shipping binary deliberately ignores the controlled GUI root. It can
# access the real known folders, registry and other application state.
# Do not rename, back up, delete or overwrite an existing user's profile.
if (-not $DisposableWindowsProfile) {
    throw 'Run only in a disposable Windows account or VM and explicitly supply -DisposableWindowsProfile.'
}
$local = [Environment]::GetFolderPath([Environment+SpecialFolder]::LocalApplicationData)
if ([string]::IsNullOrWhiteSpace($local) -or -not [IO.Path]::IsPathRooted($local)) {
    throw 'Cannot resolve the actual Windows LocalApplicationData folder.'
}
foreach ($name in @('Qiewer','FastICCView')) {
    if (Test-Path -LiteralPath (Join-Path $local $name)) {
        throw "Existing application state detected at $local\$name. Refusing production smoke; use a clean disposable profile."
    }
}
$exe = Join-Path ([IO.Path]::GetFullPath($BuildDir)) 'Qiewer.exe'
if (-not (Test-Path -LiteralPath $exe -PathType Leaf)) { throw "Missing production executable: $exe" }
if (Get-Process -Name Qiewer -ErrorAction SilentlyContinue) { throw 'Close other Qiewer instances before running production smoke.' }
Add-Type -AssemblyName System.Drawing
Add-Type @'
using System;
using System.Runtime.InteropServices;
public static class QiewerReleaseSmokeNative {
    [DllImport("user32.dll", SetLastError=true)]
    public static extern IntPtr SendMessageTimeout(IntPtr h, uint msg, UIntPtr w, IntPtr l, uint flags, uint timeout, out UIntPtr result);
    [DllImport("user32.dll", SetLastError=true)]
    public static extern bool PostMessage(IntPtr h, uint msg, UIntPtr w, IntPtr l);
}
'@
$root = Join-Path ([IO.Path]::GetTempPath()) ('QiewerProductionSmoke-' + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $root | Out-Null
$p = $null
$previous = $env:QIEWER_CONTROLLED_GUI_TEST
$previousRoot = $env:QIEWER_CONTROLLED_GUI_TEST_ROOT
function Wait-Title([string]$Name) {
    $limit = [DateTime]::UtcNow.AddSeconds(30)
    do {
        $p.Refresh()
        if ($p.HasExited) { throw "Production process exited: $($p.ExitCode)" }
        if ($p.MainWindowHandle -ne [IntPtr]::Zero -and $p.MainWindowTitle.Contains($Name)) { return }
        Start-Sleep -Milliseconds 100
    } while ([DateTime]::UtcNow -lt $limit)
    throw "Production viewer did not display $Name"
}
try {
    foreach ($name in @('01-production-smoke.bmp','02-production-smoke.bmp')) {
        $bmp = New-Object Drawing.Bitmap(64,48)
        try { $bmp.Save((Join-Path $root $name),[Drawing.Imaging.ImageFormat]::Bmp) }
        finally { $bmp.Dispose() }
    }
    $env:QIEWER_CONTROLLED_GUI_TEST = '1'
    $env:QIEWER_CONTROLLED_GUI_TEST_ROOT = $root
    $p = Start-Process -FilePath $exe -ArgumentList ('"' + (Join-Path $root '01-production-smoke.bmp') + '"') -PassThru
    Wait-Title '01-production-smoke'
    [UIntPtr]$result = [UIntPtr]::Zero
    $sent = [QiewerReleaseSmokeNative]::SendMessageTimeout($p.MainWindowHandle,0x804d,[UIntPtr]1,[IntPtr]::Zero,2,3000,[ref]$result)
    if ($sent -eq [IntPtr]::Zero -or $result.ToUInt64() -ne [UInt64]::MaxValue) { throw 'Controlled GUI entry point did not reject the production request' }
    if (-not [QiewerReleaseSmokeNative]::PostMessage($p.MainWindowHandle,0x100,[UIntPtr]39,[IntPtr]::Zero)) { throw 'Navigation key-down failed' }
    [void][QiewerReleaseSmokeNative]::PostMessage($p.MainWindowHandle,0x101,[UIntPtr]39,[IntPtr]::Zero)
    Wait-Title '02-production-smoke'
    if (-not $p.CloseMainWindow() -or -not $p.WaitForExit(15000) -or $p.ExitCode -ne 0) { throw 'Production viewer did not close normally' }
    if (Test-Path -LiteralPath (Join-Path $root 'settings.ini')) { throw 'Production executable honored controlled test settings root' }
    Write-Host '[PASS] Production open, navigation, close and disabled test message'
} finally {
    $env:QIEWER_CONTROLLED_GUI_TEST = $previous
    $env:QIEWER_CONTROLLED_GUI_TEST_ROOT = $previousRoot
    if ($p -and -not $p.HasExited) { [void]$p.CloseMainWindow(); [void]$p.WaitForExit(5000) }
    if (-not $p -or $p.HasExited) { Remove-Item -LiteralPath $root -Recurse -Force }
}
