$ErrorActionPreference = "Stop"
$Clsid = "{754A66FE-D13E-445B-BA7E-579086FF282B}"
$ThumbGuid = "{E357FCCD-A995-4576-B01F-234630154E96}"
$Extensions = @(".gif", ".jpg", ".jpeg", ".jpe", ".jfif", ".tif", ".tiff", ".exr", ".hdr", ".pic", ".tga", ".pxr", ".iff", ".eps", ".svg")
$StateRoot = "HKCU:\Software\QiewerCmykThumbnailFix"
$ClassesRoot = "HKCU:\Software\Classes"
$GenericImageHandlerPath = Join-Path $ClassesRoot "Qiewer.Image\ShellEx\$ThumbGuid"

function Get-DefaultValue([string]$Path) {
    if (-not (Test-Path -LiteralPath $Path)) { return $null }
    $key = Get-Item -LiteralPath $Path -ErrorAction Stop
    try {
        if (@($key.GetValueNames()) -notcontains '') { return $null }
        return ,$key.GetValue('', $null,
            [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames)
    } finally {
        $key.Close()
    }
}

function Remove-QiewerDefaultAndPruneEmptyHandler([string]$HandlerPath,
    [string]$ExpectedOwned) {
    if (-not (Test-Path -LiteralPath $HandlerPath)) { return }
    # The handler key is shared with Shell/other providers. Verify Qiewer's
    # value and delete it on the same open handle; retain the container.
    $key = Get-Item -LiteralPath $HandlerPath -ErrorAction Stop
    try {
        if (@($key.GetValueNames()) -notcontains '') { return }
        $current = $key.GetValue('', $null,
            [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames)
        if ([string]$current -ine $ExpectedOwned) { return }
        $key.DeleteValue('', $false)
        if (@($key.GetValueNames()) -contains '') {
            throw "Qiewer-owned handler default could not be removed: $HandlerPath"
        }
    } finally {
        $key.Close()
    }
}

function Remove-RegistryStringValueIfOwned([string]$Path, [string]$Name,
    [string]$Expected) {
    if ([string]::IsNullOrWhiteSpace($Expected) -or -not (Test-Path -LiteralPath $Path)) { return }
    $key = Get-Item -LiteralPath $Path -ErrorAction Stop
    try {
        if (@($key.GetValueNames()) -notcontains $Name) { return }
        $kind = $key.GetValueKind($Name)
        if ($kind -ne [Microsoft.Win32.RegistryValueKind]::String -and
            $kind -ne [Microsoft.Win32.RegistryValueKind]::ExpandString) { return }
        $current = $key.GetValue($Name, $null,
            [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames)
        if ([string]$current -ine $Expected) { return }
        $key.DeleteValue($Name, $false)
        if (@($key.GetValueNames()) -contains $Name) {
            throw "Qiewer-owned registry value could not be removed: $Path [$Name]"
        }
    } finally {
        $key.Close()
    }
}

function Test-QiewerRasterProviderPath([string]$Value) {
    if ([string]::IsNullOrWhiteSpace($Value)) { return $false }
    try {
        return ([IO.Path]::GetFileName($Value) -match '^Qiewer.*Thumbnail.*\.dll$')
    } catch {
        return $false
    }
}

function Remove-QiewerRasterClassValues([string]$ClassKey, [string]$ExpectedDll,
    [string]$ExpectedVersion) {
    if (-not (Test-Path -LiteralPath $ClassKey)) { return }
    $inprocKey = Join-Path $ClassKey 'InprocServer32'
    $registeredDll = [string](Get-DefaultValue $inprocKey)
    if (-not (Test-QiewerRasterProviderPath $registeredDll)) { return }
    if (-not [string]::IsNullOrWhiteSpace($ExpectedDll) -and
        -not $registeredDll.Equals($ExpectedDll, [StringComparison]::OrdinalIgnoreCase)) { return }
    foreach ($description in @(
        'Qiewer Extended Raster Thumbnail Provider',
        'Qiewer Color Managed Raster Thumbnail Provider')) {
        Remove-RegistryStringValueIfOwned $ClassKey '' $description
    }
    Remove-RegistryStringValueIfOwned $inprocKey '' $registeredDll
    Remove-RegistryStringValueIfOwned $inprocKey 'ThreadingModel' 'Apartment'
    if (-not [string]::IsNullOrWhiteSpace($ExpectedVersion)) {
        Remove-RegistryStringValueIfOwned $ClassKey 'Version' $ExpectedVersion
    }
}

function Remove-KnownRegistryValues([string]$Path, [string[]]$Names) {
    if (-not (Test-Path -LiteralPath $Path)) { return }
    $key = Get-Item -LiteralPath $Path -ErrorAction Stop
    try {
        foreach ($name in $Names) {
            if (@($key.GetValueNames()) -contains $name) { $key.DeleteValue($name, $false) }
        }
    } finally {
        $key.Close()
    }
}

function Restore-One([string]$BackupKey, [string]$Prefix, [string]$Path) {
    $current = [string](Get-DefaultValue $Path)
    # A backup can restore only while the current handler is still this exact
    # manual provider. A later user/third-party choice must win.
    if ($current -ine $Clsid) { return }

    $hadName = "Had${Prefix}Override"
    $prevName = "Previous${Prefix}Clsid"
    $kindName = "Previous${Prefix}Kind"
    $rawName = "Previous${Prefix}Raw"
    $had = 0
    $backup = $null
    try {
        if (Test-Path -LiteralPath $BackupKey) {
            $backup = Get-Item -LiteralPath $BackupKey -ErrorAction Stop
            if (@($backup.GetValueNames()) -contains $hadName) {
                $had = [int]$backup.GetValue($hadName, $null,
                    [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames)
            }
        }
        if ($had -eq 1 -and $null -ne $backup -and
            @($backup.GetValueNames()) -contains $kindName -and
            @($backup.GetValueNames()) -contains $rawName) {
            $kindText = [string]$backup.GetValue($kindName, $null,
                [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames)
            $kind = [Enum]::Parse([Microsoft.Win32.RegistryValueKind], $kindText, $true)
            $raw = $backup.GetValue($rawName, $null,
                [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames)
            New-Item -Path $Path -Force | Out-Null
            $target = Get-Item -LiteralPath $Path -ErrorAction Stop
            try {
                if ($null -eq $raw) { $raw = [byte[]]@() }
                $target.SetValue('', $raw, $kind)
            } finally {
                $target.Close()
            }
        } elseif ($had -eq 1 -and $null -ne $backup -and
            @($backup.GetValueNames()) -contains $prevName) {
            New-Item -Path $Path -Force | Out-Null
            Set-Item -LiteralPath $Path -Value ([string]$backup.GetValue($prevName, $null,
                [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames))
        } elseif ($had -eq 1) {
            throw "Saved handler backup is incomplete: $BackupKey ($Prefix)"
        } elseif (Test-Path -LiteralPath $Path) {
            Remove-QiewerDefaultAndPruneEmptyHandler $Path $Clsid
        }
    } finally {
        if ($null -ne $backup) { $backup.Close() }
    }
}

foreach ($ext in $Extensions) {
    $backupKey = Join-Path $StateRoot ("Backup\" + $ext.TrimStart('.'))
    Restore-One $backupKey 'Direct' (Join-Path $ClassesRoot "$ext\ShellEx\$ThumbGuid")
    Restore-One $backupKey 'System' (Join-Path $ClassesRoot "SystemFileAssociations\$ext\ShellEx\$ThumbGuid")
}

if (Test-Path -LiteralPath $GenericImageHandlerPath) {
    $genericKey = Get-Item -LiteralPath $GenericImageHandlerPath -ErrorAction Stop
    try {
        $generic = [string]$genericKey.GetValue('', $null,
            [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames)
    } finally {
        $genericKey.Close()
    }
    if ($generic -ieq $Clsid) {
        Remove-QiewerDefaultAndPruneEmptyHandler $GenericImageHandlerPath $generic
    }
}

$installedDll = $null
$installedVersion = $null
if (Test-Path -LiteralPath $StateRoot) {
    $state = Get-ItemProperty -LiteralPath $StateRoot -ErrorAction SilentlyContinue
    if ($null -ne $state.InstalledDll) { $installedDll = [string]$state.InstalledDll }
    if ($null -ne $state.Version) { $installedVersion = [string]$state.Version }
}
$classKey = Join-Path $ClassesRoot "CLSID\$Clsid"
Remove-QiewerRasterClassValues $classKey ([string]$installedDll) ([string]$installedVersion)

Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
public static class QiewerShellNotifyRemove {
    [DllImport("shell32.dll")]
    public static extern void SHChangeNotify(uint eventId, uint flags, IntPtr item1, IntPtr item2);
}
"@
[QiewerShellNotifyRemove]::SHChangeNotify(0x08000000, 0, [IntPtr]::Zero, [IntPtr]::Zero)

if ($installedDll -and (Test-Path -LiteralPath $installedDll)) {
    Remove-Item -LiteralPath $installedDll -Force -ErrorAction SilentlyContinue
}
$backupNames = @(
    'HadDirectOverride', 'PreviousDirectClsid', 'PreviousDirectKind', 'PreviousDirectRaw',
    'HadSystemOverride', 'PreviousSystemClsid', 'PreviousSystemKind', 'PreviousSystemRaw')
foreach ($ext in $Extensions) {
    Remove-KnownRegistryValues (Join-Path $StateRoot ("Backup\\" + $ext.TrimStart('.'))) $backupNames
}
Remove-KnownRegistryValues $StateRoot @('Version', 'InstalledDll')
Write-Host "[OK] Removed manual raster thumbnail provider without restarting Explorer."
