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
$realInvokeNative = (Get-Item Function:Invoke-Native).ScriptBlock
$realGetChangedFiles = (Get-Item Function:Get-ChangedFiles).ScriptBlock
$realInvokePreflight = (Get-Item Function:Invoke-Preflight).ScriptBlock
$realInvokeFullFast = (Get-Item Function:Invoke-FullFast).ScriptBlock
$realInvokeToolingValidation = (Get-Item Function:Invoke-ToolingValidation).ScriptBlock
$realGetInstallerCompiler = (Get-Item Function:Get-InstallerCompiler).ScriptBlock
$realInvokeInstallerValidation = (Get-Item Function:Invoke-InstallerValidation).ScriptBlock
function Invoke-Preflight { $script:preflightCalls++ }
function Get-ChangedFiles { return $script:changedFiles }
function Invoke-FullFast { $script:fastCalls++ }
function Invoke-ToolingValidation {
    param([string[]]$Files)
    $script:toolCalls++
    $script:toolFileBatches += ,@($Files)
}
function Invoke-InstallerValidation { $script:installerCalls++ }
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
    @{ files = @(); deferred = $false; fast = 0 },
    @{ files = @('version.iss'); deferred = $false; fast = 0 },
    @{ files = @('tools/run_validation.ps1'); deferred = $false; fast = 0 },
    @{ files = @('src/main.cpp', 'version.iss', 'tools/run_validation.ps1'); deferred = $false; fast = 1 }
)) {
    $script:changedFiles = $case.files
    $script:preflightCalls = 0
    $script:fastCalls = 0
    $script:toolCalls = 0
    $script:installerCalls = 0
    $script:toolFileBatches = @()
    $messages = @(Invoke-Auto 6>&1 | ForEach-Object { "$_" }) -join "`n"
    Assert-True ($script:preflightCalls -eq 1) "Auto skipped preflight"
    Assert-True ($script:fastCalls -eq $case.fast) "Auto fast validation changed for $($case.files)"
    Assert-True ($messages.Contains("[DEFER]") -eq $case.deferred) "Wrong soak classification for $($case.files)"
    $wantInstaller = @($case.files | Where-Object { Test-AnyPattern $_ @($Policy.groups.installer) }).Count -gt 0
    $wantTools = @($case.files | Where-Object { Test-AnyPattern $_ @($Policy.groups.validation) }).Count -gt 0
    Assert-True ($script:installerCalls -eq [int]$wantInstaller) 'Installer scope was lost'
    Assert-True ($script:toolCalls -eq [int]$wantTools) 'Tool scope was lost'
}
$script:changedFiles = @('unknown/notes.txt')
$script:preflightCalls = 0
$script:fastCalls = 0
$script:toolCalls = 0
$script:installerCalls = 0
$unknownFailed = $false
$unknownMessage = ''
try { [void](Invoke-Auto 6>&1) } catch {
    $unknownFailed = $true
    $unknownMessage = $_.Exception.Message
}
Assert-True $unknownFailed 'Unknown classification was silently accepted'
Assert-True ($unknownMessage.Contains('NOT_RUN')) 'Unknown classification did not report NOT_RUN'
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

    # Get-ChangedFiles must merge the committed candidate, tracked local edits,
    # and an explicit new-file list while ignoring unrelated untracked output.
    Set-Item Function:Get-ChangedFiles $realGetChangedFiles
    $BaseRef = "origin/main"
    $ChangedFiles = @("new/source.cpp")
    $script:changedGitCalls = @()
    function Test-Git-ChangedFiles {
        $script:changedGitCalls += ,@($args)
        if ($args -contains "rev-parse") {
            $global:LASTEXITCODE = 0
            return
        }
        if ($args -contains "diff") {
            $range = @($args)[-1]
            if ($range -eq "origin/main...HEAD") {
                $global:LASTEXITCODE = 0
                return "committed/tool.py"
            }
            if ($range -eq "HEAD") {
                $global:LASTEXITCODE = 0
                return "tracked/working.cpp"
            }
        }
        $global:LASTEXITCODE = 1
    }
    $Git = "Test-Git-ChangedFiles"
    $changed = @(Get-ChangedFiles)
    Assert-True ($changed -contains "committed/tool.py") "Committed candidate diff was omitted"
    Assert-True ($changed -contains "tracked/working.cpp") "Tracked working-tree diff was omitted"
    Assert-True ($changed -contains "new/source.cpp") "Explicit candidate file was omitted"
    Assert-True (-not ($changed -contains "untracked/artifact.obj")) "Untracked output was admitted implicitly"
    Assert-True (-not (@($script:changedGitCalls | Where-Object { $_ -contains "--others" }).Count)) `
        "Get-ChangedFiles unexpectedly scanned all untracked files"

    function Test-Git-ChangedFilesFailure {
        if ($args -contains "rev-parse") {
            $global:LASTEXITCODE = 1
            return
        }
        $global:LASTEXITCODE = 1
    }
    $Git = "Test-Git-ChangedFilesFailure"
    $changedFailure = $false
    try { [void](Get-ChangedFiles) } catch { $changedFailure = $true }
    Assert-True $changedFailure "Native changed-file failure was silently accepted"
    $Git = "Test-Git"
    $ChangedFiles = @()

    # Exercise the real Full/tooling/installer functions with native commands
    # captured at Invoke-Native, so this remains a command-shape test without
    # compiling, packaging, or executing a project binary.
    $script:nativeNames = @()
    function Invoke-Native {
        param([string]$Name, [scriptblock]$Command)
        $script:nativeNames += $Name
        & $Command
        if ($LASTEXITCODE -ne 0) { throw "$Name failed with exit code $LASTEXITCODE" }
    }
    Set-Item Function:Invoke-FullFast $realInvokeFullFast
    $script:directPreflightCalls = 0
    function Invoke-Preflight { $script:directPreflightCalls++ }
    New-Item -ItemType Directory -Force -Path (Join-Path $Root "build") | Out-Null
    Set-Content -LiteralPath (Join-Path $Root "build/CMakeCache.txt") -Value "# isolated cache" -Encoding UTF8
    $script:cmakeArgs = @()
    $script:ctestArgs = @()
    function cmake.exe {
        $script:cmakeArgs = @($args)
        $global:LASTEXITCODE = 0
    }
    function ctest.exe {
        $script:ctestArgs = @($args)
        $global:LASTEXITCODE = 0
    }
    $BuildDir = "build"
    Invoke-FullFast
    Assert-True ($script:directPreflightCalls -eq 1) "Full mode skipped Preflight"
    Assert-True ($script:cmakeArgs -contains "Qiewer") "Full mode did not build the main Qiewer target"
    Assert-True ($script:cmakeArgs -contains "QiewerReleaseValidationTargets") `
        "Full mode did not build the validation aggregate"
    Assert-True ($script:ctestArgs -contains "-LE" -and $script:ctestArgs -contains "soak") `
        "Full mode did not exclude soak tests"

    $nativeFailed = $false
    Set-Item Function:Invoke-Native $realInvokeNative
    try { Invoke-Native "native-failure" { $global:LASTEXITCODE = 9 } } catch { $nativeFailed = $true }
    Assert-True $nativeFailed "Invoke-Native did not propagate a native failure"
    function Invoke-Native {
        param([string]$Name, [scriptblock]$Command)
        $script:nativeNames += $Name
        & $Command
        if ($LASTEXITCODE -ne 0) { throw "$Name failed with exit code $LASTEXITCODE" }
    }

    Set-Item Function:Invoke-ToolingValidation $realInvokeToolingValidation
    $scratchRoot = $Root
    $Root = $repo
    $Python = "Fake-Python"
    $script:pythonCalls = @()
    $script:powershellCalls = @()
    function Fake-Python {
        $script:pythonCalls += (($args | ForEach-Object { [string]$_ }) -join '|')
        $global:LASTEXITCODE = 0
    }
    function powershell.exe {
        $script:powershellCalls += (($args | ForEach-Object { [string]$_ }) -join '|')
        $global:LASTEXITCODE = 0
    }
    $script:nativeNames = @()
    Invoke-ToolingValidation -Files @("tools/run_validation.ps1")
    Assert-True (@($script:nativeNames | Where-Object { $_ -eq "Tool behavior: tools/tests/test_validation_policy.ps1" }).Count -eq 1) `
        "Tooling behavior test mapping was not executed"
    Assert-True (@($script:powershellCalls | Where-Object { $_ -match '(^|\|)-File(\||$)' }).Count -eq 1) `
        "PowerShell tooling test command was not captured"
    $script:nativeNames = @()
    Invoke-ToolingValidation -Files @("tools/test_release_validation_target_coverage.py")
    Assert-True (@($script:pythonCalls | Where-Object { $_ -match '(^|\|)-m\|py_compile(\||$)' }).Count -ge 1) `
        "Python syntax command was not captured"
    Assert-True (@($script:nativeNames | Where-Object { $_ -eq "Tool behavior: tools/test_release_validation_target_coverage.py" }).Count -eq 1) `
        "Python tooling behavior test mapping was not executed"

    Set-Item Function:Invoke-InstallerValidation $realInvokeInstallerValidation
    function Stage-InstallerInputs { $script:stageCalls++ }
    $script:stageCalls = 0
    Set-Item Function:Get-InstallerCompiler { return "Fake-ISCC" }
    $script:isccCalls = @()
    $script:isccExitCode = 0
    function Fake-ISCC {
        $script:isccCalls += (($args | ForEach-Object { [string]$_ }) -join '|')
        $global:LASTEXITCODE = $script:isccExitCode
    }
    $script:nativeNames = @()
    Invoke-InstallerValidation
    Assert-True ($script:stageCalls -eq 1) 'Installer did not stage the selected build inputs'
    Assert-True (@($script:nativeNames | Where-Object { $_ -eq "Installer association behavior contract" }).Count -eq 1) `
        "Installer association contract was not executed"
    Assert-True (@($script:nativeNames | Where-Object { $_ -eq "Compile formal installer" }).Count -eq 1) `
        "Installer compile command was not executed"
    $installerSource = (Join-Path $repo "installer/Qiewer.iss")
    Assert-True (@($script:isccCalls | Where-Object { $_ -match '(^|\|)/Q(\||$)' -and $_.Contains($installerSource) }).Count -eq 1) `
        "Inno Setup command shape was not captured"
    $script:isccExitCode = 7
    $installerCompileFailed = $false
    try { Invoke-InstallerValidation } catch { $installerCompileFailed = $true }
    Assert-True $installerCompileFailed "Installer compiler failure was silently accepted"
    $script:isccExitCode = 0
    Set-Item Function:Get-InstallerCompiler { throw "NOT_RUN: compiler unavailable" }
    $compilerMissing = $false
    try { Invoke-InstallerValidation } catch { $compilerMissing = $true }
    Assert-True $compilerMissing "Missing installer compiler was silently accepted"
    Set-Item Function:Get-InstallerCompiler $realGetInstallerCompiler
    $Root = $scratchRoot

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
