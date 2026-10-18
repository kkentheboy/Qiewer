# Exercise the real validation functions with isolated files and mocked build/CTest.
# No compiler, GUI, long test, or repository evidence is invoked or modified.
Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"
$repo = (Resolve-Path (Join-Path $PSScriptRoot "../..")).Path
$tokens = $null
$parseErrors = $null
$ast = [System.Management.Automation.Language.Parser]::ParseFile(
    (Join-Path $repo "tools/run_validation.ps1"), [ref]$tokens, [ref]$parseErrors)
if ($parseErrors.Count) { throw "Validation entry point has syntax errors: $parseErrors" }
foreach ($definition in $ast.FindAll({ param($node)
    $node -is [System.Management.Automation.Language.FunctionDefinitionAst]
}, $false)) {
    Invoke-Expression $definition.Extent.Text
}
$Policy = Get-Content (Join-Path $repo "tools/validation_policy.json") -Raw | ConvertFrom-Json
function Assert-True([bool]$Condition, [string]$Message) {
    if (-not $Condition) { throw $Message }
}

# Auto must never run soak, even for worker changes and explicit force.
$realGetChangedFiles = (Get-Item Function:Get-ChangedFiles).ScriptBlock
function Invoke-Preflight { $script:preflightCalls++ }
function Get-ChangedFiles { return $script:changedFiles }
function Invoke-FullFast { $script:fastCalls++ }
$realSoak = (Get-Item Function:Invoke-Soak).ScriptBlock
function Invoke-Soak { throw "Auto unexpectedly executed soak" }
$BuildDir = "build"
$ForceSoak = $false
foreach ($case in @(
    @{ files = @("external/QiewerAdvancedPreview/tools/model_worker.cpp"); deferred = $true; fast = 1 },
    @{ files = @("external/QiewerAdvancedPreview/preview/src/asset_loaders.cpp"); deferred = $true; fast = 1 },
    @{ files = @("src/ipc/model_worker_protocol.h"); deferred = $true; fast = 1 },
    @{ files = @("external/QiewerAdvancedPreview/tests/pbr_generator_tests.cpp"); deferred = $false; fast = 1 },
    @{ files = @("external/QiewerAdvancedPreview/demo/main.cpp"); deferred = $false; fast = 1 },
    @{ files = @("docs/README.md"); deferred = $false; fast = 0 },
    @{ files = @("src/png_worker.cpp"); deferred = $false; fast = 1 },
    @{ files = @(); deferred = $false; fast = 0 }
)) {
    $script:changedFiles = $case.files
    $script:preflightCalls = 0
    $script:fastCalls = 0
    $messages = @(Invoke-Auto 6>&1 | ForEach-Object { "$_" }) -join "`n"
    Assert-True ($script:preflightCalls -eq 1) "Auto skipped preflight"
    Assert-True ($script:fastCalls -eq $case.fast) "Auto fast validation changed for $($case.files)"
    Assert-True ($messages.Contains("[DEFER]") -eq $case.deferred) "Wrong soak classification for $($case.files)"
}
$ForceSoak = $true
$script:changedFiles = @("external/QiewerAdvancedPreview/tools/model_worker.cpp")
$messages = @(Invoke-Auto 6>&1 | ForEach-Object { "$_" }) -join "`n"
Assert-True ($messages.Contains("-Mode Soak -ForceSoak")) "Auto force did not explain the explicit entry"
Set-Item Function:Invoke-Soak $realSoak
Set-Item Function:Get-ChangedFiles $realGetChangedFiles

