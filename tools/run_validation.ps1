param(
    [ValidateSet("Preflight", "Auto", "Full", "Soak", "Fingerprint")]
    [string]$Mode = "Auto",
    [string]$BaseRef = "origin/main",
    [string]$BuildDir = "build",
    [string]$Configuration = "Release",
    # Explicit candidate paths supplement committed/index/worktree changes and
    # non-ignored untracked files collected from Git.
    [string[]]$ChangedFiles = @(),
    [switch]$ForceSoak,
    [switch]$PreflightComplete
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

# Windows PowerShell launched from pwsh/cmd/MSVC can inherit a module path
# without its own inbox modules. Repair only this validation process and its
# children; keep the caller paths and the existing SHA256 checks intact.
function Initialize-ValidationPowerShellModulePath {
    if ($PSVersionTable.PSEdition -ne "Desktop") { return }
    $inboxModules = Join-Path $PSHOME "Modules"
    $paths = @($env:PSModulePath -split ";" | Where-Object { $_ -and $_ -ne $inboxModules })
    $env:PSModulePath = (@($inboxModules) + $paths) -join ";"
}
Initialize-ValidationPowerShellModulePath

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

function Get-CTestParallelJobs {
    return [math]::Min(4, [math]::Max(1, [Environment]::ProcessorCount))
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
        if ($Mode -in @("Auto", "Full")) {
            Invoke-Native "Release target coverage static contract" {
                & $Python $coverage --static-only
            }
        } else {
            Invoke-Native "Release target coverage contract" {
                & $Python $coverage
            }
        }
    }

    if ($Mode -ne "Auto") {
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

    }

    Invoke-Native "Git diff check" {
        & $Git -C $Root diff --check
    }
    Write-Host "[PASS] G0 Preflight"
}

