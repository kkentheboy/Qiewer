param(
    [Parameter(Mandatory=$true)][ValidateSet('Enable','Disable','Status')][string]$Mode,
    [string[]]$ExcludeProgIds = @()
)

$ErrorActionPreference = 'Stop'

$formalProgIds = @(
    'Qiewer.Image',
    'Qiewer.PSD',
    'Qiewer.AI',
    'Qiewer.PDF',
    'Qiewer.FBX',
    'Qiewer.OBJ',
    'Qiewer.STL',
    'Qiewer.GLB',
    'Qiewer.GLTF',
    'Qiewer.HDR',
    'Qiewer.EXR',
    'Qiewer.PIC'
)

$formalProgIdSet = New-Object 'System.Collections.Generic.HashSet[string]' ([System.StringComparer]::OrdinalIgnoreCase)
foreach ($id in $formalProgIds) {
    [void]$formalProgIdSet.Add($id)
}

$excludedSet = New-Object 'System.Collections.Generic.HashSet[string]' ([System.StringComparer]::OrdinalIgnoreCase)
foreach ($rawExclude in @($ExcludeProgIds)) {
    if ($null -eq $rawExclude) { continue }
    $trimmed = $rawExclude.Trim()
    if (-not $trimmed) { continue }
    if (-not $formalProgIdSet.Contains($trimmed)) {
        throw "Unknown ProgID in -ExcludeProgIds: $trimmed"
    }
    [void]$excludedSet.Add($trimmed)
}

$targetProgIds = @($formalProgIds | Where-Object { -not $excludedSet.Contains($_) })
$skippedProgIds = @($formalProgIds | Where-Object { $excludedSet.Contains($_) })

$devRoot = [IO.Path]::GetFullPath((Join-Path $env:LOCALAPPDATA 'Programs\QiewerDev'))
$devExe = Join-Path $devRoot 'Qiewer.exe'
$backupPath = Join-Path $devRoot 'dev_progid_backup.json'
$openCommand = '"' + $devExe + '" "%1"'
$applicationsBaseKey = 'HKCU:\Software\Classes\Applications\Qiewer.exe'
$issPath = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot 'Qiewer_core.iss'))

function Get-FormalInstallerExtensions {
    if (-not (Test-Path -LiteralPath $issPath -PathType Leaf)) {
        return @(
            '.avif', '.bmp', '.dds', '.dib', '.gif', '.hdp', '.heic', '.heif', '.ico',
            '.jfif', '.jpe', '.jpeg', '.jpg', '.jxr', '.png', '.rle', '.svg', '.tga',
            '.tif', '.tiff', '.wdp', '.webp', '.psd', '.psb', '.ai', '.pdf', '.fbx',
            '.obj', '.stl', '.glb', '.gltf', '.hdr', '.exr', '.pic'
        )
    }
    $issText = [IO.File]::ReadAllText($issPath, [Text.Encoding]::UTF8)
    $exts = New-Object 'System.Collections.Generic.List[string]'
    $seen = New-Object 'System.Collections.Generic.HashSet[string]' ([System.StringComparer]::OrdinalIgnoreCase)
    foreach ($m in [regex]::Matches($issText, "RegisterCapability\('(\.[a-z0-9]+)',\s*\w+ProgIdName\);")) {
        $ext = $m.Groups[1].Value.ToLowerInvariant()
        if ($seen.Add($ext)) { [void]$exts.Add($ext) }
    }
    return @($exts)
}

function Refresh-Shell {
    try {
        Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public class ShellNotifier {
    [DllImport("shell32.dll")]
    public static extern void SHChangeNotify(int eventId, int flags, IntPtr item1, IntPtr item2);
}
'@ -ErrorAction SilentlyContinue
        [ShellNotifier]::SHChangeNotify(0x08000000, 0, [IntPtr]::Zero, [IntPtr]::Zero)
    } catch {
        Write-Warning "Shell notification failed: $_"
    }
}

function Get-ProgIdState([string]$ProgId) {
    $baseKey = "HKCU:\Software\Classes\$ProgId"
    $cmdKey = Join-Path $baseKey 'shell\open\command'
    $hasBase = Test-Path -LiteralPath $baseKey
    $hasCmd = Test-Path -LiteralPath $cmdKey
    $cmdVal = if ($hasCmd) { [string](Get-ItemProperty -LiteralPath $cmdKey -ErrorAction SilentlyContinue).'(default)' } else { '' }
    $isDev = ($cmdVal -and $cmdVal.Equals($openCommand, [StringComparison]::OrdinalIgnoreCase))
    return [pscustomobject]@{
        ProgId = $ProgId
        BaseExists = $hasBase
        CommandExists = $hasCmd
        Command = $cmdVal
        IsDevOverride = $isDev
    }
}

