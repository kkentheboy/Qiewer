$ErrorActionPreference = "Stop"
$Clsid = "{754A66FE-D13E-445B-BA7E-579086FF282B}"
$ThumbGuid = "{E357FCCD-A995-4576-B01F-234630154E96}"
$Extensions = @(".gif", ".jpg", ".jpeg", ".jpe", ".jfif", ".tif", ".tiff", ".exr", ".hdr", ".pic", ".tga", ".pxr", ".iff", ".eps", ".svg")
$StateRoot = "HKCU:\Software\QiewerCmykThumbnailFix"
$ClassesRoot = "HKCU:\Software\Classes"
$GenericImageHandlerPath = Join-Path $ClassesRoot "Qiewer.Image\ShellEx\$ThumbGuid"

function Restore-One([string]$BackupKey, [string]$Prefix, [string]$Path) {
    $state = Get-ItemProperty -LiteralPath $BackupKey -ErrorAction SilentlyContinue
    $hadName = "Had${Prefix}Override"
    $prevName = "Previous${Prefix}Clsid"
    $had = 0
    if ($null -ne $state -and $null -ne $state.$hadName) { $had = [int]$state.$hadName }
    if ($had -eq 1 -and $null -ne $state.$prevName) {
        New-Item -Path $Path -Force | Out-Null
        Set-Item -LiteralPath $Path -Value ([string]$state.$prevName)
    } elseif (Test-Path -LiteralPath $Path) {
        Remove-Item -LiteralPath $Path -Recurse -Force
    }
}

foreach ($ext in $Extensions) {
    $backupKey = Join-Path $StateRoot ("Backup\" + $ext.TrimStart('.'))
    Restore-One $backupKey 'Direct' (Join-Path $ClassesRoot "$ext\ShellEx\$ThumbGuid")
    Restore-One $backupKey 'System' (Join-Path $ClassesRoot "SystemFileAssociations\$ext\ShellEx\$ThumbGuid")
}

if (Test-Path -LiteralPath $GenericImageHandlerPath) {
    $generic = [string]((Get-Item -LiteralPath $GenericImageHandlerPath).GetValue(''))
    if ($generic -ieq $Clsid) { Remove-Item -LiteralPath $GenericImageHandlerPath -Recurse -Force }
}

$classKey = Join-Path $ClassesRoot "CLSID\$Clsid"
if (Test-Path -LiteralPath $classKey) { Remove-Item -LiteralPath $classKey -Recurse -Force }

Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
public static class QiewerShellNotifyRemove {
    [DllImport("shell32.dll")]
    public static extern void SHChangeNotify(uint eventId, uint flags, IntPtr item1, IntPtr item2);
}
"@
[QiewerShellNotifyRemove]::SHChangeNotify(0x08000000, 0, [IntPtr]::Zero, [IntPtr]::Zero)

$installedDll = $null
if (Test-Path -LiteralPath $StateRoot) {
    $state = Get-ItemProperty -LiteralPath $StateRoot -ErrorAction SilentlyContinue
    if ($null -ne $state.InstalledDll) { $installedDll = [string]$state.InstalledDll }
}
if ($installedDll -and (Test-Path -LiteralPath $installedDll)) {
    Remove-Item -LiteralPath $installedDll -Force -ErrorAction SilentlyContinue
}
if (Test-Path -LiteralPath $StateRoot) {
    Remove-Item -LiteralPath $StateRoot -Recurse -Force -ErrorAction SilentlyContinue
}
Write-Host "[OK] Removed manual raster thumbnail provider without restarting Explorer."
