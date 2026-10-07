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

# Fingerprints use real file contents; keep scratch files inside the project.
$Root = Join-Path $repo ("test_artifacts/validation-policy-" + [Guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Path $Root -Force | Out-Null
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
        $script:ctestCalls++
        $global:LASTEXITCODE = $script:ctestExitCode
    }
    $script:ctestExitCode = 0
    $ForceSoak = $false
    Invoke-Soak 6>$null # Missing evidence executes.
    Assert-True ($script:ctestCalls -eq 1) "Missing evidence did not execute soak"
    Invoke-Soak 6>$null # Matching PASS skips.
    Assert-True ($script:ctestCalls -eq 1) "Matching PASS was not reused"
    Set-Content (Join-Path $Root $script:trackedFiles[1]) "next worker edit" -Encoding UTF8
    Invoke-Soak 6>$null
    Assert-True ($script:ctestCalls -eq 2) "Stale evidence was reused"
    $ForceSoak = $true
    Invoke-Soak 6>$null
    Assert-True ($script:ctestCalls -eq 3) "Explicit force did not execute"
    $evidencePath = Join-Path $Root $Policy.soak.evidence_path
    $previousEvidence = Get-Content $evidencePath -Raw
    $script:ctestExitCode = 1
    $failed = $false
    try { Invoke-Soak 6>$null } catch { $failed = $true }
    Assert-True $failed "Failed CTest was accepted"
    Assert-True ((Get-Content $evidencePath -Raw) -eq $previousEvidence) "Failure overwrote PASS evidence"
    $ForceSoak = $false
    Set-Content $evidencePath "unreadable evidence" -Encoding UTF8
    $script:ctestExitCode = 0
    Invoke-Soak 6>$null
    Assert-True ($script:ctestCalls -eq 5) "Unreadable evidence was reused"
    Write-Host "VALIDATION POLICY BEHAVIOR: PASS"
} finally {
    # Only this test's generated project-local directory is removed.
    $resolvedScratch = (Resolve-Path -LiteralPath $Root).Path
    $artifactRoot = [IO.Path]::GetFullPath((Join-Path $repo "test_artifacts")) + [IO.Path]::DirectorySeparatorChar
    if (-not $resolvedScratch.StartsWith($artifactRoot, [StringComparison]::OrdinalIgnoreCase)) {
        throw "Refusing cleanup outside project test_artifacts: $resolvedScratch"
    }
    Remove-Item -LiteralPath $resolvedScratch -Recurse -Force
}
