param(
    [ValidateSet('Plan','Enable','Disable','Status')][string]$Mode = 'Plan',
    [hashtable]$RegistryStore,
    [string]$TestStatePath,
    [switch]$DesktopWorker
)
$ErrorActionPreference = 'Stop'
$root = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$devRoot = Join-Path $env:LOCALAPPDATA 'Programs\QiewerDev'
$viewer = Join-Path $devRoot 'Qiewer.exe'
$hostExe = Join-Path $devRoot 'QiewerShellDropHost.exe'
$backup = Join-Path $devRoot 'dev_conversion_backup.clixml'
$simulated = $null -ne $RegistryStore
if ($TestStatePath) {
    $testFull = [IO.Path]::GetFullPath($TestStatePath)
    if (-not $simulated -or -not $testFull.StartsWith($root + '\', [StringComparison]::OrdinalIgnoreCase)) {
        throw 'Test state must be inside this project and requires an in-memory registry.'
    }
    $backup = $testFull
}
if ($simulated -and -not $TestStatePath) { throw 'In-memory execution requires a project-local test state path.' }
if (-not $simulated -and $Mode -ne 'Plan' -and -not $DesktopWorker) {
    # The command host may have a virtualized HKCU view. Run the same authority
    # in an ordinary, unelevated Windows-created process so Explorer sees it.
    & (Join-Path $PSScriptRoot 'qiewer-dev-conversion-desktop.ps1') -Mode $Mode
    return
}

# Derive participation and CLSID from their production authorities.
$installer = [IO.File]::ReadAllText((Join-Path $PSScriptRoot 'Qiewer_core.iss'))
$extensions = @([regex]::Matches($installer,
    'SystemFileAssociations\\(\.[A-Za-z0-9]+)\\shell\\QiewerQuickCompress\\command"[^\r\n]*--quick-compress') |
    ForEach-Object { $_.Groups[1].Value.ToLowerInvariant() } | Sort-Object -Unique)
$header = [IO.File]::ReadAllText((Join-Path $root 'src\shell_integration\qiewer_shell_selection.h'))
$match = [regex]::Match($header, 'kDevShellDropHostClsidString\[\]\s*=\s*L"(\{[0-9A-Fa-f-]+\})"')
$exportMatch = [regex]::Match($header, 'kDevExportImageDropHostClsidString\[\]\s*=\s*L"(\{[0-9A-Fa-f-]+\})"')
if (-not $extensions.Count -or -not $match.Success -or -not $exportMatch.Success) { throw 'Cannot derive the DEV conversion registration.' }
$clsid = $match.Groups[1].Value
$exportClsid = $exportMatch.Groups[1].Value
$classRoot = "Software\Classes\CLSID\$clsid"
$plan = @([pscustomobject]@{Key=$classRoot; Name=''; Data='Qiewer DEV Format Conversion Drop Host'},
    [pscustomobject]@{Key="$classRoot\LocalServer32"; Name=''; Data=('"' + $hostExe + '"')},
    [pscustomobject]@{Key=$classRoot; Name='AppID'; Data=$clsid},
    [pscustomobject]@{Key="Software\Classes\AppID\$clsid"; Name=''; Data='Qiewer DEV Format Conversion Drop Host'})
foreach ($ext in $extensions) {
    $verb = "Software\Classes\SystemFileAssociations\$ext\shell\QiewerQuickCompress"
    $plan += @(
        [pscustomobject]@{Key=$verb; Name=''; Data='使用 Qiewer 格式转换'},
        [pscustomobject]@{Key=$verb; Name='Icon'; Data=('"' + $viewer + '",0')},
        [pscustomobject]@{Key=$verb; Name='MultiSelectModel'; Data='Player'},
        [pscustomobject]@{Key="$verb\command"; Name=''; Data=('"' + $viewer + '" --quick-compress "%1"')},
        [pscustomobject]@{Key="$verb\DropTarget"; Name='Clsid'; Data=$clsid})
}
$legacyPlanCount = $plan.Count
# Export participation and command come from the formal installer as well.
$exportClassRoot = "Software\Classes\CLSID\$exportClsid"
$plan += @(
    [pscustomobject]@{Key=$exportClassRoot; Name=''; Data='Qiewer DEV Export Image Drop Host'},
    [pscustomobject]@{Key="$exportClassRoot\LocalServer32"; Name=''; Data=('"' + $hostExe + '" --export-image')},
    [pscustomobject]@{Key=$exportClassRoot; Name='AppID'; Data=$exportClsid},
    [pscustomobject]@{Key="Software\Classes\AppID\$exportClsid"; Name=''; Data='Qiewer DEV Export Image Drop Host'})
$exportExtensions = @([regex]::Matches($installer,
    'SystemFileAssociations\\(\.[A-Za-z0-9]+)\\shell\\QiewerExportImage\\command"[^\r\n]*--export-(?:image|psd)') |
    ForEach-Object { $_.Groups[1].Value.ToLowerInvariant() } | Sort-Object -Unique)
foreach ($ext in $exportExtensions) {
    $verb = "Software\Classes\SystemFileAssociations\$ext\shell\QiewerExportImage"
    $plan += @(
        [pscustomobject]@{Key=$verb; Name=''; Data='导出图片'},
        [pscustomobject]@{Key=$verb; Name='Icon'; Data=('"' + $viewer + '",0')},
        [pscustomobject]@{Key=$verb; Name='MultiSelectModel'; Data='Player'},
        [pscustomobject]@{Key="$verb\command"; Name=''; Data=('"' + $viewer + '" --export-image "%1"')},
        [pscustomobject]@{Key="$verb\DropTarget"; Name='Clsid'; Data=$exportClsid})
}
$exportPlanCount = $plan.Count
# Retain exact restore support for prior HEAD plans (before --export-image,
# the dedicated ExportImage DropTarget CLSID, and AI/RAW participation).
# They are validated against exact historical entries and never applied again.
$legacyPlan = @($plan | Select-Object -First $legacyPlanCount)
$legacyPsdExportPlan = @($legacyPlan)
foreach ($ext in @('.psb', '.psd')) {
    $verb = "Software\Classes\SystemFileAssociations\$ext\shell\QiewerExportImage"
    $legacyPsdExportPlan += @(
        [pscustomobject]@{Key=$verb; Name=''; Data='导出图片'},
        [pscustomobject]@{Key=$verb; Name='Icon'; Data=('"' + $viewer + '",0')},
        [pscustomobject]@{Key=$verb; Name='MultiSelectModel'; Data='Player'},
        [pscustomobject]@{Key="$verb\command"; Name=''; Data=('"' + $viewer + '" --export-psd "%1"')},
        [pscustomobject]@{Key="$verb\DropTarget"; Name='Clsid'; Data=$clsid})
}
$legacyPsdPositionPlan = @($legacyPsdExportPlan)
foreach ($ext in @('.psd', '.psb')) {
    $legacyPsdPositionPlan += [pscustomobject]@{
        Key="Software\Classes\SystemFileAssociations\$ext\shell\QiewerOpen";
        Name='Position'; Data='Top'}
}
$legacyPsdOrderPlan = @($legacyPsdExportPlan)
foreach ($ext in @('.psd', '.psb')) {
    $legacyPsdOrderPlan += [pscustomobject]@{
        Key="Software\Classes\SystemFileAssociations\$ext\shell";
        Name=''; Data='open,edit,QiewerOpen,QiewerExportImage'}
}
# Explicit order keeps the pair together after canonical verbs, without Top.
$shellOrders = [regex]::Matches($installer,
    'Subkey: "Software\\Classes\\(SystemFileAssociations\\\.[A-Za-z0-9]+\\shell)"; ValueType: string; ValueName: ""; ValueData: "([^"]+)"')
foreach ($order in $shellOrders) {
    $plan += [pscustomobject]@{Key=('Software\Classes\' + $order.Groups[1].Value);
        Name=''; Data=$order.Groups[2].Value}
}
function Read-Key([string]$Path) {
    if ($simulated) {
        if (-not $RegistryStore.ContainsKey($Path)) { return $null }
        return $RegistryStore[$Path]
    }
    $key = [Microsoft.Win32.Registry]::CurrentUser.OpenSubKey($Path, $false)
    if (-not $key) { return $null }
    try {
        $values = @{}
        foreach ($name in $key.GetValueNames()) {
            $values[$name] = [pscustomobject]@{Kind=$key.GetValueKind($name).ToString();
                Data=$key.GetValue($name, $null, [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames)}
        }
        return $values
    } finally { $key.Dispose() }
}
function Write-Value([string]$Path, [string]$Name, [string]$Kind, $Data) {
    if ($simulated) {
        $cursor = $Path
        while ($cursor -and $cursor -ne 'Software\Classes') {
            if (-not $RegistryStore.ContainsKey($cursor)) { $RegistryStore[$cursor] = @{} }
            $cursor = $cursor.Substring(0, $cursor.LastIndexOf('\'))
        }
        $RegistryStore[$Path][$Name] = [pscustomobject]@{Kind=$Kind; Data=$Data}
        return
    }
    $key = [Microsoft.Win32.Registry]::CurrentUser.CreateSubKey($Path)
    try { $key.SetValue($Name, $Data, [Microsoft.Win32.RegistryValueKind]::$Kind) }
    finally { $key.Dispose() }
}
function Remove-Value([string]$Path, [string]$Name) {
    if ($simulated) { $RegistryStore[$Path].Remove($Name); return }
    $key = [Microsoft.Win32.Registry]::CurrentUser.OpenSubKey($Path, $true)
    if ($key) { try { $key.DeleteValue($Name, $false) } finally { $key.Dispose() } }
}
function Remove-EmptyKey([string]$Path) {
    if ($simulated) {
        if ($RegistryStore.ContainsKey($Path) -and $RegistryStore[$Path].Count -eq 0 -and
            -not @($RegistryStore.Keys | Where-Object { $_.StartsWith($Path + '\', [StringComparison]::OrdinalIgnoreCase) }).Count) {
            $RegistryStore.Remove($Path)
        }
        return
    }
    $key = [Microsoft.Win32.Registry]::CurrentUser.OpenSubKey($Path, $false)
    if (-not $key) { return }
    try { $empty = $key.ValueCount -eq 0 -and $key.SubKeyCount -eq 0 } finally { $key.Dispose() }
    if ($empty) { [Microsoft.Win32.Registry]::CurrentUser.DeleteSubKey($Path, $false) }
}
function Restore-State($State) {
    # Validate the complete backup before any write. A modified backup cannot
    # expand restoration outside these exact named HKCU values and ancestors.
    $entryCount = @($State.Entries).Count
    if ($State.Version -ne 1) { throw 'Invalid DEV backup.' }
    $restorePlan = $null
    $candidates = @(
        [pscustomobject]@{Items=@($plan)},
        [pscustomobject]@{Items=@($plan | Select-Object -First $exportPlanCount)},
        [pscustomobject]@{Items=@($legacyPsdOrderPlan)},
        [pscustomobject]@{Items=@($legacyPsdPositionPlan)},
        [pscustomobject]@{Items=@($legacyPsdExportPlan)},
        [pscustomobject]@{Items=@($legacyPlan)})
    foreach ($candidate in $candidates) {
        if ($entryCount -ne $candidate.Items.Count) { continue }
        $matches = $true
        for ($i=0; $i -lt $entryCount; ++$i) {
            $entry=$State.Entries[$i]; $item=$candidate.Items[$i]
            if ($entry.Key -cne $item.Key -or $entry.Name -cne $item.Name -or $entry.OwnedData -cne $item.Data) {
                $matches = $false; break
            }
        }
        if ($matches) { $restorePlan = @($candidate.Items); break }
    }
    if ($null -eq $restorePlan) { throw 'DEV backup does not match a supported exact registration plan.' }
    $allowedNodes = @{}
    foreach ($item in $restorePlan) {
        $cursor = $item.Key
        while ($cursor -ne 'Software\Classes') {
            $allowedNodes[$cursor] = $true
            $cursor = $cursor.Substring(0, $cursor.LastIndexOf('\'))
        }
    }
    for ($i=0; $i -lt $restorePlan.Count; ++$i) {
        $entry = $State.Entries[$i]; $item = $restorePlan[$i]
        if ($entry.Key -cne $item.Key -or $entry.Name -cne $item.Name -or $entry.OwnedData -cne $item.Data) {
            throw 'DEV backup does not match this registration plan.'
        }
    }
    foreach ($node in $State.MissingNodes) { if (-not $allowedNodes.ContainsKey([string]$node)) { throw 'Invalid backup node.' } }
    foreach ($entry in $State.Entries) {
        $current = Read-Key $entry.Key
        if ($null -eq $current -or -not $current.ContainsKey([string]$entry.Name)) { continue }
        $value = $current[[string]$entry.Name]
        if ($value.Kind -cne 'String' -or $value.Data -cne $entry.OwnedData) { continue }
        if ($entry.Existed) { Write-Value $entry.Key $entry.Name $entry.Kind $entry.Data }
        else { Remove-Value $entry.Key $entry.Name }
    }
    foreach ($node in @($State.MissingNodes | Sort-Object Length -Descending)) { Remove-EmptyKey $node }
}
function Notify-Shell {
    if ($simulated) { return }
    Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class QiewerDevConversionNotify {
    [DllImport("shell32.dll")] public static extern void SHChangeNotify(uint e, uint f, IntPtr a, IntPtr b);
}
'@
    [QiewerDevConversionNotify]::SHChangeNotify(0x08000000, 0, [IntPtr]::Zero, [IntPtr]::Zero)
}
if ($Mode -eq 'Plan') {
    Write-Output "Backup=$backup"
    foreach ($item in $plan) { Write-Output ("HKCU\{0} [{1}] REG_SZ = {2}" -f $item.Key, $item.Name, $item.Data) }
    return
}
if ($Mode -eq 'Status') {
    $owned = 0
    foreach ($item in $plan) {
        $current = Read-Key $item.Key
        if ($null -ne $current -and $current.ContainsKey($item.Name) -and
            $current[$item.Name].Kind -ceq 'String' -and $current[$item.Name].Data -ceq $item.Data) { ++$owned }
    }
    Write-Output "OwnedValues=$owned/$($plan.Count); BackupExists=$(Test-Path -LiteralPath $backup)"
    return
}
if (-not $simulated) {
    $cursor = [IO.Path]::GetFullPath($devRoot)
    while ($cursor) {
        if ((Get-Item -LiteralPath $cursor -Force).Attributes -band [IO.FileAttributes]::ReparsePoint) {
            throw 'Refusing a linked DEV backup directory.'
        }
        $cursor = Split-Path $cursor -Parent
    }
}
if ($Mode -eq 'Disable') {
    if (-not (Test-Path -LiteralPath $backup -PathType Leaf)) { throw 'No DEV conversion backup; nothing was changed.' }
    Restore-State (Import-Clixml -LiteralPath $backup)
    Move-Item -LiteralPath $backup -Destination ($backup + '.restored-' + [DateTime]::UtcNow.Ticks)
    Notify-Shell
    Write-Output 'DEV conversion preview disabled; only still-owned values were restored.'
    return
}
if (-not $simulated -and
    (-not (Test-Path -LiteralPath $viewer -PathType Leaf) -or -not (Test-Path -LiteralPath $hostExe -PathType Leaf))) {
    throw 'Deploy and verify the complete fixed DEV runtime first.'
}
if (Test-Path -LiteralPath $backup) { throw 'An existing DEV backup must be restored with Disable before Enable.' }
$entries = @(); $missing = @{}
foreach ($item in $plan) {
    $current = Read-Key $item.Key
    $exists = $null -ne $current -and $current.ContainsKey($item.Name)
    $entries += [pscustomobject]@{Key=$item.Key; Name=$item.Name; OwnedData=$item.Data; Existed=$exists;
        Kind=$(if ($exists) { $current[$item.Name].Kind } else { 'String' });
        Data=$(if ($exists) { $current[$item.Name].Data } else { $null })}
    $cursor = $item.Key
    while ($cursor -ne 'Software\Classes') {
        if ($null -eq (Read-Key $cursor)) { $missing[$cursor] = $true }
        $cursor = $cursor.Substring(0, $cursor.LastIndexOf('\'))
    }
}
$state = [pscustomobject]@{Version=1; Entries=$entries; MissingNodes=@($missing.Keys)}
$temporary = $backup + '.preparing-' + [Guid]::NewGuid().ToString('N')
$state | Export-Clixml -LiteralPath $temporary -Depth 8 -NoClobber
Move-Item -LiteralPath $temporary -Destination $backup
try {
    foreach ($item in $plan) { Write-Value $item.Key $item.Name 'String' $item.Data }
    foreach ($item in $plan) {
        $current = Read-Key $item.Key
        if ($current[$item.Name].Kind -cne 'String' -or $current[$item.Name].Data -cne $item.Data) { throw 'Registration verification failed.' }
        if (-not $simulated) {
            # A local read-back can agree with a silo-local write while the SCM
            # cannot see either. Verify each exact REG_SZ through the independent
            # Windows registry provider, using only this user's Classes hive.
            $sid = [Security.Principal.WindowsIdentity]::GetCurrent().User.Value
            $nativePath = $sid + '_Classes' + $item.Key.Substring('Software\Classes'.Length)
            $native = Invoke-CimMethod -Namespace root/default -ClassName StdRegProv -MethodName GetStringValue `
                -Arguments @{hDefKey=[uint32]2147483651; sSubKeyName=$nativePath; sValueName=$item.Name} -OperationTimeoutSec 5
            if ($native.ReturnValue -ne 0 -or $native.sValue -cne $item.Data) {
                throw "Registration is not visible to Windows outside this process: HKCU\$($item.Key) [$($item.Name)]."
            }
        }
    }
} catch {
    Restore-State $state
    throw
}
Notify-Shell
Write-Output "DEV conversion preview enabled. Backup=$backup"
