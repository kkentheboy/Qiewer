param(
    # Formal setup/uninstall runs elevated when it needs to clean the machine
    # hive. The default remains the original-user shadow cleanup used during
    # install, so a normal invocation never broadens its registry scope.
    [switch]$IncludeMachineClasses,
    [ValidateSet('UserShadow', 'FormalCleanup', 'CapabilitiesCleanup')][string]$Mode = 'UserShadow',
    [string]$PlanPath = '', [string]$AppDir = '',
    [string]$ShellProviderFileName = '', [string]$RasterProviderFileName = ''
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'qiewer-registry-key.ps1')

# Qiewer owns these COM class IDs. Older installer revisions could leave a
# per-user COM registration behind. HKCR merges HKCU\Software\Classes ahead of
# HKLM\Software\Classes, so a stale user-level entry can shadow the current
# machine-wide content-hashed shell DLL even when regsvr32 succeeds.
$clsids = @(
    [pscustomobject]@{ Id = '{ACC2EEBE-219F-4BD4-871C-B2F57AEB2B61}'; Legacy = $false },
    [pscustomobject]@{ Id = '{C412FD39-2F40-4A0D-B091-924BAAA99289}'; Legacy = $true },
    [pscustomobject]@{ Id = '{A2D3C98D-1B7C-4C0C-9F4A-5C9D4D8E2B31}'; Legacy = $true },
    [pscustomobject]@{ Id = '{9D35BC11-E109-43B2-A212-DBB33846FE16}'; Legacy = $false },
    [pscustomobject]@{ Id = '{6A6A0C84-D721-4A43-B3DA-412F7A549DB2}'; Legacy = $false },
    [pscustomobject]@{ Id = '{442C9D47-882F-4106-8CC1-8B0CA58D22F8}'; Legacy = $false },
    [pscustomobject]@{ Id = '{4B109C7B-E95F-4C82-9405-65EB6DBD64C1}'; Legacy = $false },
    [pscustomobject]@{ Id = '{7E3B5D92-4C18-4A65-B3E1-9F42D8C105A3}'; Legacy = $false }
)

# Raster thumbnail providers were also registered per-user by older maintenance
# revisions. Remove only handler values that point to a Qiewer-owned CLSID so
# unrelated user thumbnail providers remain untouched.
$rasterClsids = @(
    [pscustomobject]@{ Id = '{754A66FE-D13E-445B-BA7E-579086FF282B}'; Legacy = $false },
    [pscustomobject]@{ Id = '{D6F91A44-DE6E-4D70-B1D4-B4B80BF42711}'; Legacy = $true },
    [pscustomobject]@{ Id = '{1B35749A-E425-4093-A2B0-6105FA229688}'; Legacy = $true },
    [pscustomobject]@{ Id = '{941ABA94-C031-4E50-8A82-438105714A7A}'; Legacy = $true },
    [pscustomobject]@{ Id = '{C33C974B-EB69-45D6-974D-C3D46AFECA3F}'; Legacy = $true },
    [pscustomobject]@{ Id = '{17390796-9EF2-4EB9-A67D-664188865DFD}'; Legacy = $true },
    [pscustomobject]@{ Id = '{D8E64B27-5C92-4B95-A4E7-31B4B7F8C6A2}'; Legacy = $true },
    [pscustomobject]@{ Id = '{9B6A81F4-1A4F-4A74-9EF9-53D9149B82C1}'; Legacy = $true },
    [pscustomobject]@{ Id = '{32EE21D9-8A61-4EE6-B5C4-A93CA1CB682F}'; Legacy = $true },
    [pscustomobject]@{ Id = '{F73C581D-C0AF-4EC2-99F1-F76AC82C340F}'; Legacy = $true },
    [pscustomobject]@{ Id = '{FB62EB11-BECF-4D89-904A-1C8CEF675117}'; Legacy = $true },
    [pscustomobject]@{ Id = '{0FE8F3A3-87CF-4EAA-8DFD-14B868FEA605}'; Legacy = $true },
    [pscustomobject]@{ Id = '{32EEB9A8-7AEC-4C89-9FB4-631F2E130764}'; Legacy = $true },
    [pscustomobject]@{ Id = '{F73C9AE0-41E8-4BC4-9C11-0E448E467A32}'; Legacy = $true },
    [pscustomobject]@{ Id = '{FB62E4C3-9360-4914-9CCC-4030C76D095B}'; Legacy = $true },
    [pscustomobject]@{ Id = '{0FE8A842-14F1-4EA5-BC48-4878229DA287}'; Legacy = $true }
)
$thumbGuid = '{E357FCCD-A995-4576-B01F-234630154E96}'
$rasterExtensions = @('.gif', '.jpg', '.jpeg', '.jpe', '.jfif', '.tif', '.tiff', '.exr', '.hdr', '.pic', '.tga', '.pxr', '.iff', '.eps', '.svg')
$userClassesRoot = 'Registry::HKEY_CURRENT_USER\Software\Classes'
$machineClassesRoot = 'Registry::HKEY_LOCAL_MACHINE\Software\Classes'
$legacyPhotoThumbnailClsid = '{C7657C4A-9F68-40fa-A4DF-96BC08EB3551}'

