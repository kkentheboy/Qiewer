$ErrorActionPreference = 'Stop'

# This test imports only the function definitions from the production scripts.
# Their top-level install/uninstall bodies are never executed. Registry cmdlets
# are replaced by the in-memory backend below, so the test cannot touch HKCU,
# HKLM, HKCR, or the host's real registry.

$global:FakeRegistry = @{}
$global:StrictFakeRegistryHandles = $false

function Assert-Condition([bool]$Condition, [string]$Message) {
    if (-not $Condition) { throw "ASSERT FAILED: $Message" }
}

function Reset-FakeRegistry {
    $global:FakeRegistry = @{}
}

function Ensure-FakeKey([string]$Path) {
    if (-not $global:FakeRegistry.ContainsKey($Path)) {
        $global:FakeRegistry[$Path] = [pscustomobject]@{ Values = @{} }
    }
}

function Set-FakeValue([string]$Path, [string]$Name, $Value,
    [Microsoft.Win32.RegistryValueKind]$Kind = [Microsoft.Win32.RegistryValueKind]::String) {
    Ensure-FakeKey $Path
    $global:FakeRegistry[$Path].Values[$Name] = [pscustomobject]@{
        Kind = $Kind
        Value = $Value
    }
}

function Get-FakeEntry([string]$Path, [string]$Name) {
    if (-not $global:FakeRegistry.ContainsKey($Path)) { return $null }
    return $global:FakeRegistry[$Path].Values[$Name]
}

function New-FakeRegistryKey([string]$Path, [switch]$Writable) {
    if (-not $global:FakeRegistry.ContainsKey($Path)) {
        throw "Fake registry key does not exist: $Path"
    }
    $key = [pscustomobject]@{ Path = $Path; Writable = [bool]$Writable }
    Add-Member -InputObject $key -MemberType ScriptMethod -Name GetValueNames -Value {
        if (-not $global:FakeRegistry.ContainsKey($this.Path)) { return @() }
        return [string[]]@($global:FakeRegistry[$this.Path].Values.Keys)
    }
    Add-Member -InputObject $key -MemberType ScriptMethod -Name GetValueKind -Value {
        $entry = Get-FakeEntry $this.Path ([string]$args[0])
        if ($null -eq $entry) { throw "Fake registry value does not exist: $($this.Path) [$($args[0])]" }
        return $entry.Kind
    }
    Add-Member -InputObject $key -MemberType ScriptMethod -Name GetValue -Value {
        param([string]$Name, $Default, [Microsoft.Win32.RegistryValueOptions]$Options)
        $entry = Get-FakeEntry $this.Path $Name
        if ($null -eq $entry) { return $Default }
        return $entry.Value
    }
    Add-Member -InputObject $key -MemberType ScriptMethod -Name SetValue -Value {
        param([string]$Name, $Value, [Microsoft.Win32.RegistryValueKind]$Kind)
        if (-not $this.Writable) { throw "Registry key is read-only: $($this.Path)" }
        Set-FakeValue $this.Path $Name $Value $Kind
    }
    Add-Member -InputObject $key -MemberType ScriptMethod -Name DeleteValue -Value {
        param([string]$Name, [bool]$ThrowOnMissing)
        if (-not $this.Writable) { throw "Registry key is read-only: $($this.Path)" }
        if ($global:FakeRegistry.ContainsKey($this.Path)) {
            [void]$global:FakeRegistry[$this.Path].Values.Remove($Name)
        }
    }
    Add-Member -InputObject $key -MemberType ScriptMethod -Name Close -Value { }
    return $key
}

# Shadow only the registry/file cmdlets used by the extracted helpers. The
# functions are global so production functions imported into global scope find
# them when they execute.
function global:Test-Path {
    param([string]$LiteralPath, [string]$Path)
    $candidate = if ($null -ne $LiteralPath) { $LiteralPath } else { $Path }
    return $global:FakeRegistry.ContainsKey($candidate)
}

function global:Get-Item {
    param([string]$LiteralPath, [string]$Path, [switch]$Force)
    $candidate = if ($null -ne $LiteralPath) { $LiteralPath } else { $Path }
    return New-FakeRegistryKey $candidate -Writable:(-not $global:StrictFakeRegistryHandles)
}

function global:New-Item {
    param([string]$Path, [string]$LiteralPath, [switch]$Force)
    $candidate = if ($null -ne $LiteralPath) { $LiteralPath } else { $Path }
    if ($Force -and $global:StrictFakeRegistryHandles -and $global:FakeRegistry.ContainsKey($candidate)) {
        throw "Forced key creation can overwrite shared registry data: $candidate"
    }
    Ensure-FakeKey $candidate
    return New-FakeRegistryKey $candidate
}

function global:Open-QiewerWritableRegistryKey {
    param([string]$Path, [switch]$Create)
    if ($Create) { Ensure-FakeKey $Path }
    return New-FakeRegistryKey $Path -Writable
}

function global:Set-Item {
    param([string]$LiteralPath, [string]$Path, $Value, [switch]$Force)
    $candidate = if ($null -ne $LiteralPath) { $LiteralPath } else { $Path }
    Set-FakeValue $candidate '' ([string]$Value) ([Microsoft.Win32.RegistryValueKind]::String)
    return New-FakeRegistryKey $candidate
}

function Import-ProductionFunctions([string]$Path, [string[]]$Names) {
    $tokens = $null
    $errors = $null
    $ast = [System.Management.Automation.Language.Parser]::ParseFile(
        $Path, [ref]$tokens, [ref]$errors)
    if ($errors.Count -ne 0) { throw "Could not parse production script: $Path" }
    foreach ($node in $ast.FindAll({
        param($candidate)
        $candidate -is [System.Management.Automation.Language.FunctionDefinitionAst] -and
            $Names -contains $candidate.Name
    }, $true)) {
        # The global: qualifier keeps the extracted definition available after
        # this importer returns while retaining the production body verbatim.
        $definition = $node.Extent.Text -replace
            ("^function\s+" + [regex]::Escape($node.Name)),
            ("function global:" + $node.Name)
        Invoke-Expression $definition
    }
}

function Assert-FakeValue([string]$Path, [string]$Name,
    [Microsoft.Win32.RegistryValueKind]$Kind, $Expected) {
    $entry = Get-FakeEntry $Path $Name
    Assert-Condition ($null -ne $entry) "expected value '$Name' at '$Path'"
    Assert-Condition ($entry.Kind -eq $Kind) "kind mismatch for '$Name' at '$Path'"
    $equal = [System.Collections.StructuralComparisons]::StructuralEqualityComparer.Equals(
        $entry.Value, $Expected)
    Assert-Condition $equal "payload mismatch for '$Name' at '$Path'"
}

