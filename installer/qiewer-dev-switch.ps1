param(
    [Parameter(Mandatory=$true)][ValidateSet('Enable','Disable','Status')][string]$Mode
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

$devRoot = [IO.Path]::GetFullPath((Join-Path $env:LOCALAPPDATA 'Programs\QiewerDev'))
$devExe = Join-Path $devRoot 'Qiewer.exe'
$backupPath = Join-Path $devRoot 'dev_progid_backup.json'
$openCommand = '"' + $devExe + '" "%1"'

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

# Prune only empty nodes. External values and subkeys are never ours to remove.
function Remove-EmptyDevRegistryKey([string]$Path) {
    if (-not (Test-Path -LiteralPath $Path)) { return }
    $key = Get-Item -LiteralPath $Path -ErrorAction Stop
    if (@($key.GetValueNames()).Count -eq 0 -and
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
        Remove-ItemProperty -LiteralPath $cmdKey -Name '(default)' -ErrorAction Stop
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

    # Audit current UserChoice across formal file types to detect non-Qiewer.* exceptions
    $knownExts = @(
        '.avif', '.bmp', '.dds', '.dib', '.gif', '.hdp', '.heic', '.heif', '.ico',
        '.jfif', '.jpe', '.jpeg', '.jpg', '.jxr', '.png', '.rle', '.svg', '.tga',
        '.tif', '.tiff', '.wdp', '.webp', '.psd', '.ai', '.pdf', '.fbx', '.obj',
        '.stl', '.glb', '.gltf', '.hdr', '.exr', '.pic'
    )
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

    $allAlreadyDev = $true
    foreach ($id in $formalProgIds) {
        $state = Get-ProgIdState $id
        if (-not $state.IsDevOverride) {
            $allAlreadyDev = $false
            break
        }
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
        $json = $backup | ConvertTo-Json -Depth 5
        New-Item -ItemType Directory -Force -Path $devRoot | Out-Null
        [IO.File]::WriteAllText($backupPath, $json, [Text.Encoding]::UTF8)
    }

    if ($allAlreadyDev) {
        Write-Output "Qiewer Development Runtime is already fully enabled ($($formalProgIds.Count)/$($formalProgIds.Count)). Preserved existing backup."
        exit 0
    }

    foreach ($id in $formalProgIds) {
        $cmdKey = "HKCU:\Software\Classes\$id\shell\open\command"
        if (-not (Test-Path -LiteralPath $cmdKey)) {
            New-Item -Path $cmdKey -Force | Out-Null
        }
        Set-ItemProperty -LiteralPath $cmdKey -Name '(default)' -Value $openCommand -Type String
    }
    Refresh-Shell
    Write-Output "Enabled Qiewer Development Runtime for $($formalProgIds.Count) formal ProgIDs -> $devExe"
    exit 0
}

if ($Mode -eq 'Disable') {
    if (Test-Path -LiteralPath $backupPath -PathType Leaf) {
        $backup = Get-Content -LiteralPath $backupPath -Raw | ConvertFrom-Json
        foreach ($entry in @($backup.Entries)) {
            Restore-DevProgIdEntry $entry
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
                    Remove-ItemProperty -LiteralPath $cmdKey -Name '(default)' -ErrorAction Stop
                }
            }
        }
    }
    Refresh-Shell
    Write-Output "Disabled Qiewer Development Runtime; restored $($formalProgIds.Count) formal ProgIDs to formal installation."
    exit 0
}