function Test-QiewerRasterClsid([string]$value) {
    if ([string]::IsNullOrWhiteSpace($value)) { return $false }
    foreach ($owned in $rasterClsids) {
        if ($value -ieq $owned.Id) { return $true }
    }
    return $false
}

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
    # Handler keys are shared containers. Verify and delete Qiewer's default
    # on the same open handle, then retain the container.
    $key = Open-QiewerWritableRegistryKey $HandlerPath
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
    if ([string]::IsNullOrWhiteSpace($Expected) -or -not (Test-Path -LiteralPath $Path)) { return $false }
    $key = Open-QiewerWritableRegistryKey $Path
    try {
        if (@($key.GetValueNames()) -notcontains $Name) { return $false }
        $kind = $key.GetValueKind($Name)
        if ($kind -ne [Microsoft.Win32.RegistryValueKind]::String -and
            $kind -ne [Microsoft.Win32.RegistryValueKind]::ExpandString) { return $false }
        $current = $key.GetValue($Name, $null,
            [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames)
        if ([string]$current -ine $Expected) { return $false }
        $key.DeleteValue($Name, $false)
        if (@($key.GetValueNames()) -contains $Name) {
            throw "Qiewer-owned registry value could not be removed: $Path [$Name]"
        }
        return $true
    } finally {
        $key.Close()
    }
}

function Remove-KnownStringValue([string]$Path, [string]$Name) {
    if (-not (Test-Path -LiteralPath $Path)) { return $false }
    $key = Open-QiewerWritableRegistryKey $Path
    try {
        if (@($key.GetValueNames()) -notcontains $Name) { return $false }
        $kind = $key.GetValueKind($Name)
        if ($kind -ne [Microsoft.Win32.RegistryValueKind]::String -and
            $kind -ne [Microsoft.Win32.RegistryValueKind]::ExpandString) { return $false }
        $key.DeleteValue($Name, $false)
        return $true
    } finally {
        $key.Close()
    }
}

function Test-QiewerShellProviderPath([string]$Value) {
    if ([string]::IsNullOrWhiteSpace($Value)) { return $false }
    try {
        return ([IO.Path]::GetFileName($Value) -match '^Qiewer.*Thumbnail.*\.dll$')
    } catch {
        return $false
    }
}

function Remove-QiewerShellClassValues([string]$ClassPath) {
    if (-not (Test-Path -LiteralPath $ClassPath)) { return }
    $inprocPath = Join-Path $ClassPath 'InprocServer32'
    $registeredDll = [string](Get-DefaultValue $inprocPath)
    if (-not (Test-QiewerShellProviderPath $registeredDll)) { return }

    foreach ($description in @(
        'Qiewer Thumbnail Provider',
        'Qiewer Image Icon Handler',
        'Qiewer 3D Model Thumbnail Provider',
        'Qiewer Compare Drop Target',
        'Qiewer Format Conversion Drop Target',
        'Qiewer Export Image Drop Target',
        'Qiewer Extended Raster Thumbnail Provider',
        'Qiewer Color Managed Raster Thumbnail Provider')) {
        Remove-RegistryStringValueIfOwned $ClassPath '' $description | Out-Null
    }
    Remove-RegistryStringValueIfOwned $inprocPath '' $registeredDll | Out-Null
    Remove-RegistryStringValueIfOwned $inprocPath 'ThreadingModel' 'Apartment' | Out-Null
    foreach ($versionName in @(
        'QiewerThumbnailVersion', 'QiewerIconHandlerVersion',
        'QiewerModelThumbnailVersion', 'QiewerCompareDropVersion',
        'QiewerFormatConversionDropVersion', 'QiewerExportImageDropVersion', 'Version')) {
        Remove-KnownStringValue $inprocPath $versionName | Out-Null
        Remove-KnownStringValue $ClassPath $versionName | Out-Null
    }
}

