param([Parameter(Mandatory=$true)][ValidateSet('Inspect','Register','Unregister')][string]$Mode)

$ErrorActionPreference = 'Stop'
$root = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$exe = Join-Path $root 'dev_run\Qiewer.exe'
$formal = 'HKLM:\SOFTWARE\Qiewer\Capabilities\FileAssociations'
$dev = 'HKCU:\Software\QiewerDev\Capabilities'
$devMap = Join-Path $dev 'FileAssociations'
$registered = 'HKCU:\Software\RegisteredApplications'
$classes = 'HKCU:\Software\Classes'
$appName = 'Qiewer Development'

function Get-FormalAssociations {
    if (-not (Test-Path -LiteralPath $formal)) { throw 'Installed Qiewer Capabilities are missing.' }
    $map = @{}
    $props = (Get-ItemProperty -LiteralPath $formal).PSObject.Properties
    foreach ($prop in $props) {
        if ($prop.Name -notmatch '^\.[a-z0-9]+$') { continue }
        $id = [string]$prop.Value
        if ($id -notmatch '^Qiewer\.[A-Za-z0-9]+$') { throw "Unexpected formal ProgID for $($prop.Name): $id" }
        $machineCommand = Join-Path 'HKLM:\SOFTWARE\Classes' ($id + '\shell\open\command')
        if (-not (Test-Path -LiteralPath $machineCommand)) { throw "Formal ProgID is not installed: $id" }
        $actual = [string](Get-ItemProperty -LiteralPath $machineCommand).'(default)'
        if ($actual -notmatch '^"([A-Za-z]:\\[^"\r\n]*\\Qiewer\.exe)" "%1"$' -or
            -not (Test-Path -LiteralPath $matches[1] -PathType Leaf) -or
            $matches[1].StartsWith($root, [StringComparison]::OrdinalIgnoreCase)) {
            throw "Formal ProgID does not point to the installed Qiewer: $id -> $actual"
        }
        $map[$prop.Name.ToLowerInvariant()] = $id
    }
    if ($map.Count -eq 0) { throw 'Installed Qiewer advertises no file associations.' }
    return $map
}

function Get-DevMap {
    $map = @{}
    if (-not (Test-Path -LiteralPath $devMap)) { return $map }
    foreach ($prop in (Get-ItemProperty -LiteralPath $devMap).PSObject.Properties) {
        if ($prop.Name -match '^\.[a-z0-9]+$') { $map[$prop.Name.ToLowerInvariant()] = [string]$prop.Value }
    }
    return $map
}

function Set-String([string]$Key, [string]$Name, [string]$Value) {
    if (-not (Test-Path -LiteralPath $Key)) { New-Item -Path $Key | Out-Null }
    if ($Name -eq '') { $Name = '(default)' }
    Set-ItemProperty -LiteralPath $Key -Name $Name -Value $Value -Type String
}

if ($Mode -eq 'Inspect') {
    $formalMap = Get-FormalAssociations
    $current = Get-DevMap
    Write-Output "FormalScope=$($formalMap.Count)"
    foreach ($ext in @($formalMap.Keys | Sort-Object)) {
        Write-Output "$ext $($formalMap[$ext]) -> Qiewer.Dev.$($formalMap[$ext].Substring(7))"
    }
    Write-Output "DevRegistered=$($current.Count)"
    Write-Output "DevExecutable=$exe"
    exit 0
}

if ($Mode -eq 'Unregister') {
    $old = Get-DevMap
    foreach ($ext in @($old.Keys)) {
        $id = $old[$ext]
        $openWith = Join-Path $classes ($ext + '\OpenWithProgids')
        if (Test-Path -LiteralPath $openWith) {
            Remove-ItemProperty -LiteralPath $openWith -Name $id -ErrorAction SilentlyContinue
        }
    }
    foreach ($id in @($old.Values | Select-Object -Unique)) {
        $key = Join-Path $classes $id
        if ($id -match '^Qiewer\.Dev\.[A-Za-z0-9]+$' -and (Test-Path -LiteralPath $key)) {
            Remove-Item -LiteralPath $key -Recurse -Force
        }
    }
    if (Test-Path -LiteralPath $dev) { Remove-Item -LiteralPath $dev -Recurse -Force }
    if (Test-Path -LiteralPath $registered) {
        Remove-ItemProperty -LiteralPath $registered -Name $appName -ErrorAction SilentlyContinue
    }
    Write-Output "Unregistered Qiewer Development ($($old.Count) formats); UserChoice was untouched."
    exit 0
}

if (-not (Test-Path -LiteralPath $exe -PathType Leaf)) { throw "Deploy a validated Qiewer first: $exe" }
$formalMap = Get-FormalAssociations
$old = Get-DevMap
foreach ($ext in @($old.Keys)) {
    $newId = if ($formalMap.ContainsKey($ext)) { 'Qiewer.Dev.' + $formalMap[$ext].Substring(7) } else { '' }
    if ($old[$ext] -ne $newId) {
        $key = Join-Path $classes ($ext + '\OpenWithProgids')
        if (Test-Path -LiteralPath $key) {
            Remove-ItemProperty -LiteralPath $key -Name $old[$ext] -ErrorAction SilentlyContinue
        }
        Remove-ItemProperty -LiteralPath $devMap -Name $ext -ErrorAction SilentlyContinue
    }
}
$currentIds = @($formalMap.Values | ForEach-Object { 'Qiewer.Dev.' + $_.Substring(7) } | Select-Object -Unique)
foreach ($oldId in @($old.Values | Select-Object -Unique)) {
    if ($oldId -notin $currentIds -and $oldId -match '^Qiewer\.Dev\.[A-Za-z0-9]+$') {
        $key = Join-Path $classes $oldId
        if (Test-Path -LiteralPath $key) { Remove-Item -LiteralPath $key -Recurse -Force }
    }
}
Set-String $registered $appName 'Software\QiewerDev\Capabilities'
Set-String $dev 'ApplicationName' $appName
Set-String $dev 'ApplicationDescription' 'Qiewer fixed development runtime'
foreach ($ext in @($formalMap.Keys | Sort-Object)) {
    $id = 'Qiewer.Dev.' + $formalMap[$ext].Substring(7)
    $idKey = Join-Path $classes $id
    Set-String $idKey '' "$appName $($formalMap[$ext].Substring(7))"
    Set-String (Join-Path $idKey 'DefaultIcon') '' "$exe,0"
    Set-String (Join-Path $idKey 'shell\open\command') '' ('"' + $exe + '" "%1"')
    Set-String $devMap $ext $id
    Set-String (Join-Path $classes ($ext + '\OpenWithProgids')) $id ''
}
Write-Output "Registered Qiewer Development: $($formalMap.Count) formats -> $exe"
Write-Output 'UserChoice and extension default values were untouched.'
