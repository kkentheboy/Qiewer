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
  [string]$PicExtensions = '',
  [switch]$Force
)

$ErrorActionPreference = 'Stop'
. $SftaPath

$backupRoot = 'HKCU:\Software\Qiewer\Installer\UserChoiceBackup'
$userChoiceRoot = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Explorer\FileExts'
$reconcileStateValue = 'ReconciledDesiredChoices'

Add-Type -TypeDefinition @'
using System;
using System.ComponentModel;
using System.Runtime.InteropServices;

namespace Qiewer.Associations {
  public static class RegistryChoice {
    [DllImport("advapi32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    private static extern int RegDeleteKey(UIntPtr hKey, string subKey);

    [DllImport("advapi32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    private static extern int RegDeleteTree(UIntPtr hKey, string subKey);

    public static void DeleteCurrentUserKey(string subKey) {
      int result = RegDeleteKey((UIntPtr)0x80000001u, subKey);
      if (result != 0 && result != 2) {
        throw new Win32Exception(result);
      }
    }

    public static void DeleteCurrentUserTree(string subKey) {
      int result = RegDeleteTree((UIntPtr)0x80000001u, subKey);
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

function Get-CurrentClassChoice([string]$Extension) {
  $classKey = "HKCU:\Software\Classes\$Extension"
  if (Test-Path -LiteralPath $classKey) {
    $val = (Get-ItemProperty -LiteralPath $classKey -ErrorAction SilentlyContinue).'(default)'
    if ($null -ne $val -and -not [string]::IsNullOrWhiteSpace([string]$val)) {
      return [pscustomobject]@{ Present = $true; ProgId = [string]$val }
    }
  }
  return [pscustomobject]@{ Present = $false; ProgId = '' }
}

function Set-ClassChoice([string]$Extension, [bool]$Present, [string]$ProgId) {
  $classKey = "HKCU:\Software\Classes\$Extension"
  if ($Present) {
    if ([string]::IsNullOrWhiteSpace($ProgId)) { throw "Cannot restore empty ProgId for class $Extension" }
    if (-not (Test-Path -LiteralPath $classKey)) { New-Item -Path $classKey -Force | Out-Null }
    Set-ItemProperty -LiteralPath $classKey -Name '(default)' -Value $ProgId
  } else {
    if (Test-Path -LiteralPath $classKey) {
      Remove-ItemProperty -LiteralPath $classKey -Name '(default)' -ErrorAction SilentlyContinue
    }
  }
}

function Get-CurrentChoice([string]$Extension) {
  $uclProgKey = Join-Path (Join-Path $userChoiceRoot $Extension) 'UserChoiceLatest\ProgId'
  if (Test-Path -LiteralPath $uclProgKey) {
    $ucl = Get-ItemProperty -LiteralPath $uclProgKey -ErrorAction SilentlyContinue
    if ($null -ne $ucl -and -not [string]::IsNullOrWhiteSpace([string]$ucl.ProgId)) {
      return [pscustomobject]@{ Present = $true; ProgId = [string]$ucl.ProgId }
    }
  }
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
    return [pscustomobject]@{ Exists = $false; Present = $false; ProgId = ''; ClassPresent = $false; ClassProgId = '' }
  }
  $backup = Get-ItemProperty -LiteralPath $backupKey
  $present = [int]$backup.Present -eq 1
  $classPresent = $backup.PSObject.Properties['ClassPresent'] -and [int]$backup.ClassPresent -eq 1
  return [pscustomobject]@{
    Exists = $true
    Present = $present
    ProgId = if ($present) { [string]$backup.ProgId } else { '' }
    ClassPresent = $classPresent
    ClassProgId = if ($classPresent) { [string]$backup.ClassProgId } else { '' }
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
  $prevClass = Get-CurrentClassChoice $Extension
  if ($prevClass.Present -and -not (Test-QiewerProgId $prevClass.ProgId)) {
    Set-ItemProperty -LiteralPath $backupKey -Name ClassPresent -Value 1 -Type DWord
    Set-ItemProperty -LiteralPath $backupKey -Name ClassProgId -Value $prevClass.ProgId -Type String
  } else {
    Set-ItemProperty -LiteralPath $backupKey -Name ClassPresent -Value 0 -Type DWord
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
  if ($backup.PSObject.Properties['ClassPresent'] -and [int]$backup.ClassPresent -eq 1 -and
      (Test-QiewerProgId ([string]$backup.ClassProgId))) {
    Set-ItemProperty -LiteralPath $backupKey -Name ClassPresent -Value 0 -Type DWord
    Remove-ItemProperty -LiteralPath $backupKey -Name ClassProgId -ErrorAction SilentlyContinue
  }
}

function Remove-UserChoice([string]$Extension) {
  $relativeKey = "Software\Microsoft\Windows\CurrentVersion\Explorer\FileExts\$Extension\UserChoice"
  [Qiewer.Associations.RegistryChoice]::DeleteCurrentUserKey($relativeKey)
  $latestKey = "Software\Microsoft\Windows\CurrentVersion\Explorer\FileExts\$Extension\UserChoiceLatest"
  [Qiewer.Associations.RegistryChoice]::DeleteCurrentUserTree($latestKey)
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
  foreach ($extension in (Get-ExtensionList $PdfExtensions)) {
    # Windows 10/11 UCPD (User Choice Protection Driver) kernel-protects .pdf to safeguard Edge;
    # programmatic UserChoice writes to .pdf are blocked with Access Denied (Win32 error 5).
    if ($extension -ne '.pdf') { $desired[$extension] = 'Qiewer.PDF' }
  }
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

function Convert-DesiredChoiceMapToState([hashtable]$Desired) {
  # This is deliberately readable rather than a hash: it is only a Qiewer-owned
  # cache hint. A missing, malformed, or different value always falls back to
  # the complete reconciliation below.
  $entries = @($Desired.Keys | Sort-Object | ForEach-Object {
    $_ + '=' + [string]$Desired[$_]
  })
  if ($entries.Count -eq 0) { return '(none)' }
  return ($entries -join ';')
}

function Test-ReconcileFastPath([hashtable]$Desired) {
  # A successful full reconciliation records the precise desired set. On the
  # next unchanged upgrade, checking only that set is sufficient: any changed
  # selection, changed default, old installer state, or absent marker uses the
  # full scan so unchecked associations still restore exactly as before.
  if (-not (Test-Path -LiteralPath $backupRoot)) { return $false }
  $state = (Get-ItemProperty -LiteralPath $backupRoot -ErrorAction SilentlyContinue).$reconcileStateValue
  if ([string]::IsNullOrWhiteSpace([string]$state) -or
      -not ([string]$state).Equals((Convert-DesiredChoiceMapToState $Desired),
        [System.StringComparison]::Ordinal)) {
    return $false
  }
  foreach ($extension in $Desired.Keys) {
    $choice = Get-CurrentChoice $extension
    $classChoice = Get-CurrentClassChoice $extension
    $progId = [string]$Desired[$extension]
    if (-not $choice.Present -or
        -not $choice.ProgId.Equals($progId, [System.StringComparison]::OrdinalIgnoreCase) -or
        -not $classChoice.Present -or
        -not $classChoice.ProgId.Equals($progId, [System.StringComparison]::OrdinalIgnoreCase)) {
      return $false
    }
  }
  return $true
}

function Save-ReconcileFastPathState([hashtable]$Desired) {
  if (-not (Test-Path -LiteralPath $backupRoot)) {
    New-Item -Path $backupRoot -Force | Out-Null
  }
  Set-ItemProperty -LiteralPath $backupRoot -Name $reconcileStateValue -Value (Convert-DesiredChoiceMapToState $Desired) -Type String
}

function Test-ReconcileStateMarkerPresent {
  if (-not (Test-Path -LiteralPath $backupRoot)) { return $false }
  $state = Get-ItemProperty -LiteralPath $backupRoot -ErrorAction SilentlyContinue
  if ($null -eq $state) { return $false }
  $property = $state.PSObject.Properties[$reconcileStateValue]
  if ($null -eq $property) { return $false }
  $value = [string]$property.Value
  if ([string]::IsNullOrWhiteSpace($value)) { return $false }
  if ($value -eq '(none)') { return $true }
  foreach ($entry in @($value -split ';')) {
    $separator = $entry.IndexOf('=')
    if ($separator -le 1 -or $separator -ge $entry.Length - 1) { return $false }
    $extension = $entry.Substring(0, $separator)
    $progId = $entry.Substring($separator + 1)
    if (-not $extension.StartsWith('.') -or -not (Test-QiewerProgId $progId)) { return $false }
  }
  return $true
}

function Get-ReconcileExtensionSet([hashtable]$Desired) {
  $extensions = @{}
  foreach ($extension in $Desired.Keys) { $extensions[[string]$extension] = $true }

  if (Test-Path -LiteralPath $backupRoot) {
    foreach ($backupKey in @(Get-ChildItem -LiteralPath $backupRoot -ErrorAction SilentlyContinue)) {
      $extensions['.' + $backupKey.PSChildName.ToLowerInvariant()] = $true
    }
  }

  # Once a successful reconciliation marker exists, desired + backup keys are
  # the complete Qiewer-managed set. Avoid walking Explorer\FileExts and the
  # whole HKCU\Software\Classes hive on every later upgrade. Missing marker
  # means legacy migration, which deliberately keeps the broad discovery below.
  if (Test-ReconcileStateMarkerPresent) {
    return @($extensions.Keys)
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

  if (Test-Path -LiteralPath 'HKCU:\Software\Classes') {
    foreach ($classExtKey in @(Get-ChildItem -LiteralPath 'HKCU:\Software\Classes' -ErrorAction SilentlyContinue)) {
      $extension = [string]$classExtKey.PSChildName
      if (-not $extension.StartsWith('.')) { continue }
      $currentClass = Get-CurrentClassChoice $extension
      if ($currentClass.Present -and (Test-QiewerProgId $currentClass.ProgId)) {
        $extensions[$extension.ToLowerInvariant()] = $true
      }
    }
  }
  return @($extensions.Keys)
}

function Capture-ReconcileState([string]$Extension) {
  $choice = Get-CurrentChoice $Extension
  $classChoice = Get-CurrentClassChoice $Extension
  $backup = Get-BackupState $Extension
  return [pscustomobject]@{
    Extension = $Extension
    ChoicePresent = $choice.Present
    ChoiceProgId = $choice.ProgId
    ClassChoicePresent = $classChoice.Present
    ClassChoiceProgId = $classChoice.ProgId
    BackupExists = $backup.Exists
    BackupPresent = $backup.Present
    BackupProgId = $backup.ProgId
    BackupClassPresent = $backup.ClassPresent
    BackupClassProgId = $backup.ClassProgId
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
  if ($Record.PSObject.Properties['BackupClassPresent']) {
    Set-ItemProperty -LiteralPath $backupKey -Name ClassPresent -Value ($(if ($Record.BackupClassPresent) { 1 } else { 0 })) -Type DWord
    if ($Record.BackupClassPresent -and -not [string]::IsNullOrWhiteSpace([string]$Record.BackupClassProgId)) {
      Set-ItemProperty -LiteralPath $backupKey -Name ClassProgId -Value ([string]$Record.BackupClassProgId) -Type String
    }
  }
}

function Restore-ReconcileState($Record) {
  Set-ExactChoice $Record.Extension $Record.ChoicePresent ([string]$Record.ChoiceProgId)
  if ($Record.PSObject.Properties['ClassChoicePresent']) {
    Set-ClassChoice $Record.Extension $Record.ClassChoicePresent ([string]$Record.ClassChoiceProgId)
  }
  Restore-BackupState $Record
}

function Apply-Choice([string]$Extension, [string]$ProgId) {
  $currentChoice = Get-CurrentChoice $Extension
  $currentClass = Get-CurrentClassChoice $Extension
  if ($currentChoice.Present -and
      $currentChoice.ProgId.Equals($ProgId, [System.StringComparison]::OrdinalIgnoreCase) -and
      $currentClass.Present -and
      $currentClass.ProgId.Equals($ProgId, [System.StringComparison]::OrdinalIgnoreCase)) {
    return
  }
  $sessionPrevious = $currentChoice
  $backupAlreadyExists = Test-Path -LiteralPath (Get-BackupKey $Extension)
  Repair-LegacyBackup $Extension
  if (-not $Force -and $backupAlreadyExists -and $sessionPrevious.Present -and
      -not (Test-QiewerProgId $sessionPrevious.ProgId)) {
    # The user changed the default application after an earlier Qiewer install.
    # A later upgrade must never take that explicit third-party choice back.
    return
  }
  Save-PreviousChoice $Extension | Out-Null
  Set-ClassChoice $Extension $true $ProgId
  $latestKey = "Software\Microsoft\Windows\CurrentVersion\Explorer\FileExts\$Extension\UserChoiceLatest"
  [Qiewer.Associations.RegistryChoice]::DeleteCurrentUserTree($latestKey)
  Set-FTA -ProgId $ProgId -Extension $Extension -NoRefresh | Out-Null
  $actual = Get-CurrentChoice $Extension
  if (-not $actual.Present -or
      -not $actual.ProgId.Equals($ProgId, [System.StringComparison]::OrdinalIgnoreCase)) {
    throw "Association verification failed: $Extension -> $($actual.ProgId)"
  }
}

function Reconcile-UnselectedChoice([string]$Extension) {
  $current = Get-CurrentChoice $Extension
  $currentClass = Get-CurrentClassChoice $Extension
  if ((-not $current.Present -or -not (Test-QiewerProgId $current.ProgId)) -and
      (-not $currentClass.Present -or -not (Test-QiewerProgId $currentClass.ProgId))) {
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

  if ($backup.Exists -and $backup.ClassPresent -and
      -not (Test-QiewerProgId $backup.ClassProgId) -and
      -not [string]::IsNullOrWhiteSpace($backup.ClassProgId)) {
    Set-ClassChoice $Extension $true $backup.ClassProgId
  } else {
    Set-ClassChoice $Extension $false ''
  }

  Remove-Item -LiteralPath (Get-BackupKey $Extension) -Recurse -Force -ErrorAction SilentlyContinue
}

function Reconcile-ManagedAssociations {
  $desired = Get-DesiredChoiceMap
  if (Test-ReconcileFastPath $desired) {
    return
  }
  $extensions = Get-ReconcileExtensionSet $desired
  $changed = New-Object 'System.Collections.Generic.List[object]'
  try {
    foreach ($extension in $extensions) {
      $current = Get-CurrentChoice $extension
      if ($desired.ContainsKey($extension)) {
        $targetProgId = [string]$desired[$extension]
        $currentClass = Get-CurrentClassChoice $extension
        # Avoid a second Capture/Apply read pair for each already-correct
        # selected format during the first upgrade that has no fast-path state.
        if ($current.Present -and
            $current.ProgId.Equals($targetProgId, [System.StringComparison]::OrdinalIgnoreCase) -and
            $currentClass.Present -and
            $currentClass.ProgId.Equals($targetProgId, [System.StringComparison]::OrdinalIgnoreCase)) {
          continue
        }
        $backupAlreadyExists = Test-Path -LiteralPath (Get-BackupKey $extension)
        if (-not $Force -and $backupAlreadyExists -and $current.Present -and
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
  Save-ReconcileFastPathState $desired
}

function Restore-Choice([string]$BackupKey) {
  $extension = '.' + (Split-Path -Leaf $BackupKey)
  $backup = Get-ItemProperty -LiteralPath $BackupKey
  $current = Get-CurrentChoice $extension
  $currentClass = Get-CurrentClassChoice $extension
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
  if ($currentClass.Present -and (Test-QiewerProgId $currentClass.ProgId)) {
    if ($backup.PSObject.Properties['ClassPresent'] -and [int]$backup.ClassPresent -eq 1 -and
        -not (Test-QiewerProgId ([string]$backup.ClassProgId)) -and
        -not [string]::IsNullOrWhiteSpace([string]$backup.ClassProgId)) {
      Set-ClassChoice $extension $true ([string]$backup.ClassProgId)
    } else {
      Set-ClassChoice $extension $false ''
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
