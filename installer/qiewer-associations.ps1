param(
  [Parameter(Mandatory = $true)]
  [ValidateSet('Apply', 'Restore')]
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

function Apply-Choice([string]$Extension, [string]$ProgId) {
  $sessionPrevious = Get-CurrentChoice $Extension
  $backupAlreadyExists = Test-Path -LiteralPath (Get-BackupKey $Extension)
  Repair-LegacyBackup $Extension
  if ($backupAlreadyExists -and $sessionPrevious.Present -and
      -not (Test-QiewerProgId $sessionPrevious.ProgId)) {
    # A previous Qiewer installation created the backup, but the user later
    # chose another application. Upgrades must preserve that newer choice.
    return
  }
  $newBackup = Save-PreviousChoice $Extension
  $script:appliedThisRun.Add([pscustomobject]@{
      Extension = $Extension
      TargetProgId = $ProgId
      PreviousPresent = $sessionPrevious.Present
      PreviousProgId = $sessionPrevious.ProgId
      NewBackup = $newBackup
    })
  Set-FTA -ProgId $ProgId -Extension $Extension -NoRefresh | Out-Null
  $actual = Get-CurrentChoice $Extension
  if (-not $actual.Present -or
      -not $actual.ProgId.Equals($ProgId, [System.StringComparison]::OrdinalIgnoreCase)) {
    throw "Association verification failed: $Extension -> $($actual.ProgId)"
  }
}

function Restore-SessionChoice($Record) {
  $current = Get-CurrentChoice $Record.Extension
  if ($current.Present -and
      $current.ProgId.Equals($Record.TargetProgId, [System.StringComparison]::OrdinalIgnoreCase)) {
    if ($Record.PreviousPresent) {
      Set-FTA -ProgId $Record.PreviousProgId -Extension $Record.Extension -NoRefresh | Out-Null
    } else {
      Remove-UserChoice $Record.Extension
    }
  }
  if ($Record.NewBackup) {
    Remove-Item -LiteralPath (Get-BackupKey $Record.Extension) -Recurse -Force -ErrorAction SilentlyContinue
  }
}

function Restore-Choice([string]$BackupKey) {
  $extension = '.' + (Split-Path -Leaf $BackupKey)
  $backup = Get-ItemProperty -LiteralPath $BackupKey
  $choiceKey = Join-Path (Join-Path $userChoiceRoot $extension) 'UserChoice'
  $current = Get-ItemProperty -LiteralPath $choiceKey -ErrorAction SilentlyContinue
  $isQiewer = $null -ne $current -and (Test-QiewerProgId ([string]$current.ProgId))
  if ($isQiewer) {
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

if ($Mode -eq 'Apply') {
  $script:appliedThisRun = New-Object 'System.Collections.Generic.List[object]'
  try {
    foreach ($extension in (Get-ExtensionList $ImageExtensions)) { Apply-Choice $extension 'Qiewer.Image' }
    foreach ($extension in (Get-ExtensionList $PsdExtensions)) { Apply-Choice $extension 'Qiewer.PSD' }
    foreach ($extension in (Get-ExtensionList $AiExtensions)) { Apply-Choice $extension 'Qiewer.AI' }
    foreach ($extension in (Get-ExtensionList $PdfExtensions)) { Apply-Choice $extension 'Qiewer.PDF' }
    foreach ($extension in (Get-ExtensionList $FbxExtensions)) { Apply-Choice $extension 'Qiewer.FBX' }
    foreach ($extension in (Get-ExtensionList $ObjExtensions)) { Apply-Choice $extension 'Qiewer.OBJ' }
    foreach ($extension in (Get-ExtensionList $StlExtensions)) { Apply-Choice $extension 'Qiewer.STL' }
    foreach ($extension in (Get-ExtensionList $GlbExtensions)) { Apply-Choice $extension 'Qiewer.GLB' }
    foreach ($extension in (Get-ExtensionList $GltfExtensions)) { Apply-Choice $extension 'Qiewer.GLTF' }
    foreach ($extension in (Get-ExtensionList $HdrExtensions)) { Apply-Choice $extension 'Qiewer.HDR' }
    foreach ($extension in (Get-ExtensionList $ExrExtensions)) { Apply-Choice $extension 'Qiewer.EXR' }
    foreach ($extension in (Get-ExtensionList $PicExtensions)) { Apply-Choice $extension 'Qiewer.PIC' }
  } catch {
    $applyError = $_
    for ($index = $script:appliedThisRun.Count - 1; $index -ge 0; $index--) {
      try { Restore-SessionChoice $script:appliedThisRun[$index] } catch {}
    }
    throw $applyError
  }
} else {
  if (Test-Path -LiteralPath $backupRoot) {
    @(Get-ChildItem -LiteralPath $backupRoot -ErrorAction SilentlyContinue) | ForEach-Object { Restore-Choice $_.PSPath }
    Remove-Item -LiteralPath $backupRoot -Recurse -Force -ErrorAction SilentlyContinue
  }
}
