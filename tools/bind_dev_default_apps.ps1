param(
    [ValidateSet('Apply','Plan','Status','Disable')][string]$Mode = 'Apply',
    [string[]]$ExcludeExtensions = @('.psd', '.psb', '.ai', '.exr'),
    [string]$BuildDir = ''
)

$ErrorActionPreference = 'Stop'

$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$issPath = Join-Path $repoRoot 'installer\Qiewer_core.iss'
$assocScript = Join-Path $repoRoot 'installer\qiewer-associations.ps1'
$sftaScript = Join-Path $repoRoot 'third_party\PS-SFTA\SFTA.ps1'
$switchScript = Join-Path $repoRoot 'installer\qiewer-dev-switch.ps1'
$devRunScript = Join-Path $repoRoot 'tools\dev_run.ps1'

$devRoot = [IO.Path]::GetFullPath((Join-Path $env:LOCALAPPDATA 'Programs\QiewerDev'))
$devExe = Join-Path $devRoot 'Qiewer.exe'
$formalInstallKey = 'HKLM:\Software\Classes\Qiewer.Image'

if (-not (Test-Path -LiteralPath $issPath -PathType Leaf)) {
    throw "Single authority installer script not found: $issPath"
}
if (-not (Test-Path -LiteralPath $switchScript -PathType Leaf)) {
    throw "DEV switch script not found: $switchScript"
}

$issText = [IO.File]::ReadAllText($issPath, [Text.Encoding]::UTF8)

$macroToProgId = @{}
foreach ($m in [regex]::Matches($issText, '(?m)^\s*#define\s+(\w+)\s+"(Qiewer\.[^"]+)"\s*$')) {
    $macroToProgId[$m.Groups[1].Value] = $m.Groups[2].Value
}

$varToProgId = @{}
$formalProgIdsOrdered = New-Object 'System.Collections.Generic.List[string]'
foreach ($m in [regex]::Matches($issText, "(?m)^\s*(\w+ProgIdName)\s*=\s*'\{#(\w+)\}';")) {
    $varName = $m.Groups[1].Value
    $macroName = $m.Groups[2].Value
    if ($macroToProgId.ContainsKey($macroName)) {
        $progId = $macroToProgId[$macroName]
        $varToProgId[$varName] = $progId
        if (-not $formalProgIdsOrdered.Contains($progId)) {
            [void]$formalProgIdsOrdered.Add($progId)
        }
    }
}

$capabilities = @{}
$capabilityOrder = New-Object 'System.Collections.Generic.List[string]'
foreach ($m in [regex]::Matches($issText, "RegisterCapability\('(\.[a-z0-9]+)',\s*(\w+ProgIdName)\);")) {
    $ext = $m.Groups[1].Value.ToLowerInvariant()
    $varName = $m.Groups[2].Value
    if (-not $varToProgId.ContainsKey($varName)) {
        throw "Failed to resolve ProgId variable '$varName' for extension '$ext' in $issPath"
    }
    $progId = $varToProgId[$varName]
    if (-not $capabilities.ContainsKey($ext)) {
        $capabilities[$ext] = $progId
        [void]$capabilityOrder.Add($ext)
    }
}

if ($capabilities.Count -eq 0) {
    throw "Failed to parse any RegisterCapability entries from $issPath"
}

$excludeSet = New-Object 'System.Collections.Generic.HashSet[string]' ([System.StringComparer]::OrdinalIgnoreCase)
foreach ($rawItem in @($ExcludeExtensions)) {
    if ($null -eq $rawItem) { continue }
    foreach ($piece in ($rawItem -split ',')) {
        $trimmed = $piece.Trim().ToLowerInvariant()
        if (-not $trimmed) { continue }
        if (-not $trimmed.StartsWith('.')) {
            $trimmed = '.' + $trimmed
        }
        [void]$excludeSet.Add($trimmed)
    }
}

$allExtensionsByProgId = @{}
foreach ($progId in $formalProgIdsOrdered) {
    $allExtensionsByProgId[$progId] = New-Object 'System.Collections.Generic.List[string]'
}

