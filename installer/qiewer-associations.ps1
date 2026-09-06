param(
  [Parameter(Mandatory = $true)]
  [ValidateSet('Apply', 'Reconcile', 'Restore')]
  [string]$Mode,
  [Parameter(Mandatory = $true)]
  [string]$SftaPath,
  [string]$ImageExtensions = '',
  [string]$PsdExtensions = '',
  [string]$AiExtensions = '',
  [string]$PdfExtensions = '',
  [string]$FbxExtensions = '',
  [string]$ObjExtensions = '',
  [string]$StlExtensions = '',
  [string]$GlbExtensions = '',
  [string]$GltfExtensions = '',
  [string]$HdrExtensions = '',
  [string]$ExrExtensions = '',
  [string]$PicExtensions = ''
)

$ErrorActionPreference = 'Stop'
. $SftaPath

$backupRoot = 'HKCU:\Software\Qiewer\Installer\UserChoiceBackup'
$userChoiceRoot = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Explorer\FileExts'

Add-Type -TypeDefinition @'
using System;
using System.ComponentModel;
using System.Runtime.InteropServices;

namespace Qiewer.Associations {
  public static class RegistryChoice {
    [DllImport("advapi32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    private static extern int RegDeleteKey(UIntPtr hKey, string subKey);

    public static void DeleteCurrentUserKey(string subKey) {
      int result = RegDeleteKey((UIntPtr)0x80000001u, subKey);
      if (result != 0 && result != 2) {
        throw new Win32Exception(result);
      }
    }
  }
}
'@

function Get-ExtensionList([string]$Value) {
  if ([string]::IsNullOrWhiteSpace($Value)) { return @() }
  return @($Value.Split(',') | ForEach-Object { $_.Trim().ToLowerInvariant() } | Where-Object { $_ })
}

function Get-BackupKey([string]$Extension) {
  return Join-Path $backupRoot $Extension.TrimStart('.')
}

function Test-QiewerProgId([string]$ProgId) {
  return -not [string]::IsNullOrWhiteSpace($ProgId) -and
    $ProgId.StartsWith('Qiewer.', [System.StringComparison]::OrdinalIgnoreCase)
}

function Get-CurrentChoice([string]$Extension) {
  $choiceKey = Join-Path (Join-Path $userChoiceRoot $Extension) 'UserChoice'
  $choice = Get-ItemProperty -LiteralPath $choiceKey -ErrorAction SilentlyContinue
  if ($null -ne $choice -and -not [string]::IsNullOrWhiteSpace([string]$choice.ProgId)) {
    return [pscustomobject]@{ Present = $true; ProgId = [string]$choice.ProgId }
  }
  return [pscustomobject]@{ Present = $false; ProgId = '' }
}

function Get-BackupState([string]$Extension) {
  $backupKey = Get-BackupKey $Extension
  if (-not (Test-Path -LiteralPath $backupKey)) {
    return [pscustomobject]@{ Exists = $false; Present = $false; ProgId = '' }
  }
  $backup = Get-ItemProperty -LiteralPath $backupKey
  $present = [int]$backup.Present -eq 1
  return [pscustomobject]@{
    Exists = $true
    Present = $present
    ProgId = if ($present) { [string]$backup.ProgId } else { '' }
  }
}

function Save-PreviousChoice([string]$Extension) {
  $backupKey = Get-BackupKey $Extension
  if (Test-Path -LiteralPath $backupKey) { return $false }
  New-Item -Path $backupKey -Force | Out-Null
  $previous = Get-CurrentChoice $Extension
  if ($previous.Present -and -not (Test-QiewerProgId $previous.ProgId)) {
    Set-ItemProperty -LiteralPath $backupKey -Name Present -Value 1 -Type DWord
    Set-ItemProperty -LiteralPath $backupKey -Name ProgId -Value $previous.ProgId -Type String
  } else {
    Set-ItemProperty -LiteralPath $backupKey -Name Present -Value 0 -Type DWord
  }
  return $true
}

function Repair-LegacyBackup([string]$Extension) {
  $backupKey = Get-BackupKey $Extension
  if (-not (Test-Path -LiteralPath $backupKey)) { return }
  $backup = Get-ItemProperty -LiteralPath $backupKey
  if ([int]$backup.Present -eq 1 -and (Test-QiewerProgId ([string]$backup.ProgId))) {
    Set-ItemProperty -LiteralPath $backupKey -Name Present -Value 0 -Type DWord
    Remove-ItemProperty -LiteralPath $backupKey -Name ProgId -ErrorAction SilentlyContinue
  }
}

function Remove-UserChoice([string]$Extension) {
  $relativeKey = "Software\Microsoft\Windows\CurrentVersion\Explorer\FileExts\$Extension\UserChoice"
  [Qiewer.Associations.RegistryChoice]::DeleteCurrentUserKey($relativeKey)
}

function Set-ExactChoice([string]$Extension, [bool]$Present, [string]$ProgId) {
  if ($Present) {
    if ([string]::IsNullOrWhiteSpace($ProgId)) { throw "Cannot restore empty ProgId for $Extension" }
    Set-FTA -ProgId $ProgId -Extension $Extension -NoRefresh | Out-Null
  } else {
    Remove-UserChoice $Extension
  }
}

function Get-DesiredChoiceMap {
  $desired = @{}
  foreach ($extension in (Get-ExtensionList $ImageExtensions)) { $desired[$extension] = 'Qiewer.Image' }
  foreach ($extension in (Get-ExtensionList $PsdExtensions)) { $desired[$extension] = 'Qiewer.PSD' }
  foreach ($extension in (Get-ExtensionList $AiExtensions)) { $desired[$extension] = 'Qiewer.AI' }
  foreach ($extension in (Get-ExtensionList $PdfExtensions)) { $desired[$extension] = 'Qiewer.PDF' }
  foreach ($extension in (Get-ExtensionList $FbxExtensions)) { $desired[$extension] = 'Qiewer.FBX' }
  foreach ($extension in (Get-ExtensionList $ObjExtensions)) { $desired[$extension] = 'Qiewer.OBJ' }
  foreach ($extension in (Get-ExtensionList $StlExtensions)) { $desired[$extension] = 'Qiewer.STL' }
  foreach ($extension in (Get-ExtensionList $GlbExtensions)) { $desired[$extension] = 'Qiewer.GLB' }
  foreach ($extension in (Get-ExtensionList $GltfExtensions)) { $desired[$extension] = 'Qiewer.GLTF' }
  foreach ($extension in (Get-ExtensionList $HdrExtensions)) { $desired[$extension] = 'Qiewer.HDR' }
  foreach ($extension in (Get-ExtensionList $ExrExtensions)) { $desired[$extension] = 'Qiewer.EXR' }
  foreach ($extension in (Get-ExtensionList $PicExtensions)) { $desired[$extension] = 'Qiewer.PIC' }
  return $desired
}

function Get-ReconcileExtensionSet([hashtable]$Desired) {
  $extensions = @{}
  foreach ($extension in $Desired.Keys) { $extensions[[string]$extension] = $true }

  if (Test-Path -LiteralPath $backupRoot) {
    foreach ($backupKey in @(Get-ChildItem -LiteralPath $backupRoot -ErrorAction SilentlyContinue)) {
      $extensions['.' + $backupKey.PSChildName.ToLowerInvariant()] = $true
    }
  }

  if (Test-Path -LiteralPath $userChoiceRoot) {
    foreach ($fileExtKey in @(Get-ChildItem -LiteralPath $userChoiceRoot -ErrorAction SilentlyContinue)) {
      $extension = [string]$fileExtKey.PSChildName
      if (-not $extension.StartsWith('.')) { continue }
      $current = Get-CurrentChoice $extension
      if ($current.Present -and (Test-QiewerProgId $current.ProgId)) {
        $extensions[$extension.ToLowerInvariant()] = $true
      }
    }
  }
  return @($extensions.Keys)
}

function Capture-ReconcileState([string]$Extension) {
  $choice = Get-CurrentChoice $Extension
  $backup = Get-BackupState $Extension
  return [pscustomobject]@{
    Extension = $Extension
    ChoicePresent = $choice.Present
    ChoiceProgId = $choice.ProgId
    BackupExists = $backup.Exists
    BackupPresent = $backup.Present
    BackupProgId = $backup.ProgId
  }
}

function Restore-BackupState($Record) {
  $backupKey = Get-BackupKey $Record.Extension
  Remove-Item -LiteralPath $backupKey -Recurse -Force -ErrorAction SilentlyContinue
  if (-not $Record.BackupExists) { return }
  New-Item -Path $backupKey -Force | Out-Null
  Set-ItemProperty -LiteralPath $backupKey -Name Present -Value ($(if ($Record.BackupPresent) { 1 } else { 0 })) -Type DWord
  if ($Record.BackupPresent -and -not [string]::IsNullOrWhiteSpace([string]$Record.BackupProgId)) {
    Set-ItemProperty -LiteralPath $backupKey -Name ProgId -Value ([string]$Record.BackupProgId) -Type String
  }
}

function Restore-ReconcileState($Record) {
  Set-ExactChoice $Record.Extension $Record.ChoicePresent ([string]$Record.ChoiceProgId)
  Restore-BackupState $Record
}

function Apply-Choice([string]$Extension, [string]$ProgId) {
  $sessionPrevious = Get-CurrentChoice $Extension
  $backupAlreadyExists = Test-Path -LiteralPath (Get-BackupKey $Extension)
  Repair-LegacyBackup $Extension
  if ($backupAlreadyExists -and $sessionPrevious.Present -and
      -not (Test-QiewerProgId $sessionPrevious.ProgId)) {
    # The user changed the default application after an earlier Qiewer install.
    # A later upgrade must never take that explicit third-party choice back.
    return
  }
  Save-PreviousChoice $Extension | Out-Null
  Set-FTA -ProgId $ProgId -Extension $Extension -NoRefresh | Out-Null
  $actual = Get-CurrentChoice $Extension
  if (-not $actual.Present -or
      -not $actual.ProgId.Equals($ProgId, [System.StringComparison]::OrdinalIgnoreCase)) {
    throw "Association verification failed: $Extension -> $($actual.ProgId)"
  }
}

function Reconcile-UnselectedChoice([string]$Extension) {
  $current = Get-CurrentChoice $Extension
  if (-not $current.Present -or -not (Test-QiewerProgId $current.ProgId)) {
    # Present third-party choices and already-unassociated extensions are outside
    # Qiewer's authority and are deliberately left untouched.
    return
  }

  Repair-LegacyBackup $Extension
  $backup = Get-BackupState $Extension
  if ($backup.Exists -and $backup.Present -and
      -not (Test-QiewerProgId $backup.ProgId) -and
      -not [string]::IsNullOrWhiteSpace($backup.ProgId)) {
    Set-FTA -ProgId $backup.ProgId -Extension $Extension -NoRefresh | Out-Null
    $actual = Get-CurrentChoice $Extension
    if (-not $actual.Present -or
        -not $actual.ProgId.Equals($backup.ProgId, [System.StringComparison]::OrdinalIgnoreCase)) {
      throw "Association restore verification failed: $Extension -> $($actual.ProgId)"
    }
  } else {
    Remove-UserChoice $Extension
    if ((Get-CurrentChoice $Extension).Present) {
      throw "Association removal verification failed: $Extension"
    }
  }
  Remove-Item -LiteralPath (Get-BackupKey $Extension) -Recurse -Force -ErrorAction SilentlyContinue
}

function Reconcile-ManagedAssociations {
  $desired = Get-DesiredChoiceMap
  $extensions = Get-ReconcileExtensionSet $desired
  $changed = New-Object 'System.Collections.Generic.List[object]'
  try {
    foreach ($extension in $extensions) {
      $current = Get-CurrentChoice $extension
      if ($desired.ContainsKey($extension)) {
        $targetProgId = [string]$desired[$extension]
        $backupAlreadyExists = Test-Path -LiteralPath (Get-BackupKey $extension)
        if ($backupAlreadyExists -and $current.Present -and
            -not (Test-QiewerProgId $current.ProgId)) {
          continue
        }
        $changed.Add((Capture-ReconcileState $extension))
        Apply-Choice $extension $targetProgId
      } elseif ($current.Present -and (Test-QiewerProgId $current.ProgId)) {
        $changed.Add((Capture-ReconcileState $extension))
        Reconcile-UnselectedChoice $extension
      }
    }
  } catch {
    $reconcileError = $_
    for ($index = $changed.Count - 1; $index -ge 0; $index--) {
      try { Restore-ReconcileState $changed[$index] } catch {}
    }
    throw $reconcileError
  }
}

function Restore-Choice([string]$BackupKey) {
  $extension = '.' + (Split-Path -Leaf $BackupKey)
  $backup = Get-ItemProperty -LiteralPath $BackupKey
  $current = Get-CurrentChoice $extension
  if ($current.Present -and (Test-QiewerProgId $current.ProgId)) {
    if ([int]$backup.Present -eq 1 -and
        -not (Test-QiewerProgId ([string]$backup.ProgId)) -and
        -not [string]::IsNullOrWhiteSpace([string]$backup.ProgId)) {
      Set-FTA -ProgId ([string]$backup.ProgId) -Extension $extension -NoRefresh | Out-Null
      $restored = Get-CurrentChoice $extension
      if (-not $restored.Present -or
          -not $restored.ProgId.Equals([string]$backup.ProgId, [System.StringComparison]::OrdinalIgnoreCase)) {
        throw "Association restore verification failed: $extension -> $($restored.ProgId)"
      }
    } else {
      Remove-UserChoice $extension
      if ((Get-CurrentChoice $extension).Present) {
        throw "Association removal verification failed: $extension"
      }
    }
  }
  Remove-Item -LiteralPath $BackupKey -Recurse -Force
}

if ($Mode -eq 'Restore') {
  if (Test-Path -LiteralPath $backupRoot) {
    @(Get-ChildItem -LiteralPath $backupRoot -ErrorAction SilentlyContinue) | ForEach-Object { Restore-Choice $_.PSPath }
    Remove-Item -LiteralPath $backupRoot -Recurse -Force -ErrorAction SilentlyContinue
  }
} else {
  # Apply is retained as an installer compatibility alias. Both modes execute
  # the same desired-state reconciliation, including unchecked legacy choices.
  Reconcile-ManagedAssociations
}
