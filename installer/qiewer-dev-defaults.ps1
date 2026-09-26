param([Parameter(Mandatory=$true)][ValidateSet('Inspect','Apply','Restore')][string]$Mode)

$ErrorActionPreference = 'Stop'
$root = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$run = Join-Path $root 'dev_run'
$exe = Join-Path $run 'Qiewer.exe'
$backup = Join-Path $run 'previous_default_apps.json'
$formalKey = 'HKLM:\SOFTWARE\Qiewer\Capabilities\FileAssociations'
$devKey = 'HKCU:\Software\QiewerDev\Capabilities\FileAssociations'
$fileExts = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Explorer\FileExts'
$sfta = Join-Path $root 'third_party\PS-SFTA\SFTA.ps1'

Add-Type -TypeDefinition @'
using System;
using System.ComponentModel;
using System.Runtime.InteropServices;
namespace Qiewer.DevDefaults {
  public static class RegistryChoice {
    [DllImport("advapi32.dll", SetLastError=true, CharSet=CharSet.Unicode)]
    private static extern int RegDeleteKey(UIntPtr hKey, string subKey);
    [DllImport("advapi32.dll", SetLastError=true, CharSet=CharSet.Unicode)]
    private static extern int RegDeleteTree(UIntPtr hKey, string subKey);
    [DllImport("shell32.dll")]
    private static extern void SHChangeNotify(int eventId, int flags, IntPtr item1, IntPtr item2);
    public static void Refresh() { SHChangeNotify(0x08000000, 0, IntPtr.Zero, IntPtr.Zero); }
    public static void DeleteChoice(string subKey) {
      int code = RegDeleteKey((UIntPtr)0x80000001u, subKey);
      if (code != 0 && code != 2) throw new Win32Exception(code);
    }
    public static void DeleteTree(string subKey) {
      int code = RegDeleteTree((UIntPtr)0x80000001u, subKey);
      if (code != 0 && code != 2) throw new Win32Exception(code);
    }
  }
}
'@

function Get-Choice([string]$Extension) {
    $base = Join-Path $fileExts $Extension
    $latest = Join-Path $base 'UserChoiceLatest\ProgId'
    $latestId = (Get-ItemProperty -LiteralPath $latest -ErrorAction SilentlyContinue).ProgId
    if (-not [string]::IsNullOrWhiteSpace([string]$latestId)) { return [string]$latestId }
    $id = Get-DirectChoice $Extension
    if ($id) { return [string]$id }
    return ''
}

function Get-DirectChoice([string]$Extension) {
    $key = Join-Path (Join-Path $fileExts $Extension) 'UserChoice'
    return [string](Get-ItemProperty -LiteralPath $key -ErrorAction SilentlyContinue).ProgId
}

function Get-Map([string]$Key) {
    if (-not (Test-Path -LiteralPath $Key)) { throw "Missing association map: $Key" }
    $map = @{}
    foreach ($property in (Get-ItemProperty -LiteralPath $Key).PSObject.Properties) {
        if ($property.Name -match '^\.[a-z0-9]+$') { $map[$property.Name.ToLowerInvariant()] = [string]$property.Value }
    }
    if ($map.Count -eq 0) { throw "Empty association map: $Key" }
    return $map
}

function Get-TargetMap {
    $formal = Get-Map $formalKey
    $dev = Get-Map $devKey
    if ($formal.Count -ne $dev.Count) { throw 'Formal and development association scopes differ. Rerun qiewer-dev-associations.ps1 -Mode Register first.' }
    foreach ($extension in $formal.Keys) {
        $expected = 'Qiewer.Dev.' + $formal[$extension].Substring(7)
        if ($dev[$extension] -ne $expected) { throw "Development association mismatch: $extension" }
        $commandKey = "HKCU:\Software\Classes\$expected\shell\open\command"
        $command = (Get-ItemProperty -LiteralPath $commandKey -ErrorAction SilentlyContinue).'(default)'
        if ($command -ne ('"' + $exe + '" "%1"')) { throw "Development command mismatch: $expected" }
    }
    return $dev
}

function Remove-LatestChoice([string]$Extension) {
    [Qiewer.DevDefaults.RegistryChoice]::DeleteTree("Software\Microsoft\Windows\CurrentVersion\Explorer\FileExts\$Extension\UserChoiceLatest")
}