$excludedMatched = New-Object 'System.Collections.Generic.List[string]'
$ucpdProtected = New-Object 'System.Collections.Generic.List[string]'
$bindByProgId = @{}

foreach ($ext in $capabilityOrder) {
    $progId = $capabilities[$ext]
    if (-not $allExtensionsByProgId.ContainsKey($progId)) {
        $allExtensionsByProgId[$progId] = New-Object 'System.Collections.Generic.List[string]'
    }
    [void]$allExtensionsByProgId[$progId].Add($ext)

    if ($excludeSet.Contains($ext)) {
        [void]$excludedMatched.Add($ext)
        continue
    }
    if ($ext -eq '.pdf') {
        [void]$ucpdProtected.Add($ext)
        continue
    }
    if (-not $bindByProgId.ContainsKey($progId)) {
        $bindByProgId[$progId] = New-Object 'System.Collections.Generic.List[string]'
    }
    [void]$bindByProgId[$progId].Add($ext)
}

$excludedProgIds = @()
$enabledProgIds = @()
foreach ($progId in $formalProgIdsOrdered) {
    $extsForProgId = $allExtensionsByProgId[$progId]
    if ($extsForProgId.Count -gt 0) {
        $allExcluded = $true
        foreach ($ext in $extsForProgId) {
            if (-not $excludeSet.Contains($ext)) {
                $allExcluded = $false
                break
            }
        }
        if ($allExcluded) {
            $excludedProgIds += $progId
        } else {
            $enabledProgIds += $progId
        }
    } else {
        $enabledProgIds += $progId
    }
}

$progIdToParam = @{
    'Qiewer.Image' = 'ImageExtensions'
    'Qiewer.PSD'   = 'PsdExtensions'
    'Qiewer.AI'    = 'AiExtensions'
    'Qiewer.FBX'   = 'FbxExtensions'
    'Qiewer.OBJ'   = 'ObjExtensions'
    'Qiewer.STL'   = 'StlExtensions'
    'Qiewer.GLB'   = 'GlbExtensions'
    'Qiewer.GLTF'  = 'GltfExtensions'
    'Qiewer.HDR'   = 'HdrExtensions'
    'Qiewer.EXR'   = 'ExrExtensions'
    'Qiewer.PIC'   = 'PicExtensions'
}

function Get-CurrentUserChoice([string]$Extension) {
    $ucKey = "HKCU:\Software\Microsoft\Windows\CurrentVersion\Explorer\FileExts\$Extension\UserChoice"
    $uc = Get-ItemProperty -LiteralPath $ucKey -ErrorAction SilentlyContinue
    if ($null -ne $uc -and -not [string]::IsNullOrWhiteSpace([string]$uc.ProgId)) {
        return [string]$uc.ProgId
    }
    return ''
}

function Get-ProgIdDevCommandState([string]$ProgId) {
    $cmdKey = "HKCU:\Software\Classes\$ProgId\shell\open\command"
    if (-not (Test-Path -LiteralPath $cmdKey)) { return '(HKLM formal)' }
    $val = [string](Get-ItemProperty -LiteralPath $cmdKey -ErrorAction SilentlyContinue).'(default)'
    $expected = '"' + $devExe + '" "%1"'
    if ($val -and $val.Equals($expected, [System.StringComparison]::OrdinalIgnoreCase)) {
        return 'DEV Override'
    }
    if ($val) { return "CUSTOM: $val" }
    return '(HKLM formal)'
}

if ($Mode -eq 'Disable') {
    $global:LASTEXITCODE = 0
    & $switchScript -Mode Disable
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    exit 0
}

$totalBindCount = 0
foreach ($progId in $bindByProgId.Keys) {
    $totalBindCount += $bindByProgId[$progId].Count
}