function Get-ChangedFiles {
    $files = New-Object "System.Collections.Generic.HashSet[string]" ([System.StringComparer]::Ordinal)

    $explicitChangedFiles = Get-Variable -Name ChangedFiles -ValueOnly -ErrorAction SilentlyContinue
    foreach ($candidate in @($explicitChangedFiles)) {
        if ($null -eq $candidate) { continue }
        $normalized = ([string]$candidate).Replace("\", "/")
        if ([IO.Path]::IsPathRooted($normalized) -or $normalized.Split('/') -contains '..') {
            throw "ChangedFiles must contain project-relative paths: $candidate"
        }
        if ($normalized.Length -gt 0) { [void]$files.Add($normalized) }
    }

    function Add-ChangedFilesFromGit {
        param(
            [System.Collections.Generic.HashSet[string]]$Target,
            [string[]]$Arguments
        )

        $paths = @(Invoke-GitPathQuery -Arguments $Arguments)
        foreach ($path in $paths) {
            if ($null -eq $path) { continue }
            $normalized = ([string]$path).Replace("\", "/")
            if ([IO.Path]::IsPathRooted($normalized) -or $normalized.Split('/') -contains '..') {
                throw "Git returned a non-project-relative path: $path"
            }
            if ($normalized.Length -gt 0) { [void]$Target.Add($normalized) }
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
    param([switch]$PreflightComplete)
    if (-not $PreflightComplete) { Invoke-Preflight }
    $buildPath = Join-Path $Root $BuildDir
    if (-not (Test-Path -LiteralPath (Join-Path $buildPath "CMakeCache.txt"))) {
        throw "Configured build directory required for Full mode: $buildPath"
    }
    Invoke-Native "Build release validation targets" {
        & cmake.exe --build $buildPath --config $Configuration --target Qiewer QiewerReleaseValidationTargets
    }
    Invoke-Native "Full CTest excluding long soak" {
        $parallel = Get-CTestParallelJobs
        & ctest.exe --test-dir $buildPath -C $Configuration --output-on-failure --no-tests=error --parallel $parallel -LE "soak|gui-interactive|core-aggregate"
    }
    Write-Host "[PASS] G2 Full Fast"
}

function Invoke-ProductionValidation {
    param([string[]]$Files)
    $buildPath = [IO.Path]::GetFullPath((Join-Path $Root $BuildDir))
    $rootPrefix = [IO.Path]::GetFullPath($Root).TrimEnd('\', '/') + [IO.Path]::DirectorySeparatorChar
    if (-not $buildPath.StartsWith($rootPrefix, [StringComparison]::OrdinalIgnoreCase)) {
        throw 'Auto build directory must be inside this project'
    }
    $cachePath = Join-Path $buildPath 'CMakeCache.txt'
    if (-not (Test-Path -LiteralPath $cachePath)) {
        throw "Configured build directory required for Auto production validation: $buildPath"
    }
    $cache = Get-Content -LiteralPath $cachePath -Raw
    $sourceRoot = [regex]::Match($cache, '(?m)^CMAKE_HOME_DIRECTORY:INTERNAL=(.+)\r?$')
    if (-not $sourceRoot.Success -or
        [IO.Path]::GetFullPath($sourceRoot.Groups[1].Value.Trim()) -ne [IO.Path]::GetFullPath($Root)) {
        throw 'Auto build directory belongs to another source project'
    }
    # Refresh the native dependency graph from CMake itself. A stale object or
    # depfile cannot hide a newly added include, target, or link dependency.
    $query = Join-Path $buildPath '.cmake/api/v1/query/codemodel-v2'
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $query) | Out-Null
    if (-not (Test-Path -LiteralPath $query)) {
        [IO.File]::WriteAllText($query, '')
    }
    Invoke-Native 'Refresh CMake validation dependencies' {
        & cmake.exe -S $Root -B $buildPath
    }
    $planArgs = @('--root', $Root, '--build-dir', $buildPath, '--configuration', $Configuration)
    foreach ($file in $Files) { $planArgs += @('--changed-file', $file) }
    $planJson = @(& $Python (Join-Path $Root 'tools/validation_scope.py') @planArgs)
    if ($LASTEXITCODE -ne 0) { throw 'Validation dependency selection failed' }
    $plan = ($planJson -join "`n") | ConvertFrom-Json
    if ($plan.mode -eq 'Full') {
        Write-Host "[AUTO] Full validation required: $($plan.reason)"
        Invoke-FullFast -PreflightComplete
        return
    }
    if ($plan.mode -ne 'Targeted' -or -not @($plan.targets).Count) {
        throw 'Invalid targeted validation plan'
    }
    Write-Host "[AUTO] Targeted validation: $($plan.reason)"
    Write-Host "[AUTO] Build targets: $($plan.targets -join ', ')"
    Write-Host "[AUTO] Tests ($(@($plan.tests).Count)): $($plan.tests -join ', ')"
    $buildOnlyFiles = @()
    if ($plan.PSObject.Properties["build_only_files"]) {
        $buildOnlyFiles = @($plan.build_only_files)
    }
    if ($buildOnlyFiles.Count) {
        Write-Host "[AUTO] Build-only production files (no direct native test): $($buildOnlyFiles -join ', ')"
    }
    if (@($plan.conservative_checks).Count) {
        Write-Host "[AUTO] Computed source-check inputs cannot be narrowed; retained: $($plan.conservative_checks -join ', ')"
    }
    Invoke-Native 'Build affected validation targets' {
        & cmake.exe --build $buildPath --config $Configuration --target @($plan.targets)
    }
    if (@($plan.tests).Count) {
        # Exact escaped names prevent partial matches and unexpected test expansion.
        $selection = '^(' + ((@($plan.tests) | ForEach-Object { [regex]::Escape($_) }) -join '|') + ')$'
        Invoke-Native 'Related CTest excluding soak' {
            $parallel = Get-CTestParallelJobs
            & ctest.exe --test-dir $buildPath -C $Configuration --output-on-failure --no-tests=error --parallel $parallel -LE soak -R $selection
        }
    } else {
        Write-Host '[AUTO] No direct CTest mapping; affected targets were compiled without running unrelated suites'
    }
    Write-Host '[PASS] Auto targeted validation (not a Full-suite PASS)'
}

function Invoke-ToolingValidation {
    param([string[]]$Files)
    # Syntax checks cover every changed script; behavior commands come from the
    # same policy as classification, rather than a second workflow whitelist.
    foreach ($file in $Files) {
        $path = Join-Path $Root $file
        if (-not (Test-Path -LiteralPath $path)) { continue } # deletion
        if ($file.EndsWith('.py')) {
            Invoke-Native "Python syntax: $file" { & $Python -m py_compile $path }
        } elseif ($file.EndsWith('.ps1')) {
            $parseTokens = $null
            $parseErrors = $null
            [void][Management.Automation.Language.Parser]::ParseFile($path, [ref]$parseTokens, [ref]$parseErrors)
            if ($parseErrors.Count) { throw "PowerShell syntax errors in ${file}: $parseErrors" }
        }
    }
    $commands = New-Object 'System.Collections.Generic.HashSet[string]'
    foreach ($rule in $Policy.tooling_tests) {
        if (@($Files | Where-Object { Test-AnyPattern $_ @($rule.paths) }).Count) {
            foreach ($command in $rule.tests) { [void]$commands.Add(($command | ConvertTo-Json -Compress)) }
        }
    }
    foreach ($file in $Files) {
        $covered = @($Policy.tooling_tests | Where-Object { Test-AnyPattern $file @($_.paths) }).Count -gt 0
        if (-not $covered) {
            throw "NOT_RUN: no behavior test registered in validation_policy.json for $file"
        }
    }
    foreach ($encoded in @($commands | Sort-Object)) {
        $entry = $encoded | ConvertFrom-Json
        $command = if ($entry -is [string]) { $entry } else { [string]$entry.path }
        $commandArgs = @()
        if ($entry -isnot [string]) {
            $runDir = Join-Path $Root ('out/validation/tool-' + [Guid]::NewGuid().ToString('N'))
            $commandArgs = @($entry.args | ForEach-Object { ([string]$_).Replace('{BuildDir}', $BuildDir).Replace('{RunDir}', $runDir) })
        }
        $path = Join-Path $Root $command
        if ($command.EndsWith('.ps1')) {
            Invoke-Native "Tool behavior: $command" { & powershell.exe -NoProfile -ExecutionPolicy Bypass -File $path @commandArgs }
        } else {
            Invoke-Native "Tool behavior: $command" { & $Python $path @commandArgs }
        }
    }
}

function Get-InstallerCompiler {
    $compiler = Get-Command ISCC.exe -ErrorAction SilentlyContinue
    $compilerPath = if ($compiler) { $compiler.Source } else { $null }
    if (-not $compilerPath) {
        foreach ($base in @(${env:ProgramFiles(x86)}, $env:ProgramFiles)) {
            if ($base) {
                $candidate = Join-Path $base 'Inno Setup 6/ISCC.exe'
                if (Test-Path -LiteralPath $candidate) { $compilerPath = $candidate; break }
            }
        }
    }
    if (-not $compilerPath) { throw 'NOT_RUN: Inno Setup compiler unavailable; installer validation incomplete' }
    return $compilerPath
}

function Invoke-InstallerValidation {
    # The formal wrapper expands its effective source in validate_source.py.
    # Compile that exact installer; missing compiler/package inputs are failures,
    # never a successful G0-only substitute. No installer is executed here.
    Invoke-Native "Installer association behavior contract" {
        & $Python (Join-Path $Root 'tools/test_installer_selected_default_associations_contract.py')
    }
    $compilerPath = Get-InstallerCompiler
    Stage-InstallerInputs
    Invoke-Native "Compile formal installer" {
        & $compilerPath /Q (Join-Path $Root 'installer/Qiewer.iss')
    }
}

function Stage-InstallerInputs {
    # Derive package inputs from the formal installer; never maintain another
    # runtime whitelist here. Existing package/release entry points use this
    # same private stage. Copy failures (including mapped DLLs) fail normally.
    $source = (Get-Content (Join-Path $Root 'installer/Qiewer_core.iss') -Raw)
    $exeName = [regex]::Match($source, '(?m)^#define MyAppExeName "([^"]+)"').Groups[1].Value
    if (-not $exeName) { throw 'Installer executable definition is missing' }
    $matches = [regex]::Matches($source, '(?m)^Source:\s*"(?:\{#PackageStageDir\}|_package_stage)\\([^"\r\n]+)"')
    if (-not $matches.Count) { throw 'Installer package source declarations are missing' }
    $buildPath = [IO.Path]::GetFullPath((Join-Path $Root $BuildDir))
    $rootPrefix = [IO.Path]::GetFullPath($Root).TrimEnd('\', '/') + [IO.Path]::DirectorySeparatorChar
    if (-not $buildPath.StartsWith($rootPrefix, [StringComparison]::OrdinalIgnoreCase)) {
        throw 'Installer build directory must be inside this project'
    }
    $cachePath = Join-Path $buildPath 'CMakeCache.txt'
    if (-not (Test-Path -LiteralPath $cachePath)) { throw 'NOT_RUN: configured installer build is required' }
    $cache = Get-Content -LiteralPath $cachePath -Raw
    $homeMatch = [regex]::Match($cache, '(?m)^CMAKE_HOME_DIRECTORY:INTERNAL=(.+)\r?$')
    if (-not $homeMatch.Success -or
        [IO.Path]::GetFullPath($homeMatch.Groups[1].Value.Trim()) -ne [IO.Path]::GetFullPath($Root)) {
        throw 'Installer build does not belong to this source project'
    }
    $stagePath = Join-Path $Root 'installer/_package_stage'
    foreach ($match in $matches) {
        $relative = $match.Groups[1].Value.Replace('{#MyAppExeName}', $exeName)
        if ($relative -eq 'qiewer-owned-registry-values.json') { continue } # existing generator below
        if ([IO.Path]::IsPathRooted($relative) -or $relative.Split('\') -contains '..' -or $relative.Contains('{#')) {
            throw "Unsupported installer package source: $relative"
        }
        $inputPath = Join-Path $buildPath $relative
        if (-not (Test-Path -LiteralPath $inputPath -PathType Leaf)) {
            throw "NOT_RUN: package input missing from selected build: $inputPath"
        }
        $destination = Join-Path $stagePath $relative
        New-Item -ItemType Directory -Force -Path (Split-Path $destination -Parent) | Out-Null
        Copy-Item -LiteralPath $inputPath -Destination $destination -Force
    }
    Invoke-Native 'Derive installer owned-registry cleanup input' {
        & $Python (Join-Path $Root 'tools/generate_installer_registry_cleanup.py') --output (Join-Path $stagePath 'qiewer-owned-registry-values.json')
    }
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
    $deleted = $null
    foreach ($relative in @($selected | Sort-Object)) {
        # ls-files still lists unstaged deletions. Include that change in the
        # evidence, but keep failing on missing inputs Git did not delete.
        if (-not (Test-Path -LiteralPath (Join-Path $Root $relative) -PathType Leaf)) {
            if ($null -eq $deleted) {
                $deleted = @(& $Git -C $Root -c core.quotePath=false ls-files --deleted --)
                if ($LASTEXITCODE -ne 0) { throw "Cannot enumerate deleted soak inputs" }
            }
            if ($deleted -cnotcontains $relative) { throw "Missing soak input: $relative" }
            $lines.Add("$relative=deleted")
            continue
        }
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
    param([switch]$PreflightComplete)
    if (-not $PreflightComplete) {
        Invoke-Preflight
    }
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
    $installer = $false
    $tooling = @()
    $productionFiles = @()
    $unclassified = @()
    foreach ($file in $changed) {
        if (-not (Test-AnyPattern -Path $file -Patterns @($Policy.groups.docs))) {
            $docsOnly = $false
        }
        if (Test-AnyPattern -Path $file -Patterns @($Policy.groups.production)) {
            $production = $true
            $productionFiles += $file
        }
        if (Test-AnyPattern $file @($Policy.groups.installer)) { $installer = $true }
        if (Test-AnyPattern $file @($Policy.groups.validation)) { $tooling += $file }
        if (Test-AnyPattern -Path $file -Patterns @($Policy.soak.scope)) {
            $needsSoak = $true
        }
        if (-not (Test-AnyPattern $file @($Policy.groups.docs)) -and
            -not (Test-AnyPattern $file @($Policy.groups.production)) -and
            -not (Test-AnyPattern $file @($Policy.groups.installer)) -and
            -not (Test-AnyPattern $file @($Policy.groups.validation))) {
            $unclassified += $file
        }
    }

    if ($docsOnly) {
        Write-Host "[AUTO] docs-only => G0 complete"
        return
    }
    if ($unclassified.Count) {
        throw "NOT_RUN: unclassified changes: $($unclassified -join ', '); extend the validation policy"
    }
    if ($production) {
        Invoke-ProductionValidation -Files $productionFiles
    }
    if ($tooling.Count) { Invoke-ToolingValidation -Files $tooling }
    if ($installer) { Invoke-InstallerValidation }
    if (-not $production -and -not $installer -and -not $tooling.Count) {
        throw 'NOT_RUN: candidate contains unclassified changes; pass a supported scope or extend the validation policy'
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
    "Full" { Invoke-FullFast -PreflightComplete:$PreflightComplete }
    "Soak" { Invoke-Soak }
    "Fingerprint" {
        $fingerprint = Get-SoakFingerprint
        Write-Host "SOAK_FINGERPRINT=$fingerprint"
    }
    "Auto" { Invoke-Auto -PreflightComplete:$PreflightComplete }
}
