# Exercise Get-ChangedFiles against real temporary Git repositories.
# The caller owns execution; all writes are bounded to test_artifacts.
Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"
[Console]::OutputEncoding = [System.Text.UTF8Encoding]::new($false)
$OutputEncoding = [System.Text.UTF8Encoding]::new($false)

$repo = (Resolve-Path (Join-Path $PSScriptRoot "../..")).Path
$artifactRoot = [IO.Path]::GetFullPath((Join-Path $repo "test_artifacts"))
$testRoot = Join-Path $artifactRoot ("validation-changed-files-" + [Guid]::NewGuid().ToString("N"))
$git = (Get-Command git.exe -ErrorAction Stop).Source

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

$script:Root = $null
$script:BaseRef = $null
$script:Git = $git
try {
    New-Item -ItemType Directory -Force -Path $testRoot | Out-Null

    $repoRoot = Join-Path $testRoot "worktree"
    New-Item -ItemType Directory -Force -Path $repoRoot | Out-Null
    Invoke-TestGit $repoRoot @("init") | Out-Null
    Invoke-TestGit $repoRoot @("config", "core.autocrlf", "false") | Out-Null
    Invoke-TestGit $repoRoot @("config", "commit.gpgsign", "false") | Out-Null
    Invoke-TestGit $repoRoot @("config", "core.hooksPath", (Join-Path $testRoot "disabled-hooks")) | Out-Null
    Invoke-TestGit $repoRoot @("config", "user.name", "Qiewer validation") | Out-Null
    Invoke-TestGit $repoRoot @("config", "user.email", "validation@qiewer.invalid") | Out-Null

    $initialFiles = [ordered]@{
        "rename source 中文.txt" = "committed rename source"
        "commit delete 中文.txt" = "committed deletion"
        "staged source 中文.txt" = "staged rename source"
        "staged delete 中文.txt" = "staged deletion"
        "unstaged source 中文.txt" = "unstaged rename source"
        "unstaged delete 中文.txt" = "unstaged deletion"
        "staged edit 中文.txt" = "staged edit before"
        "unstaged edit 中文.txt" = "unstaged edit before"
    }
    foreach ($entry in $initialFiles.GetEnumerator()) {
        Write-TestFile (Join-Path $repoRoot $entry.Key) $entry.Value
    }
    Invoke-TestGit $repoRoot @("add", "--all") | Out-Null
    Invoke-TestGit $repoRoot @("commit", "-m", "initial validation state") | Out-Null
    $baseCommit = ([string](Invoke-TestGit $repoRoot @("rev-parse", "HEAD"))).Trim()
    Invoke-TestGit $repoRoot @("branch", "base", $baseCommit) | Out-Null

    # The branch diff contains both endpoints of a committed rename and a
    # committed deletion. --no-renames in the production query must expose
    # the rename as old-path plus new-path.
    Move-Item -LiteralPath (Join-Path $repoRoot "rename source 中文.txt") `
        -Destination (Join-Path $repoRoot "rename target 中文 name.txt")
    Remove-Item -LiteralPath (Join-Path $repoRoot "commit delete 中文.txt")
    Invoke-TestGit $repoRoot @("add", "--all") | Out-Null
    Invoke-TestGit $repoRoot @("commit", "-m", "branch rename and delete") | Out-Null

    # The index contains another rename, deletion, and modification.
    Move-Item -LiteralPath (Join-Path $repoRoot "staged source 中文.txt") `
        -Destination (Join-Path $repoRoot "staged target 中文 name.txt")
    Remove-Item -LiteralPath (Join-Path $repoRoot "staged delete 中文.txt")
    Write-TestFile (Join-Path $repoRoot "staged edit 中文.txt") "staged edit after"
    Invoke-TestGit $repoRoot @("add", "--all") | Out-Null

    # The worktree contains an unstaged rename, deletion, and modification.
    # Move-Item is deliberately used instead of git mv so the rename remains
    # unstaged and the production --no-renames query must report both paths.
    Move-Item -LiteralPath (Join-Path $repoRoot "unstaged source 中文.txt") `
        -Destination (Join-Path $repoRoot "unstaged target 中文 name.txt")
    Remove-Item -LiteralPath (Join-Path $repoRoot "unstaged delete 中文.txt")
    Write-TestFile (Join-Path $repoRoot "unstaged edit 中文.txt") "unstaged edit after"
    Write-TestFile (Join-Path $repoRoot "untracked 文件 中文 name.txt") "untracked"

    $script:Root = $repoRoot
    $script:BaseRef = "base"
    $changed = @(Get-ChangedFiles)
    $expected = @(
        "rename source 中文.txt",
        "rename target 中文 name.txt",
        "commit delete 中文.txt",
        "staged source 中文.txt",
        "staged target 中文 name.txt",
        "staged delete 中文.txt",
        "staged edit 中文.txt",
        "unstaged source 中文.txt",
        "unstaged target 中文 name.txt",
        "unstaged delete 中文.txt",
        "unstaged edit 中文.txt",
        "untracked 文件 中文 name.txt"
    )
    foreach ($path in $expected) {
        Assert-True ($changed -contains $path) "Real Git changed-file query omitted: $path"
    }
    Assert-True ($changed.Count -eq $expected.Count) `
        "Real Git changed-file query returned unexpected paths: $($changed -join ' | ')"

    # With two commits, an unavailable BaseRef falls back to HEAD^ and still
    # reports the committed rename endpoints and deletion.
    $script:BaseRef = "missing/base"
    $missingBaseChanged = @(Get-ChangedFiles)
    foreach ($path in @(
        "rename source 中文.txt", "rename target 中文 name.txt", "commit delete 中文.txt"
    )) {
        Assert-True ($missingBaseChanged -contains $path) `
            "Missing BaseRef fallback omitted committed path: $path"
    }

    # A repository with one commit has no HEAD^ and no configured BaseRef.
    # The root diff must still expose the committed Unicode/space path.
    $singleCommitRoot = Join-Path $testRoot "single-commit"
    New-Item -ItemType Directory -Force -Path $singleCommitRoot | Out-Null
    Invoke-TestGit $singleCommitRoot @("init") | Out-Null
    Invoke-TestGit $singleCommitRoot @("config", "core.autocrlf", "false") | Out-Null
    Invoke-TestGit $singleCommitRoot @("config", "commit.gpgsign", "false") | Out-Null
    Invoke-TestGit $singleCommitRoot @("config", "core.hooksPath", (Join-Path $testRoot "disabled-hooks")) | Out-Null
    Invoke-TestGit $singleCommitRoot @("config", "user.name", "Qiewer validation") | Out-Null
    Invoke-TestGit $singleCommitRoot @("config", "user.email", "validation@qiewer.invalid") | Out-Null
    Write-TestFile (Join-Path $singleCommitRoot "单提交 中文 file.txt") "single commit"
    Invoke-TestGit $singleCommitRoot @("add", "--all") | Out-Null
    Invoke-TestGit $singleCommitRoot @("commit", "-m", "single validation commit") | Out-Null
    $script:Root = $singleCommitRoot
    $script:BaseRef = "missing/base"
    $singleChanged = @(Get-ChangedFiles)
    Assert-True ($singleChanged.Count -eq 1 -and
        $singleChanged[0] -eq "单提交 中文 file.txt") `
        "Single-commit root diff did not return the expected path: $($singleChanged -join ' | ')"

    Write-Host "VALIDATION CHANGED FILES: PASS"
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
