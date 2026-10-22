$ErrorActionPreference = 'Stop'
$root = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..'))
$script = Join-Path $root 'installer\qiewer-dev-conversion.ps1'
$run = Join-Path $root ('out\dev-conversion-tests\' + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $run -Force | Out-Null
$state = Join-Path $run 'backup.clixml'
$store = @{}
$key = 'Software\Classes\SystemFileAssociations\.jpg\shell\QiewerQuickCompress'
$store[$key] = @{
    ''=[pscustomobject]@{Kind='ExpandString'; Data='%USERPROFILE% original label'}
    'Icon'=[pscustomobject]@{Kind='Binary'; Data=[byte[]]@(3,8,7)}
    'ThirdParty'=[pscustomobject]@{Kind='DWord'; Data=91}
}
function Need([bool]$Condition, [string]$Message) { if (-not $Condition) { throw $Message } }
$before = $store.Count
$plan = @(& $script -Mode Plan -RegistryStore $store -TestStatePath $state)
Need ($store.Count -eq $before -and -not (Test-Path -LiteralPath $state)) 'Plan must be read-only.'
Need (@($plan | Where-Object { $_ -like 'HKCU\*' }).Count -gt 2) 'Plan must list exact HKCU values.'
& $script -Mode Enable -RegistryStore $store -TestStatePath $state
Need (Test-Path -LiteralPath $state) 'Backup must exist before Enable succeeds.'
Need ($store[$key][''].Data -eq '使用 Qiewer 格式转换') 'Conversion label was not enabled.'
$exportKey = 'Software\Classes\SystemFileAssociations\.psd\shell\QiewerExportImage'
$psbExportKey = 'Software\Classes\SystemFileAssociations\.psb\shell\QiewerExportImage'
foreach ($exportVerb in @($exportKey, $psbExportKey)) {
    Need ($store[$exportVerb][''].Data -eq '导出图片') 'PSD/PSB export verb label is missing.'
    Need ($store["$exportVerb\command"][''].Data -like '* --export-psd "%1"') 'Export command is missing.'
    Need ($store["$exportVerb\DropTarget"]['Clsid'].Data -eq $store["$key\DropTarget"]['Clsid'].Data) 'Export must reuse the independent DEV transport.'
}
Need ($store[$key]['ThirdParty'].Data -eq 91) 'Enable touched an unrelated value.'
# Preserve a third-party change made after Enable, including its data kind.
$store[$key]['Icon'] = [pscustomobject]@{Kind='String'; Data='external-new-icon'}
$foreignSubkey = "$key\external"
$store[$foreignSubkey] = @{'keep'=[pscustomobject]@{Kind='String'; Data='keep'}}
$repeatRejected = $false
try { & $script -Mode Enable -RegistryStore $store -TestStatePath $state } catch { $repeatRejected = $true }
Need $repeatRejected 'Repeated Enable must not overwrite the original backup.'
& $script -Mode Disable -RegistryStore $store -TestStatePath $state
Need ($store[$key][''].Kind -eq 'ExpandString' -and $store[$key][''].Data -eq '%USERPROFILE% original label') 'Original kind/data were not restored.'
Need ($store[$key]['Icon'].Data -eq 'external-new-icon') 'Disable overwrote a third-party replacement.'
Need ($store[$key]['ThirdParty'].Data -eq 91 -and $store.ContainsKey($foreignSubkey)) 'Disable removed external content.'
Need (-not $store[$key].ContainsKey('MultiSelectModel')) 'New owned value was not removed.'
Need (-not @($store.Keys | Where-Object { $_ -like '*\LocalServer32' }).Count) 'Created LocalServer key was not pruned.'

# An all-new install restores to the exact empty simulated registry.
$empty = @{}; $emptyState = Join-Path $run 'empty.clixml'
& $script -Mode Enable -RegistryStore $empty -TestStatePath $emptyState
& $script -Mode Disable -RegistryStore $empty -TestStatePath $emptyState
Need ($empty.Count -eq 0) 'Empty-key cleanup left an owned key behind.'

# An exact conversion-only backup from an older deployment remains restorable.
$legacy = @{}; $legacyPath = Join-Path $run 'legacy.clixml'
& $script -Mode Enable -RegistryStore $legacy -TestStatePath $legacyPath
$legacyBackup = Import-Clixml -LiteralPath $legacyPath
$legacyBackup.Entries = @($legacyBackup.Entries | Where-Object { $_.Key -notlike '*\QiewerExportImage*' })
$legacyBackup.MissingNodes = @($legacyBackup.MissingNodes | Where-Object { $_ -notlike '*\QiewerExportImage*' -and
    $_ -notmatch 'SystemFileAssociations\\\.ps[db](\\shell)?$' })
$legacyBackup | Export-Clixml -LiteralPath $legacyPath -Depth 8
foreach ($entryKey in @($legacy.Keys)) {
    if ($entryKey -like '*\QiewerExportImage*' -or
        $entryKey -match 'SystemFileAssociations\\\.ps[db](\\shell)?$') { $legacy.Remove($entryKey) }
}
& $script -Mode Disable -RegistryStore $legacy -TestStatePath $legacyPath
Need ($legacy.Count -eq 0) 'The exact legacy backup did not restore cleanly.'
# A malformed backup cannot expand the write scope.
$bad = @{}; $badState = Join-Path $run 'tampered.clixml'
& $script -Mode Enable -RegistryStore $bad -TestStatePath $badState
$backup = Import-Clixml -LiteralPath $badState
$backup.Entries[0].Key = 'Software\Unrelated'
$backup | Export-Clixml -LiteralPath $badState -Depth 8
$count = $bad.Count; $rejected = $false
try { & $script -Mode Disable -RegistryStore $bad -TestStatePath $badState } catch { $rejected = $true }
Need ($rejected -and $bad.Count -eq $count -and -not $bad.ContainsKey('Software\Unrelated')) 'Tampered backup escaped its scope.'

# Reproduce a denied native process transport without starting a process or
# accessing the registry. It must report failure, never fall back to local HKCU.
& {
    function New-CimInstance {
        param($ClassName, [switch]$ClientOnly, $Property)
        return [pscustomobject]@{ShowWindow=0}
    }
    function Invoke-CimMethod {
        param($ClassName, $MethodName, $Arguments, $OperationTimeoutSec)
        Need ($ClassName -eq 'Win32_Process' -and $MethodName -eq 'Create') 'Unexpected transport call.'
        return [pscustomobject]@{ReturnValue=5; ProcessId=0}
    }
    $denied = $false
    try {
        & (Join-Path $root 'installer\qiewer-dev-conversion-desktop.ps1') -Mode Status
    } catch {
        $denied = $_.Exception.Message -like '*ReturnValue=5*no elevation or fallback*'
    }
    Need $denied 'Denied desktop transport did not fail without fallback.'
}
Write-Output 'PASS: DEV Plan + typed backup + owned rollback + third-party preservation + denied transport; no real registration.'
