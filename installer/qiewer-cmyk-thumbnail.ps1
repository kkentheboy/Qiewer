param(
    [ValidateSet('Install', 'Uninstall')]
    [string]$Mode = 'Install',
    [string]$DllPath = '',
    [string]$ProviderVersion = '1.25.0',
    [int]$CacheRevision = 25
)

$ErrorActionPreference = 'Stop'
$Clsid = '{754A66FE-D13E-445B-BA7E-579086FF282B}'
$PreviousQiewerClsids = @(
    '{D6F91A44-DE6E-4D70-B1D4-B4B80BF42711}',
    '{1B35749A-E425-4093-A2B0-6105FA229688}',
    '{941ABA94-C031-4E50-8A82-438105714A7A}',
    '{C33C974B-EB69-45D6-974D-C3D46AFECA3F}',
    '{17390796-9EF2-4EB9-A67D-664188865DFD}',
    '{D8E64B27-5C92-4B95-A4E7-31B4B7F8C6A2}',
    '{9B6A81F4-1A4F-4A74-9EF9-53D9149B82C1}',
    '{32EE21D9-8A61-4EE6-B5C4-A93CA1CB682F}',
    '{F73C581D-C0AF-4EC2-99F1-F76AC82C340F}',
    '{FB62EB11-BECF-4D89-904A-1C8CEF675117}',
    '{0FE8F3A3-87CF-4EAA-8DFD-14B868FEA605}',
    '{32EEB9A8-7AEC-4C89-9FB4-631F2E130764}',
    '{F73C9AE0-41E8-4BC4-9C11-0E448E467A32}',
    '{FB62E4C3-9360-4914-9CCC-4030C76D095B}',
    '{0FE8A842-14F1-4EA5-BC48-4878229DA287}'
)
$ThumbGuid = '{E357FCCD-A995-4576-B01F-234630154E96}'
# 4.5.79 brings the JPEG family back only after the raster provider gained a
# size-independent CMYK/YCCK path. TIFF is now included because the provider
# classifies PhotometricInterpretation first: only CMYK/Separated TIFF is handled
# locally while ordinary TIFF is delegated to Microsoft's Photo provider.
$Extensions = @('.gif', '.exr', '.hdr', '.pic', '.tga', '.pxr', '.iff', '.eps', '.svg', '.jpg', '.jpeg', '.jpe', '.jfif', '.tif', '.tiff')
$RetiredExtensions = @()
$MigrationExtensions = $Extensions + $RetiredExtensions
$ClassesRoot = 'HKLM:\Software\Classes'
$GenericImageHandlerPath = Join-Path $ClassesRoot "Qiewer.Image\ShellEx\$ThumbGuid"
# Keep the historical state path so upgrades preserve the original Windows handlers.
$StateRoot = 'HKLM:\Software\Qiewer\Installer\JpegThumbnailProvider'
$BackupRoot = Join-Path $StateRoot 'Backup'

function Get-DefaultValue([string]$Path) {
    if (-not (Test-Path -LiteralPath $Path)) { return $null }
    return (Get-Item -LiteralPath $Path).GetValue('')
}

function Set-DefaultValue([string]$Path, [string]$Value) {
    New-Item -Path $Path -Force | Out-Null
    Set-Item -LiteralPath $Path -Value $Value
}

function Get-DirectHandlerPath([string]$Ext) {
    return Join-Path $ClassesRoot "$Ext\ShellEx\$ThumbGuid"
}

function Get-SystemHandlerPath([string]$Ext) {
    return Join-Path $ClassesRoot "SystemFileAssociations\$Ext\ShellEx\$ThumbGuid"
}

function Is-QiewerClsid([string]$Value) {
    if ([string]::IsNullOrWhiteSpace($Value)) { return $false }
    if ($Value -ieq $Clsid) { return $true }
    foreach ($legacyClsid in $PreviousQiewerClsids) {
        if ($Value -ieq $legacyClsid) { return $true }
    }
    return $false
}

