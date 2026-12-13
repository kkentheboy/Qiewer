# Exercise Invoke-Soak with a real temporary CTest tree and isolated evidence.
# The caller owns execution; all writes are bounded to test_artifacts.
Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$repo = (Resolve-Path (Join-Path $PSScriptRoot "../..")).Path
$artifactRoot = [IO.Path]::GetFullPath((Join-Path $repo "test_artifacts"))
$testRoot = Join-Path $artifactRoot ("validation-ctest-" + [Guid]::NewGuid().ToString("N"))
$git = (Get-Command git.exe -ErrorAction Stop).Source
$null = Get-Command ctest.exe -ErrorAction Stop
$cmake = ((Get-Command cmake.exe -ErrorAction Stop).Source).Replace("\", "/")

function Assert-True([bool]$Condition, [string]$Message) {
    if (-not $Condition) { throw $Message }
}

function Invoke-TestGit {
    param(
        [string]$Path,
        [string[]]$Arguments
    )
    $priorActionPreference = $ErrorActionPreference
    try {
        $ErrorActionPreference = "Continue"
        $output = @(& $git -C $Path @Arguments 2>&1)
        $code = $LASTEXITCODE
    } finally { $ErrorActionPreference = $priorActionPreference }
    if ($code -ne 0) {
        throw "Git command failed ($code) in ${Path}: git $($Arguments -join ' ')`n$($output -join "`n")"
    }
    return @($output | ForEach-Object { [string]$_ })
}

function Write-TestFile {
    param(
        [string]$Path,
        [string]$Contents
    )
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $Path) | Out-Null
    [System.IO.File]::WriteAllText($Path, $Contents, [System.Text.UTF8Encoding]::new($false))
}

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
$script:Root = $null
$script:BuildDir = "build"
$script:ForceSoak = $false
$script:Git = $git

function Set-TestCMakeFile {
    param([string]$Contents)
    $buildPath = Join-Path $script:Root $script:BuildDir
    Write-TestFile (Join-Path $buildPath "CTestTestfile.cmake") $Contents
}

function Invoke-SoakExpectFailure([string]$Message) {
    $failed = $false
    try {
        Invoke-Soak 6>$null
    } catch {
        $failed = $true
    }
    Assert-True $failed $Message
}

try {
    New-Item -ItemType Directory -Force -Path $testRoot | Out-Null
    $script:Root = $testRoot
    New-Item -ItemType Directory -Force -Path (Join-Path $testRoot $script:BuildDir) | Out-Null

    # The fingerprint only needs a real tracked file inside the configured
    # soak scope. Keep the source tiny so this test never reads project data.
    Write-TestFile (Join-Path $testRoot "CMakeLists.txt") ('set(QIEWER_VERSION "1.0")' + "`n")
    Write-TestFile (Join-Path $testRoot "src/advanced_preview_host.cpp") "// isolated soak fingerprint fixture`n"
    Invoke-TestGit $testRoot @("init") | Out-Null
    Invoke-TestGit $testRoot @("config", "core.autocrlf", "false") | Out-Null
    Invoke-TestGit $testRoot @("config", "commit.gpgsign", "false") | Out-Null
    Invoke-TestGit $testRoot @("config", "core.hooksPath", (Join-Path $testRoot "disabled-hooks")) | Out-Null
    Invoke-TestGit $testRoot @("config", "user.name", "Qiewer validation") | Out-Null
    Invoke-TestGit $testRoot @("config", "user.email", "validation@qiewer.invalid") | Out-Null
    Invoke-TestGit $testRoot @("add", "--all") | Out-Null
    Invoke-TestGit $testRoot @("commit", "-m", "isolated soak fingerprint") | Out-Null

    $hostFixture = Join-Path $testRoot "src/advanced_preview_host.cpp"
    $withHost = Get-SoakFingerprint
    Remove-Item -LiteralPath $hostFixture
    $withoutHost = Get-SoakFingerprint
    Assert-True ($withoutHost -ne $withHost) "Deleted worker input reused old soak evidence"
    Write-TestFile $hostFixture "// isolated soak fingerprint fixture`n"
    Assert-True ((Get-SoakFingerprint) -eq $withHost) "Restored worker input changed soak scope"

    # A tracked path missing outside Git's deletion view is an input-integrity
    # error, not an intentional worktree deletion that may get fingerprinted.
    Invoke-TestGit $testRoot @("update-index", "--skip-worktree", "--", "src/advanced_preview_host.cpp") | Out-Null
    Remove-Item -LiteralPath $hostFixture
    $gitDeleted = @(Invoke-TestGit $testRoot @("ls-files", "--deleted", "--"))
    Assert-True ($gitDeleted -cnotcontains "src/advanced_preview_host.cpp") `
        "Skip-worktree fixture was reported as a Git deletion"
    $missingInputError = $null
    try { Invoke-Soak 6>$null } catch { $missingInputError = $_.Exception.Message }
    Assert-True ($missingInputError -like "Missing soak input: src/advanced_preview_host.cpp") `
        "Missing scoped input did not fail as an unclassified missing input"
    Assert-True (-not (Test-Path -LiteralPath (Join-Path $testRoot ([string]$Policy.soak.evidence_path)))) `
        "Unclassified missing input created soak evidence"
    Write-TestFile $hostFixture "// isolated soak fingerprint fixture`n"
    Invoke-TestGit $testRoot @("update-index", "--no-skip-worktree", "--", "src/advanced_preview_host.cpp") | Out-Null

    # Staged and committed deletions are represented by the current index file
    # set used above, so they change the fingerprint by removing that path.
    Invoke-TestGit $testRoot @("rm", "--cached", "--", "src/advanced_preview_host.cpp") | Out-Null
    $stagedDeletion = Get-SoakFingerprint
    Assert-True ($stagedDeletion -ne $withHost) "Staged scoped deletion reused the old fingerprint"
    Remove-Item -LiteralPath $hostFixture
    Invoke-TestGit $testRoot @("commit", "-m", "remove scoped soak input") | Out-Null
    Assert-True ((Get-SoakFingerprint) -eq $stagedDeletion) `
        "Committed scoped deletion changed the index-based fingerprint unexpectedly"

    $evidencePath = Join-Path $testRoot ([string]$Policy.soak.evidence_path)
    $evidencePrefix = [IO.Path]::GetFullPath($testRoot).TrimEnd(
        [IO.Path]::DirectorySeparatorChar, [IO.Path]::AltDirectorySeparatorChar) +
        [IO.Path]::DirectorySeparatorChar
    Assert-True ([IO.Path]::GetFullPath($evidencePath).StartsWith(
        $evidencePrefix, [StringComparison]::OrdinalIgnoreCase)) `
        "Soak evidence escaped the isolated fixture root"

    # A genuinely empty CTest tree must fail with --no-tests=error and must
    # not manufacture PASS evidence.
    Set-TestCMakeFile "# no tests in this tree`n"
    $script:ForceSoak = $false
    Invoke-SoakExpectFailure "Empty CTest tree was accepted as a soak PASS"
    Assert-True (-not (Test-Path -LiteralPath $evidencePath)) `
        "Empty CTest tree created soak evidence"

    # A real test without the soak label also selects zero tests and must fail.
    Set-TestCMakeFile @"
add_test(fast_test "$cmake" -E true)
"@
    Invoke-SoakExpectFailure "CTest tree without a soak label was accepted"
    Assert-True (-not (Test-Path -LiteralPath $evidencePath)) `
        "No-soak-label CTest tree created soak evidence"

    # A labeled test is a real success path; evidence records that tests ran.
    Set-TestCMakeFile @"
add_test(soak_test "$cmake" -E true)
set_tests_properties(soak_test PROPERTIES LABELS "soak")
"@
    Invoke-Soak
    Assert-True (Test-Path -LiteralPath $evidencePath) "Successful soak omitted evidence"
    $successfulEvidence = Get-Content -LiteralPath $evidencePath -Raw | ConvertFrom-Json
    Assert-True ($successfulEvidence.status -eq "PASS") "Successful soak did not record PASS"
    Assert-True ($successfulEvidence.tests_executed -is [bool] -and
        $successfulEvidence.tests_executed) "Successful soak omitted tests_executed=true"
    $successfulEvidenceText = Get-Content -LiteralPath $evidencePath -Raw

    # Matching PASS evidence is reusable. Make the real CTest tree empty; a
    # correct reuse path returns before invoking CTest and leaves evidence.
    Set-TestCMakeFile "# changed to empty after a valid PASS`n"
    Invoke-Soak
    Assert-True ((Get-Content -LiteralPath $evidencePath -Raw) -eq $successfulEvidenceText) `
        "Matching PASS evidence was not reused"

    # A legacy PASS without tests_executed must not be reused. The no-label
    # real CTest tree proves the entry point actually attempts the run.
    $legacyEvidence = [ordered]@{
        schema = 1
        status = "PASS"
        fingerprint = [string]$successfulEvidence.fingerprint
        head = "legacy-head"
        label = [string]$Policy.soak.label
    } | ConvertTo-Json
    Write-TestFile $evidencePath $legacyEvidence
    Set-TestCMakeFile @"
add_test(fast_again "$cmake" -E true)
"@
    Invoke-SoakExpectFailure "Legacy PASS without execution evidence was reused"
    Assert-True ((Get-Content -LiteralPath $evidencePath -Raw) -eq $legacyEvidence) `
        "Failed legacy recheck overwrote the old evidence"

    # Re-establish a valid PASS, then force a real failing run and verify that
    # failure does not overwrite the last successful evidence.
    Set-TestCMakeFile @"
add_test(soak_again "$cmake" -E true)
set_tests_properties(soak_again PROPERTIES LABELS "soak")
"@
    $script:ForceSoak = $false
    Invoke-Soak
    $passBeforeForcedFailure = Get-Content -LiteralPath $evidencePath -Raw
    Set-TestCMakeFile @"
add_test(fast_forced_failure "$cmake" -E true)
"@
    $script:ForceSoak = $true
    Invoke-SoakExpectFailure "Forced no-label soak unexpectedly passed"
    Assert-True ((Get-Content -LiteralPath $evidencePath -Raw) -eq $passBeforeForcedFailure) `
        "Failed forced soak overwrote the last PASS evidence"

    Write-Host "VALIDATION CTEST BEHAVIOR: PASS"
} finally {
    if (Test-Path -LiteralPath $testRoot) {
        $resolvedTestRoot = (Resolve-Path -LiteralPath $testRoot).Path
        $artifactPrefix = $artifactRoot.TrimEnd([IO.Path]::DirectorySeparatorChar,
            [IO.Path]::AltDirectorySeparatorChar) + [IO.Path]::DirectorySeparatorChar
        if (-not $resolvedTestRoot.StartsWith($artifactPrefix, [StringComparison]::OrdinalIgnoreCase) -or
            $resolvedTestRoot.Equals($artifactRoot, [StringComparison]::OrdinalIgnoreCase)) {
            throw "Refusing cleanup outside project test_artifacts: $resolvedTestRoot"
        }
        Remove-Item -LiteralPath $resolvedTestRoot -Recurse -Force
    }
}
