param(
    [ValidateSet("Preflight", "Auto", "Full", "Soak", "Fingerprint")]
    [string]$Mode = "Auto",
    [string]$BaseRef = "origin/main",
    [string]$BuildDir = "build",
    [switch]$ForceSoak
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$Root = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$PolicyPath = Join-Path $PSScriptRoot "validation_policy.json"
if (-not (Test-Path -LiteralPath $PolicyPath)) {
    throw "Validation policy missing: $PolicyPath"
}
$Policy = Get-Content -LiteralPath $PolicyPath -Raw | ConvertFrom-Json
$Python = (Get-Command python.exe -ErrorAction Stop).Source
$Git = (Get-Command git.exe -ErrorAction Stop).Source

function Invoke-Native {
    param([string]$Name, [scriptblock]$Command)
    Write-Host "[GATE] $Name"
    & $Command
    $code = $LASTEXITCODE
    if ($code -ne 0) {
        throw "$Name failed with exit code $code"
    }
}

function Test-PolicyPattern {
    param([string]$Path, [string]$Pattern)
    $p = $Path.Replace("\", "/")
    $patternNorm = $Pattern.Replace("\", "/")
    if ($patternNorm.EndsWith("/**")) {
        $prefix = $patternNorm.Substring(0, $patternNorm.Length - 3)
        return $p.StartsWith($prefix, [System.StringComparison]::OrdinalIgnoreCase)
    }
    return $p -like $patternNorm
}

function Test-AnyPattern {
    param([string]$Path, [object[]]$Patterns)
    foreach ($pattern in $Patterns) {
        if (Test-PolicyPattern -Path $Path -Pattern ([string]$pattern)) {
            return $true
        }
    }
    return $false
}

function Get-ReferencedToolFiles {
    $authorities = @(
        "build_release.bat",
        "build_release_core.bat",
        "tools/run_windows_validation.bat"
    )
    $found = New-Object "System.Collections.Generic.HashSet[string]" ([System.StringComparer]::OrdinalIgnoreCase)
    $regex = [regex]'tools[\\/][A-Za-z0-9_.\-/\\]+\.(?:py|ps1|bat)'
    foreach ($relative in $authorities) {
        $path = Join-Path $Root $relative
        if (-not (Test-Path -LiteralPath $path)) {
            throw "Validation authority file missing: $relative"
        }
        $text = Get-Content -LiteralPath $path -Raw
        foreach ($match in $regex.Matches($text)) {
            $raw = $match.Value
            $optionalPattern = '(?im)^\s*if\s+exist\s+"?' + [regex]::Escape($raw) + '"?\s*\('
            if ([regex]::IsMatch($text, $optionalPattern)) {
                Write-Host "[SKIP] Optional validation reference may be absent: $raw"
                continue
            }
            $normalized = $raw.Replace("\", "/")
            [void]$found.Add($normalized)
        }
    }
    return @($found | Sort-Object)
}

function Invoke-Preflight {
    Write-Host "[MODE] G0 Preflight"
    Invoke-Native "Source validator" {
        & $Python (Join-Path $Root "tools/validate_source.py")
    }

    $instancePreflight = Join-Path $Root "tools/test_instance_preflight.py"
    if (-not (Test-Path -LiteralPath $instancePreflight)) {
        throw "Instance ownership preflight missing: $instancePreflight"
    }
    Invoke-Native "Instance ownership preflight" {
        & $Python $instancePreflight
    }

    $refs = Get-ReferencedToolFiles
    $pythonRefs = New-Object "System.Collections.Generic.List[string]"
    foreach ($relative in $refs) {
        $path = Join-Path $Root $relative
        if (-not (Test-Path -LiteralPath $path)) {
            throw "Stale validation reference: $relative"
        }
        if ($relative.EndsWith(".py", [System.StringComparison]::OrdinalIgnoreCase)) {
            $pythonRefs.Add($path)
        }
    }
    Write-Host "[PASS] Validation references exist: $($refs.Count)"

    if ($pythonRefs.Count -gt 0) {
        Invoke-Native "Referenced Python syntax" {
            & $Python -m py_compile @($pythonRefs)
        }
    }

    $coverage = Join-Path $Root "tools/test_release_validation_target_coverage.py"
    if (Test-Path -LiteralPath $coverage) {
        Invoke-Native "Release target coverage contract" {
            & $Python $coverage
        }
    }

    Invoke-Native "Validation timing and evidence reuse tests" {
        & powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $Root "tools/tests/test_validation_policy.ps1")
    }

    Invoke-Native "Real changed-file Git regression" {
        & powershell.exe -NoProfile -ExecutionPolicy Bypass -File (
            Join-Path $Root "tools/tests/test_validation_changed_files.ps1")
    }

    Invoke-Native "Real CTest soak regression" {
        & powershell.exe -NoProfile -ExecutionPolicy Bypass -File (
            Join-Path $Root "tools/tests/test_validation_ctest.ps1")
    }

    Invoke-Native "Git diff check" {
        & $Git -C $Root diff --check
    }
    Write-Host "[PASS] G0 Preflight"
}

function Get-ChangedFiles {
    $files = New-Object "System.Collections.Generic.HashSet[string]" ([System.StringComparer]::Ordinal)

    function Add-ChangedFilesFromGit {
        param(
            [System.Collections.Generic.HashSet[string]]$Target,
            [string[]]$Arguments
        )

        $paths = @(Invoke-GitPathQuery -Arguments $Arguments)
        foreach ($path in $paths) {
            if ($null -eq $path) {
                continue
            }
            $normalized = ([string]$path).Replace("\", "/")
            if ($normalized.Length -gt 0) {
                [void]$Target.Add($normalized)
            }
        }
    }

    # --no-renames deliberately exposes both endpoints of a rename as a
    # deletion/addition pair so Auto classifies the old and new owners.
    if (Test-GitReference -Reference $BaseRef) {
        Add-ChangedFilesFromGit -Target $files -Arguments @(
            "diff", "--name-only", "--no-renames", "$BaseRef...HEAD", "--"
        )
    } elseif (Test-GitReference -Reference "HEAD^") {
        Add-ChangedFilesFromGit -Target $files -Arguments @(
            "diff", "--name-only", "--no-renames", "HEAD^..HEAD", "--"
        )
    } elseif (Test-GitReference -Reference "HEAD") {
        # A repository with only an initial commit has no HEAD^; include its
        # root commit so an invalid/missing BaseRef cannot hide its changes.
        Add-ChangedFilesFromGit -Target $files -Arguments @(
            "diff-tree", "--root", "--no-commit-id", "--name-only", "--no-renames", "-r", "HEAD", "--"
        )
    }

    # Include every worktree state.  The name-only form keeps spaces and
    # Unicode intact (core.quotePath=false is set by Invoke-GitPathQuery).
    Add-ChangedFilesFromGit -Target $files -Arguments @(
        "diff", "--cached", "--name-only", "--no-renames", "--"
    )
    Add-ChangedFilesFromGit -Target $files -Arguments @(
        "diff", "--name-only", "--no-renames", "--"
    )
    Add-ChangedFilesFromGit -Target $files -Arguments @(
        "ls-files", "--others", "--exclude-standard", "--"
    )

    return @($files | Sort-Object)
}

function Invoke-GitPathQuery {
    param([string[]]$Arguments)

    $paths = @(& $Git -C $Root -c "core.quotePath=false" @Arguments 2>$null)
    if ($LASTEXITCODE -ne 0) {
        throw "git path query failed: $($Arguments -join ' ') (exit $LASTEXITCODE)"
    }
    return @($paths | ForEach-Object { [string]$_ })
}

function Test-GitReference {
    param([string]$Reference)

    & $Git -C $Root rev-parse --quiet --verify $Reference *> $null
    return ($LASTEXITCODE -eq 0)
}

function Invoke-FullFast {
    Invoke-Preflight
    $buildPath = Join-Path $Root $BuildDir
    if (-not (Test-Path -LiteralPath (Join-Path $buildPath "CMakeCache.txt"))) {
        throw "Configured build directory required for Full mode: $buildPath"
    }
    Invoke-Native "Build release validation targets" {
        & cmake.exe --build $buildPath --target QiewerReleaseValidationTargets
    }
    Invoke-Native "Full CTest excluding long soak" {
        & ctest.exe --test-dir $buildPath --output-on-failure -LE soak
    }
    Write-Host "[PASS] G2 Full Fast"
}

function Get-ContentHashNormalized {
    param([string]$RelativePath)
    $path = Join-Path $Root $RelativePath
    if ($RelativePath -eq "CMakeLists.txt") {
        $text = Get-Content -LiteralPath $path -Raw
        $text = [regex]::Replace(
            $text,
            'set\(QIEWER_VERSION\s+"[^"]+"\)',
            'set(QIEWER_VERSION "<version-ignored-for-soak>")'
        )
        $bytes = [System.Text.Encoding]::UTF8.GetBytes($text)
        $sha = [System.Security.Cryptography.SHA256]::Create()
        try {
            return ([BitConverter]::ToString($sha.ComputeHash($bytes))).Replace("-", "").ToLowerInvariant()
        } finally {
            $sha.Dispose()
        }
    }
    return (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash.ToLowerInvariant()
}

function Get-SoakFingerprint {
    $tracked = @(& $Git -C $Root ls-files)
    if ($LASTEXITCODE -ne 0) {
        throw "git ls-files failed while computing soak fingerprint"
    }
    $selected = New-Object "System.Collections.Generic.List[string]"
    foreach ($item in $tracked) {
        $relative = $item.Replace("\", "/")
        if (Test-AnyPattern -Path $relative -Patterns @($Policy.soak.scope)) {
            $selected.Add($relative)
        }
    }
    if ($selected.Count -eq 0) {
        throw "Soak fingerprint scope resolved to zero files"
    }

    $lines = New-Object "System.Collections.Generic.List[string]"
    $lines.Add("policy_schema=$($Policy.schema_version)")
    foreach ($relative in @($selected | Sort-Object)) {
        $lines.Add("$relative=$(Get-ContentHashNormalized -RelativePath $relative)")
    }
    $payload = [System.Text.Encoding]::UTF8.GetBytes(($lines -join "`n"))
    $sha = [System.Security.Cryptography.SHA256]::Create()
    try {
        return ([BitConverter]::ToString($sha.ComputeHash($payload))).Replace("-", "").ToLowerInvariant()
    } finally {
        $sha.Dispose()
    }
}

function Invoke-Soak {
    $fingerprint = Get-SoakFingerprint
    $evidencePath = Join-Path $Root ([string]$Policy.soak.evidence_path)
    if (-not $ForceSoak -and (Test-Path -LiteralPath $evidencePath)) {
        try {
            $evidence = Get-Content -LiteralPath $evidencePath -Raw | ConvertFrom-Json
            $testsExecutedProperty = $evidence.PSObject.Properties["tests_executed"]
            $hasExecutedTests = $null -ne $testsExecutedProperty -and
                $testsExecutedProperty.Value -is [bool] -and
                $testsExecutedProperty.Value
            if ($evidence.status -eq "PASS" -and
                $evidence.fingerprint -eq $fingerprint -and
                $hasExecutedTests) {
                Write-Host "[SKIP] G5 soak already PASS for unchanged scope"
                Write-Host "SOAK_FINGERPRINT=$fingerprint"
                Write-Host "SOAK_EVIDENCE=$evidencePath"
                return
            }
        } catch {
            Write-Host "[WARN] Ignoring unreadable soak evidence: $($_.Exception.Message)"
        }
    }

    $buildPath = Join-Path $Root $BuildDir
    if (-not (Test-Path -LiteralPath (Join-Path $buildPath "CTestTestfile.cmake"))) {
        throw "Configured CTest build required for Soak mode: $buildPath"
    }
    Invoke-Native "G5 long stability soak" {
        & ctest.exe --test-dir $buildPath --output-on-failure --no-tests=error -L ([string]$Policy.soak.label)
    }

    $evidenceDir = Split-Path -Parent $evidencePath
    New-Item -ItemType Directory -Force -Path $evidenceDir | Out-Null
    $head = (& $Git -C $Root rev-parse HEAD).Trim()
    [ordered]@{
        schema = 1
        status = "PASS"
        fingerprint = $fingerprint
        head = $head
        label = [string]$Policy.soak.label
        tests_executed = $true
        recorded_at_utc = [DateTime]::UtcNow.ToString("o")
    } | ConvertTo-Json | Set-Content -LiteralPath $evidencePath -Encoding UTF8
    Write-Host "[PASS] G5 soak"
    Write-Host "SOAK_FINGERPRINT=$fingerprint"
}

function Invoke-Auto {
    Invoke-Preflight
    $changed = @(Get-ChangedFiles)
    if ($changed.Count -eq 0) {
        Write-Host "[AUTO] No changed files; G0 only"
        return
    }
    Write-Host "[AUTO] Changed files:"
    $changed | ForEach-Object { Write-Host "  $_" }

    $docsOnly = $true
    $production = $false
    $needsSoak = $false
    foreach ($file in $changed) {
        if (-not (Test-AnyPattern -Path $file -Patterns @($Policy.groups.docs))) {
            $docsOnly = $false
        }
        if (Test-AnyPattern -Path $file -Patterns @($Policy.groups.production)) {
            $production = $true
        }
        if (Test-AnyPattern -Path $file -Patterns @($Policy.soak.scope)) {
            $needsSoak = $true
        }
    }

    if ($docsOnly) {
        Write-Host "[AUTO] docs-only => G0 complete"
        return
    }
    if ($production) {
        Invoke-FullFast
    } else {
        Write-Host "[AUTO] validation/tooling-only => G0 complete; run affected runtime gate explicitly"
    }
    if ($needsSoak) {
        Write-Host "[DEFER] 3D stability scope changed; check G5 at acceptance after implementation and fast tests are complete"
        Write-Host "[DEFER] Run -Mode Soak -BuildDir $BuildDir then; matching PASS evidence is reused"
    }
    if ($ForceSoak) {
        Write-Host "[INFO] Auto runs fast validation only; use -Mode Soak -ForceSoak for an explicit long test"
    }
}

switch ($Mode) {
    "Preflight" { Invoke-Preflight }
    "Full" { Invoke-FullFast }
    "Soak" { Invoke-Soak }
    "Fingerprint" {
        $fingerprint = Get-SoakFingerprint
        Write-Host "SOAK_FINGERPRINT=$fingerprint"
    }
    "Auto" { Invoke-Auto }
}