function Get-ApplicationsCommandState {
    $cmdKey = Join-Path $applicationsBaseKey 'shell\open\command'
    $hasBase = Test-Path -LiteralPath $applicationsBaseKey
    $hasCmd = Test-Path -LiteralPath $cmdKey
    $cmdVal = if ($hasCmd) { [string](Get-ItemProperty -LiteralPath $cmdKey -ErrorAction SilentlyContinue).'(default)' } else { '' }
    $isDev = ($cmdVal -and $cmdVal.Equals($openCommand, [StringComparison]::OrdinalIgnoreCase))
    return [pscustomobject]@{
        BaseExists = $hasBase
        CommandExists = $hasCmd
        Command = $cmdVal
        IsDevOverride = $isDev
    }
}

function New-ApplicationsCommandBackup {
    $baseKey = $applicationsBaseKey
    $shellKey = Join-Path $baseKey 'shell'
    $openKey = Join-Path $shellKey 'open'
    $cmdKey = Join-Path $openKey 'command'

    $baseExists = Test-Path -LiteralPath $baseKey
    $shellExists = Test-Path -LiteralPath $shellKey
    $openExists = Test-Path -LiteralPath $openKey
    $cmdExists = Test-Path -LiteralPath $cmdKey
    $origCmd = if ($cmdExists) { [string](Get-ItemProperty -LiteralPath $cmdKey -ErrorAction SilentlyContinue).'(default)' } else { '' }

    if ($origCmd -and $origCmd.Equals($openCommand, [StringComparison]::OrdinalIgnoreCase)) {
        $cmdExists = $false
        $origCmd = ''
    }

    return [pscustomobject]@{
        BaseExisted = $baseExists
        ShellExisted = $shellExists
        OpenExisted = $openExists
        CommandExisted = $cmdExists
        OriginalCommand = $origCmd
    }
}

