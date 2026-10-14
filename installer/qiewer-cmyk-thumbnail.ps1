param(
    [ValidateSet('Install', 'Uninstall', 'ModelBind', 'ModelRestore')]
    [string]$Mode = 'Install',
    [string]$DllPath = '',
    [string]$ProviderVersion = '1.25.0',
    [int]$CacheRevision = 25,
    [string]$BackupKey = '',
    [string]$HandlerKey = '',
    [string]$ExpectedClsid = ''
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
        $actualKind = $key.GetValueKind('')
        $actualValue = $key.GetValue('', $null,
            [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames)
        if ($actualKind -ne $Kind -or
            -not [System.Collections.StructuralComparisons]::StructuralEqualityComparer.Equals(
                $actualValue, $Value)) {
            throw "Registry handler default did not round-trip its saved type/data: $Path"
        }
    } finally {
        $key.Close()
    }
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
    $kindName = 'Previous' + $Prefix + 'Kind'
    $rawName = 'Previous' + $Prefix + 'Raw'
    $backup = Get-Item -LiteralPath $BackupKey -ErrorAction Stop
    try {
        if (@($backup.GetValueNames()) -contains $hadName) { return }

        $current = Get-DefaultRegistryValue $HandlerPath
        $hasPrevious = $null -ne $current -and -not (Is-QiewerClsid ([string]$current.Value))
        $backup.SetValue($hadName, [int]$(if ($hasPrevious) { 1 } else { 0 }),
            [Microsoft.Win32.RegistryValueKind]::DWord)
        foreach ($staleName in @($previousName, $kindName, $rawName)) {
            if (-not $hasPrevious -and @($backup.GetValueNames()) -contains $staleName) {
                $backup.DeleteValue($staleName, $false)
            }
        }
        if (-not $hasPrevious) { return }

        $kind = [Microsoft.Win32.RegistryValueKind]$current.Kind
        $raw = $current.Value
        if ($null -eq $raw) { $raw = [byte[]]@() }
        # Kind is metadata for the raw payload; the payload itself keeps the
        # original registry representation and DoNotExpand read semantics.
        $backup.SetValue($kindName, [string]$kind,
            [Microsoft.Win32.RegistryValueKind]::String)
        $backup.SetValue($rawName, $raw, $kind)
        # Keep the historical String field for older uninstallers. New readers
        # prefer Kind/Raw so REG_EXPAND_SZ and non-string values round-trip.
        if ($kind -eq [Microsoft.Win32.RegistryValueKind]::String -or
            $kind -eq [Microsoft.Win32.RegistryValueKind]::ExpandString) {
            $backup.SetValue($previousName, [string]$current.Value,
                [Microsoft.Win32.RegistryValueKind]::String)
        } elseif (@($backup.GetValueNames()) -contains $previousName) {
            $backup.DeleteValue($previousName, $false)
        }
    } finally {
        $backup.Close()
    }
}