function Set-Choice([string]$Extension, [string]$ProgId) {
    if ((Get-Choice $Extension) -eq $ProgId) { return }
    if ($ProgId) {
        Set-FTA -ProgId $ProgId -Extension $Extension -NoRefresh | Out-Null
        if ((Get-Choice $Extension) -ne $ProgId) {
            if ((Get-DirectChoice $Extension) -ne $ProgId) {
                throw "PS-SFTA did not set UserChoice for $Extension; UserChoiceLatest was retained."
            }
            # The formal installer uses this for a stale UserChoiceLatest entry.
            Remove-LatestChoice $Extension
            Set-FTA -ProgId $ProgId -Extension $Extension -NoRefresh | Out-Null
        }
    } else {
        [Qiewer.DevDefaults.RegistryChoice]::DeleteChoice("Software\Microsoft\Windows\CurrentVersion\Explorer\FileExts\$Extension\UserChoice")
        Remove-LatestChoice $Extension
    }
    if ((Get-Choice $Extension) -ne $ProgId) { throw "Default-app verification failed: $Extension -> $(Get-Choice $Extension)" }
}

if ($Mode -eq 'Restore') {
    if (-not (Test-Path -LiteralPath $backup -PathType Leaf)) { throw "No saved defaults: $backup" }
    if (-not (Test-Path -LiteralPath $sfta -PathType Leaf)) { throw "Missing installer association helper: $sfta" }
    . $sfta
    $saved = Get-Content -LiteralPath $backup -Raw | ConvertFrom-Json
    if ($saved.Schema -ne 1) { throw 'Unsupported default-app backup schema.' }
    $restored = 0
    $skipped = 0
    foreach ($entry in @($saved.Choices)) {
        $extension = [string]$entry.Extension
        $devId = [string]$entry.DevProgId
        if ($extension -notmatch '^\.[a-z0-9]+$' -or $devId -notmatch '^Qiewer\.Dev\.[A-Za-z0-9]+$') {
            throw "Invalid backup entry: $extension"
        }
        if ((Get-Choice $extension) -ne $devId) { $skipped++; continue }
        Set-Choice $extension ([string]$entry.PreviousProgId)
        $restored++
    }
    Remove-Item -LiteralPath $backup -Force
    [Qiewer.DevDefaults.RegistryChoice]::Refresh()
    Write-Output "Restored=$restored SkippedUserChanged=$skipped; development registration was retained."
    exit 0
}

$targets = Get-TargetMap
if ($Mode -eq 'Inspect') {
    foreach ($extension in @($targets.Keys | Sort-Object)) {
        Write-Output "$extension current=$(Get-Choice $extension) target=$($targets[$extension])"
    }
    Write-Output "Formats=$($targets.Count) BackupExists=$(Test-Path -LiteralPath $backup)"
    exit 0
}

if (-not (Test-Path -LiteralPath $sfta -PathType Leaf)) { throw "Missing installer association helper: $sfta" }
. $sfta

if (-not (Test-Path -LiteralPath $exe -PathType Leaf)) { throw "Missing fixed development EXE: $exe" }
if (Test-Path -LiteralPath $backup) {
    $pending = @($targets.Keys | Where-Object { (Get-Choice $_) -ne $targets[$_] })
    if ($pending.Count -eq 0) { Write-Output "AlreadyDefault=$($targets.Count)"; exit 0 }
    throw "A prior default-app backup exists. Restore it before applying again: $backup"
}

$choices = @($targets.Keys | Sort-Object | ForEach-Object {
    [pscustomobject]@{ Extension = $_; PreviousProgId = (Get-Choice $_); DevProgId = $targets[$_] }
})
$snapshot = [pscustomobject]@{ Schema = 1; Choices = $choices }
$temp = $backup + '.new'
[IO.File]::WriteAllText($temp, ($snapshot | ConvertTo-Json -Depth 5), [Text.Encoding]::UTF8)
Move-Item -LiteralPath $temp -Destination $backup
try {
    foreach ($entry in $choices) { Set-Choice $entry.Extension $entry.DevProgId }
    [Qiewer.DevDefaults.RegistryChoice]::Refresh()
    Write-Output "DevelopmentDefault=$($choices.Count) Backup=$backup"
} catch {
    $failure = $_
    $restoreErrors = @()
    foreach ($entry in $choices) {
        if ((Get-Choice $entry.Extension) -eq $entry.DevProgId -or
            (Get-DirectChoice $entry.Extension) -eq $entry.DevProgId) {
            try { Set-Choice $entry.Extension $entry.PreviousProgId }
            catch { $restoreErrors += "$($entry.Extension): $_" }
        }
    }
    if ($restoreErrors.Count -eq 0) { Remove-Item -LiteralPath $backup -Force }
    else { Write-Warning "Partial restore needs attention: $($restoreErrors -join '; ')" }
    [Qiewer.DevDefaults.RegistryChoice]::Refresh()
    throw $failure
}
