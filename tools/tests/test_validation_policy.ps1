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
$Configuration = 'Release'
& python.exe (Join-Path $repo 'tools/tests/test_validation_scope.py')
if ($LASTEXITCODE -ne 0) { throw 'Production validation selection regression failed' }
function Assert-True([bool]$Condition, [string]$Message) {
    if (-not $Condition) { throw $Message }
}

function Test-CompactValidation([string]$FixtureRoot) {
    $fixtureTools = Join-Path $FixtureRoot 'tools'
    New-Item -ItemType Directory -Path $fixtureTools -Force | Out-Null
    $entry = Join-Path $fixtureTools 'run_validation.ps1'
    Copy-Item -LiteralPath (Join-Path $repo 'tools/run_validation.ps1') -Destination $entry
    Set-Content -LiteralPath (Join-Path $fixtureTools 'validation_policy.json') -Value '{}'
    Set-Content -LiteralPath (Join-Path $fixtureTools 'broken.cmake') -Value @'
message(FATAL_ERROR "CMake fixture root cause on a separate line")
'@
    Set-Content -LiteralPath (Join-Path $fixtureTools 'validate_source.py') -Value @'
from pathlib import Path
import subprocess
import sys

here = Path(__file__).parent
if len(sys.argv) == 1:
    raise SystemExit(subprocess.run([
        "ctest.exe", "--test-dir", str(here), "--output-on-failure", "--parallel", "3"
    ]).returncode)
if sys.argv[1] == "plain":
    print("fixture input was empty")
    raise SystemExit(7)
for i in range(150):
    print(f"passing item {i}", flush=True)
if sys.argv[1] == "compiler":
    print(r"example.cpp(99): error C2220: compiler fixture root cause [example.vcxproj]")
    print(r"sample.obj : error LNK2019: linker fixture root cause [sample.vcxproj]")
    raise SystemExit(9)
raise AssertionError("Python fixture root cause at the end")
'@
    $pythonExe = ((Get-Command python.exe -ErrorAction Stop).Source).Replace('\', '/')
    $cmakeExe = ((Get-Command cmake.exe -ErrorAction Stop).Source).Replace('\', '/')
    Set-Content -LiteralPath (Join-Path $fixtureTools 'CTestTestfile.cmake') -Value @"
add_test(CompilerFailure [[$pythonExe]] validate_source.py compiler)
add_test(CMakeFailure [[$cmakeExe]] -P broken.cmake)
add_test(PythonFailure [[$pythonExe]] validate_source.py python)
add_test(PlainFailure [[$pythonExe]] validate_source.py plain)
"@
    $shell = (Get-Command powershell.exe -CommandType Application -ErrorAction Stop).Source
    $exitCodes = @()
    $logs = @()
    $firstLog = $null
    foreach ($case in @('default', 'compact-1', 'compact-2')) {
        $arguments = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $entry, '-Mode', 'Preflight')
        if ($case -ne 'default') { $arguments += '-Compact' }
        $previousPreference = $ErrorActionPreference
        try {
            $ErrorActionPreference = 'Continue'
            $lines = @(& $shell @arguments 2>&1)
            $exitCodes += $LASTEXITCODE
        } finally { $ErrorActionPreference = $previousPreference }

        $console = ($lines | ForEach-Object { [string]$_ }) -join "`n"
        $console | Set-Content -LiteralPath (Join-Path $FixtureRoot "$case.console.log") -Encoding UTF8
        if ($case -eq 'default') {
            Assert-True ($console.Contains('passing item 149')) 'Default mode lost verbose output'
            Assert-True (-not $console.Contains('Full log:')) 'Default mode enabled Compact'
            continue
        }
        foreach ($name in @('CompilerFailure', 'CMakeFailure', 'PythonFailure', 'PlainFailure')) {
            Assert-True ($console.Contains("[FAIL] $name")) "Compact omitted failed test $name"
        }
        foreach ($cause in @('error C2220', 'error LNK2019', 'CMake Error',
            'CMake fixture root cause on a separate line', 'Traceback (most recent call last):',
            'AssertionError: Python fixture root cause at the end', 'fixture input was empty')) {
            Assert-True ($console.Contains($cause)) "Compact omitted root cause $cause"
        }
        Assert-True (-not $console.Contains('passing item 50')) 'Compact leaked verbose output'
        Assert-True ($console -match '(?m)^Full log: (.+)$') 'Compact omitted its log path'
        $log = $Matches[1].Trim()
        $logs += $log
        $full = Get-Content -LiteralPath $log -Raw
        if ($case -eq 'compact-1') { $firstLog = $full }
        Assert-True ($full.Contains('passing item 50') -and $full.Contains('passing item 149') -and
            $full.Contains('AssertionError: Python fixture root cause at the end')) 'Compact full log was incomplete'
    }
    Assert-True ($exitCodes[0] -ne 0 -and $exitCodes[0] -eq $exitCodes[1] -and
        $exitCodes[0] -eq $exitCodes[2]) "Compact changed failure exit codes: $exitCodes"
    Assert-True ($logs[0] -ne $logs[1] -and (Test-Path -LiteralPath $logs[0])) 'Compact overwrote its first log'
    Assert-True ((Get-Content -LiteralPath $logs[0] -Raw) -ceq $firstLog) 'Compact changed its first log'
}

# G0 must recover its inbox Utility module path when launched through a
# caller with an incompatible inherited PSModulePath. Preserve other entries.
if ($PSVersionTable.PSEdition -eq "Desktop") {
    $savedModulePath = $env:PSModulePath
    try {
        $inboxModules = Join-Path $PSHOME "Modules"
        $callerModulePath = Join-Path $repo "test_artifacts/caller_modules"
        $env:PSModulePath = $callerModulePath
        Initialize-ValidationPowerShellModulePath
        $expectedModulePath = "$inboxModules;$callerModulePath"
        Assert-True ($env:PSModulePath -eq $expectedModulePath) "G0 did not restore its inbox module path"
        Initialize-ValidationPowerShellModulePath
        Assert-True ($env:PSModulePath -eq $expectedModulePath) "G0 duplicated its inbox module path"
        $digest = Get-FileHash -LiteralPath (Join-Path $repo "tools/validation_policy.json") -Algorithm SHA256
        Assert-True ($digest.Hash -match "^[0-9A-Fa-f]{64}$") "G0 SHA256 check is unavailable"
    } finally {
        $env:PSModulePath = $savedModulePath
    }
}

# Auto must never run soak, even for worker changes and explicit force.
$realInvokeNative = (Get-Item Function:Invoke-Native).ScriptBlock
$realGetChangedFiles = (Get-Item Function:Get-ChangedFiles).ScriptBlock
$realInvokePreflight = (Get-Item Function:Invoke-Preflight).ScriptBlock
$realInvokeFullFast = (Get-Item Function:Invoke-FullFast).ScriptBlock
$realInvokeProductionValidation = (Get-Item Function:Invoke-ProductionValidation).ScriptBlock
$realInvokeToolingValidation = (Get-Item Function:Invoke-ToolingValidation).ScriptBlock
$realGetInstallerCompiler = (Get-Item Function:Get-InstallerCompiler).ScriptBlock
$realInvokeInstallerValidation = (Get-Item Function:Invoke-InstallerValidation).ScriptBlock
function Invoke-Preflight { $script:preflightCalls++ }
function Get-ChangedFiles { return $script:changedFiles }
function Invoke-FullFast { throw 'Auto bypassed dependency selection' }
function Invoke-ProductionValidation {
    param([string[]]$Files)
    $script:fastCalls++
    $script:productionFileBatches += ,@($Files)
}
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
    @{ files = @('tools/test_assets/batch_conversion/basketball1.png', 'tools/test_assets/batch_conversion/README.md'); deferred = $false; fast = 1 },
    @{ files = @('third_party/lucide_icons/paths.inc', 'third_party/lucide_icons/search.svg', 'third_party/lucide_icons/README.md'); deferred = $false; fast = 1 },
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
    $script:productionFileBatches = @()
    $messages = @(Invoke-Auto 6>&1 | ForEach-Object { "$_" }) -join "`n"
    Assert-True ($script:preflightCalls -eq 1) "Auto skipped preflight"
    Assert-True ($script:fastCalls -eq $case.fast) "Auto fast validation changed for $($case.files)"
    Assert-True ($messages.Contains("[DEFER]") -eq $case.deferred) "Wrong soak classification for $($case.files)"
    $wantInstaller = @($case.files | Where-Object { Test-AnyPattern $_ @($Policy.groups.installer) }).Count -gt 0
    $wantTools = @($case.files | Where-Object { Test-AnyPattern $_ @($Policy.groups.validation) }).Count -gt 0
    Assert-True ($script:installerCalls -eq [int]$wantInstaller) 'Installer scope was lost'
    Assert-True ($script:toolCalls -eq [int]$wantTools) 'Tool scope was lost'
    $expectedProduction = @($case.files | Where-Object { Test-AnyPattern $_ @($Policy.groups.production) })
    if ($expectedProduction.Count) {
        Assert-True (($script:productionFileBatches[0] -join '|') -eq ($expectedProduction -join '|')) `
            'Production selection received unrelated docs/tooling/installer paths'
    }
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
$script:changedFiles = @('src/main.cpp', 'unknown/notes.txt')
$mixedUnknownFailed = $false
try { [void](Invoke-Auto 6>&1) } catch { $mixedUnknownFailed = $_.Exception.Message.Contains('NOT_RUN') }
Assert-True $mixedUnknownFailed 'Mixed production changes concealed an unknown scope'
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
    Test-CompactValidation (Join-Path $scratchRoot 'compact fixture')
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

    # Get-ChangedFiles must merge the committed candidate, staged and unstaged
    # tracked edits, untracked project files, and an explicit new-file list.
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
            if ($args -contains "origin/main...HEAD") {
                $global:LASTEXITCODE = 0
                return "committed/tool.py"
            }
            if ($args -contains "--cached") {
                $global:LASTEXITCODE = 0
                return "staged/working.cpp"
            }
            if ($args -contains "--no-renames") {
                $global:LASTEXITCODE = 0
                return "tracked/working.cpp"
            }
        }
        if ($args -contains "ls-files") {
            $global:LASTEXITCODE = 0
            return "untracked/artifact.obj"
        }
        $global:LASTEXITCODE = 1
    }
    $Git = "Test-Git-ChangedFiles"
    $changed = @(Get-ChangedFiles)
    Assert-True ($changed -contains "committed/tool.py") "Committed candidate diff was omitted"
    Assert-True ($changed -contains "staged/working.cpp") "Staged working-tree diff was omitted"
    Assert-True ($changed -contains "tracked/working.cpp") "Tracked working-tree diff was omitted"
    Assert-True ($changed -contains "new/source.cpp") "Explicit candidate file was omitted"
    Assert-True ($changed -contains "untracked/artifact.obj") "Untracked project file was omitted"
    Assert-True (@($script:changedGitCalls | Where-Object { $_ -contains "--others" }).Count -eq 1) `
        "Get-ChangedFiles did not include untracked project files"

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
        $script:cmakeArgs = @($args | ForEach-Object { $_ })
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
    Assert-True ($script:ctestArgs -contains "-LE" -and $script:ctestArgs -contains "soak|gui-interactive|core-aggregate") "Full mode did not exclude soak, interactive GUI and aggregate harness tests"
    Assert-True ($script:ctestArgs -contains "--parallel") "Full mode did not pass --parallel to CTest"
    Invoke-FullFast -PreflightComplete
    Assert-True ($script:directPreflightCalls -eq 1) 'Full fallback repeated completed G0'
    Assert-True ($script:ctestArgs -contains '--no-tests=error') 'Full accepted zero tests'

    # Exercise the real production dispatcher too: dependency selection must
    # reach the targeted build/CTest commands, not just a mocked Auto branch.
    Set-Item Function:Invoke-ProductionValidation $realInvokeProductionValidation
    Set-Content -LiteralPath (Join-Path $Root 'build/CMakeCache.txt') `
        -Value "CMAKE_HOME_DIRECTORY:INTERNAL=$Root" -Encoding UTF8
    $Python = 'Fake-PlanPython'
    $script:planJson = '{"mode":"Targeted","reason":"fixture dependencies","targets":["Qiewer","RelatedTests"],"tests":["Related.Test+One"],"conservative_checks":[]}'
    function Fake-PlanPython {
        $script:planArgs = @($args)
        $global:LASTEXITCODE = 0
        return $script:planJson
    }
    Invoke-ProductionValidation -Files @('src/toolbar_layout.cpp')
    Assert-True ($script:cmakeArgs -contains 'RelatedTests' -and
        $script:cmakeArgs -notcontains 'QiewerReleaseValidationTargets') 'Targeted path built the full aggregate'
    Assert-True ($script:planArgs -contains 'src/toolbar_layout.cpp') 'Planner lost candidate inputs'
    Assert-True ($script:ctestArgs -contains '-R' -and $script:ctestArgs -contains '^(Related\.Test\+One)$') `
        'Targeted CTest did not escape and anchor exact test names'
    Assert-True ($script:ctestArgs -contains '--no-tests=error' -and
        $script:ctestArgs -contains '-LE' -and $script:ctestArgs -contains 'soak') `
        'Targeted CTest lost empty-selection or soak protection'
    Assert-True ($script:ctestArgs -contains '--parallel') 'Targeted CTest did not pass --parallel'
    Assert-True ($script:directPreflightCalls -eq 1) 'Targeted path repeated completed G0'

    $script:planJson = '{"mode":"Full","reason":"uncovered shared input","targets":[],"tests":[]}'
    Invoke-ProductionValidation -Files @('src/shared.h')
    Assert-True ($script:cmakeArgs -contains 'QiewerReleaseValidationTargets') 'Full fallback did not execute Full'
    Assert-True ($script:directPreflightCalls -eq 1) 'Full fallback repeated completed G0'

    $script:ctestArgs = @()
    $script:planJson = '{"mode":"Targeted","reason":"build-only fixture","targets":["Qiewer"],"tests":[],"build_only_files":["src/shared.h"],"conservative_checks":[]}'
    Invoke-ProductionValidation -Files @('src/shared.h')
    Assert-True ($script:cmakeArgs -contains 'Qiewer') 'Build-only targeted plan did not compile the application'
    Assert-True ($script:ctestArgs.Count -eq 0) 'Build-only targeted plan ran unrelated CTest suites'

    $script:planJson = '{"mode":"Targeted","reason":"fixture dependencies","targets":["Qiewer","RelatedTests"],"tests":["RelatedTests"],"conservative_checks":[]}'
    function ctest.exe { $global:LASTEXITCODE = 8 }
    $targetedFailure = $false
    try { Invoke-ProductionValidation -Files @('src/toolbar_layout.cpp') } catch { $targetedFailure = $true }
    Assert-True $targetedFailure 'Targeted CTest failure was accepted'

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
    foreach ($expectedTool in @(
        "tools/tests/test_validation_policy.ps1",
        "tools/tests/test_validation_changed_files.ps1",
        "tools/tests/test_validation_ctest.ps1"
    )) {
        Assert-True (@($script:nativeNames | Where-Object { $_ -eq "Tool behavior: $expectedTool" }).Count -eq 1) `
            "Tooling behavior test mapping was not executed: $expectedTool"
    }
    Assert-True (@($script:powershellCalls | Where-Object { $_ -match '(^|\|)-File(\||$)' }).Count -eq 3) `
        "PowerShell tooling test commands were not captured"
    $script:nativeNames = @()
    Invoke-ToolingValidation -Files @("tools/test_release_validation_target_coverage.py")
    Assert-True (@($script:pythonCalls | Where-Object { $_ -match '(^|\|)-m\|py_compile(\||$)' }).Count -ge 1) `
        "Python syntax command was not captured"
    Assert-True (@($script:nativeNames | Where-Object { $_ -eq "Tool behavior: tools/test_release_validation_target_coverage.py" }).Count -eq 1) `
        "Python tooling behavior test mapping was not executed"

    # PSD contract changes must execute the contract, not merely compile Python.
    $script:nativeNames = @()
    $script:pythonCalls = @()
    Invoke-ToolingValidation -Files @('tools/test_psd_unified_edit_workspace_contract.py')
    Assert-True (@($script:nativeNames | Where-Object { $_ -eq 'Tool behavior: tools/test_psd_unified_edit_workspace_contract.py' }).Count -eq 1) `
        'PSD workspace contract tooling mapping was not executed'

    # Editing the manual conversion GUI harness must not launch its windows
    # from Auto. Exercise the actual tooling dispatcher with recorded commands.
    $script:nativeNames = @()
    $script:pythonCalls = @()
    Invoke-ToolingValidation -Files @("tools/test_batch_conversion_gui.py")
    Assert-True ($script:pythonCalls.Count -eq 1 -and
        $script:pythonCalls[0] -match '(^|\|)-m\|py_compile(\||$)') `
        "Manual conversion GUI harness must receive syntax checking only"
    Assert-True (@($script:nativeNames | Where-Object { $_ -like "Tool behavior:*" }).Count -eq 0) `
        "Auto unexpectedly launched a manual conversion GUI regression"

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