function Remove-QiewerCompareVerbValues([string]$VerbPath) {
    if (-not (Test-Path -LiteralPath $VerbPath)) { return }
    $owned = $false
    $owned = (Remove-RegistryStringValueIfOwned $VerbPath '' '使用 Qiewer 对比') -or $owned
    $owned = (Remove-RegistryStringValueIfOwned $VerbPath 'MultiSelectModel' 'Player') -or $owned
    $dropTarget = Join-Path $VerbPath 'DropTarget'
    $owned = (Remove-RegistryStringValueIfOwned $dropTarget 'Clsid' '{442C9D47-882F-4106-8CC1-8B0CA58D22F8}') -or $owned
    if ($owned -and (Test-Path -LiteralPath $VerbPath)) {
        $key = Open-QiewerWritableRegistryKey $VerbPath
        try {
            if (@($key.GetValueNames()) -contains 'Icon') {
                $iconKind = $key.GetValueKind('Icon')
                if ($iconKind -eq [Microsoft.Win32.RegistryValueKind]::String -or
                    $iconKind -eq [Microsoft.Win32.RegistryValueKind]::ExpandString) {
                    $icon = [string]$key.GetValue('Icon', $null,
                        [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames)
                    if ($icon -match '(?i)(^|[\\/])Qiewer\.exe,0$') {
                        $key.DeleteValue('Icon', $false)
                    }
                }
            }
        } finally {
            $key.Close()
        }
    }
}

# Remove stale Qiewer registrations only after the ownership helpers have been
# defined. PowerShell executes function declarations in source order. Setup
# normally runs this script for the original-user shadow hive; formal setup or
# uninstall can opt into the machine hive with -IncludeMachineClasses and uses
# the same owned-value helpers and identity lists.

function Expand-FormalRegistryValue([string]$Value, [string]$InstallDir,
    [string]$ShellName, [string]$RasterName) {
    return $Value.Replace('{app}', $InstallDir).
        Replace('{#ShellProviderFileName}', $ShellName).
        Replace('{#CmykThumbnailFileName}', $RasterName)
}

function Get-FormalRegistryPath($Row) {
    if ($Row.Root -eq 'HKCU') { return 'Registry::HKEY_CURRENT_USER\' + $Row.Subkey }
    if (-not $Row.Root -or $Row.Root -eq 'HKLM') { return 'Registry::HKEY_LOCAL_MACHINE\' + $Row.Subkey }
    throw "Unsupported cleanup registry root: $($Row.Root)"
}

function Remove-FormalRegistryValues($Plan, [string]$InstallDir,
    [string]$ShellName, [string]$RasterName) {
    foreach ($group in $Plan.Groups) {
        $guard = $group.Guard
        $guardPath = Get-FormalRegistryPath $guard
        if (-not (Test-Path -LiteralPath $guardPath)) { continue }
        $guardKey = Get-Item -LiteralPath $guardPath -ErrorAction Stop
        try {
            $guardName = Expand-FormalRegistryValue $guard.ValueName $InstallDir $ShellName $RasterName
            $expectedGuard = Expand-FormalRegistryValue $guard.ValueData $InstallDir $ShellName $RasterName
            foreach ($row in $group.Values) {
                # Keep the owner command/DropTarget until the last row. A later
                # takeover aborts this group's cleanup, including matching icons.
                if (@($guardKey.GetValueNames()) -notcontains $guardName -or
                    $guardKey.GetValueKind($guardName) -ne [Microsoft.Win32.RegistryValueKind]::String -or
                    [string]$guardKey.GetValue($guardName, $null,
                        [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames) -ine $expectedGuard) { break }
                $path = Get-FormalRegistryPath $row
                $valueName = Expand-FormalRegistryValue $row.ValueName $InstallDir $ShellName $RasterName
                $expected = Expand-FormalRegistryValue $row.ValueData $InstallDir $ShellName $RasterName
                if (-not (Test-Path -LiteralPath $path)) { continue }
                $key = Open-QiewerWritableRegistryKey $path
                try {
                    if (@($key.GetValueNames()) -contains $valueName -and
                        $key.GetValueKind($valueName) -eq [Microsoft.Win32.RegistryValueKind]::String -and
                        [string]$key.GetValue($valueName, $null,
                            [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames) -ieq $expected) {
                        $key.DeleteValue($valueName, $false)
                    }
                } finally { $key.Close() }
            }
        } finally { $guardKey.Close() }
    }
}

function Invoke-FormalRegistryCleanup($Plan, [string]$CleanupMode,
    [string]$InstallDir, [string]$ShellName, [string]$RasterName) {
    if ($CleanupMode -eq 'CapabilitiesCleanup') {
        $Plan = [pscustomobject]@{ Groups = $Plan.Capabilities }
    } elseif ($CleanupMode -ne 'FormalCleanup') {
        throw 'Unsupported formal registry cleanup mode'
    }
    Remove-FormalRegistryValues $Plan $InstallDir $ShellName $RasterName
}

if ($Mode -in @('FormalCleanup', 'CapabilitiesCleanup')) {
    if ([string]::IsNullOrWhiteSpace($AppDir) -or [string]::IsNullOrWhiteSpace($PlanPath) -or
        [string]::IsNullOrWhiteSpace($ShellProviderFileName) -or [string]::IsNullOrWhiteSpace($RasterProviderFileName)) {
        throw 'Formal cleanup requires the installed package registry plan and provider names'
    }
    $plan = Get-Content -LiteralPath $PlanPath -Raw -Encoding UTF8 | ConvertFrom-Json
    Invoke-FormalRegistryCleanup $plan $Mode $AppDir $ShellProviderFileName $RasterProviderFileName
    exit 0
}

function Invoke-QiewerShellCleanup([string]$ClassesRoot, [bool]$MachineRoot) {
    # The current-user shadow is cleared before COM registration and therefore
    # may remove every known Qiewer generation. The machine pass runs after
    # this install registers the current classes, so it is legacy-only and
    # never touches current classes or handler routes.
    foreach ($entry in $clsids) {
        if ($MachineRoot -and -not $entry.Legacy) { continue }
        $clsid = $entry.Id
        foreach ($classRoot in @(
            (Join-Path $ClassesRoot "CLSID\$clsid"),
            (Join-Path $ClassesRoot "Wow6432Node\CLSID\$clsid")
        )) {
            Remove-QiewerShellClassValues $classRoot
        }
    }

    if (-not $MachineRoot) {
        # Clear only stale Qiewer-owned/user-shadow values (or Qiewer's
        # historical reference to the stock Windows provider) so a later
        # binding can win. Unknown third-party values are deliberately left
        # untouched. Machine cleanup retains all current handler routes.
        $legacyGenericImageThumb = Join-Path $ClassesRoot "Qiewer.Image\ShellEx\$thumbGuid"
        if (Test-Path -LiteralPath $legacyGenericImageThumb) {
            $current = [string](Get-DefaultValue $legacyGenericImageThumb)
            if (($current -ieq $legacyPhotoThumbnailClsid) -or (Test-QiewerRasterClsid $current)) {
                Remove-QiewerDefaultAndPruneEmptyHandler $legacyGenericImageThumb $current
            }
        }

        foreach ($ext in $rasterExtensions) {
            foreach ($prefix in @('', 'SystemFileAssociations\')) {
                $handlerPath = Join-Path $ClassesRoot ($prefix + "$ext\ShellEx\$thumbGuid")
                if (-not (Test-Path -LiteralPath $handlerPath)) { continue }
                $current = [string](Get-DefaultValue $handlerPath)
                if (Test-QiewerRasterClsid $current) {
                    Remove-QiewerDefaultAndPruneEmptyHandler $handlerPath $current
                }
            }
        }
    }

    foreach ($entry in $rasterClsids) {
        if ($MachineRoot -and -not $entry.Legacy) { continue }
        $owned = $entry.Id
        foreach ($classRoot in @(
            (Join-Path $ClassesRoot "CLSID\$owned"),
            (Join-Path $ClassesRoot "Wow6432Node\CLSID\$owned")
        )) {
            Remove-QiewerShellClassValues $classRoot
        }
    }

    # Remove legacy copies of the QiewerCompare static verb as well. Current
    # releases own the verb machine-wide under SystemFileAssociations.
    $associationRoot = Join-Path $ClassesRoot 'SystemFileAssociations'
    if (Test-Path -LiteralPath $associationRoot) {
        Get-ChildItem -LiteralPath $associationRoot -ErrorAction SilentlyContinue | ForEach-Object {
            $verbPath = Join-Path -Path $_.PSPath -ChildPath 'shell\QiewerCompare'
            Remove-QiewerCompareVerbValues $verbPath
        }
    }
}

$cleanupRoots = @($userClassesRoot)
if ($IncludeMachineClasses) { $cleanupRoots += $machineClassesRoot }

foreach ($classesRoot in $cleanupRoots) {
    Invoke-QiewerShellCleanup $classesRoot ($classesRoot -eq $machineClassesRoot)
}

# Default-app ownership is intentionally untouched here. This cleanup is limited
# to stale Qiewer-owned shell/COM registrations.

exit 0