function Assert-FakeValueMissing([string]$Path, [string]$Name) {
    Assert-Condition ($null -eq (Get-FakeEntry $Path $Name)) `
        "value '$Name' unexpectedly remains at '$Path'"
}

function Assert-Throws([scriptblock]$Action, [string]$Message) {
    $threw = $false
    try { & $Action } catch { $threw = $true }
    Assert-Condition $threw $Message
}

$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$integrated = Join-Path $root 'installer/qiewer-cmyk-thumbnail.ps1'
$manual = Join-Path $root 'tools/cmyk_thumbnail_fix/uninstall.ps1'
$shellCleanup = Join-Path $root 'installer/qiewer-shell-user-cleanup.ps1'

$global:Clsid = '{754A66FE-D13E-445B-BA7E-579086FF282B}'
$global:PreviousQiewerClsids = @('{D6F91A44-DE6E-4D70-B1D4-B4B80BF42711}')
$global:ProviderVersion = '1.25.0'

Import-ProductionFunctions $integrated @(
    'Is-QiewerClsid', 'Get-DefaultValue', 'Get-DefaultRegistryValue',
    'Set-DefaultRegistryValue', 'Set-DefaultValue',
    'Remove-QiewerDefaultAndPruneEmptyHandler',
    'Remove-RegistryStringValueIfOwned', 'Test-QiewerRasterProviderPath',
    'Remove-QiewerRasterClassValues', 'Remove-KnownRegistryValues',
    'Remove-QiewerInstallerState', 'Restore-OneHandler',
    'Convert-ModelRegistryPath', 'Get-ModelBackupSchema',
    'Invoke-ModelBind', 'Invoke-ModelRestore')

Import-ProductionFunctions $manual @(
    'Get-DefaultValue', 'Remove-QiewerDefaultAndPruneEmptyHandler',
    'Remove-RegistryStringValueIfOwned', 'Test-QiewerRasterProviderPath',
    'Remove-QiewerRasterClassValues', 'Restore-One')

Import-ProductionFunctions $shellCleanup @(
    'Get-DefaultValue', 'Remove-RegistryStringValueIfOwned',
    'Remove-KnownStringValue', 'Test-QiewerShellProviderPath',
    'Remove-QiewerShellClassValues', 'Remove-QiewerCompareVerbValues',
    'Expand-FormalRegistryValue', 'Get-FormalRegistryPath', 'Remove-FormalRegistryValues', 'Invoke-FormalRegistryCleanup',
    'Invoke-QiewerShellCleanup')

# The production script declares one identity list with a Legacy flag. The
# fake dispatch fixture carries only the current and one historical entry from
# each list, so it exercises the same branch without executing script
# top-level cleanup.
$global:clsids = @(
    [pscustomobject]@{ Id = '{ACC2EEBE-219F-4BD4-871C-B2F57AEB2B61}'; Legacy = $false },
    [pscustomobject]@{ Id = '{C412FD39-2F40-4A0D-B091-924BAAA99289}'; Legacy = $true },
    [pscustomobject]@{ Id = '{6A6A0C84-D721-4A43-B3DA-412F7A549DB2}'; Legacy = $false },
    [pscustomobject]@{ Id = '{4B109C7B-E95F-4C82-9405-65EB6DBD64C1}'; Legacy = $false }
)
$global:rasterClsids = @(
    [pscustomobject]@{ Id = '{754A66FE-D13E-445B-BA7E-579086FF282B}'; Legacy = $false },
    [pscustomobject]@{ Id = '{D6F91A44-DE6E-4D70-B1D4-B4B80BF42711}'; Legacy = $true }
)
$global:thumbGuid = '{E357FCCD-A995-4576-B01F-234630154E96}'
$global:rasterExtensions = @('.jpg')
$global:legacyPhotoThumbnailClsid = '{C7657C4A-9F68-40fa-A4DF-96BC08EB3551}'

$handler = 'HKCU:\Fake\Classes\.jpg\ShellEx\{E357FCCD-A995-4576-B01F-234630154E96}'
$backup = 'HKCU:\Fake\State\Backup\jpg'
$thirdParty = '{11111111-2222-3333-4444-555555555555}'
$qiewer = $global:Clsid

# Integrated Restore-OneHandler: exact String, REG_EXPAND_SZ and binary data
# must round-trip with their original type/payload.
Reset-FakeRegistry
Ensure-FakeKey $handler
Ensure-FakeKey $backup
Set-FakeValue $handler '' $qiewer ([Microsoft.Win32.RegistryValueKind]::String)
Set-FakeValue $backup 'HadDirectOverride' 1 ([Microsoft.Win32.RegistryValueKind]::DWord)
Set-FakeValue $backup 'PreviousDirectKind' 'String'
Set-FakeValue $backup 'PreviousDirectRaw' 'Adobe'
Restore-OneHandler $backup 'Direct' $handler
Assert-FakeValue $handler '' ([Microsoft.Win32.RegistryValueKind]::String) 'Adobe'

Reset-FakeRegistry
Ensure-FakeKey $handler
Ensure-FakeKey $backup
Set-FakeValue $handler '' $qiewer ([Microsoft.Win32.RegistryValueKind]::String)
Set-FakeValue $backup 'HadDirectOverride' 1 ([Microsoft.Win32.RegistryValueKind]::DWord)
Set-FakeValue $backup 'PreviousDirectKind' 'ExpandString'
Set-FakeValue $backup 'PreviousDirectRaw' '%QIEWER_TEST_EXPAND%'
Restore-OneHandler $backup 'Direct' $handler
Assert-FakeValue $handler '' ([Microsoft.Win32.RegistryValueKind]::ExpandString) '%QIEWER_TEST_EXPAND%'

Reset-FakeRegistry
Ensure-FakeKey $handler
Ensure-FakeKey $backup
$binary = [byte[]](0x00, 0x7f, 0xff, 0x10)
Set-FakeValue $handler '' $qiewer ([Microsoft.Win32.RegistryValueKind]::String)
Set-FakeValue $backup 'HadDirectOverride' 1 ([Microsoft.Win32.RegistryValueKind]::DWord)
Set-FakeValue $backup 'PreviousDirectKind' 'Binary'
Set-FakeValue $backup 'PreviousDirectRaw' $binary ([Microsoft.Win32.RegistryValueKind]::Binary)
Restore-OneHandler $backup 'Direct' $handler
Assert-FakeValue $handler '' ([Microsoft.Win32.RegistryValueKind]::Binary) $binary

# Missing current handler is a no-op, and a later third-party takeover blocks
# backup restoration even when the backup is present.
Reset-FakeRegistry
Ensure-FakeKey $backup
Set-FakeValue $backup 'HadDirectOverride' 1 ([Microsoft.Win32.RegistryValueKind]::DWord)
Set-FakeValue $backup 'PreviousDirectKind' 'String'
Set-FakeValue $backup 'PreviousDirectRaw' 'Adobe'
Restore-OneHandler $backup 'Direct' $handler
Assert-Condition (-not $global:FakeRegistry.ContainsKey($handler)) 'missing handler was recreated'

Reset-FakeRegistry
Ensure-FakeKey $handler
Ensure-FakeKey $backup
Set-FakeValue $handler '' $thirdParty ([Microsoft.Win32.RegistryValueKind]::String)
Set-FakeValue $backup 'HadDirectOverride' 1 ([Microsoft.Win32.RegistryValueKind]::DWord)
Set-FakeValue $backup 'PreviousDirectKind' 'String'
Set-FakeValue $backup 'PreviousDirectRaw' 'Adobe'
Restore-OneHandler $backup 'Direct' $handler
Assert-FakeValue $handler '' ([Microsoft.Win32.RegistryValueKind]::String) $thirdParty

# No-backup cleanup removes only the Qiewer default and keeps later values and
# subkeys in the shared handler container.
Reset-FakeRegistry
Ensure-FakeKey $handler
Ensure-FakeKey (Join-Path $handler 'ThirdPartySubkey')
Set-FakeValue $handler '' $qiewer ([Microsoft.Win32.RegistryValueKind]::String)
Set-FakeValue $handler 'ThirdPartyNamedValue' 'keep-me'
Restore-OneHandler $backup 'Direct' $handler
Assert-FakeValueMissing $handler ''
Assert-FakeValue $handler 'ThirdPartyNamedValue' ([Microsoft.Win32.RegistryValueKind]::String) 'keep-me'
Assert-Condition $global:FakeRegistry.ContainsKey((Join-Path $handler 'ThirdPartySubkey')) `
    'shared handler subkey was removed'

# Manual Restore-One has the same takeover guard and fixed-owner no-backup
# cleanup. A later third-party value must never be restored over.
Reset-FakeRegistry
Ensure-FakeKey $handler
Ensure-FakeKey $backup
Set-FakeValue $handler '' $thirdParty
Set-FakeValue $backup 'HadDirectOverride' 1 ([Microsoft.Win32.RegistryValueKind]::DWord)
Set-FakeValue $backup 'PreviousDirectClsid' 'Adobe'
Restore-One $backup 'Direct' $handler
Assert-FakeValue $handler '' ([Microsoft.Win32.RegistryValueKind]::String) $thirdParty

# The standalone manual Restore-One path also consumes the typed backup
# representation used by the installer path.
Reset-FakeRegistry
Ensure-FakeKey $handler
Ensure-FakeKey $backup
Set-FakeValue $handler '' $qiewer
Set-FakeValue $backup 'HadDirectOverride' 1 ([Microsoft.Win32.RegistryValueKind]::DWord)
Set-FakeValue $backup 'PreviousDirectKind' 'String'
Set-FakeValue $backup 'PreviousDirectRaw' 'Adobe'
Restore-One $backup 'Direct' $handler
Assert-FakeValue $handler '' ([Microsoft.Win32.RegistryValueKind]::String) 'Adobe'

Reset-FakeRegistry
Ensure-FakeKey $handler
Ensure-FakeKey $backup
Set-FakeValue $handler '' $qiewer
Set-FakeValue $backup 'HadDirectOverride' 1 ([Microsoft.Win32.RegistryValueKind]::DWord)
Set-FakeValue $backup 'PreviousDirectKind' 'ExpandString'
Set-FakeValue $backup 'PreviousDirectRaw' '%QIEWER_TEST_EXPAND%'
Restore-One $backup 'Direct' $handler
Assert-FakeValue $handler '' ([Microsoft.Win32.RegistryValueKind]::ExpandString) '%QIEWER_TEST_EXPAND%'

Reset-FakeRegistry
Ensure-FakeKey $handler
Ensure-FakeKey $backup
$manualBinary = [byte[]](0x00, 0x7f, 0xff, 0x10)
Set-FakeValue $handler '' $qiewer
Set-FakeValue $backup 'HadDirectOverride' 1 ([Microsoft.Win32.RegistryValueKind]::DWord)
Set-FakeValue $backup 'PreviousDirectKind' 'Binary'
Set-FakeValue $backup 'PreviousDirectRaw' $manualBinary ([Microsoft.Win32.RegistryValueKind]::Binary)
Restore-One $backup 'Direct' $handler
Assert-FakeValue $handler '' ([Microsoft.Win32.RegistryValueKind]::Binary) $manualBinary

Reset-FakeRegistry
Ensure-FakeKey $handler
Ensure-FakeKey (Join-Path $handler 'ThirdPartySubkey')
Set-FakeValue $handler '' $qiewer
Set-FakeValue $handler 'ThirdPartyNamedValue' 'keep-me'
Restore-One $backup 'Direct' $handler
Assert-FakeValueMissing $handler ''
Assert-FakeValue $handler 'ThirdPartyNamedValue' ([Microsoft.Win32.RegistryValueKind]::String) 'keep-me'
Assert-Condition $global:FakeRegistry.ContainsKey((Join-Path $handler 'ThirdPartySubkey')) `
    'manual shared handler subkey was removed'

# ModelBind/ModelRestore use the same typed raw-value storage as the raster
# helper, while keeping the old Captured/HadPrevious/Previous schema readable.
# The adapter receives one concrete handler and backup key per call, so the
# test does not create a second format list or touch the host registry.
$global:StrictFakeRegistryHandles = $true
Import-ProductionFunctions $integrated @('Remove-QiewerDefaultAndPruneEmptyHandler')
$modelHandler = 'HKLM:\Fake\Classes\.fbx\ShellEx\{E357FCCD-A995-4576-B01F-234630154E96}'
$modelBackup = 'HKLM:\Fake\Software\Qiewer\ModelThumbnailBackup\.fbx\Direct'
$modelClsid = '{6A6A0C84-D721-4A43-B3DA-412F7A549DB2}'

Reset-FakeRegistry
Ensure-FakeKey $modelHandler
Ensure-FakeKey $modelBackup
Ensure-FakeKey (Join-Path $modelBackup 'ThirdPartySubkey')
Set-FakeValue $modelHandler '' 'Adobe' ([Microsoft.Win32.RegistryValueKind]::String)
Set-FakeValue $modelHandler 'ThirdPartyHandlerValue' 'keep-me'
Ensure-FakeKey (Join-Path $modelHandler 'ThirdPartySubkey')
Set-FakeValue $modelBackup 'ThirdPartyBackupValue' 'keep-me'
Invoke-ModelBind $modelBackup $modelHandler $modelClsid
Assert-FakeValue $modelHandler '' ([Microsoft.Win32.RegistryValueKind]::String) $modelClsid
Assert-FakeValue $modelBackup 'Captured' ([Microsoft.Win32.RegistryValueKind]::DWord) 1
Assert-FakeValue $modelBackup 'HadPrevious' ([Microsoft.Win32.RegistryValueKind]::DWord) 1
Assert-FakeValue $modelBackup 'Previous' ([Microsoft.Win32.RegistryValueKind]::String) 'Adobe'
Assert-FakeValue $modelBackup 'PreviousKind' ([Microsoft.Win32.RegistryValueKind]::String) 'String'
Assert-FakeValue $modelBackup 'PreviousRaw' ([Microsoft.Win32.RegistryValueKind]::String) 'Adobe'
Invoke-ModelRestore $modelBackup $modelHandler $modelClsid
Assert-FakeValue $modelHandler '' ([Microsoft.Win32.RegistryValueKind]::String) 'Adobe'
foreach ($name in @('Captured', 'HadPrevious', 'Previous', 'PreviousKind', 'PreviousRaw')) {
    Assert-FakeValueMissing $modelBackup $name
}
Assert-FakeValue $modelBackup 'ThirdPartyBackupValue' ([Microsoft.Win32.RegistryValueKind]::String) 'keep-me'
Assert-FakeValue $modelHandler 'ThirdPartyHandlerValue' ([Microsoft.Win32.RegistryValueKind]::String) 'keep-me'
Assert-Condition $global:FakeRegistry.ContainsKey((Join-Path $modelBackup 'ThirdPartySubkey')) `
    'model backup subkey was removed'
Assert-Condition $global:FakeRegistry.ContainsKey((Join-Path $modelHandler 'ThirdPartySubkey')) `
    'model handler subkey was removed'

Reset-FakeRegistry
Ensure-FakeKey $modelHandler
Ensure-FakeKey $modelBackup
$modelExpand = '%QIEWER_MODEL_EXPAND%'
Set-FakeValue $modelHandler '' $modelExpand ([Microsoft.Win32.RegistryValueKind]::ExpandString)
Invoke-ModelBind $modelBackup $modelHandler $modelClsid
Invoke-ModelRestore $modelBackup $modelHandler $modelClsid
Assert-FakeValue $modelHandler '' ([Microsoft.Win32.RegistryValueKind]::ExpandString) $modelExpand

Reset-FakeRegistry
Ensure-FakeKey $modelHandler
Ensure-FakeKey $modelBackup
$modelBinary = [byte[]](0x00, 0x7f, 0xff, 0x10)
Set-FakeValue $modelHandler '' $modelBinary ([Microsoft.Win32.RegistryValueKind]::Binary)
Invoke-ModelBind $modelBackup $modelHandler $modelClsid
Invoke-ModelRestore $modelBackup $modelHandler $modelClsid
Assert-FakeValue $modelHandler '' ([Microsoft.Win32.RegistryValueKind]::Binary) $modelBinary

# A missing previous handler records HadPrevious=0. Restore removes only the
# still-owned model default and leaves the handler container available.
Reset-FakeRegistry
Ensure-FakeKey $modelHandler
Ensure-FakeKey $modelBackup
Invoke-ModelBind $modelBackup $modelHandler $modelClsid
Assert-FakeValue $modelBackup 'HadPrevious' ([Microsoft.Win32.RegistryValueKind]::DWord) 0
Invoke-ModelRestore $modelBackup $modelHandler $modelClsid
Assert-FakeValueMissing $modelHandler ''
Assert-FakeValueMissing $modelBackup 'Captured'

# Legacy model backups contain no typed fields. They still restore as String
# and their known fields are removed without deleting the backup container.
Reset-FakeRegistry
Ensure-FakeKey $modelHandler
Ensure-FakeKey $modelBackup
Ensure-FakeKey (Join-Path $modelBackup 'ThirdPartySubkey')
Set-FakeValue $modelBackup 'Captured' 1 ([Microsoft.Win32.RegistryValueKind]::DWord)
Set-FakeValue $modelBackup 'HadPrevious' 1 ([Microsoft.Win32.RegistryValueKind]::DWord)
Set-FakeValue $modelBackup 'Previous' 'LegacyModelProvider'
Set-FakeValue $modelBackup 'ThirdPartyBackupValue' 'keep-me'
# Retry an upgrade where the legacy backup exists but the handler default
# is missing. A second bind must keep the original saved value.
Invoke-ModelBind $modelBackup $modelHandler $modelClsid
Invoke-ModelBind $modelBackup $modelHandler $modelClsid
Assert-FakeValue $modelHandler '' ([Microsoft.Win32.RegistryValueKind]::String) $modelClsid
Assert-FakeValue $modelBackup 'Previous' ([Microsoft.Win32.RegistryValueKind]::String) 'LegacyModelProvider'
Invoke-ModelRestore $modelBackup $modelHandler $modelClsid
Assert-FakeValue $modelHandler '' ([Microsoft.Win32.RegistryValueKind]::String) 'LegacyModelProvider'
Assert-FakeValue $modelBackup 'ThirdPartyBackupValue' ([Microsoft.Win32.RegistryValueKind]::String) 'keep-me'
Assert-Condition $global:FakeRegistry.ContainsKey((Join-Path $modelBackup 'ThirdPartySubkey')) `
    'legacy model backup subkey was removed'

# A later provider takeover wins. The model backup fields are retired, but the
# third-party handler and unknown backup metadata remain untouched.
Reset-FakeRegistry
Ensure-FakeKey $modelHandler
Ensure-FakeKey $modelBackup
Set-FakeValue $modelHandler '' 'ThirdPartyModelProvider'
Set-FakeValue $modelBackup 'Captured' 1 ([Microsoft.Win32.RegistryValueKind]::DWord)
Set-FakeValue $modelBackup 'HadPrevious' 1 ([Microsoft.Win32.RegistryValueKind]::DWord)
Set-FakeValue $modelBackup 'PreviousKind' 'Binary'
Set-FakeValue $modelBackup 'PreviousRaw' $modelBinary ([Microsoft.Win32.RegistryValueKind]::Binary)
Set-FakeValue $modelBackup 'ThirdPartyBackupValue' 'keep-me'
Invoke-ModelRestore $modelBackup $modelHandler $modelClsid
Assert-FakeValue $modelHandler '' ([Microsoft.Win32.RegistryValueKind]::String) 'ThirdPartyModelProvider'
Assert-FakeValueMissing $modelBackup 'Captured'
Assert-FakeValueMissing $modelBackup 'PreviousRaw'
Assert-FakeValue $modelBackup 'ThirdPartyBackupValue' ([Microsoft.Win32.RegistryValueKind]::String) 'keep-me'

# Malformed model schema is rejected before either side is changed. A wrong
# Captured kind, Captured=0, missing/wrong HadPrevious, or an invalid typed
# payload must never be interpreted as a fresh capture or as "no previous".
Reset-FakeRegistry
Ensure-FakeKey $modelHandler
Ensure-FakeKey $modelBackup
Set-FakeValue $modelHandler '' 'OriginalModelProvider'
Set-FakeValue $modelBackup 'Captured' 'not-a-dword'
Set-FakeValue $modelBackup 'HadPrevious' 1 ([Microsoft.Win32.RegistryValueKind]::DWord)
Set-FakeValue $modelBackup 'Previous' 'saved-model'
Assert-Throws { Invoke-ModelBind $modelBackup $modelHandler $modelClsid } `
    'wrong Captured kind was accepted by ModelBind'
Assert-FakeValue $modelHandler '' ([Microsoft.Win32.RegistryValueKind]::String) 'OriginalModelProvider'
Assert-FakeValue $modelBackup 'Captured' ([Microsoft.Win32.RegistryValueKind]::String) 'not-a-dword'
Assert-FakeValue $modelBackup 'Previous' ([Microsoft.Win32.RegistryValueKind]::String) 'saved-model'

Reset-FakeRegistry
Ensure-FakeKey $modelHandler
Ensure-FakeKey $modelBackup
Set-FakeValue $modelHandler '' 'OriginalModelProvider'
Set-FakeValue $modelBackup 'Captured' 0 ([Microsoft.Win32.RegistryValueKind]::DWord)
Assert-Throws { Invoke-ModelBind $modelBackup $modelHandler $modelClsid } `
    'Captured=0 was treated as a completed ModelBind'
Assert-FakeValue $modelHandler '' ([Microsoft.Win32.RegistryValueKind]::String) 'OriginalModelProvider'
Assert-FakeValue $modelBackup 'Captured' ([Microsoft.Win32.RegistryValueKind]::DWord) 0

Reset-FakeRegistry
Ensure-FakeKey $modelHandler
Ensure-FakeKey $modelBackup
Set-FakeValue $modelHandler '' 'OriginalModelProvider'
Set-FakeValue $modelBackup 'HadPrevious' 1 ([Microsoft.Win32.RegistryValueKind]::DWord)
Set-FakeValue $modelBackup 'Previous' 'partial-capture'
Assert-Throws { Invoke-ModelBind $modelBackup $modelHandler $modelClsid } `
    'known fields without Captured were treated as a first capture'
Assert-FakeValue $modelHandler '' ([Microsoft.Win32.RegistryValueKind]::String) 'OriginalModelProvider'
Assert-FakeValue $modelBackup 'HadPrevious' ([Microsoft.Win32.RegistryValueKind]::DWord) 1
Assert-FakeValue $modelBackup 'Previous' ([Microsoft.Win32.RegistryValueKind]::String) 'partial-capture'

Reset-FakeRegistry
Ensure-FakeKey $modelHandler
Ensure-FakeKey $modelBackup
Set-FakeValue $modelHandler '' $modelClsid
Set-FakeValue $modelBackup 'Captured' 1 ([Microsoft.Win32.RegistryValueKind]::DWord)
Assert-Throws { Invoke-ModelRestore $modelBackup $modelHandler $modelClsid } `
    'missing HadPrevious was treated as no previous value'
Assert-FakeValue $modelHandler '' ([Microsoft.Win32.RegistryValueKind]::String) $modelClsid
Assert-FakeValue $modelBackup 'Captured' ([Microsoft.Win32.RegistryValueKind]::DWord) 1

Reset-FakeRegistry
Ensure-FakeKey $modelHandler
Ensure-FakeKey $modelBackup
Set-FakeValue $modelHandler '' $modelClsid
Set-FakeValue $modelBackup 'Captured' 1 ([Microsoft.Win32.RegistryValueKind]::DWord)
Set-FakeValue $modelBackup 'HadPrevious' 'not-a-dword'
Assert-Throws { Invoke-ModelRestore $modelBackup $modelHandler $modelClsid } `
    'wrong HadPrevious kind was accepted by ModelRestore'
Assert-FakeValue $modelHandler '' ([Microsoft.Win32.RegistryValueKind]::String) $modelClsid
Assert-FakeValue $modelBackup 'HadPrevious' ([Microsoft.Win32.RegistryValueKind]::String) 'not-a-dword'

Reset-FakeRegistry
Ensure-FakeKey $modelHandler
Ensure-FakeKey $modelBackup
Set-FakeValue $modelHandler '' $modelClsid
Set-FakeValue $modelBackup 'Captured' 1 ([Microsoft.Win32.RegistryValueKind]::DWord)
Set-FakeValue $modelBackup 'HadPrevious' 2 ([Microsoft.Win32.RegistryValueKind]::DWord)
Assert-Throws { Invoke-ModelRestore $modelBackup $modelHandler $modelClsid } `
    'HadPrevious=2 was accepted by ModelRestore'
Assert-FakeValue $modelHandler '' ([Microsoft.Win32.RegistryValueKind]::String) $modelClsid
Assert-FakeValue $modelBackup 'HadPrevious' ([Microsoft.Win32.RegistryValueKind]::DWord) 2

Reset-FakeRegistry
Ensure-FakeKey $modelHandler
Ensure-FakeKey $modelBackup
Set-FakeValue $modelHandler '' $modelClsid
Set-FakeValue $modelBackup 'Captured' 1 ([Microsoft.Win32.RegistryValueKind]::DWord)
Set-FakeValue $modelBackup 'HadPrevious' 1 ([Microsoft.Win32.RegistryValueKind]::DWord)
Set-FakeValue $modelBackup 'PreviousKind' 'Binary' ([Microsoft.Win32.RegistryValueKind]::DWord)
Set-FakeValue $modelBackup 'PreviousRaw' $modelBinary ([Microsoft.Win32.RegistryValueKind]::Binary)
Assert-Throws { Invoke-ModelRestore $modelBackup $modelHandler $modelClsid } `
    'non-REG_SZ PreviousKind was accepted by ModelRestore'
Assert-FakeValue $modelHandler '' ([Microsoft.Win32.RegistryValueKind]::String) $modelClsid
Assert-FakeValue $modelBackup 'PreviousKind' ([Microsoft.Win32.RegistryValueKind]::DWord) 'Binary'

Reset-FakeRegistry
Ensure-FakeKey $modelHandler
Ensure-FakeKey $modelBackup
Set-FakeValue $modelHandler '' $modelClsid
Set-FakeValue $modelBackup 'Captured' 1 ([Microsoft.Win32.RegistryValueKind]::DWord)
Set-FakeValue $modelBackup 'HadPrevious' 1 ([Microsoft.Win32.RegistryValueKind]::DWord)
Set-FakeValue $modelBackup 'PreviousKind' 'Binary'
Set-FakeValue $modelBackup 'PreviousRaw' 'not-binary'
Assert-Throws { Invoke-ModelRestore $modelBackup $modelHandler $modelClsid } `
    'PreviousRaw kind mismatch was accepted by ModelRestore'
Assert-FakeValue $modelHandler '' ([Microsoft.Win32.RegistryValueKind]::String) $modelClsid
Assert-FakeValue $modelBackup 'PreviousRaw' ([Microsoft.Win32.RegistryValueKind]::String) 'not-binary'

# Class cleanup removes only the known Qiewer values when the registered DLL
# still belongs to Qiewer, while a third-party DLL takeover preserves all
# values. This is the production helper used for current and legacy classes.
$classKey = 'HKLM:\Fake\Classes\CLSID\{754A66FE-D13E-445B-BA7E-579086FF282B}'
$inprocKey = Join-Path $classKey 'InprocServer32'
Reset-FakeRegistry
Ensure-FakeKey $classKey
Ensure-FakeKey $inprocKey
Ensure-FakeKey (Join-Path $classKey 'ThirdPartySubkey')
Set-FakeValue $classKey '' 'Qiewer Extended Raster Thumbnail Provider'
Set-FakeValue $classKey 'Version' '1.25.0'
Set-FakeValue $classKey 'ThirdPartyNamedValue' 'keep-me'
Set-FakeValue $inprocKey '' 'C:\Qiewer\QiewerImageThumbnail_1.25.0.dll'
Set-FakeValue $inprocKey 'ThreadingModel' 'Apartment'
Set-FakeValue $inprocKey 'ThirdPartyInprocValue' 'keep-me'
Remove-QiewerRasterClassValues $classKey 'C:\Qiewer\QiewerImageThumbnail_1.25.0.dll' '1.25.0' | Out-Null
Assert-FakeValueMissing $classKey ''
Assert-FakeValueMissing $classKey 'Version'
Assert-FakeValueMissing $inprocKey ''
Assert-FakeValueMissing $inprocKey 'ThreadingModel'
Assert-FakeValue $classKey 'ThirdPartyNamedValue' ([Microsoft.Win32.RegistryValueKind]::String) 'keep-me'
Assert-FakeValue $inprocKey 'ThirdPartyInprocValue' ([Microsoft.Win32.RegistryValueKind]::String) 'keep-me'
Assert-Condition $global:FakeRegistry.ContainsKey((Join-Path $classKey 'ThirdPartySubkey')) `
    'class subkey was removed'
Remove-QiewerRasterClassValues $classKey 'C:\Qiewer\QiewerImageThumbnail_1.25.0.dll' '1.25.0' | Out-Null

Reset-FakeRegistry
Ensure-FakeKey $classKey
Ensure-FakeKey $inprocKey
Set-FakeValue $classKey '' 'Qiewer Extended Raster Thumbnail Provider'
Set-FakeValue $classKey 'Version' '1.25.0'
Set-FakeValue $inprocKey '' 'C:\ThirdParty\QiewerLikeThumbnail.dll'
Set-FakeValue $inprocKey 'ThreadingModel' 'Apartment'
Remove-QiewerRasterClassValues $classKey 'C:\Qiewer\QiewerImageThumbnail_1.25.0.dll' '1.25.0' | Out-Null
Assert-FakeValue $classKey '' ([Microsoft.Win32.RegistryValueKind]::String) 'Qiewer Extended Raster Thumbnail Provider'
Assert-FakeValue $classKey 'Version' ([Microsoft.Win32.RegistryValueKind]::String) '1.25.0'
Assert-FakeValue $inprocKey '' ([Microsoft.Win32.RegistryValueKind]::String) 'C:\ThirdParty\QiewerLikeThumbnail.dll'
Assert-FakeValue $inprocKey 'ThreadingModel' ([Microsoft.Win32.RegistryValueKind]::String) 'Apartment'

# The Shell cleanup helper has the same DLL owner guard. A third-party DLL
# keeps the class description, Apartment/Version values, named values and
# subkeys intact even when the CLSID itself is one of Qiewer's old classes.
Import-ProductionFunctions $shellCleanup @('Remove-QiewerDefaultAndPruneEmptyHandler')
$shellClassKey = 'HKLM:\Fake\Classes\CLSID\{ACC2EEBE-219F-4BD4-871C-B2F57AEB2B61}'
$shellInprocKey = Join-Path $shellClassKey 'InprocServer32'
Reset-FakeRegistry
Ensure-FakeKey $shellClassKey
Ensure-FakeKey $shellInprocKey
Ensure-FakeKey (Join-Path $shellClassKey 'ThirdPartySubkey')
Set-FakeValue $shellClassKey '' 'Qiewer Thumbnail Provider'
Set-FakeValue $shellClassKey 'Version' '1.25.0'
Set-FakeValue $shellClassKey 'ThirdPartyNamedValue' 'keep-me'
Set-FakeValue $shellInprocKey '' 'C:\ThirdParty\ThirdPartyThumbnail.dll'
Set-FakeValue $shellInprocKey 'ThreadingModel' 'Apartment'
Set-FakeValue $shellInprocKey 'Version' '1.25.0'
Remove-QiewerShellClassValues $shellClassKey
Assert-FakeValue $shellClassKey '' ([Microsoft.Win32.RegistryValueKind]::String) 'Qiewer Thumbnail Provider'
Assert-FakeValue $shellClassKey 'Version' ([Microsoft.Win32.RegistryValueKind]::String) '1.25.0'
Assert-FakeValue $shellInprocKey '' ([Microsoft.Win32.RegistryValueKind]::String) 'C:\ThirdParty\ThirdPartyThumbnail.dll'
Assert-FakeValue $shellInprocKey 'ThreadingModel' ([Microsoft.Win32.RegistryValueKind]::String) 'Apartment'
Assert-FakeValue $shellInprocKey 'Version' ([Microsoft.Win32.RegistryValueKind]::String) '1.25.0'
Assert-FakeValue $shellClassKey 'ThirdPartyNamedValue' ([Microsoft.Win32.RegistryValueKind]::String) 'keep-me'
Assert-Condition $global:FakeRegistry.ContainsKey((Join-Path $shellClassKey 'ThirdPartySubkey')) `
    'Shell class subkey was removed after a third-party DLL takeover'

# The format-conversion DropTarget class follows the same per-value cleanup
# contract as the existing shell classes. A Qiewer-owned DLL permits removal
# of its description/version fields, while a third-party takeover preserves
# every value and subkey, including the new class-specific fields.
$conversionClassKey = 'HKLM:\Fake\Classes\CLSID\{4B109C7B-E95F-4C82-9405-65EB6DBD64C1}'
$conversionInprocKey = Join-Path $conversionClassKey 'InprocServer32'
Reset-FakeRegistry
Ensure-FakeKey $conversionClassKey
Ensure-FakeKey $conversionInprocKey
Ensure-FakeKey (Join-Path $conversionClassKey 'ThirdPartySubkey')
Set-FakeValue $conversionClassKey '' 'Qiewer Format Conversion Drop Target'
Set-FakeValue $conversionClassKey 'QiewerFormatConversionDropVersion' '1.25.0'
Set-FakeValue $conversionClassKey 'ThirdPartyNamedValue' 'keep-me'
Set-FakeValue $conversionInprocKey '' 'C:\Qiewer\QiewerThumbnail_1.25.0.dll'
Set-FakeValue $conversionInprocKey 'ThreadingModel' 'Apartment'
Set-FakeValue $conversionInprocKey 'QiewerFormatConversionDropVersion' '1.25.0'
Set-FakeValue $conversionInprocKey 'ThirdPartyInprocValue' 'keep-me'
Remove-QiewerShellClassValues $conversionClassKey
Assert-FakeValueMissing $conversionClassKey ''
Assert-FakeValueMissing $conversionClassKey 'QiewerFormatConversionDropVersion'
Assert-FakeValueMissing $conversionInprocKey ''
Assert-FakeValueMissing $conversionInprocKey 'ThreadingModel'
Assert-FakeValueMissing $conversionInprocKey 'QiewerFormatConversionDropVersion'
Assert-FakeValue $conversionClassKey 'ThirdPartyNamedValue' ([Microsoft.Win32.RegistryValueKind]::String) 'keep-me'
Assert-FakeValue $conversionInprocKey 'ThirdPartyInprocValue' ([Microsoft.Win32.RegistryValueKind]::String) 'keep-me'
Assert-Condition $global:FakeRegistry.ContainsKey((Join-Path $conversionClassKey 'ThirdPartySubkey')) `
    'format-conversion class subkey was removed'

Reset-FakeRegistry
Ensure-FakeKey $conversionClassKey
Ensure-FakeKey $conversionInprocKey
Ensure-FakeKey (Join-Path $conversionClassKey 'ThirdPartySubkey')
Set-FakeValue $conversionClassKey '' 'Qiewer Format Conversion Drop Target'
Set-FakeValue $conversionClassKey 'QiewerFormatConversionDropVersion' '1.25.0'
Set-FakeValue $conversionClassKey 'ThirdPartyNamedValue' 'keep-me'
Set-FakeValue $conversionInprocKey '' 'C:\ThirdParty\ThirdPartyThumbnail.dll'
Set-FakeValue $conversionInprocKey 'ThreadingModel' 'Apartment'
Set-FakeValue $conversionInprocKey 'QiewerFormatConversionDropVersion' '1.25.0'
Set-FakeValue $conversionInprocKey 'ThirdPartyInprocValue' 'keep-me'
Remove-QiewerShellClassValues $conversionClassKey
Assert-FakeValue $conversionClassKey '' ([Microsoft.Win32.RegistryValueKind]::String) 'Qiewer Format Conversion Drop Target'
Assert-FakeValue $conversionClassKey 'QiewerFormatConversionDropVersion' ([Microsoft.Win32.RegistryValueKind]::String) '1.25.0'
Assert-FakeValue $conversionInprocKey '' ([Microsoft.Win32.RegistryValueKind]::String) 'C:\ThirdParty\ThirdPartyThumbnail.dll'
Assert-FakeValue $conversionInprocKey 'ThreadingModel' ([Microsoft.Win32.RegistryValueKind]::String) 'Apartment'
Assert-FakeValue $conversionInprocKey 'QiewerFormatConversionDropVersion' ([Microsoft.Win32.RegistryValueKind]::String) '1.25.0'
Assert-FakeValue $conversionClassKey 'ThirdPartyNamedValue' ([Microsoft.Win32.RegistryValueKind]::String) 'keep-me'
Assert-FakeValue $conversionInprocKey 'ThirdPartyInprocValue' ([Microsoft.Win32.RegistryValueKind]::String) 'keep-me'
Assert-Condition $global:FakeRegistry.ContainsKey((Join-Path $conversionClassKey 'ThirdPartySubkey')) `
    'format-conversion class subkey was removed after a third-party DLL takeover'

# Machine cleanup runs after the current COM classes and handler routes are
# registered. It must process only legacy class identities while preserving
# the newly registered current classes/routes and unknown data on old classes.
$machineRoot = 'HKLM:\Fake\MachineClasses'
$currentShellClass = Join-Path $machineRoot 'CLSID\{ACC2EEBE-219F-4BD4-871C-B2F57AEB2B61}'
$currentShellInproc = Join-Path $currentShellClass 'InprocServer32'
$currentConversionClass = Join-Path $machineRoot 'CLSID\{4B109C7B-E95F-4C82-9405-65EB6DBD64C1}'
$currentConversionInproc = Join-Path $currentConversionClass 'InprocServer32'
$currentRasterClass = Join-Path $machineRoot 'CLSID\{754A66FE-D13E-445B-BA7E-579086FF282B}'
$currentRasterInproc = Join-Path $currentRasterClass 'InprocServer32'
$currentHandler = Join-Path $machineRoot '.jpg\ShellEx\{E357FCCD-A995-4576-B01F-234630154E96}'
$oldShellClass = Join-Path $machineRoot 'CLSID\{C412FD39-2F40-4A0D-B091-924BAAA99289}'
$oldShellInproc = Join-Path $oldShellClass 'InprocServer32'
$oldRasterClass = Join-Path $machineRoot 'CLSID\{D6F91A44-DE6E-4D70-B1D4-B4B80BF42711}'
$oldRasterInproc = Join-Path $oldRasterClass 'InprocServer32'
Reset-FakeRegistry
Ensure-FakeKey $currentShellClass
Ensure-FakeKey $currentShellInproc
Set-FakeValue $currentShellClass '' 'Qiewer Thumbnail Provider'
Set-FakeValue $currentShellClass 'Version' '1.25.0'
Set-FakeValue $currentShellInproc '' 'C:\Qiewer\QiewerThumbnail_current.dll'
Set-FakeValue $currentShellInproc 'ThreadingModel' 'Apartment'
Ensure-FakeKey $currentConversionClass
Ensure-FakeKey $currentConversionInproc
Set-FakeValue $currentConversionClass '' 'Qiewer Format Conversion Drop Target'
Set-FakeValue $currentConversionInproc '' 'C:\Qiewer\QiewerThumbnail_current.dll'
Set-FakeValue $currentConversionInproc 'ThreadingModel' 'Apartment'
Ensure-FakeKey $currentRasterClass
Ensure-FakeKey $currentRasterInproc
Set-FakeValue $currentRasterClass '' 'Qiewer Color Managed Raster Thumbnail Provider'
Set-FakeValue $currentRasterClass 'Version' '1.25.0'
Set-FakeValue $currentRasterInproc '' 'C:\Qiewer\QiewerImageThumbnail_1.25.0.dll'
Set-FakeValue $currentRasterInproc 'ThreadingModel' 'Apartment'
Ensure-FakeKey $currentHandler
Set-FakeValue $currentHandler '' '{754A66FE-D13E-445B-BA7E-579086FF282B}'

Ensure-FakeKey $oldShellClass
Ensure-FakeKey $oldShellInproc
Ensure-FakeKey (Join-Path $oldShellClass 'ThirdPartySubkey')
Set-FakeValue $oldShellClass '' 'Qiewer Thumbnail Provider'
Set-FakeValue $oldShellClass 'Version' '1.10.0'
Set-FakeValue $oldShellClass 'ThirdPartyNamedValue' 'keep-me'
Set-FakeValue $oldShellInproc '' 'C:\Qiewer\QiewerThumbnail_legacy.dll'
Set-FakeValue $oldShellInproc 'ThreadingModel' 'Apartment'
Set-FakeValue $oldShellInproc 'ThirdPartyInprocValue' 'keep-me'

Ensure-FakeKey $oldRasterClass
Ensure-FakeKey $oldRasterInproc
Ensure-FakeKey (Join-Path $oldRasterClass 'ThirdPartySubkey')
Set-FakeValue $oldRasterClass '' 'Qiewer Color Managed Raster Thumbnail Provider'
Set-FakeValue $oldRasterClass 'Version' '1.10.0'
Set-FakeValue $oldRasterClass 'ThirdPartyNamedValue' 'keep-me'
Set-FakeValue $oldRasterInproc '' 'C:\Qiewer\QiewerImageThumbnail_legacy.dll'
Set-FakeValue $oldRasterInproc 'ThreadingModel' 'Apartment'
Set-FakeValue $oldRasterInproc 'ThirdPartyInprocValue' 'keep-me'

Invoke-QiewerShellCleanup $machineRoot $true
Assert-FakeValue $currentShellClass '' ([Microsoft.Win32.RegistryValueKind]::String) 'Qiewer Thumbnail Provider'
Assert-FakeValue $currentShellInproc '' ([Microsoft.Win32.RegistryValueKind]::String) 'C:\Qiewer\QiewerThumbnail_current.dll'
Assert-FakeValue $currentShellInproc 'ThreadingModel' ([Microsoft.Win32.RegistryValueKind]::String) 'Apartment'
Assert-FakeValue $currentConversionClass '' ([Microsoft.Win32.RegistryValueKind]::String) 'Qiewer Format Conversion Drop Target'
Assert-FakeValue $currentConversionInproc '' ([Microsoft.Win32.RegistryValueKind]::String) 'C:\Qiewer\QiewerThumbnail_current.dll'
Assert-FakeValue $currentConversionInproc 'ThreadingModel' ([Microsoft.Win32.RegistryValueKind]::String) 'Apartment'
Assert-FakeValue $currentRasterClass '' ([Microsoft.Win32.RegistryValueKind]::String) 'Qiewer Color Managed Raster Thumbnail Provider'
Assert-FakeValue $currentRasterInproc '' ([Microsoft.Win32.RegistryValueKind]::String) 'C:\Qiewer\QiewerImageThumbnail_1.25.0.dll'
Assert-FakeValue $currentHandler '' ([Microsoft.Win32.RegistryValueKind]::String) '{754A66FE-D13E-445B-BA7E-579086FF282B}'
Assert-FakeValueMissing $oldShellClass ''
Assert-FakeValueMissing $oldShellClass 'Version'
Assert-FakeValueMissing $oldShellInproc ''
Assert-FakeValueMissing $oldShellInproc 'ThreadingModel'
Assert-FakeValue $oldShellClass 'ThirdPartyNamedValue' ([Microsoft.Win32.RegistryValueKind]::String) 'keep-me'
Assert-FakeValue $oldShellInproc 'ThirdPartyInprocValue' ([Microsoft.Win32.RegistryValueKind]::String) 'keep-me'
Assert-Condition $global:FakeRegistry.ContainsKey((Join-Path $oldShellClass 'ThirdPartySubkey')) `
    'legacy shell class subkey was removed'
Assert-FakeValueMissing $oldRasterClass ''
Assert-FakeValueMissing $oldRasterClass 'Version'
Assert-FakeValueMissing $oldRasterInproc ''
Assert-FakeValueMissing $oldRasterInproc 'ThreadingModel'
Assert-FakeValue $oldRasterClass 'ThirdPartyNamedValue' ([Microsoft.Win32.RegistryValueKind]::String) 'keep-me'
Assert-FakeValue $oldRasterInproc 'ThirdPartyInprocValue' ([Microsoft.Win32.RegistryValueKind]::String) 'keep-me'
Assert-Condition $global:FakeRegistry.ContainsKey((Join-Path $oldRasterClass 'ThirdPartySubkey')) `
    'legacy raster class subkey was removed'

# Integrated state cleanup and repeated execution remove only its known fields.
$global:MigrationExtensions = @('.jpg')
$global:BackupRoot = 'HKLM:\Fake\InstallerState\Backup'
$global:StateRoot = 'HKLM:\Fake\InstallerState'
$stateBackup = Join-Path $global:BackupRoot 'jpg'
Reset-FakeRegistry
Ensure-FakeKey $stateBackup
Ensure-FakeKey $global:StateRoot
Ensure-FakeKey (Join-Path $stateBackup 'ThirdPartySubkey')
Set-FakeValue $stateBackup 'HadDirectOverride' 1 ([Microsoft.Win32.RegistryValueKind]::DWord)
Set-FakeValue $stateBackup 'PreviousDirectRaw' 'owned'
Set-FakeValue $stateBackup 'ThirdPartyStateValue' 'keep-me'
Set-FakeValue $global:StateRoot 'Installed' 1 ([Microsoft.Win32.RegistryValueKind]::DWord)
Set-FakeValue $global:StateRoot 'ProviderVersion' '1.25.0'
Set-FakeValue $global:StateRoot 'ThirdPartyStateValue' 'keep-me'
Remove-QiewerInstallerState
Remove-QiewerInstallerState
Assert-FakeValueMissing $stateBackup 'HadDirectOverride'
Assert-FakeValueMissing $stateBackup 'PreviousDirectRaw'
Assert-FakeValueMissing $global:StateRoot 'Installed'
Assert-FakeValueMissing $global:StateRoot 'ProviderVersion'
Assert-FakeValue $stateBackup 'ThirdPartyStateValue' ([Microsoft.Win32.RegistryValueKind]::String) 'keep-me'
Assert-FakeValue $global:StateRoot 'ThirdPartyStateValue' ([Microsoft.Win32.RegistryValueKind]::String) 'keep-me'
Assert-Condition $global:FakeRegistry.ContainsKey((Join-Path $stateBackup 'ThirdPartySubkey')) `
    'state subkey was removed'

# QiewerCompare cleanup removes concrete owned verb values and preserves
# unrelated verb metadata and DropTarget subkeys.
$verb = 'HKCU:\Fake\Classes\SystemFileAssociations\.jpg\shell\QiewerCompare'
$dropTarget = Join-Path $verb 'DropTarget'
Reset-FakeRegistry
Ensure-FakeKey $verb
Ensure-FakeKey $dropTarget
Ensure-FakeKey (Join-Path $dropTarget 'ThirdPartySubkey')
Set-FakeValue $verb '' '使用 Qiewer 对比'
Set-FakeValue $verb 'MultiSelectModel' 'Player'
Set-FakeValue $verb 'Icon' 'C:\Qiewer\Qiewer.exe,0'
Set-FakeValue $verb 'ThirdPartyVerbValue' 'keep-me'
Set-FakeValue $dropTarget 'Clsid' '{442C9D47-882F-4106-8CC1-8B0CA58D22F8}'
Set-FakeValue $dropTarget 'ThirdPartyDropValue' 'keep-me'
Remove-QiewerCompareVerbValues $verb
Remove-QiewerCompareVerbValues $verb
Assert-FakeValueMissing $verb ''
Assert-FakeValueMissing $verb 'MultiSelectModel'
Assert-FakeValueMissing $verb 'Icon'
Assert-FakeValueMissing $dropTarget 'Clsid'
Assert-FakeValue $verb 'ThirdPartyVerbValue' ([Microsoft.Win32.RegistryValueKind]::String) 'keep-me'
Assert-FakeValue $dropTarget 'ThirdPartyDropValue' ([Microsoft.Win32.RegistryValueKind]::String) 'keep-me'
Assert-Condition $global:FakeRegistry.ContainsKey((Join-Path $dropTarget 'ThirdPartySubkey')) `
    'verb DropTarget subkey was removed'


# Formal installer cleanup executes the same package data derived from its
# Registry section. Seed all rows, then verify owned values only, repetition,
# a later owner command and different registry value types.
$planPath = Join-Path $root 'out/pr67-continuation/formal-registry-test-plan.json'
$plan = [IO.File]::ReadAllText($planPath) | ConvertFrom-Json
$installDir = 'C:\Fake\Qiewer'
$shellName = 'QiewerThumbnail_test.dll'
$rasterName = 'QiewerImageThumbnail_1.25.0.dll'
Reset-FakeRegistry
foreach ($group in $plan.Groups) {
    foreach ($row in $group.Values) {
        $path = (Get-FormalRegistryPath $row)
        $value = Expand-FormalRegistryValue $row.ValueData $installDir $shellName $rasterName
        $name = Expand-FormalRegistryValue $row.ValueName $installDir $shellName $rasterName
        Set-FakeValue $path $name $value
        Set-FakeValue $path 'ThirdPartyNamedValue' 'keep'
        Ensure-FakeKey ($path + '\ThirdPartySubkey')
    }
}
Remove-FormalRegistryValues $plan $installDir $shellName $rasterName
Remove-FormalRegistryValues $plan $installDir $shellName $rasterName
foreach ($group in $plan.Groups) {
    foreach ($row in $group.Values) {
        $path = (Get-FormalRegistryPath $row)
        $name = Expand-FormalRegistryValue $row.ValueName $installDir $shellName $rasterName
        Assert-FakeValueMissing $path $name
        Assert-FakeValue $path 'ThirdPartyNamedValue' ([Microsoft.Win32.RegistryValueKind]::String) 'keep'
        Assert-Condition $global:FakeRegistry.ContainsKey($path + '\ThirdPartySubkey') 'formal cleanup removed shared subkey'
    }
}
$group = $plan.Groups | Where-Object { $_.Guard.Subkey -like '*\command' } | Select-Object -First 1
Reset-FakeRegistry
foreach ($row in $group.Values) {
    Set-FakeValue ((Get-FormalRegistryPath $row)) $row.ValueName `
        (Expand-FormalRegistryValue $row.ValueData $installDir $shellName $rasterName)
}
Set-FakeValue ((Get-FormalRegistryPath $group.Guard)) $group.Guard.ValueName 'ThirdParty.exe %1'
Remove-FormalRegistryValues ([pscustomobject]@{ Groups = @($group) }) $installDir $shellName $rasterName
foreach ($row in $group.Values) {
    Assert-Condition ($null -ne (Get-FakeEntry ((Get-FormalRegistryPath $row)) $row.ValueName)) `
        'formal cleanup erased later owner or its shared metadata'
}
Reset-FakeRegistry
$row = $plan.Groups[0].Values[0]
$path = (Get-FormalRegistryPath $row)
Set-FakeValue $path $row.ValueName ([byte[]](0, 1, 255)) ([Microsoft.Win32.RegistryValueKind]::Binary)
Remove-FormalRegistryValues ([pscustomobject]@{ Groups = @([pscustomobject]@{ Guard = $row; Values = @($row) }) }) `
    $installDir $shellName $rasterName
Assert-FakeValue $path $row.ValueName ([Microsoft.Win32.RegistryValueKind]::Binary) ([byte[]](0, 1, 255))


# Unknown capability names are not ours merely because their data matches.
$capabilityPath = 'Registry::HKEY_LOCAL_MACHINE\Software\Qiewer\Capabilities\FileAssociations'
Reset-FakeRegistry
foreach ($group in $plan.Capabilities) {
    $row = $group.Guard
    Set-FakeValue $capabilityPath $row.ValueName $row.ValueData
}
Set-FakeValue $capabilityPath 'ThirdPartyNamedValue' 'Qiewer.Image'
Set-FakeValue $capabilityPath '.third-party-format' 'Qiewer.Image'
Ensure-FakeKey ($capabilityPath + '\ThirdPartySubkey')
# A known name whose value was taken over is also preserved.
$takenOver = $plan.Capabilities[0].Guard.ValueName
Set-FakeValue $capabilityPath $takenOver 'ThirdParty.ProgId'
Invoke-FormalRegistryCleanup $plan 'CapabilitiesCleanup' $installDir $shellName $rasterName
foreach ($group in $plan.Capabilities) {
    $name = $group.Guard.ValueName
    if ($name -eq $takenOver) { continue }
    Assert-FakeValueMissing $capabilityPath $name
}
Assert-FakeValue $capabilityPath $takenOver ([Microsoft.Win32.RegistryValueKind]::String) 'ThirdParty.ProgId'
Assert-FakeValue $capabilityPath 'ThirdPartyNamedValue' ([Microsoft.Win32.RegistryValueKind]::String) 'Qiewer.Image'
Assert-FakeValue $capabilityPath '.third-party-format' ([Microsoft.Win32.RegistryValueKind]::String) 'Qiewer.Image'
Assert-Condition $global:FakeRegistry.ContainsKey($capabilityPath + '\ThirdPartySubkey') 'capability cleanup removed shared subkey'

# A later third-party ProgID thumbnail handler must never be removed.
Reset-FakeRegistry
$handlerGroup = $plan.Groups | Where-Object { $_.Guard.Root -eq 'HKLM' -and $_.Guard.Subkey -like '*Qiewer.PSD\ShellEx\*' } | Select-Object -First 1
Assert-Condition ($null -ne $handlerGroup) 'missing dynamic ProgID cleanup group'
$handlerPath = Get-FormalRegistryPath $handlerGroup.Guard
Set-FakeValue $handlerPath '' '{00000000-1111-2222-3333-444444444444}'
Set-FakeValue $handlerPath 'ThirdPartyValue' 'keep'
Remove-FormalRegistryValues ([pscustomobject]@{ Groups = @($handlerGroup) }) $installDir $shellName $rasterName
Assert-FakeValue $handlerPath '' ([Microsoft.Win32.RegistryValueKind]::String) '{00000000-1111-2222-3333-444444444444}'
Assert-FakeValue $handlerPath 'ThirdPartyValue' ([Microsoft.Win32.RegistryValueKind]::String) 'keep'
# MuiCache ownership includes the expanded install path in the value name.
Reset-FakeRegistry
$muiGroup = $plan.Groups | Where-Object { $_.Guard.Subkey -like '*\MuiCache' } | Select-Object -First 1
Assert-Condition ($null -ne $muiGroup) 'missing MuiCache cleanup group'
$muiPath = Get-FormalRegistryPath $muiGroup.Guard
$muiName = Expand-FormalRegistryValue $muiGroup.Guard.ValueName $installDir $shellName $rasterName
Assert-Condition ($muiName -eq ($installDir + '\Qiewer.exe.FriendlyAppName')) 'wrong MuiCache expanded name'
Set-FakeValue $muiPath $muiName 'ThirdParty name'
Set-FakeValue $muiPath 'C:\Other\Qiewer.exe.FriendlyAppName' 'Qiewer'
Remove-FormalRegistryValues ([pscustomobject]@{ Groups = @($muiGroup) }) $installDir $shellName $rasterName
Assert-FakeValue $muiPath $muiName ([Microsoft.Win32.RegistryValueKind]::String) 'ThirdParty name'
Set-FakeValue $muiPath $muiName 'Qiewer'
Remove-FormalRegistryValues ([pscustomobject]@{ Groups = @($muiGroup) }) $installDir $shellName $rasterName
Assert-FakeValueMissing $muiPath $muiName
Assert-FakeValue $muiPath 'C:\Other\Qiewer.exe.FriendlyAppName' ([Microsoft.Win32.RegistryValueKind]::String) 'Qiewer'
Write-Output 'SHELL RESTORE BEHAVIOR PASS (fake registry; production helpers executed)'
