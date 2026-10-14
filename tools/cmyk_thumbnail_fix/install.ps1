param(
    [string]$DllPath = ""
)

$ErrorActionPreference = "Stop"
$Clsid = "{754A66FE-D13E-445B-BA7E-579086FF282B}"
$ThumbGuid = "{E357FCCD-A995-4576-B01F-234630154E96}"
$Extensions = @(".gif", ".jpg", ".jpeg", ".jpe", ".jfif", ".tif", ".tiff", ".exr", ".hdr", ".pic", ".tga", ".pxr", ".iff", ".eps", ".svg")
$StateRoot = "HKCU:\Software\QiewerCmykThumbnailFix"
$ClassesRoot = "HKCU:\Software\Classes"
$GenericImageHandlerPath = Join-Path $ClassesRoot "Qiewer.Image\ShellEx\$ThumbGuid"
$InstallDir = Join-Path $env:LOCALAPPDATA "QiewerCmykThumbnailFix\1.15.0"
$InstallDll = Join-Path $InstallDir "QiewerCmykThumbnail.dll"

if ([string]::IsNullOrWhiteSpace($DllPath)) {
    $ProjectRoot = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
    $DllPath = Join-Path $ProjectRoot "build\vscode\QiewerCmykThumbnail.dll"
}
if (-not (Test-Path -LiteralPath $DllPath)) {
    throw "QiewerCmykThumbnail.dll not found: $DllPath"
}

function Get-DefaultValue([string]$Path) {
    $record = Get-DefaultRegistryValue $Path
    if ($null -eq $record) { return $null }
    return ,$record.Value
}
function Get-DefaultRegistryValue([string]$Path) {
    if (-not (Test-Path -LiteralPath $Path)) { return $null }
    $key = Get-Item -LiteralPath $Path -ErrorAction Stop
    try {
        if (@($key.GetValueNames()) -notcontains '') { return $null }
        $kind = $key.GetValueKind('')
        $value = $key.GetValue('', $null,
            [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames)
        return [pscustomobject]@{
            Kind = [Microsoft.Win32.RegistryValueKind]$kind
            Value = $value
        }
    } finally {
        $key.Close()
    }
}
function Set-DefaultRegistryValue([string]$Path, $Value,
    [Microsoft.Win32.RegistryValueKind]$Kind) {
    New-Item -Path $Path -Force | Out-Null
    $key = Get-Item -LiteralPath $Path -ErrorAction Stop
    try {
        if ($null -eq $Value) { $Value = [byte[]]@() }
        $key.SetValue('', $Value, $Kind)
    } finally {
        $key.Close()
    }
}
function Set-DefaultValue([string]$Path, [string]$Value) {
    New-Item -Path $Path -Force | Out-Null
    Set-Item -LiteralPath $Path -Value $Value
}
function Backup-One([string]$BackupKey, [string]$Prefix, [string]$Path) {
    $hadName = "Had${Prefix}Override"
    $prevName = "Previous${Prefix}Clsid"
    $kindName = "Previous${Prefix}Kind"
    $rawName = "Previous${Prefix}Raw"
    $backup = Get-Item -LiteralPath $BackupKey -ErrorAction Stop
    try {
        if (@($backup.GetValueNames()) -contains $hadName) { return }
        $record = Get-DefaultRegistryValue $Path
        $hasPrevious = $null -ne $record
        $backup.SetValue($hadName, [int]$(if ($hasPrevious) { 1 } else { 0 }),
            [Microsoft.Win32.RegistryValueKind]::DWord)
        if (-not $hasPrevious) { return }
        $kind = [Microsoft.Win32.RegistryValueKind]$record.Kind
        $raw = $record.Value
        if ($null -eq $raw) { $raw = [byte[]]@() }
        $backup.SetValue($kindName, [string]$kind,
            [Microsoft.Win32.RegistryValueKind]::String)
        $backup.SetValue($rawName, $raw, $kind)
        if ($kind -eq [Microsoft.Win32.RegistryValueKind]::String -or
            $kind -eq [Microsoft.Win32.RegistryValueKind]::ExpandString) {
            $backup.SetValue($prevName, [string]$record.Value,
                [Microsoft.Win32.RegistryValueKind]::String)
        }
    } finally {
        $backup.Close()
    }
}

New-Item -ItemType Directory -Force -Path $InstallDir | Out-Null
Copy-Item -LiteralPath $DllPath -Destination $InstallDll -Force
New-Item -Path $StateRoot -Force | Out-Null
New-ItemProperty -Path $StateRoot -Name "Version" -Value "1.15.0" -PropertyType String -Force | Out-Null
New-ItemProperty -Path $StateRoot -Name "InstalledDll" -Value $InstallDll -PropertyType String -Force | Out-Null

foreach ($ext in $Extensions) {
    $backupKey = Join-Path $StateRoot ("Backup\" + $ext.TrimStart('.'))
    New-Item -Path $backupKey -Force | Out-Null
    $direct = Join-Path $ClassesRoot "$ext\ShellEx\$ThumbGuid"
    $system = Join-Path $ClassesRoot "SystemFileAssociations\$ext\ShellEx\$ThumbGuid"
    Backup-One $backupKey 'Direct' $direct
    Backup-One $backupKey 'System' $system
}

$classKey = Join-Path $ClassesRoot "CLSID\$Clsid"
$inprocKey = Join-Path $classKey "InprocServer32"
New-Item -Path $inprocKey -Force | Out-Null
Set-Item -LiteralPath $classKey -Value "Qiewer Extended Raster Thumbnail Provider"
Set-Item -LiteralPath $inprocKey -Value $InstallDll
New-ItemProperty -LiteralPath $inprocKey -Name "ThreadingModel" -Value "Apartment" -PropertyType String -Force | Out-Null
New-ItemProperty -LiteralPath $classKey -Name "Version" -Value "1.15.0" -PropertyType String -Force | Out-Null

# Ensure Shell dispatches Qiewer.Image through the current raster provider.
Set-DefaultValue $GenericImageHandlerPath $Clsid

foreach ($ext in $Extensions) {
    Set-DefaultValue (Join-Path $ClassesRoot "$ext\ShellEx\$ThumbGuid") $Clsid
    Set-DefaultValue (Join-Path $ClassesRoot "SystemFileAssociations\$ext\ShellEx\$ThumbGuid") $Clsid
}

Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
public static class QiewerShellNotify {
    [DllImport("shell32.dll")]
    public static extern void SHChangeNotify(uint eventId, uint flags, IntPtr item1, IntPtr item2);
}
"@
[QiewerShellNotify]::SHChangeNotify(0x08000000, 0, [IntPtr]::Zero, [IntPtr]::Zero)

Write-Host "[OK] Installed manual color-managed raster thumbnail provider 1.15.0."
Write-Host "[INFO] Explorer was not restarted. Use clear_thumbnail_cache.bat only when you explicitly want to rebuild old cached thumbnails."