# Fingerprints use real file contents; keep scratch files inside the project.
$Root = Join-Path $repo ("test_artifacts/validation-policy-" + [Guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Path $Root -Force | Out-Null
$scratchRoot = $Root
try {
    $script:trackedFiles = @(
        "CMakeLists.txt",
        "external/QiewerAdvancedPreview/tools/model_worker.cpp",
        "external/QiewerAdvancedPreview/tests/pbr_generator_tests.cpp"
    )
    foreach ($relative in $script:trackedFiles) {
        $path = Join-Path $Root $relative
        New-Item -ItemType Directory -Path (Split-Path $path -Parent) -Force | Out-Null
        Set-Content -LiteralPath $path -Value 'set(QIEWER_VERSION "1.0")' -Encoding UTF8
    }
    $Git = "Test-Git"
    function Test-Git {
        $global:LASTEXITCODE = 0
        if ($args -contains "ls-files") { return $script:trackedFiles }
        return "test-head"
    }
    $initial = Get-SoakFingerprint
    Set-Content (Join-Path $Root "CMakeLists.txt") 'set(QIEWER_VERSION "1.1")' -Encoding UTF8
    Set-Content (Join-Path $Root $script:trackedFiles[2]) "unrelated test edit" -Encoding UTF8
    Assert-True ((Get-SoakFingerprint) -eq $initial) "Version/test-only edit invalidated soak evidence"
    Set-Content (Join-Path $Root $script:trackedFiles[1]) "worker implementation edit" -Encoding UTF8
    $updated = Get-SoakFingerprint
    Assert-True ($updated -ne $initial) "Worker edit failed to invalidate evidence"

    New-Item -ItemType Directory -Path (Join-Path $Root "build") -Force | Out-Null
    Set-Content (Join-Path $Root "build/CTestTestfile.cmake") "# isolated test" -Encoding UTF8
    $script:ctestCalls = 0
    function ctest.exe {
        Assert-True ($args -contains "-L") "Soak lost its test label selection"
        Assert-True ($args -contains $Policy.soak.label) "Soak selected the wrong label"
        Assert-True ($args -contains "--no-tests=error") "Soak did not reject zero matching tests"
        $script:ctestCalls++
        if ($script:ctestNoTests) {
            $global:LASTEXITCODE = 1
        } else {
            $global:LASTEXITCODE = $script:ctestExitCode
        }
    }
    $script:ctestNoTests = $false
    $script:ctestExitCode = 0
    $ForceSoak = $false
    Invoke-Soak 6>$null # Missing evidence executes.
    Assert-True ($script:ctestCalls -eq 1) "Missing evidence did not execute soak"
    $evidencePath = Join-Path $Root $Policy.soak.evidence_path
    $newEvidence = Get-Content $evidencePath -Raw | ConvertFrom-Json
    Assert-True ($newEvidence.tests_executed -eq $true) "New soak evidence omitted actual execution marker"

    # Legacy PASS evidence did not record whether CTest ran any test.  It is
    # deliberately rechecked once instead of being reused as a success.
    [ordered]@{
        schema = 1
        status = "PASS"
        fingerprint = (Get-SoakFingerprint)
        head = "legacy-head"
        label = [string]$Policy.soak.label
    } | ConvertTo-Json | Set-Content -LiteralPath $evidencePath -Encoding UTF8
    Invoke-Soak 6>$null
    Assert-True ($script:ctestCalls -eq 2) "Legacy PASS without execution evidence was reused"
    Invoke-Soak 6>$null # Matching PASS with execution marker skips.
    Assert-True ($script:ctestCalls -eq 2) "Matching PASS was not reused"
    Set-Content (Join-Path $Root $script:trackedFiles[1]) "next worker edit" -Encoding UTF8
    Invoke-Soak 6>$null
    Assert-True ($script:ctestCalls -eq 3) "Stale evidence was reused"
    $ForceSoak = $true
    Invoke-Soak 6>$null
    Assert-True ($script:ctestCalls -eq 4) "Explicit force did not execute"
    $previousEvidence = Get-Content $evidencePath -Raw
    $script:ctestNoTests = $true
    $zeroTestsFailed = $false
    try { Invoke-Soak 6>$null } catch { $zeroTestsFailed = $true }
    Assert-True $zeroTestsFailed "Zero matching tests were accepted"
    Assert-True ((Get-Content $evidencePath -Raw) -eq $previousEvidence) "Zero-test run overwrote PASS evidence"
    $script:ctestNoTests = $false
    $script:ctestExitCode = 1
    $failed = $false
    try { Invoke-Soak 6>$null } catch { $failed = $true }
    Assert-True $failed "Failed CTest was accepted"
    Assert-True ((Get-Content $evidencePath -Raw) -eq $previousEvidence) "Failure overwrote PASS evidence"
    $ForceSoak = $false
    Set-Content $evidencePath "unreadable evidence" -Encoding UTF8
    $script:ctestExitCode = 0
    Invoke-Soak 6>$null
    Assert-True ($script:ctestCalls -eq 7) "Unreadable evidence was reused"

    # Changed-file collection must merge commit, staged, unstaged and
    # untracked paths, preserving both rename endpoints and Unicode/spaces.
    $Root = Join-Path $repo "test_artifacts/validation-policy-git-shape"
    $BaseRef = "origin/main"
    $Git = "Test-GitChangedFiles"
    $script:baseRefExists = $true
    $script:parentRefExists = $false
    $script:headRefExists = $true
    $script:branchChanged = @("external\旧文件.cpp", "docs/中文 文档.md")
    $script:stagedChanged = @("src/暂存 file.cpp")
    $script:unstagedChanged = @("src/未暂存.cpp")
    $script:untrackedChanged = @("src/新增 中文.cpp")
    function Test-GitChangedFiles {
        $arguments = @($args | ForEach-Object { [string]$_ })
        $global:LASTEXITCODE = 0
        if ($arguments -contains "rev-parse") {
            $reference = [string]$arguments[$arguments.Count - 1]
            if ($reference -eq $BaseRef) {
                $global:LASTEXITCODE = if ($script:baseRefExists) { 0 } else { 1 }
            } elseif ($reference -eq "HEAD^") {
                $global:LASTEXITCODE = if ($script:parentRefExists) { 0 } else { 1 }
            } elseif ($reference -eq "HEAD") {
                $global:LASTEXITCODE = if ($script:headRefExists) { 0 } else { 1 }
            } else {
                $global:LASTEXITCODE = 1
            }
            return
        }
        if ($arguments -contains "ls-files") {
            return $script:untrackedChanged
        }
        if ($arguments -contains "diff-tree") {
            Assert-True ($arguments -contains "--no-renames") "Initial commit diff exposed rename as one endpoint"
            return $script:branchChanged
        }
        if ($arguments -contains "diff") {
            Assert-True ($arguments -contains "--no-renames") "Worktree diff omitted rename expansion"
            if ($arguments -contains "--cached") {
                return $script:stagedChanged
            }
            if ($arguments -contains "$BaseRef...HEAD") {
                return $script:branchChanged
            }
            if ($arguments -contains "HEAD^..HEAD") {
                return $script:branchChanged
            }
            return $script:unstagedChanged
        }
        throw "Unexpected git query: $($arguments -join ' | ')"
    }

    $changed = @(Get-ChangedFiles)
    foreach ($expected in @(
        "external/旧文件.cpp", "docs/中文 文档.md", "src/暂存 file.cpp",
        "src/未暂存.cpp", "src/新增 中文.cpp"
    )) {
        Assert-True ($changed -contains $expected) "Changed-file collection omitted $expected"
    }
    Assert-True ($changed.Count -eq 5) "Changed-file collection did not deduplicate paths"

    # An unavailable BaseRef still uses the latest commit parent when one
    # exists, while preserving the same worktree union.
    $script:baseRefExists = $false
    $script:parentRefExists = $true
    $changed = @(Get-ChangedFiles)
    Assert-True ($changed -contains "external/旧文件.cpp") "Invalid BaseRef did not use HEAD^ fallback"

    # A single-commit repository has no HEAD^; exercise the root diff path.
    $script:parentRefExists = $false
    $script:branchChanged = @("src/初始提交.cpp")
    $changed = @(Get-ChangedFiles)
    Assert-True ($changed -contains "src/初始提交.cpp") "Initial commit changes were omitted"

    # The changed-file fake does not need a filesystem root; restore the real
    # scratch directory so the bounded cleanup below remains valid.
    $Root = $scratchRoot
    Write-Host "VALIDATION POLICY BEHAVIOR: PASS"
} finally {
    # Only this test's generated project-local directory is removed.
    # The changed-file fake intentionally points $Root at a non-existent
    # shape-only path; cleanup must always resolve the directory we created.
    $resolvedScratch = (Resolve-Path -LiteralPath $scratchRoot).Path
    $artifactRoot = [IO.Path]::GetFullPath((Join-Path $repo "test_artifacts")) + [IO.Path]::DirectorySeparatorChar
    if (-not $resolvedScratch.StartsWith($artifactRoot, [StringComparison]::OrdinalIgnoreCase)) {
        throw "Refusing cleanup outside project test_artifacts: $resolvedScratch"
    }
    Remove-Item -LiteralPath $resolvedScratch -Recurse -Force
}