function Save-HandlerBackup([string]$BackupKey, [string]$Prefix, [string]$HandlerPath) {
    $hadName = 'Had' + $Prefix + 'Override'
    $previousName = 'Previous' + $Prefix + 'Clsid'
    $existingBackup = Get-ItemProperty -LiteralPath $BackupKey -ErrorAction SilentlyContinue
    if ($null -ne $existingBackup -and $null -ne $existingBackup.$hadName) { return }

    $current = [string](Get-DefaultValue $HandlerPath)
    if ((Test-Path -LiteralPath $HandlerPath) -and -not (Is-QiewerClsid $current)) {
        New-ItemProperty -Path $BackupKey -Name $hadName -Value 1 -PropertyType DWord -Force | Out-Null
        if (-not [string]::IsNullOrWhiteSpace($current)) {
            New-ItemProperty -Path $BackupKey -Name $previousName -Value $current -PropertyType String -Force | Out-Null
        }
    } else {
        New-ItemProperty -Path $BackupKey -Name $hadName -Value 0 -PropertyType DWord -Force | Out-Null
    }
}

function Ensure-Backup([string]$Ext) {
    $name = $Ext.TrimStart('.')
    $backupKey = Join-Path $BackupRoot $name
    New-Item -Path $backupKey -Force | Out-Null

    # Migrate the v1.x backup schema. It stored only the SystemFileAssociations path.
    $legacy = Get-ItemProperty -LiteralPath $backupKey -ErrorAction SilentlyContinue
    if ($null -ne $legacy -and $null -ne $legacy.HadMachineOverride -and $null -eq $legacy.HadSystemOverride) {
        New-ItemProperty -Path $backupKey -Name 'HadSystemOverride' -Value ([int]$legacy.HadMachineOverride) -PropertyType DWord -Force | Out-Null
        if ($null -ne $legacy.PreviousClsid) {
            New-ItemProperty -Path $backupKey -Name 'PreviousSystemClsid' -Value ([string]$legacy.PreviousClsid) -PropertyType String -Force | Out-Null
        }
    }

    Save-HandlerBackup $backupKey 'Direct' (Get-DirectHandlerPath $Ext)
    Save-HandlerBackup $backupKey 'System' (Get-SystemHandlerPath $Ext)
}

function Test-RegistrationHealthy([string]$ExpectedDll) {
    $classKey = Join-Path $ClassesRoot "CLSID\$Clsid"
    $inprocKey = Join-Path $classKey 'InprocServer32'
    if (([string](Get-DefaultValue $inprocKey)) -ine $ExpectedDll) { return $false }
    $threading = (Get-ItemProperty -LiteralPath $inprocKey -Name 'ThreadingModel' -ErrorAction SilentlyContinue).ThreadingModel
    if ([string]$threading -ine 'Apartment') { return $false }
    if (([string](Get-DefaultValue $GenericImageHandlerPath)) -ine $Clsid) { return $false }
    foreach ($ext in $Extensions) {
        if (([string](Get-DefaultValue (Get-DirectHandlerPath $ext))) -ine $Clsid) { return $false }
        if (([string](Get-DefaultValue (Get-SystemHandlerPath $ext))) -ine $Clsid) { return $false }
    }
    return $true
}

function Remove-LegacyQiewerClasses {
    foreach ($legacyClsid in $PreviousQiewerClsids) {
        $legacyClassKey = Join-Path $ClassesRoot "CLSID\$legacyClsid"
        if (Test-Path -LiteralPath $legacyClassKey) {
            Remove-Item -LiteralPath $legacyClassKey -Recurse -Force -ErrorAction SilentlyContinue
        }
    }
}