function Remove-QiewerDefaultAndPruneEmptyHandler([string]$HandlerPath,
    [string]$ExpectedOwned) {
    if (-not (Test-Path -LiteralPath $HandlerPath)) { return }

    # The handler key is a shared container. Verify ownership and delete the
    # default through the same open handle, then verify it is gone. The
    # container itself is intentionally retained to avoid a prune race.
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
        $leaf = [IO.Path]::GetFileName($Value)
        return $leaf -match '^Qiewer.*Thumbnail.*\.dll$'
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

function Convert-ModelRegistryPath([string]$Path) {
    if ([string]::IsNullOrWhiteSpace($Path)) {
        throw 'Model registry path is required.'
    }
    if ($Path -match '^(?i)(HKLM|HKCU|HKCR):\\' -or
        $Path -match '^Registry::') {
        return $Path
    }
    return 'HKLM:\' + $Path.TrimStart('\')
}

function Get-ModelBackupSchema([string]$Path) {
    $empty = [pscustomobject]@{
        Exists = $false
        HasCaptured = $false
        HadPrevious = $false
        HasTyped = $false
        HasLegacy = $false
        Kind = $null
        Raw = $null
        Legacy = $null
    }
    if (-not (Test-Path -LiteralPath $Path)) { return $empty }

    $key = Get-Item -LiteralPath $Path -ErrorAction Stop
    try {
        $names = @($key.GetValueNames())
        $knownNames = @('Captured', 'HadPrevious', 'Previous',
            'PreviousKind', 'PreviousRaw')
        $hasCaptured = $names -contains 'Captured'
        if (-not $hasCaptured) {
            foreach ($name in $knownNames) {
                if ($names -contains $name) {
                    throw "Malformed model backup '$Path': Captured is missing."
                }
            }
            return [pscustomobject]@{
                Exists = $true
                HasCaptured = $false
                HadPrevious = $false
                HasTyped = $false
                HasLegacy = $false
                Kind = $null
                Raw = $null
                Legacy = $null
            }
        }

        if ($key.GetValueKind('Captured') -ne
            [Microsoft.Win32.RegistryValueKind]::DWord) {
            throw "Malformed model backup '$Path': Captured must be a DWord."
        }
        $captured = [int]$key.GetValue('Captured', $null,
            [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames)
        if ($captured -ne 1) {
            throw "Malformed model backup '$Path': Captured must equal 1."
        }
        if ($names -notcontains 'HadPrevious' -or
            $key.GetValueKind('HadPrevious') -ne
            [Microsoft.Win32.RegistryValueKind]::DWord) {
            throw "Malformed model backup '$Path': HadPrevious must be a DWord."
        }
        $hadPreviousValue = [int]$key.GetValue('HadPrevious', $null,
            [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames)
        if ($hadPreviousValue -ne 0 -and $hadPreviousValue -ne 1) {
            throw "Malformed model backup '$Path': HadPrevious must be 0 or 1."
        }

        $hasLegacy = $names -contains 'Previous'
        $hasKind = $names -contains 'PreviousKind'
        $hasRaw = $names -contains 'PreviousRaw'
        if ($hadPreviousValue -eq 0) {
            if ($hasLegacy -or $hasKind -or $hasRaw) {
                throw "Malformed model backup '$Path': no previous value may be stored when HadPrevious is 0."
            }
            return [pscustomobject]@{
                Exists = $true
                HasCaptured = $true
                HadPrevious = $false
                HasTyped = $false
                HasLegacy = $false
                Kind = $null
                Raw = $null
                Legacy = $null
            }
        }

        if ($hasKind -ne $hasRaw) {
            throw "Malformed model backup '$Path': PreviousKind and PreviousRaw must be paired."
        }

        $kind = $null
        $raw = $null
        $legacy = $null
        if ($hasKind) {
            if ($key.GetValueKind('PreviousKind') -ne
                [Microsoft.Win32.RegistryValueKind]::String) {
                throw "Malformed model backup '$Path': PreviousKind must be REG_SZ."
            }
            $kindText = [string]$key.GetValue('PreviousKind', $null,
                [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames)
            try {
                $kind = [Enum]::Parse([Microsoft.Win32.RegistryValueKind],
                    $kindText, $true)
            } catch {
                throw "Malformed model backup '$Path': invalid PreviousKind '$kindText'."
            }
            if ($kind -eq [Microsoft.Win32.RegistryValueKind]::Unknown -or
                $key.GetValueKind('PreviousRaw') -ne $kind) {
                throw "Malformed model backup '$Path': PreviousRaw type does not match PreviousKind."
            }
            $raw = $key.GetValue('PreviousRaw', $null,
                [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames)
            if ($hasLegacy) {
                if ($kind -ne [Microsoft.Win32.RegistryValueKind]::String -and
                    $kind -ne [Microsoft.Win32.RegistryValueKind]::ExpandString -or
                    $key.GetValueKind('Previous') -ne
                    [Microsoft.Win32.RegistryValueKind]::String) {
                    throw "Malformed model backup '$Path': legacy Previous conflicts with typed backup."
                }
                $legacy = [string]$key.GetValue('Previous', $null,
                    [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames)
                if ([string]$raw -cne $legacy) {
                    throw "Malformed model backup '$Path': legacy Previous does not match typed backup."
                }
            }
        } else {
            if (-not $hasLegacy -or
                $key.GetValueKind('Previous') -ne
                [Microsoft.Win32.RegistryValueKind]::String) {
                throw "Malformed model backup '$Path': typed previous data is missing."
            }
            $legacy = [string]$key.GetValue('Previous', $null,
                [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames)
        }

        return [pscustomobject]@{
            Exists = $true
            HasCaptured = $true
            HadPrevious = $true
            HasTyped = $hasKind
            HasLegacy = $hasLegacy
            Kind = $kind
            Raw = $raw
            Legacy = $legacy
        }
    } finally {
        $key.Close()
    }
}

function Invoke-ModelBind([string]$ModelBackupKey, [string]$ModelHandlerKey,
    [string]$ModelExpectedClsid) {
    $backupPath = Convert-ModelRegistryPath $ModelBackupKey
    $handlerPath = Convert-ModelRegistryPath $ModelHandlerKey
    if ([string]::IsNullOrWhiteSpace($ModelExpectedClsid)) {
        throw 'Model binding requires ExpectedClsid.'
    }

    $schema = Get-ModelBackupSchema $backupPath
    if (-not $schema.Exists) {
        New-Item -Path $backupPath -Force | Out-Null
    }
    if (-not $schema.HasCaptured) {
        $backup = Get-Item -LiteralPath $backupPath -ErrorAction Stop
        try {
            $current = Get-DefaultRegistryValue $handlerPath
            $hasPrevious = $null -ne $current
            $backup.SetValue('HadPrevious', [int]$(if ($hasPrevious) { 1 } else { 0 }),
                [Microsoft.Win32.RegistryValueKind]::DWord)
            if ($hasPrevious) {
                $kind = [Microsoft.Win32.RegistryValueKind]$current.Kind
                $raw = $current.Value
                if ($null -eq $raw) { $raw = [byte[]]@() }
                $backup.SetValue('PreviousKind', [string]$kind,
                    [Microsoft.Win32.RegistryValueKind]::String)
                $backup.SetValue('PreviousRaw', $raw, $kind)
                # Keep the old String field readable by older uninstallers.
                if ($kind -eq [Microsoft.Win32.RegistryValueKind]::String -or
                    $kind -eq [Microsoft.Win32.RegistryValueKind]::ExpandString) {
                    $backup.SetValue('Previous', [string]$current.Value,
                        [Microsoft.Win32.RegistryValueKind]::String)
                }
            }
            $backup.SetValue('Captured', 1,
                [Microsoft.Win32.RegistryValueKind]::DWord)
        } finally {
            $backup.Close()
        }
    }

    # The binding itself is always a Qiewer-owned REG_SZ CLSID value.
    Set-DefaultRegistryValue $handlerPath $ModelExpectedClsid `
        ([Microsoft.Win32.RegistryValueKind]::String) | Out-Null
}

function Invoke-ModelRestore([string]$ModelBackupKey, [string]$ModelHandlerKey,
    [string]$ModelExpectedClsid) {
    $backupPath = Convert-ModelRegistryPath $ModelBackupKey
    $handlerPath = Convert-ModelRegistryPath $ModelHandlerKey
    if ([string]::IsNullOrWhiteSpace($ModelExpectedClsid)) {
        throw 'Model restore requires ExpectedClsid.'
    }

    $schema = Get-ModelBackupSchema $backupPath
    $cleanup = $false
    try {
        $current = [string](Get-DefaultValue $handlerPath)
        if ($current -ine $ModelExpectedClsid) {
            # A later provider wins. Its value is never overwritten, while our
            # private schema fields can be retired safely.
            $cleanup = $true
            return
        }

        if ($schema.HadPrevious) {
            if ($schema.HasTyped) {
                Set-DefaultRegistryValue $handlerPath $schema.Raw $schema.Kind | Out-Null
            } elseif ($schema.HasLegacy) {
                # Legacy model backups stored only a REG_SZ Previous field.
                Set-DefaultValue $handlerPath $schema.Legacy | Out-Null
            } else {
                throw "Saved model backup is incomplete: $backupPath"
            }
        } else {
            # No prior handler was captured. Remove only the still-owned
            # Qiewer default and retain the shared handler container.
            Remove-QiewerDefaultAndPruneEmptyHandler $handlerPath $ModelExpectedClsid
        }
        $cleanup = $true
    } finally {
        if ($cleanup) {
            Remove-KnownRegistryValues $backupPath @(
                'Captured', 'HadPrevious', 'Previous', 'PreviousKind', 'PreviousRaw')
        }
    }
}

function Remove-QiewerInstallerState {
    $backupNames = @(
        'HadDirectOverride', 'PreviousDirectClsid', 'PreviousDirectKind', 'PreviousDirectRaw',
        'HadSystemOverride', 'PreviousSystemClsid', 'PreviousSystemKind', 'PreviousSystemRaw',
        'HadMachineOverride', 'PreviousClsid', 'HadSystemOverride', 'PreviousSystemClsid')
    foreach ($ext in $MigrationExtensions) {
        Remove-KnownRegistryValues (Join-Path $BackupRoot $ext.TrimStart('.')) $backupNames
    }
    Remove-KnownRegistryValues $StateRoot @(
        'Installed', 'ProviderVersion', 'ProviderClsid', 'InstalledDll', 'CacheRevision')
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
        # Historical CLSIDs remain known Qiewer identities, but their class
        # containers may have acquired third-party values or subkeys. Remove
        # only the values that still carry the Qiewer provider shape.
        Remove-QiewerRasterClassValues $legacyClassKey '' ''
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
            Remove-QiewerDefaultAndPruneEmptyHandler $handlerKey $current
        }
    }
    foreach ($legacyClsid in $PreviousQiewerClsids) {
        $legacyClassKey = Join-Path $legacyClassesRoot "CLSID\$legacyClsid"
        Remove-QiewerRasterClassValues $legacyClassKey '' ''
    }
    $legacyBackupRoot = Join-Path $legacyStateRoot 'Backup'
    $legacyBackupNames = @(
        'HadDirectOverride', 'PreviousDirectClsid', 'PreviousDirectKind', 'PreviousDirectRaw',
        'HadSystemOverride', 'PreviousSystemClsid', 'PreviousSystemKind', 'PreviousSystemRaw')
    foreach ($ext in $MigrationExtensions) {
        Remove-KnownRegistryValues (Join-Path $legacyBackupRoot $ext.TrimStart('.')) $legacyBackupNames
    }
    Remove-KnownRegistryValues $legacyStateRoot @('Version', 'InstalledDll')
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

    $hadName = 'Had' + $Prefix + 'Override'
    $previousName = 'Previous' + $Prefix + 'Clsid'
    $kindName = 'Previous' + $Prefix + 'Kind'
    $rawName = 'Previous' + $Prefix + 'Raw'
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
            try {
                $kind = [Enum]::Parse([Microsoft.Win32.RegistryValueKind], $kindText, $true)
            } catch {
                throw "Invalid saved registry value kind '$kindText' for $HandlerPath"
            }
            $raw = $backup.GetValue($rawName, $null,
                [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames)
            Set-DefaultRegistryValue $HandlerPath $raw $kind
        } elseif ($had -eq 1 -and $null -ne $backup -and
            @($backup.GetValueNames()) -contains $previousName) {
            # Legacy backups contain only a String Previous*Clsid value.
            Set-DefaultValue $HandlerPath ([string]$backup.GetValue($previousName, $null,
                [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames))
        } elseif ($had -eq 1) {
            throw "Saved handler backup is incomplete: $BackupKey ($Prefix)"
        } elseif (Test-Path -LiteralPath $HandlerPath) {
            Remove-QiewerDefaultAndPruneEmptyHandler $HandlerPath $current
        }
    } finally {
        if ($null -ne $backup) { $backup.Close() }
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
    $state = $null
    if (Test-Path -LiteralPath $StateRoot) {
        $state = Get-ItemProperty -LiteralPath $StateRoot -ErrorAction SilentlyContinue
    }
    $expectedDll = ''
    if (-not [string]::IsNullOrWhiteSpace($DllPath)) {
        $expectedDll = [IO.Path]::GetFullPath($DllPath)
    } elseif ($null -ne $state -and -not [string]::IsNullOrWhiteSpace($state.InstalledDll)) {
        $expectedDll = [IO.Path]::GetFullPath([string]$state.InstalledDll)
    }
    if (-not [string]::IsNullOrWhiteSpace($registeredDll) -and
        -not [string]::IsNullOrWhiteSpace($expectedDll)) {
        $actualDll = [IO.Path]::GetFullPath($registeredDll)
        if (-not $actualDll.Equals($expectedDll, [StringComparison]::OrdinalIgnoreCase)) {
            Write-Warning "Raster provider is now owned by another installed DLL; leaving its bindings intact: $actualDll"
            return
        }
    }

    foreach ($ext in $Extensions) { Restore-Handler $ext }

    $genericCurrent = [string](Get-DefaultValue $GenericImageHandlerPath)
    if (Is-QiewerClsid $genericCurrent) {
        Remove-QiewerDefaultAndPruneEmptyHandler $GenericImageHandlerPath $genericCurrent
    }

    $expectedVersion = if ($null -ne $state -and $null -ne $state.ProviderVersion) {
        [string]$state.ProviderVersion
    } else { $ProviderVersion }
    Remove-QiewerRasterClassValues $classKey $expectedDll $expectedVersion
    Remove-LegacyQiewerClasses
    Remove-QiewerInstallerState
    Send-ShellAssociationChanged
    Write-Host '[OK] Restored the previous raster thumbnail handler state without restarting Explorer.'
}

if ($Mode -eq 'ModelBind') {
    Invoke-ModelBind $BackupKey $HandlerKey $ExpectedClsid
    exit 0
} elseif ($Mode -eq 'ModelRestore') {
    Invoke-ModelRestore $BackupKey $HandlerKey $ExpectedClsid
    exit 0
} elseif ($Mode -eq 'Install') {
    Install-Provider
} else {
    Uninstall-Provider
}