function Remove-DevDefaultRegistryValue([string]$Path) {
    if (-not (Test-Path -LiteralPath $Path)) { return }
    if (-not $Path.StartsWith('HKCU:\', [StringComparison]::OrdinalIgnoreCase)) {
        throw "Refusing to modify non-HKCU registry path: $Path"
    }
    $subKey = $Path.Substring(6)
    $key = [Microsoft.Win32.Registry]::CurrentUser.OpenSubKey($subKey, $true)
    if ($null -eq $key) { throw "Cannot open registry key for write: $Path" }
    try {
        $key.DeleteValue('', $false)
    } finally {
        $key.Close()
    }
}

# Prune only empty nodes. External values and subkeys are never ours to remove.
function Remove-EmptyDevRegistryKey([string]$Path) {
    if (-not (Test-Path -LiteralPath $Path)) { return }
    $key = Get-Item -LiteralPath $Path -ErrorAction Stop
    try {
        $valueCount = @($key.GetValueNames()).Count
    } finally {
        if ($key -is [IDisposable]) { $key.Dispose() }
    }
    if ($valueCount -eq 0 -and
        @(Get-ChildItem -LiteralPath $Path -ErrorAction Stop).Count -eq 0) {
        Remove-Item -LiteralPath $Path -Force -ErrorAction Stop
    }
}

function Restore-DevProgIdEntry($Entry) {
    $baseKey = "HKCU:\Software\Classes\$([string]$Entry.ProgId)"
    $shellKey = Join-Path $baseKey 'shell'
    $openKey = Join-Path $shellKey 'open'
    $cmdKey = Join-Path $openKey 'command'
    if (-not (Test-Path -LiteralPath $cmdKey)) { return }
    $command = Get-ItemProperty -LiteralPath $cmdKey -ErrorAction Stop
    $current = [string]$command.'(default)'
    # Enable owns exactly one value. A new external command, even at an
    # originally existing ProgID, is never replaced with our stale backup.
    if (-not $current.Equals($openCommand, [StringComparison]::Ordinal)) { return }
    if ($Entry.CommandExisted) {
        Set-ItemProperty -LiteralPath $cmdKey -Name '(default)' -Value ([string]$Entry.OriginalCommand) -Type String -ErrorAction Stop
    } else {
        Remove-DevDefaultRegistryValue $cmdKey
        Remove-EmptyDevRegistryKey $cmdKey
        if (-not $Entry.OpenExisted) { Remove-EmptyDevRegistryKey $openKey }
        if (-not $Entry.ShellExisted) { Remove-EmptyDevRegistryKey $shellKey }
        if (-not $Entry.BaseExisted) { Remove-EmptyDevRegistryKey $baseKey }
    }
}

function Restore-DevApplicationsEntry($Entry) {
    $baseKey = $applicationsBaseKey
    $shellKey = Join-Path $baseKey 'shell'
    $openKey = Join-Path $shellKey 'open'
    $cmdKey = Join-Path $openKey 'command'
    if (-not (Test-Path -LiteralPath $cmdKey)) { return }
    $command = Get-ItemProperty -LiteralPath $cmdKey -ErrorAction Stop
    $current = [string]$command.'(default)'
    if (-not $current.Equals($openCommand, [StringComparison]::Ordinal)) { return }
    if ($Entry.CommandExisted) {
        Set-ItemProperty -LiteralPath $cmdKey -Name '(default)' -Value ([string]$Entry.OriginalCommand) -Type String -ErrorAction Stop
    } else {
        Remove-DevDefaultRegistryValue $cmdKey
        Remove-EmptyDevRegistryKey $cmdKey
        if (-not $Entry.OpenExisted) { Remove-EmptyDevRegistryKey $openKey }
        if (-not $Entry.ShellExisted) { Remove-EmptyDevRegistryKey $shellKey }
        if (-not $Entry.BaseExisted) { Remove-EmptyDevRegistryKey $baseKey }
    }
}

if ($Mode -eq 'Status') {
    Write-Output "DevDirectory=$devRoot"
    Write-Output "DevExecutable=$devExe (Exists=$(Test-Path -LiteralPath $devExe -PathType Leaf))"
    Write-Output "BackupExists=$(Test-Path -LiteralPath $backupPath -PathType Leaf)"

    $activeCount = 0
    foreach ($id in $formalProgIds) {
        $state = Get-ProgIdState $id
        if ($state.IsDevOverride) { $activeCount++ }
        $desc = if ($state.IsDevOverride) { 'ACTIVE (Dev Override)' } elseif ($state.CommandExists) { "CUSTOM: $($state.Command)" } else { 'INACTIVE (Fallback to HKLM)' }
        Write-Output "  $id : $desc"
    }
    Write-Output "ActiveOverrides=$activeCount/$($formalProgIds.Count)"
    $appState = Get-ApplicationsCommandState
    $appDesc = if ($appState.IsDevOverride) { 'ACTIVE (Dev Override)' } elseif ($appState.CommandExists) { "CUSTOM: $($appState.Command)" } else { 'INACTIVE (Fallback to HKLM)' }
    Write-Output "  Applications\Qiewer.exe : $appDesc"

    # Audit current UserChoice across formal file types (derived from Qiewer_core.iss)
    $knownExts = Get-FormalInstallerExtensions
    $exceptions = @()
    foreach ($ext in $knownExts) {
        $ucKey = "HKCU:\Software\Microsoft\Windows\CurrentVersion\Explorer\FileExts\$ext\UserChoice"
        $uc = Get-ItemProperty -LiteralPath $ucKey -ErrorAction SilentlyContinue
        if ($uc -and $uc.ProgId) {
            $progId = [string]$uc.ProgId
            if (-not ($progId.StartsWith('Qiewer.', [StringComparison]::OrdinalIgnoreCase) -and $formalProgIds -contains $progId)) {
                $exceptions += [pscustomobject]@{ Extension = $ext; UserChoiceProgId = $progId }
            }
        }
    }
    if ($exceptions.Count -gt 0) {
        Write-Output "`n[UserChoice Exceptions (Not handled by ProgID override; requires manual choice in Windows if desired)]:"
        foreach ($ex in $exceptions) {
            Write-Output "  $($ex.Extension): $($ex.UserChoiceProgId)"
        }
    } else {
        Write-Output "`nUserChoiceExceptions=None"
    }
    exit 0
}

if ($Mode -eq 'Enable') {
    if (-not (Test-Path -LiteralPath $devExe -PathType Leaf)) {
        throw "Cannot enable development runtime: $devExe does not exist. Run dev_run.ps1 -Mode Deploy first."
    }

    if (-not (Test-Path -LiteralPath $backupPath -PathType Leaf)) {
        $backup = [pscustomobject]@{
            Schema = 1
            Timestamp = (Get-Date).ToString('o')
            TargetExe = $devExe
            Entries = @()
        }
        foreach ($id in $formalProgIds) {
            $baseKey = "HKCU:\Software\Classes\$id"
            $shellKey = Join-Path $baseKey 'shell'
            $openKey = Join-Path $shellKey 'open'
            $cmdKey = Join-Path $openKey 'command'

            $baseExists = Test-Path -LiteralPath $baseKey
            $shellExists = Test-Path -LiteralPath $shellKey
            $openExists = Test-Path -LiteralPath $openKey
            $cmdExists = Test-Path -LiteralPath $cmdKey
            $origCmd = if ($cmdExists) { [string](Get-ItemProperty -LiteralPath $cmdKey -ErrorAction SilentlyContinue).'(default)' } else { '' }

            # Critical protection: If the command is already the development command,
            # never record it as original state; treat as not having preexisting command.
            if ($origCmd -and $origCmd.Equals($openCommand, [StringComparison]::OrdinalIgnoreCase)) {
                $cmdExists = $false
                $origCmd = ''
            }

            $backup.Entries += [pscustomobject]@{
                ProgId = $id
                BaseExisted = $baseExists
                ShellExisted = $shellExists
                OpenExisted = $openExists
                CommandExisted = $cmdExists
                OriginalCommand = $origCmd
            }
        }
        Add-Member -InputObject $backup -MemberType NoteProperty -Name 'ApplicationsCommandBackup' -Value (New-ApplicationsCommandBackup) -Force
        $json = $backup | ConvertTo-Json -Depth 5
        New-Item -ItemType Directory -Force -Path $devRoot | Out-Null
        [IO.File]::WriteAllText($backupPath, $json, [Text.Encoding]::UTF8)
    }

    $backupByProgId = @{}
    if (Test-Path -LiteralPath $backupPath -PathType Leaf) {
        $loadedBackup = Get-Content -LiteralPath $backupPath -Raw | ConvertFrom-Json
        foreach ($entry in @($loadedBackup.Entries)) {
            if ($entry -and $entry.ProgId) {
                $backupByProgId[[string]$entry.ProgId] = $entry
            }
        }
        # Upgrade legacy Schema 1 backups in-place with Applications\Qiewer.exe
        # baseline before writing the HKCU override for the first time.
        if (-not $loadedBackup.PSObject.Properties['ApplicationsCommandBackup']) {
            Add-Member -InputObject $loadedBackup -MemberType NoteProperty -Name 'ApplicationsCommandBackup' -Value (New-ApplicationsCommandBackup) -Force
            $json = $loadedBackup | ConvertTo-Json -Depth 5
            [IO.File]::WriteAllText($backupPath, $json, [Text.Encoding]::UTF8)
        }
    }

    $alreadyDesiredState = $true
    foreach ($id in $targetProgIds) {
        $state = Get-ProgIdState $id
        if (-not $state.IsDevOverride) {
            $alreadyDesiredState = $false
            break
        }
    }
    if ($alreadyDesiredState -and -not (Get-ApplicationsCommandState).IsDevOverride) {
        $alreadyDesiredState = $false
    }
    if ($alreadyDesiredState) {
        foreach ($id in $skippedProgIds) {
            $state = Get-ProgIdState $id
            if ($state.IsDevOverride) {
                $alreadyDesiredState = $false
                break
            }
        }
    }

    if ($alreadyDesiredState) {
        if ($skippedProgIds.Count -gt 0) {
            Write-Output "Qiewer Development Runtime is already enabled for $($targetProgIds.Count)/$($formalProgIds.Count) formal ProgIDs + Applications\Qiewer.exe (excluded: $($skippedProgIds -join ', ')). Preserved existing backup."
        } else {
            Write-Output "Qiewer Development Runtime is already fully enabled ($($formalProgIds.Count)/$($formalProgIds.Count) + Applications\Qiewer.exe). Preserved existing backup."
        }
        exit 0
    }

    foreach ($id in $targetProgIds) {
        $cmdKey = "HKCU:\Software\Classes\$id\shell\open\command"
        if (-not (Test-Path -LiteralPath $cmdKey)) {
            New-Item -Path $cmdKey -Force | Out-Null
        }
        Set-ItemProperty -LiteralPath $cmdKey -Name '(default)' -Value $openCommand -Type String
    }

    $appCmdKey = Join-Path $applicationsBaseKey 'shell\open\command'
    if (-not (Test-Path -LiteralPath $appCmdKey)) {
        New-Item -Path $appCmdKey -Force | Out-Null
    }
    Set-ItemProperty -LiteralPath $appCmdKey -Name '(default)' -Value $openCommand -Type String

    foreach ($id in $skippedProgIds) {
        $state = Get-ProgIdState $id
        if (-not $state.IsDevOverride) { continue }
        if ($backupByProgId.ContainsKey($id)) {
            Restore-DevProgIdEntry $backupByProgId[$id]
        } else {
            $cmdKey = "HKCU:\Software\Classes\$id\shell\open\command"
            if (Test-Path -LiteralPath $cmdKey) {
                $cmdVal = [string](Get-ItemProperty -LiteralPath $cmdKey -ErrorAction Stop).'(default)'
                if ($cmdVal.Equals($openCommand, [StringComparison]::Ordinal)) {
                    Remove-DevDefaultRegistryValue $cmdKey
                }
            }
        }
    }

    Refresh-Shell
    if ($skippedProgIds.Count -gt 0) {
        Write-Output "Enabled Qiewer Development Runtime for $($targetProgIds.Count)/$($formalProgIds.Count) formal ProgIDs + Applications\Qiewer.exe -> $devExe (excluded: $($skippedProgIds -join ', '))"
    } else {
        Write-Output "Enabled Qiewer Development Runtime for $($formalProgIds.Count) formal ProgIDs + Applications\Qiewer.exe -> $devExe"
    }
    exit 0
}

if ($Mode -eq 'Disable') {
    if (Test-Path -LiteralPath $backupPath -PathType Leaf) {
        $backup = Get-Content -LiteralPath $backupPath -Raw | ConvertFrom-Json
        foreach ($entry in @($backup.Entries)) {
            Restore-DevProgIdEntry $entry
        }
        if ($backup.PSObject.Properties['ApplicationsCommandBackup'] -and $null -ne $backup.ApplicationsCommandBackup) {
            Restore-DevApplicationsEntry $backup.ApplicationsCommandBackup
        } else {
            $appCmdKey = Join-Path $applicationsBaseKey 'shell\open\command'
            if (Test-Path -LiteralPath $appCmdKey) {
                $appVal = [string](Get-ItemProperty -LiteralPath $appCmdKey -ErrorAction Stop).'(default)'
                if ($appVal.Equals($openCommand, [StringComparison]::Ordinal)) {
                    Remove-DevDefaultRegistryValue $appCmdKey
                }
            }
        }
        # Stop-on-error above retains the complete backup for a safe retry.
        Remove-Item -LiteralPath $backupPath -Force -ErrorAction Stop
    } else {
        # Without historical key ownership, remove only our exact command
        # value. Even an otherwise empty ProgID key may have another owner.
        foreach ($id in $formalProgIds) {
            $cmdKey = "HKCU:\Software\Classes\$id\shell\open\command"
            if (Test-Path -LiteralPath $cmdKey) {
                $cmdVal = [string](Get-ItemProperty -LiteralPath $cmdKey -ErrorAction Stop).'(default)'
                if ($cmdVal.Equals($openCommand, [StringComparison]::Ordinal)) {
                    Remove-DevDefaultRegistryValue $cmdKey
                }
            }
        }
        $appCmdKey = Join-Path $applicationsBaseKey 'shell\open\command'
        if (Test-Path -LiteralPath $appCmdKey) {
            $appVal = [string](Get-ItemProperty -LiteralPath $appCmdKey -ErrorAction Stop).'(default)'
            if ($appVal.Equals($openCommand, [StringComparison]::Ordinal)) {
                Remove-DevDefaultRegistryValue $appCmdKey
            }
        }
    }
    Refresh-Shell
    Write-Output "Disabled Qiewer Development Runtime; restored $($formalProgIds.Count) formal ProgIDs and Applications\Qiewer.exe to formal installation."
    exit 0
}