function Migrate-LegacyPerUserFix {
    $legacyStateRoot = 'HKCU:\Software\QiewerCmykThumbnailFix'
    if (-not (Test-Path -LiteralPath $legacyStateRoot)) { return $false }

    $legacyClassesRoot = 'HKCU:\Software\Classes'
    foreach ($ext in $MigrationExtensions) {
        foreach ($prefix in @('', 'SystemFileAssociations\')) {
            $handlerKey = Join-Path $legacyClassesRoot ($prefix + "$ext\ShellEx\$ThumbGuid")
            $current = [string](Get-DefaultValue $handlerKey)
            if (-not (Is-QiewerClsid $current)) { continue }
            Remove-Item -LiteralPath $handlerKey -Recurse -Force -ErrorAction SilentlyContinue
        }
    }
    foreach ($legacyClsid in $PreviousQiewerClsids) {
        $legacyClassKey = Join-Path $legacyClassesRoot "CLSID\$legacyClsid"
        if (Test-Path -LiteralPath $legacyClassKey) {
            Remove-Item -LiteralPath $legacyClassKey -Recurse -Force -ErrorAction SilentlyContinue
        }
    }
    Remove-Item -LiteralPath $legacyStateRoot -Recurse -Force -ErrorAction SilentlyContinue
    return $true
}

function Send-ShellAssociationChanged {
    if (-not ('QiewerShellNotifyRasterThumb' -as [type])) {
        Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
public static class QiewerShellNotifyRasterThumb {
    [DllImport("shell32.dll")]
    public static extern void SHChangeNotify(uint eventId, uint flags, IntPtr item1, IntPtr item2);
}
"@
    }
    [QiewerShellNotifyRasterThumb]::SHChangeNotify(0x08000000, 0, [IntPtr]::Zero, [IntPtr]::Zero)
}

function Install-Provider {
    if ([string]::IsNullOrWhiteSpace($DllPath)) { throw 'DllPath is required.' }
    $ExpectedDll = [IO.Path]::GetFullPath($DllPath)
    if (-not (Test-Path -LiteralPath $ExpectedDll)) { throw "Raster thumbnail DLL not found: $ExpectedDll" }

    $legacyMigrated = Migrate-LegacyPerUserFix

    # Restore bindings retired by older provider revisions before applying the
    # complete current managed-extension set.
    foreach ($ext in $RetiredExtensions) {
        $retiredBackup = Join-Path $BackupRoot $ext.TrimStart('.')
        if (Test-Path -LiteralPath $retiredBackup) { Restore-Handler $ext }
    }
    foreach ($ext in $Extensions) { Ensure-Backup $ext }

    $state = $null
    if (Test-Path -LiteralPath $StateRoot) {
        $state = Get-ItemProperty -LiteralPath $StateRoot -ErrorAction SilentlyContinue
    }
    $installed = ($null -ne $state -and $null -ne $state.Installed -and [int]$state.Installed -eq 1)
    $healthy = $installed -and ([string]$state.ProviderVersion -eq $ProviderVersion) -and (Test-RegistrationHealthy $ExpectedDll)
    if ((-not $legacyMigrated) -and $healthy) {
        Write-Host "[OK] raster thumbnail provider $ProviderVersion is already active; no registry work needed."
        return
    }

    $classKey = Join-Path $ClassesRoot "CLSID\$Clsid"
    $inprocKey = Join-Path $classKey 'InprocServer32'
    Set-DefaultValue $classKey 'Qiewer Extended Raster Thumbnail Provider'
    Set-DefaultValue $inprocKey $ExpectedDll
    New-ItemProperty -LiteralPath $inprocKey -Name 'ThreadingModel' -Value 'Apartment' -PropertyType String -Force | Out-Null
    New-ItemProperty -LiteralPath $classKey -Name 'Version' -Value $ProviderVersion -PropertyType String -Force | Out-Null

    # Bind Qiewer's own shared ProgID to this provider as well. When the user's
    # UserChoice is Qiewer.Image, Shell may resolve the ProgID handler before the
    # extension handler. The provider delegates ordinary formats and TIFF back
    # to Windows, so this binding does not broaden Qiewer's custom decode scope.
    Set-DefaultValue $GenericImageHandlerPath $Clsid

    # Keep direct and SystemFileAssociations bindings too, so managed formats
    # remain owned even when another ProgID is active.
    foreach ($ext in $Extensions) {
        Set-DefaultValue (Get-DirectHandlerPath $ext) $Clsid
        Set-DefaultValue (Get-SystemHandlerPath $ext) $Clsid
    }

    if (-not (Test-RegistrationHealthy $ExpectedDll)) {
        throw 'raster thumbnail provider registry verification failed.'
    }

    New-Item -Path $StateRoot -Force | Out-Null
    New-ItemProperty -LiteralPath $StateRoot -Name 'Installed' -Value 1 -PropertyType DWord -Force | Out-Null
    New-ItemProperty -LiteralPath $StateRoot -Name 'ProviderVersion' -Value $ProviderVersion -PropertyType String -Force | Out-Null
    New-ItemProperty -LiteralPath $StateRoot -Name 'ProviderClsid' -Value $Clsid -PropertyType String -Force | Out-Null
    New-ItemProperty -LiteralPath $StateRoot -Name 'InstalledDll' -Value $ExpectedDll -PropertyType String -Force | Out-Null
    New-ItemProperty -LiteralPath $StateRoot -Name 'CacheRevision' -Value $CacheRevision -PropertyType DWord -Force | Out-Null
    # Never kill/restart Explorer from the normal installer. A new provider
    # version gets a new CLSID and side-by-side DLL path, so new cache misses
    # cannot reuse a previous COM class factory.
    # Existing visible PDF/HDR badge entries are refreshed by the installer's
    # separate current-view helper, which asks Explorer for the real icon size.
    Send-ShellAssociationChanged
    Remove-LegacyQiewerClasses
    Write-Host "[OK] Installed raster thumbnail provider $ProviderVersion without restarting Explorer."
}

function Restore-OneHandler([string]$BackupKey, [string]$Prefix, [string]$HandlerPath) {
    $current = [string](Get-DefaultValue $HandlerPath)
    if (-not (Is-QiewerClsid $current)) { return }

    $backup = $null
    if (Test-Path -LiteralPath $BackupKey) {
        $backup = Get-ItemProperty -LiteralPath $BackupKey -ErrorAction SilentlyContinue
    }
    $hadName = 'Had' + $Prefix + 'Override'
    $previousName = 'Previous' + $Prefix + 'Clsid'
    $had = 0
    if ($null -ne $backup -and $null -ne $backup.$hadName) { $had = [int]$backup.$hadName }
    if ($had -eq 1 -and $null -ne $backup.$previousName) {
        Set-DefaultValue $HandlerPath ([string]$backup.$previousName)
    } elseif (Test-Path -LiteralPath $HandlerPath) {
        Remove-Item -LiteralPath $HandlerPath -Recurse -Force
    }
}

function Restore-Handler([string]$Ext) {
    $backupKey = Join-Path $BackupRoot $Ext.TrimStart('.')
    Restore-OneHandler $backupKey 'Direct' (Get-DirectHandlerPath $Ext)
    Restore-OneHandler $backupKey 'System' (Get-SystemHandlerPath $Ext)
}

function Uninstall-Provider {
    $classKey = Join-Path $ClassesRoot "CLSID\$Clsid"
    $inprocKey = Join-Path $classKey 'InprocServer32'
    $registeredDll = [string](Get-DefaultValue $inprocKey)
    if (-not [string]::IsNullOrWhiteSpace($registeredDll) -and
        -not [string]::IsNullOrWhiteSpace($DllPath)) {
        $expectedDll = [IO.Path]::GetFullPath($DllPath)
        $actualDll = [IO.Path]::GetFullPath($registeredDll)
        if (-not $actualDll.Equals($expectedDll, [StringComparison]::OrdinalIgnoreCase)) {
            Write-Warning "Raster provider is now owned by another installed DLL; leaving its bindings intact: $actualDll"
            return
        }
    }

    foreach ($ext in $Extensions) { Restore-Handler $ext }

    $genericCurrent = [string](Get-DefaultValue $GenericImageHandlerPath)
    if (Is-QiewerClsid $genericCurrent) {
        Remove-Item -LiteralPath $GenericImageHandlerPath -Recurse -Force -ErrorAction SilentlyContinue
    }

    if (Test-Path -LiteralPath $classKey) {
        Remove-Item -LiteralPath $classKey -Recurse -Force
    }
    Remove-LegacyQiewerClasses
    if (Test-Path -LiteralPath $StateRoot) {
        Remove-Item -LiteralPath $StateRoot -Recurse -Force
    }
    Send-ShellAssociationChanged
    Write-Host '[OK] Restored the previous raster thumbnail handler state without restarting Explorer.'
}

if ($Mode -eq 'Install') {
    Install-Provider
} else {
    Uninstall-Provider
}