if ($Mode -eq 'Plan') {
    Write-Output "=== Qiewer DEV Default App Binding Plan ==="
    Write-Output "AuthoritySource=$issPath ($($capabilities.Count) capabilities)"
    Write-Output "DevExecutable=$devExe (Exists=$(Test-Path -LiteralPath $devExe -PathType Leaf))"
    Write-Output "FormalInstallProgId=$formalInstallKey (Exists=$(Test-Path -LiteralPath $formalInstallKey))"
    Write-Output ""
    Write-Output "[Extensions to bind to Qiewer.* ($totalBindCount total)]:"
    foreach ($progId in $formalProgIdsOrdered) {
        if (-not $bindByProgId.ContainsKey($progId)) { continue }
        $sorted = @($bindByProgId[$progId] | Sort-Object)
        Write-Output "  $progId ($($sorted.Count)): $($sorted -join ', ')"
    }
    Write-Output ""
    $unmatchedExcludes = @($excludeSet | Where-Object { -not $capabilities.ContainsKey($_) } | Sort-Object)
    Write-Output "[Excluded extensions (untouched; $($excludedMatched.Count) matched)]:"
    Write-Output "  Matched: $(if ($excludedMatched.Count -gt 0) { ($excludedMatched | Sort-Object) -join ', ' } else { '(none)' })"
    if ($unmatchedExcludes.Count -gt 0) {
        Write-Output "  NotInInstaller: $($unmatchedExcludes -join ', ')"
    }
    Write-Output ""
    Write-Output "[DEV ProgID HKCU overrides]:"
    Write-Output "  Enable ($($enabledProgIds.Count)): $($enabledProgIds -join ', ')"
    Write-Output "  Exclude ($($excludedProgIds.Count)): $(if ($excludedProgIds.Count -gt 0) { $excludedProgIds -join ', ' } else { '(none)' })"
    if ($ucpdProtected.Count -gt 0) {
        Write-Output ""
        Write-Output "[Windows UCPD note]:"
        foreach ($uExt in $ucpdProtected) {
            $ucProg = Get-CurrentUserChoice $uExt
            $ucText = if ($ucProg) { $ucProg } else { '(unset)' }
            Write-Output "  $uExt is kernel-protected by Windows UCPD (Set-FTA skipped). Current UserChoice=$ucText. Qiewer.PDF ProgID is still routed to DEV when selected in Windows Default Apps."
        }
    }
    exit 0
}

if ($Mode -eq 'Status') {
    $global:LASTEXITCODE = 0
    & $switchScript -Mode Status
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

    Write-Output ""
    Write-Output "=== Extension UserChoice Audit (vs Exclude: $(if ($excludedMatched.Count -gt 0) { ($excludedMatched | Sort-Object) -join ', ' } else { '(none)' })) ==="
    $matchedCount = 0
    $mismatches = New-Object 'System.Collections.Generic.List[string]'
    foreach ($progId in $formalProgIdsOrdered) {
        if (-not $bindByProgId.ContainsKey($progId)) { continue }
        foreach ($ext in ($bindByProgId[$progId] | Sort-Object)) {
            $current = Get-CurrentUserChoice $ext
            if ($current.Equals($progId, [System.StringComparison]::OrdinalIgnoreCase)) {
                $matchedCount++
            } else {
                $disp = if ($current) { $current } else { '(unset)' }
                [void]$mismatches.Add("  $ext : $disp (expected $progId)")
            }
        }
    }
    Write-Output "NonExcludedBound=$matchedCount/$totalBindCount"
    if ($mismatches.Count -gt 0) {
        Write-Output "[Non-excluded mismatches]:"
        foreach ($line in $mismatches) { Write-Output $line }
    }
    if ($excludedMatched.Count -gt 0) {
        Write-Output "[Excluded extensions]:"
        foreach ($ext in ($excludedMatched | Sort-Object)) {
            $expectedProgId = $capabilities[$ext]
            $current = Get-CurrentUserChoice $ext
            $disp = if ($current) { $current } else { '(unset)' }
            $progState = Get-ProgIdDevCommandState $expectedProgId
            Write-Output "  $ext : UserChoice=$disp | $expectedProgId=$progState"
        }
    }
    if ($ucpdProtected.Count -gt 0) {
        Write-Output "[UCPD-protected extensions]:"
        foreach ($ext in $ucpdProtected) {
            $expectedProgId = $capabilities[$ext]
            $current = Get-CurrentUserChoice $ext
            $disp = if ($current) { $current } else { '(unset)' }
            $progState = Get-ProgIdDevCommandState $expectedProgId
            Write-Output "  $ext : UserChoice=$disp | $expectedProgId=$progState (Windows UCPD blocks programmatic Set-FTA)"
        }
    }
    exit 0
}

