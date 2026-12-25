$ErrorActionPreference = 'Stop'

$candidateRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..'))
$associationScript = Join-Path $candidateRoot 'installer\qiewer-associations.ps1'
$devSwitchScript = Join-Path $candidateRoot 'installer\qiewer-dev-switch.ps1'

function Get-ProductionFunction([string]$Path, [string]$Name) {
    $tokens = $null
    $parseErrors = $null
    $ast = [System.Management.Automation.Language.Parser]::ParseFile(
        $Path, [ref]$tokens, [ref]$parseErrors)
    if ($parseErrors.Count -ne 0) {
        throw "Could not parse ${Path}: $($parseErrors[0].Message)"
    }
    $functionAst = @($ast.FindAll({
        param($node)
        $node -is [System.Management.Automation.Language.FunctionDefinitionAst] -and
            $node.Name -eq $Name
    }, $true)) | Select-Object -First 1
    if ($null -eq $functionAst) {
        throw "Function $Name was not found in $Path"
    }
    return [scriptblock]::Create($functionAst.Extent.Text)
}

# Extract only the production functions under test. Dot-sourcing these returned
# blocks defines the functions without executing either script's top-level mode,
# registry provider setup, Add-Type declarations, or external SFTA command.
$associationAst = [System.Management.Automation.Language.Parser]::ParseFile(
    $associationScript, [ref]$null, [ref]$null)
foreach ($definition in $associationAst.FindAll({
    param($node)
    $node -is [System.Management.Automation.Language.FunctionDefinitionAst]
}, $false)) {
    . ([scriptblock]::Create($definition.Extent.Text))
}
$removeEmptyKeyBlock = Get-ProductionFunction $devSwitchScript 'Remove-EmptyDevRegistryKey'
$restoreProgIdBlock = Get-ProductionFunction $devSwitchScript 'Restore-DevProgIdEntry'
$restoreAppsBlock = Get-ProductionFunction $devSwitchScript 'Restore-DevApplicationsEntry'
. $removeEmptyKeyBlock
. $restoreProgIdBlock
. $restoreAppsBlock

$script:FakeKeys = @{}
$script:FakeReadErrors = @{}
$script:FakeWriteErrors = @{}
$script:FakeOperations = New-Object 'System.Collections.Generic.List[object]'

