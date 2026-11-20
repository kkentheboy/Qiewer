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
$psdOpen = 'Software\Classes\SystemFileAssociations\.psd\shell\QiewerOpen'
$psbOpen = 'Software\Classes\SystemFileAssociations\.psb\shell\QiewerOpen'
$psdShell = 'Software\Classes\SystemFileAssociations\.psd\shell'
$psbShell = 'Software\Classes\SystemFileAssociations\.psb\shell'
$store[$psdShell] = @{
    ''=[pscustomobject]@{Kind='ExpandString'; Data='%PREVIOUS_VERB_ORDER%'}
}
$store[$psdOpen] = @{
    'Position'=[pscustomobject]@{Kind='ExpandString'; Data='%QIEWER_PREVIOUS_POSITION%'}
    'ThirdParty'=[pscustomobject]@{Kind='String'; Data='keep-open'}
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
$aiExportKey = 'Software\Classes\SystemFileAssociations\.ai\shell\QiewerExportImage'
$cr3ExportKey = 'Software\Classes\SystemFileAssociations\.cr3\shell\QiewerExportImage'
foreach ($exportVerb in @($exportKey, $psbExportKey, $aiExportKey, $cr3ExportKey)) {
    Need ($store[$exportVerb][''].Data -eq '导出图片') 'Export verb label is missing.'
    Need ($store["$exportVerb\command"][''].Data -like '* --export-image "%1"') 'Export command is missing.'
    Need ($store["$exportVerb\DropTarget"]['Clsid'].Data -ne $store["$key\DropTarget"]['Clsid'].Data) 'Export must use its explicit DEV ExportImage transport.'
    $exportHostClsid = $store["$exportVerb\DropTarget"]['Clsid'].Data
    Need ($store["Software\Classes\CLSID\$exportHostClsid\LocalServer32"][''].Data -like '* --export-image') 'Export LocalServer32 command must pass --export-image.'
}
foreach ($shell in @($psdShell, $psbShell)) {
    Need ($store[$shell][''].Kind -eq 'String' -and
        $store[$shell][''].Data -eq 'open,edit,QiewerOpen,QiewerExportImage') 'Qiewer Open/export must be adjacent after canonical verbs.'
}
Need (-not @($plan | Where-Object { $_ -like '*[[]Position[]]*' }).Count) 'The plan must not pin a verb to Top or Bottom.'
foreach ($openVerb in @($psdOpen, $psbOpen)) {
    Need (-not $store.ContainsKey("$openVerb\command") -and
        -not $store.ContainsKey("$openVerb\DropTarget")) 'Ordering must not replace the Open transport.'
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
Need ($store[$psdOpen]['Position'].Kind -eq 'ExpandString' -and
    $store[$psdOpen]['Position'].Data -eq '%QIEWER_PREVIOUS_POSITION%' -and
    $store[$psdOpen]['ThirdParty'].Data -eq 'keep-open') 'Original Open ordering type/data were not restored.'
Need (-not $store.ContainsKey($psbOpen)) 'New Open ordering key was not pruned.'
Need ($store[$psdShell][''].Kind -eq 'ExpandString' -and
    $store[$psdShell][''].Data -eq '%PREVIOUS_VERB_ORDER%') 'Original Shell order type/data were not restored.'

# An all-new install restores to the exact empty simulated registry.
$empty = @{}; $emptyState = Join-Path $run 'empty.clixml'
& $script -Mode Enable -RegistryStore $empty -TestStatePath $emptyState
& $script -Mode Disable -RegistryStore $empty -TestStatePath $emptyState
Need ($empty.Count -eq 0) 'Empty-key cleanup left an owned key behind.'

# An exact conversion-only backup from an older deployment remains restorable.
$legacy = @{}; $legacyPath = Join-Path $run 'legacy.clixml'
& $script -Mode Enable -RegistryStore $legacy -TestStatePath $legacyPath
$legacyBackup = Import-Clixml -LiteralPath $legacyPath
$exportClsids = @($legacy.Keys | Where-Object { $_ -like '*\QiewerExportImage\DropTarget' } |
    ForEach-Object { $legacy[$_]['Clsid'].Data } | Sort-Object -Unique)
$legacyBackup.Entries = @($legacyBackup.Entries | Where-Object {
    $_.Key -notlike '*\QiewerExportImage*' -and
    $_.Key -notmatch 'SystemFileAssociations\\\.ps[db]\\shell$' -and
    ($exportClsids -notcontains ($_.Key -replace '^Software\\Classes\\(?:CLSID|AppID)\\([^\\]+).*$', '$1')) })
$allowedLegacyNodes = @{}
foreach ($e in $legacyBackup.Entries) {
    $cursor = $e.Key
    while ($cursor -and $cursor -ne 'Software\Classes') {
        $allowedLegacyNodes[$cursor] = $true
        $cursor = $cursor.Substring(0, $cursor.LastIndexOf('\'))
    }
}
$legacyBackup.MissingNodes = @($legacyBackup.MissingNodes | Where-Object { $allowedLegacyNodes.ContainsKey([string]$_) })
$legacyBackup | Export-Clixml -LiteralPath $legacyPath -Depth 8
foreach ($entryKey in @($legacy.Keys)) {
    if (-not $allowedLegacyNodes.ContainsKey([string]$entryKey)) { $legacy.Remove($entryKey) }
}
& $script -Mode Disable -RegistryStore $legacy -TestStatePath $legacyPath
Need ($legacy.Count -eq 0) 'The exact legacy backup did not restore cleanly.'

# The previous conversion-plus-export layout (HEAD before --export-image) remains restorable as well.
$viewerExe = Join-Path $env:LOCALAPPDATA 'Programs\QiewerDev\Qiewer.exe'
$legacyConvClsid = ($legacyBackup.Entries | Where-Object { $_.Key -like '*\QiewerQuickCompress\DropTarget' } | Select-Object -First 1).OwnedData
function New-LegacyPsdEntries {
    $rows = @()
    foreach ($ext in @('.psb', '.psd')) {
        $verb = "Software\Classes\SystemFileAssociations\$ext\shell\QiewerExportImage"
        $rows += @(
            [pscustomobject]@{Key=$verb; Name=''; OwnedData='导出图片'; Existed=$false; Kind='String'; Data=$null},
            [pscustomobject]@{Key=$verb; Name='Icon'; OwnedData=('"' + $viewerExe + '",0'); Existed=$false; Kind='String'; Data=$null},
            [pscustomobject]@{Key=$verb; Name='MultiSelectModel'; OwnedData='Player'; Existed=$false; Kind='String'; Data=$null},
            [pscustomobject]@{Key="$verb\command"; Name=''; OwnedData=('"' + $viewerExe + '" --export-psd "%1"'); Existed=$false; Kind='String'; Data=$null},
            [pscustomobject]@{Key="$verb\DropTarget"; Name='Clsid'; OwnedData=$legacyConvClsid; Existed=$false; Kind='String'; Data=$null})
    }
    return $rows
}
function Populate-SimulatedFromEntries([hashtable]$Store, $Entries) {
    $nodes = @{}
    foreach ($entry in $Entries) {
        $cursor = $entry.Key
        while ($cursor -and $cursor -ne 'Software\Classes') {
            $nodes[$cursor] = $true
            if (-not $Store.ContainsKey($cursor)) { $Store[$cursor] = @{} }
            $cursor = $cursor.Substring(0, $cursor.LastIndexOf('\'))
        }
        $Store[$entry.Key][$entry.Name] = [pscustomobject]@{Kind='String'; Data=$entry.OwnedData}
    }
    return @($nodes.Keys)
}

$previous = @{}; $previousPath = Join-Path $run 'previous-export.clixml'
$prevEntries = @($legacyBackup.Entries) + @(New-LegacyPsdEntries)
$prevNodes = Populate-SimulatedFromEntries $previous $prevEntries
([pscustomobject]@{Version=1; Entries=$prevEntries; MissingNodes=$prevNodes}) | Export-Clixml -LiteralPath $previousPath -Depth 8
& $script -Mode Disable -RegistryStore $previous -TestStatePath $previousPath
Need ($previous.Count -eq 0) 'The previous PSD export backup did not restore cleanly.'

# The superseded legacy Position=Top plan has the same entry count as the prior shell-order plan.
# Validate its exact fields rather than accepting a count-compatible backup.
$oldTop = @{}; $oldTopPath = Join-Path $run 'old-top.clixml'
$oldTopEntries = @($prevEntries)
foreach ($openVerb in @($psdOpen, $psbOpen)) {
    $oldTopEntries += [pscustomobject]@{Key=$openVerb; Name='Position'; OwnedData='Top'; Existed=$false; Kind='String'; Data=$null}
}
$oldTopNodes = Populate-SimulatedFromEntries $oldTop $oldTopEntries
([pscustomobject]@{Version=1; Entries=$oldTopEntries; MissingNodes=$oldTopNodes}) | Export-Clixml -LiteralPath $oldTopPath -Depth 8
& $script -Mode Disable -RegistryStore $oldTop -TestStatePath $oldTopPath
Need ($oldTop.Count -eq 0) 'The superseded Top backup did not restore cleanly.'

# Exact prior-HEAD backup with shell order on .psd and .psb also restores cleanly.
$legacyOrder = @{}; $legacyOrderPath = Join-Path $run 'legacy-order.clixml'
$legacyOrderEntries = @($prevEntries)
foreach ($shell in @($psdShell, $psbShell)) {
    $legacyOrderEntries += [pscustomobject]@{Key=$shell; Name=''; OwnedData='open,edit,QiewerOpen,QiewerExportImage'; Existed=$false; Kind='String'; Data=$null}
}
$legacyOrderNodes = Populate-SimulatedFromEntries $legacyOrder $legacyOrderEntries
([pscustomobject]@{Version=1; Entries=$legacyOrderEntries; MissingNodes=$legacyOrderNodes}) | Export-Clixml -LiteralPath $legacyOrderPath -Depth 8
& $script -Mode Disable -RegistryStore $legacyOrder -TestStatePath $legacyOrderPath
Need ($legacyOrder.Count -eq 0) 'The prior HEAD shell-order backup did not restore cleanly.'

# A later third-party ordering choice is not ours to roll back.
$changedOrder = @{}; $changedOrderPath = Join-Path $run 'changed-order.clixml'
& $script -Mode Enable -RegistryStore $changedOrder -TestStatePath $changedOrderPath
$changedOrder[$psbShell][''] = [pscustomobject]@{Kind='String'; Data='external-order'}
& $script -Mode Disable -RegistryStore $changedOrder -TestStatePath $changedOrderPath
Need ($changedOrder[$psbShell][''].Data -eq 'external-order') 'Disable replaced a third-party ordering change.'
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