# Apply mode
if (-not [string]::IsNullOrWhiteSpace($BuildDir)) {
    if (-not (Test-Path -LiteralPath $devRunScript -PathType Leaf)) {
        throw "DEV deployment helper not found: $devRunScript"
    }
    $global:LASTEXITCODE = 0
    & $devRunScript -Mode Deploy -BuildDir $BuildDir
    if ($LASTEXITCODE -ne 0) {
        throw "dev_run.ps1 -Mode Deploy failed with exit code $LASTEXITCODE"
    }
    $global:LASTEXITCODE = 0
    & $devRunScript -Mode Verify -BuildDir $BuildDir
    if ($LASTEXITCODE -ne 0) {
        throw "dev_run.ps1 -Mode Verify failed with exit code $LASTEXITCODE"
    }
}

if (-not (Test-Path -LiteralPath $devExe -PathType Leaf)) {
    throw "DEV Qiewer.exe not found at $devExe. Run tools/dev_run.ps1 -Mode Deploy -BuildDir <build> first (or pass -BuildDir)."
}
if (-not (Test-Path -LiteralPath $formalInstallKey)) {
    throw "Formal Qiewer installation was not found ($formalInstallKey missing). Please install the formal Qiewer_Setup_*.exe package first."
}
if (-not (Test-Path -LiteralPath $assocScript -PathType Leaf)) {
    throw "Association script not found: $assocScript"
}
if (-not (Test-Path -LiteralPath $sftaScript -PathType Leaf)) {
    throw "SFTA script not found: $sftaScript"
}

$assocParams = @{
    Mode     = 'Apply'
    SftaPath = $sftaScript
    Force    = $true
}
foreach ($progId in $formalProgIdsOrdered) {
    if (-not $bindByProgId.ContainsKey($progId)) { continue }
    $exts = @($bindByProgId[$progId] | Sort-Object)
    if ($exts.Count -eq 0) { continue }
    if (-not $progIdToParam.ContainsKey($progId)) {
        throw "No qiewer-associations.ps1 parameter mapping for ProgID $progId"
    }
    $paramName = $progIdToParam[$progId]
    $assocParams[$paramName] = ($exts -join ',')
}

$global:LASTEXITCODE = 0
& $assocScript @assocParams
if ($LASTEXITCODE -ne 0) {
    throw "qiewer-associations.ps1 failed with exit code $LASTEXITCODE"
}

$global:LASTEXITCODE = 0
& $switchScript -Mode Enable -ExcludeProgIds $excludedProgIds
if ($LASTEXITCODE -ne 0) {
    throw "qiewer-dev-switch.ps1 failed with exit code $LASTEXITCODE"
}

if ($ucpdProtected.Contains('.pdf')) {
    $pdfChoice = Get-CurrentUserChoice '.pdf'
    if (-not $pdfChoice.Equals('Qiewer.PDF', [System.StringComparison]::OrdinalIgnoreCase)) {
        $disp = if ($pdfChoice) { $pdfChoice } else { '(unset)' }
        Write-Output "[NOTE] .pdf is protected by Windows 10/11 UCPD (current UserChoice=$disp). Qiewer.PDF is already routed to $devExe; select Qiewer once in Windows Default Apps if you want .pdf to open with QiewerDev by default."
    }
}

Write-Output "[PASS] Bound $totalBindCount formats to QiewerDev ($devExe)."
Write-Output "       Excluded (untouched): $(if ($excludedMatched.Count -gt 0) { ($excludedMatched | Sort-Object) -join ', ' } else { '(none)' })"
Write-Output "       Active DEV ProgIDs ($($enabledProgIds.Count)): $($enabledProgIds -join ', ')"