function Normalize-FakePath([string]$Path) {
    if ($null -eq $Path) { return '' }
    $normalized = $Path.Replace('/', '\')
    while ($normalized.Length -gt 1 -and $normalized.EndsWith('\')) {
        $normalized = $normalized.Substring(0, $normalized.Length - 1)
    }
    return $normalized.ToLowerInvariant()
}

function Add-FakeOperation([string]$Operation, [string]$Path, [string]$Name = '') {
    $script:FakeOperations.Add([pscustomobject]@{
        Operation = $Operation
        Path = $Path
        Name = $Name
    })
}

function Get-FakeKey([string]$Path) {
    $key = Normalize-FakePath $Path
    if ($script:FakeKeys.ContainsKey($key)) { return $script:FakeKeys[$key] }
    return $null
}

function Add-FakeKey([string]$Path) {
    $normalized = Normalize-FakePath $Path
    if (-not $script:FakeKeys.ContainsKey($normalized)) {
        $script:FakeKeys[$normalized] = [pscustomobject]@{
            Path = $Path
            Values = @{}
        }
    }
    return $script:FakeKeys[$normalized]
}

function Add-FakeTree([string]$Path) {
    $parts = $Path.Replace('/', '\').Split('\')
    if ($parts.Count -eq 0) { return }
    $current = $parts[0]
    [void](Add-FakeKey $current)
    for ($index = 1; $index -lt $parts.Count; ++$index) {
        $current = $current.TrimEnd('\') + '\' + $parts[$index]
        [void](Add-FakeKey $current)
    }
}

function Remove-FakeTree([string]$Path) {
    $normalized = Normalize-FakePath $Path
    $prefix = $normalized + '\'
    foreach ($key in @($script:FakeKeys.Keys)) {
        if ($key -eq $normalized -or $key.StartsWith($prefix, [StringComparison]::Ordinal)) {
            $script:FakeKeys.Remove($key)
        }
    }
}

function Set-FakeValue([string]$Path, [string]$Name, $Value) {
    $key = Add-FakeKey $Path
    $key.Values[$Name] = $Value
}

function Get-FakeValue([string]$Path, [string]$Name) {
    $key = Get-FakeKey $Path
    if ($null -eq $key -or -not $key.Values.ContainsKey($Name)) { return $null }
    return $key.Values[$Name]
}

function Reset-FakeRegistry {
    $script:FakeKeys.Clear()
    $script:FakeReadErrors.Clear()
    $script:FakeWriteErrors.Clear()
    $script:FakeOperations.Clear()
}

function New-FakeKeyObject([string]$Path) {
    $object = [pscustomobject]@{
        FakePath = $Path
        PSPath = $Path
        PSChildName = $Path.Substring($Path.LastIndexOf('\') + 1)
    }
    Add-Member -InputObject $object -MemberType ScriptMethod -Name GetValueNames -Value {
        $key = Get-FakeKey $this.FakePath
        if ($null -eq $key) { return @() }
        return @($key.Values.Keys)
    }
    return $object
}

function Join-Path {
    [CmdletBinding()]
    param(
        [Parameter(Position = 0)][string]$Path,
        [Parameter(Position = 1)][string]$ChildPath
    )
    if ([string]::IsNullOrEmpty($ChildPath)) { return $Path }
    return $Path.TrimEnd('\') + '\' + $ChildPath.TrimStart('\')
}

function Test-Path {
    [CmdletBinding()]
    param(
        [string]$LiteralPath,
        [string]$PathType
    )
    return $null -ne (Get-FakeKey $LiteralPath)
}

function Get-ItemProperty {
    [CmdletBinding()]
    param(
        [string]$LiteralPath
    )
    Add-FakeOperation 'Get-ItemProperty' $LiteralPath
    $normalized = Normalize-FakePath $LiteralPath
    if ($script:FakeReadErrors.ContainsKey($normalized)) {
        if ($ErrorActionPreference -eq 'SilentlyContinue') { return $null }
        throw "fake registry read failed: $LiteralPath"
    }
    $key = Get-FakeKey $LiteralPath
    if ($null -eq $key) {
        if ($ErrorActionPreference -eq 'SilentlyContinue') { return $null }
        throw "fake registry key missing: $LiteralPath"
    }
    $object = [pscustomobject]@{}
    foreach ($name in $key.Values.Keys) {
        Add-Member -InputObject $object -MemberType NoteProperty -Name $name -Value $key.Values[$name] -Force
    }
    return $object
}

function Get-Item {
    [CmdletBinding()]
    param(
        [string]$LiteralPath
    )
    Add-FakeOperation 'Get-Item' $LiteralPath
    $key = Get-FakeKey $LiteralPath
    if ($null -eq $key) { throw "fake registry key missing: $LiteralPath" }
    return New-FakeKeyObject $key.Path
}

function Get-ChildItem {
    [CmdletBinding()]
    param(
        [string]$LiteralPath
    )
    Add-FakeOperation 'Get-ChildItem' $LiteralPath
    $parent = Normalize-FakePath $LiteralPath
    $prefix = $parent + '\'
    $children = @{}
    foreach ($key in $script:FakeKeys.Values) {
        $normalized = Normalize-FakePath $key.Path
        if (-not $normalized.StartsWith($prefix, [StringComparison]::Ordinal)) { continue }
        $remainder = $normalized.Substring($prefix.Length)
        if ($remainder.Length -eq 0 -or $remainder.Contains('\')) { continue }
        if (-not $children.ContainsKey($normalized)) { $children[$normalized] = $key.Path }
    }
    return @($children.Values | ForEach-Object { New-FakeKeyObject $_ })
}

function Set-ItemProperty {
    [CmdletBinding()]
    param(
        [string]$LiteralPath,
        [string]$Name,
        $Value,
        [string]$Type
    )
    Add-FakeOperation 'Set-ItemProperty' $LiteralPath $Name
    $normalized = Normalize-FakePath $LiteralPath
    if ($script:FakeWriteErrors.ContainsKey($normalized)) {
        throw "fake registry write failed: $LiteralPath"
    }
    $key = Get-FakeKey $LiteralPath
    if ($null -eq $key) { throw "fake registry key missing: $LiteralPath" }
    $key.Values[$Name] = $Value
}

function New-Item {
    param([string]$Path, [switch]$Force)
    Add-FakeOperation 'New-Item' $Path
    Add-FakeTree $Path
}

function Remove-ItemProperty {
    [CmdletBinding()]
    param(
        [string]$LiteralPath,
        [string]$Name
    )
    Add-FakeOperation 'Remove-ItemProperty' $LiteralPath $Name
    $key = Get-FakeKey $LiteralPath
    if ($null -eq $key) {
        if ($ErrorActionPreference -eq 'SilentlyContinue') { return }
        throw "fake registry key missing: $LiteralPath"
    }
    if (-not $key.Values.ContainsKey($Name)) {
        if ($ErrorActionPreference -eq 'SilentlyContinue') { return }
        throw "fake registry value missing: $Name"
    }
    $key.Values.Remove($Name)
}

function Remove-DevDefaultRegistryValue([string]$Path) {
    Remove-ItemProperty -LiteralPath $Path -Name '(default)' -ErrorAction Stop
}

function Remove-Item {
    [CmdletBinding()]
    param(
        [string]$LiteralPath,
        [switch]$Recurse,
        [switch]$Force
    )
    Add-FakeOperation 'Remove-Item' $LiteralPath
    if ($null -eq (Get-FakeKey $LiteralPath)) {
        if ($ErrorActionPreference -eq 'SilentlyContinue') { return }
        throw "fake registry key missing: $LiteralPath"
    }
    if ($Recurse) {
        Remove-FakeTree $LiteralPath
    } else {
        $script:FakeKeys.Remove((Normalize-FakePath $LiteralPath))
    }
}

function Assert-True([bool]$Condition, [string]$Message) {
    if (-not $Condition) { throw "Assertion failed: $Message" }
}

function Assert-Equal($Actual, $Expected, [string]$Message) {
    if ($Actual -ne $Expected) {
        throw "Assertion failed: $Message (actual='$Actual', expected='$Expected')"
    }
}

function Assert-KeyExists([string]$Path, [string]$Message) {
    Assert-True ($null -ne (Get-FakeKey $Path)) $Message
}

function Assert-KeyMissing([string]$Path, [string]$Message) {
    Assert-True ($null -eq (Get-FakeKey $Path)) $Message
}

function Assert-NoRead([string]$Path, [string]$Message) {
    $normalized = Normalize-FakePath $Path
    $read = @($script:FakeOperations | Where-Object {
        $_.Operation -eq 'Get-ItemProperty' -and
            (Normalize-FakePath $_.Path) -eq $normalized
    })
    Assert-Equal $read.Count 0 $Message
}

$script:userChoiceRoot = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Explorer\FileExts'
$script:backupRoot = 'HKCU:\Software\Qiewer\Installer\UserChoiceBackup'
$script:reconcileStateValue = 'ReconciledDesiredChoices'
$script:openCommand = 'C:\QiewerDev\Qiewer.exe "%1"'
$script:applicationsBaseKey = 'HKCU:\Software\Classes\Applications\Qiewer.exe'

function Get-UserChoicePath([string]$Extension) {
    return (Join-Path (Join-Path $script:userChoiceRoot $Extension) 'UserChoice')
}

function Set-FTA([string]$ProgId, [string]$Extension, [switch]$NoRefresh) {
    $path = Get-UserChoicePath $Extension
    Add-FakeOperation 'Set-FTA' $path
    Set-FakeValue $path 'ProgId' $ProgId
}

function Test-RawOnlyUpgradePreservesUncheckedAssociations {
    Reset-FakeRegistry
    $script:ImageExtensions = '.nef'
    $jpgChoice = Get-UserChoicePath '.jpg'
    $jpgClass = 'HKCU:\Software\Classes\.jpg'
    $jpgBackup = Join-Path $script:backupRoot 'jpg'
    $jpgLatest = Join-Path (Join-Path $script:userChoiceRoot '.jpg') 'UserChoiceLatest'
    $devCommand = 'HKCU:\Software\Classes\Qiewer.Image\shell\open\command'
    Add-FakeTree $jpgBackup
    Set-FakeValue $jpgChoice 'ProgId' 'Qiewer.Image'
    Set-FakeValue $jpgLatest 'ProgId' 'Qiewer.Image'
    Set-FakeValue $jpgClass '(default)' 'Qiewer.Image'
    Set-FakeValue $devCommand '(default)' $script:openCommand
    Set-FakeValue $jpgBackup 'Present' 1
    Set-FakeValue $jpgBackup 'ProgId' 'Prior.PhotoApp'
    Set-FakeValue (Get-UserChoicePath '.nef') 'ProgId' 'Qiewer.Image'
    Set-FakeValue 'HKCU:\Software\Classes\.nef' '(default)' 'Qiewer.Image'

    Reconcile-ManagedAssociations
    Assert-Equal (Get-FakeValue $jpgChoice 'ProgId') 'Qiewer.Image' 'RAW-only upgrade must preserve unchecked JPG UserChoice'
    Assert-Equal (Get-FakeValue $jpgLatest 'ProgId') 'Qiewer.Image' 'Unchecked JPG compatibility choice must be retained'
    Assert-Equal (Get-FakeValue $jpgClass '(default)') 'Qiewer.Image' 'Unchecked JPG class choice must be retained'
    Assert-Equal (Get-FakeValue $jpgBackup 'ProgId') 'Prior.PhotoApp' 'The uninstall backup for unchecked JPG must be retained'
    Assert-Equal (Get-FakeValue $devCommand '(default)') $script:openCommand 'Dev open command must be retained'
    Assert-NoRead $jpgChoice 'Unselected extensions are outside the install transaction'

    $script:ImageExtensions = ''
    $script:FakeOperations.Clear()
    Reconcile-ManagedAssociations
    Assert-Equal $script:FakeOperations.Count 0 'An empty selection must leave all association state untouched'
}

function Test-F16GetCurrentChoice {
    $choicePath = Get-UserChoicePath '.psd'
    $latestPath = Join-Path (Join-Path $script:userChoiceRoot '.psd') 'UserChoiceLatest'

    Reset-FakeRegistry
    Add-FakeTree $choicePath
    Set-FakeValue $choicePath 'ProgId' 'Photoshop.Image'
    Add-FakeTree $latestPath
    Set-FakeValue $latestPath 'ProgId' 'Qiewer.PSD'
    $result = Get-CurrentChoice '.psd'
    Assert-True $result.Present 'UserChoice must remain authoritative when Latest differs'
    Assert-Equal $result.ProgId 'Photoshop.Image' 'Get-CurrentChoice must return UserChoice'
    Assert-NoRead $latestPath 'Latest must not be consulted when UserChoice is present'

    Reset-FakeRegistry
    Add-FakeTree $latestPath
    Set-FakeValue $latestPath 'ProgId' 'Qiewer.PSD'
    $result = Get-CurrentChoice '.psd'
    Assert-True (-not $result.Present) 'Missing UserChoice must remain missing'
    Assert-Equal $result.ProgId '' 'Missing UserChoice must return an empty ProgId'
    Assert-NoRead $latestPath 'Latest must not become a fallback source'

    Reset-FakeRegistry
    Add-FakeTree $choicePath
    $script:FakeReadErrors[(Normalize-FakePath $choicePath)] = $true
    Add-FakeTree $latestPath
    Set-FakeValue $latestPath 'ProgId' 'Qiewer.PSD'
    $result = Get-CurrentChoice '.psd'
    Assert-True (-not $result.Present) 'A UserChoice read error must fail closed as absent'
    Assert-Equal $result.ProgId '' 'A UserChoice read error must not expose Latest'
    Assert-NoRead $latestPath 'Latest must not be consulted after a UserChoice read error'
}

function New-DevEntry(
    [string]$ProgId,
    [bool]$BaseExisted,
    [bool]$ShellExisted,
    [bool]$OpenExisted,
    [bool]$CommandExisted,
    [string]$OriginalCommand) {
    return [pscustomobject]@{
        ProgId = $ProgId
        BaseExisted = $BaseExisted
        ShellExisted = $ShellExisted
        OpenExisted = $OpenExisted
        CommandExisted = $CommandExisted
        OriginalCommand = $OriginalCommand
    }
}

function Get-DevPaths([string]$ProgId) {
    $base = "HKCU:\Software\Classes\$ProgId"
    return [pscustomobject]@{
        Base = $base
        Shell = Join-Path $base 'shell'
        Open = Join-Path (Join-Path $base 'shell') 'open'
        Command = Join-Path (Join-Path (Join-Path $base 'shell') 'open') 'command'
    }
}

function Test-F18ExternalCommandRetained {
    Reset-FakeRegistry
    $paths = Get-DevPaths 'Qiewer.PSD'
    Add-FakeTree $paths.Command
    Set-FakeValue $paths.Command '(default)' 'Photoshop.exe "%1"'
    $entry = New-DevEntry 'Qiewer.PSD' $true $true $true $true 'Qiewer.exe "%1"'
    Restore-DevProgIdEntry $entry
    Assert-Equal (Get-FakeValue $paths.Command '(default)') 'Photoshop.exe "%1"' 'External command must be retained'
    Assert-True (-not (@($script:FakeOperations | Where-Object {
        ($_.Operation -eq 'Set-ItemProperty' -or $_.Operation -eq 'Remove-ItemProperty') -and
            (Normalize-FakePath $_.Path) -eq (Normalize-FakePath $paths.Command)
    }).Count -gt 0)) 'External command must not be rewritten or deleted'

    Reset-FakeRegistry
    Add-FakeTree $paths.Command
    Set-FakeValue $paths.Command '(default)' $script:openCommand.ToUpperInvariant()
    $entry = New-DevEntry 'Qiewer.PSD' $false $false $false $false ''
    Restore-DevProgIdEntry $entry
    Assert-Equal (Get-FakeValue $paths.Command '(default)') $script:openCommand.ToUpperInvariant() 'Ownership check must be exact'
}

function Test-F18OriginalCommandRestored {
    Reset-FakeRegistry
    $paths = Get-DevPaths 'Qiewer.AI'
    Add-FakeTree $paths.Command
    Set-FakeValue $paths.Command '(default)' $script:openCommand
    Set-FakeValue $paths.Command 'ExternalValue' 'keep-me'
    $entry = New-DevEntry 'Qiewer.AI' $true $true $true $true 'Illustrator.exe "%1"'
    Restore-DevProgIdEntry $entry
    Assert-Equal (Get-FakeValue $paths.Command '(default)') 'Illustrator.exe "%1"' 'Original command must be restored'
    Assert-Equal (Get-FakeValue $paths.Command 'ExternalValue') 'keep-me' 'Unrelated command values must remain'
}

function Test-F18OwnedDefaultRemovalAndKeyOwnership {
    Reset-FakeRegistry
    $paths = Get-DevPaths 'Qiewer.PDF'
    Add-FakeTree $paths.Command
    Set-FakeValue $paths.Command '(default)' $script:openCommand
    $entry = New-DevEntry 'Qiewer.PDF' $false $false $false $false ''
    Restore-DevProgIdEntry $entry
    Assert-KeyMissing $paths.Command 'Self-owned default removal must remove an originally absent command key'
    Assert-KeyMissing $paths.Open 'Self-owned default removal must remove an originally absent open key'
    Assert-KeyMissing $paths.Shell 'Self-owned default removal must remove an originally absent shell key'
    Assert-KeyMissing $paths.Base 'Self-owned default removal must remove an originally absent base key'

    Reset-FakeRegistry
    Add-FakeTree $paths.Command
    Set-FakeValue $paths.Command '(default)' $script:openCommand
    $entry = New-DevEntry 'Qiewer.PDF' $true $true $true $false ''
    Restore-DevProgIdEntry $entry
    Assert-KeyMissing $paths.Command 'Only the command key itself was created by the override'
    Assert-KeyExists $paths.Open 'An originally existing open key must be retained'
    Assert-KeyExists $paths.Shell 'An originally existing shell key must be retained'
    Assert-KeyExists $paths.Base 'An originally existing base key must be retained'
}

function Test-F18ExternalValuesAndSubkeysRetained {
    $paths = Get-DevPaths 'Qiewer.FBX'

    Reset-FakeRegistry
    Add-FakeTree $paths.Command
    Set-FakeValue $paths.Command '(default)' $script:openCommand
    Set-FakeValue $paths.Command 'ExternalValue' 'keep-me'
    $entry = New-DevEntry 'Qiewer.FBX' $false $false $false $false ''
    Restore-DevProgIdEntry $entry
    Assert-KeyExists $paths.Command 'External command values must retain the command key'
    Assert-KeyExists $paths.Open 'External command values must retain the open key'
    Assert-KeyExists $paths.Shell 'External command values must retain the shell key'
    Assert-KeyExists $paths.Base 'External command values must retain the base key'
    Assert-Equal (Get-FakeValue $paths.Command 'ExternalValue') 'keep-me' 'External command value must remain'

    Reset-FakeRegistry
    Add-FakeTree $paths.Command
    Set-FakeValue $paths.Command '(default)' $script:openCommand
    $externalChild = Join-Path $paths.Command 'ExternalChild'
    Add-FakeTree $externalChild
    Set-FakeValue $externalChild 'Marker' 'keep-me'
    $entry = New-DevEntry 'Qiewer.FBX' $false $false $false $false ''
    Restore-DevProgIdEntry $entry
    Assert-KeyExists $paths.Command 'External child keys must retain the command key'
    Assert-KeyExists $externalChild 'External child key must remain'
    Assert-KeyExists $paths.Open 'External child keys must retain the open key'
    Assert-KeyExists $paths.Shell 'External child keys must retain the shell key'
    Assert-KeyExists $paths.Base 'External child keys must retain the base key'
}

function Test-F18RestoreFailureRetainsBackupByTopLevelOrdering {
    Reset-FakeRegistry
    $paths = Get-DevPaths 'Qiewer.GLTF'
    Add-FakeTree $paths.Command
    Set-FakeValue $paths.Command '(default)' $script:openCommand
    $script:FakeWriteErrors[(Normalize-FakePath $paths.Command)] = $true
    $entry = New-DevEntry 'Qiewer.GLTF' $true $true $true $true 'Formal.exe "%1"'
    $failed = $false
    try {
        Restore-DevProgIdEntry $entry
    } catch {
        $failed = $true
    }
    Assert-True $failed 'A restore write failure must propagate to the Disable caller'
    Assert-Equal (Get-FakeValue $paths.Command '(default)') $script:openCommand 'Failed restore must not lose the dev command'

    $tokens = $null
    $parseErrors = $null
    $ast = [System.Management.Automation.Language.Parser]::ParseFile(
        $devSwitchScript, [ref]$tokens, [ref]$parseErrors)
    Assert-Equal $parseErrors.Count 0 'Dev switch source must remain parseable'
    $disableAst = @($ast.FindAll({
        param($node)
        $node -is [System.Management.Automation.Language.IfStatementAst] -and
            $node.Extent.Text -match '\$Mode\s*-eq\s*''Disable'''
    }, $true)) | Select-Object -First 1
    Assert-True ($null -ne $disableAst) 'Disable top-level branch must remain present'
    $disableText = $disableAst.Extent.Text
    $restoreIndex = $disableText.IndexOf('Restore-DevProgIdEntry', [StringComparison]::Ordinal)
    $removeIndex = $disableText.IndexOf('Remove-Item -LiteralPath $backupPath', [StringComparison]::Ordinal)
    $foreachIndex = $disableText.IndexOf('foreach ($entry in @($backup.Entries))', [StringComparison]::Ordinal)
    Assert-True ($restoreIndex -ge 0 -and $foreachIndex -ge 0 -and $removeIndex -gt $foreachIndex) 'Backup removal must follow the restore loop'
    $removeTail = $disableText.Substring($removeIndex)
    Assert-True ($removeTail -match '-Force\s+-ErrorAction\s+Stop') 'Backup removal must stop on failure so the backup remains retryable'
}

function Test-F18DefaultValueDeletionUsesRegistryApi {
    $sourceText = [IO.File]::ReadAllText($devSwitchScript, [Text.Encoding]::UTF8)
    Assert-True (-not ($sourceText -match "Remove-ItemProperty\b[^\r\n]*-Name\s+['""]\(default\)['""]")) `
        'Remove-ItemProperty -Name "(default)" fails on Windows PowerShell 5.1 Registry provider'
    Assert-True ($sourceText -match 'function\s+Remove-DevDefaultRegistryValue') `
        'Remove-DevDefaultRegistryValue helper must exist'
    Assert-True ($sourceText.Contains('[Microsoft.Win32.Registry]::CurrentUser.OpenSubKey($subKey, $true)')) `
        'Remove-DevDefaultRegistryValue must open HKCU subkey via .NET RegistryKey'
    Assert-True ($sourceText.Contains(".DeleteValue('', `$false)")) `
        'Remove-DevDefaultRegistryValue must delete the unnamed default value via DeleteValue'
}

function Test-F18ApplicationsCommandRestore {
    $base = $script:applicationsBaseKey
    $shell = Join-Path $base 'shell'
    $open = Join-Path $shell 'open'
    $cmd = Join-Path $open 'command'

    # Restores original custom command and preserves unrelated values.
    Reset-FakeRegistry
    Add-FakeTree $cmd
    Set-FakeValue $cmd '(default)' $script:openCommand
    Set-FakeValue $cmd 'ExternalValue' 'keep'
    $entry = New-DevEntry 'Applications\Qiewer.exe' $true $true $true $true 'OldQiewer.exe "%1"'
    Restore-DevApplicationsEntry $entry
    Assert-Equal (Get-FakeValue $cmd '(default)') 'OldQiewer.exe "%1"' 'Original Applications command must be restored'
    Assert-Equal (Get-FakeValue $cmd 'ExternalValue') 'keep' 'Unrelated Applications command value must remain'

    # Leaves a newer external command untouched.
    Reset-FakeRegistry
    Add-FakeTree $cmd
    Set-FakeValue $cmd '(default)' 'ThirdParty.exe "%1"'
    Restore-DevApplicationsEntry $entry
    Assert-Equal (Get-FakeValue $cmd '(default)') 'ThirdParty.exe "%1"' 'External Applications command must be retained'

    # Removes only created empty nodes while preserving pre-existing SupportedTypes.
    Reset-FakeRegistry
    Add-FakeTree $cmd
    Add-FakeTree (Join-Path $base 'SupportedTypes')
    Set-FakeValue $cmd '(default)' $script:openCommand
    $createdEntry = New-DevEntry 'Applications\Qiewer.exe' $true $false $false $false ''
    Restore-DevApplicationsEntry $createdEntry
    Assert-KeyMissing $cmd 'Created Applications command key must be pruned'
    Assert-KeyMissing $open 'Created Applications open key must be pruned'
    Assert-KeyMissing $shell 'Created Applications shell key must be pruned'
    Assert-KeyExists $base 'Pre-existing Applications\Qiewer.exe base key must be preserved'
}

Test-F16GetCurrentChoice
Test-RawOnlyUpgradePreservesUncheckedAssociations
Test-F18ExternalCommandRetained
Test-F18OriginalCommandRestored
Test-F18OwnedDefaultRemovalAndKeyOwnership
Test-F18ExternalValuesAndSubkeysRetained
Test-F18RestoreFailureRetainsBackupByTopLevelOrdering
Test-F18DefaultValueDeletionUsesRegistryApi
Test-F18ApplicationsCommandRestore
Write-Output 'PASS: shell recovery isolated fake-registry tests'
