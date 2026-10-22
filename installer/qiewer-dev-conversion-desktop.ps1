param(
    [Parameter(Mandatory = $true, Position = 0)]
    [ValidateSet('Enable', 'Disable', 'Status')]
    [string]$Mode
)

$ErrorActionPreference = 'Stop'

# This file is deliberately only a transport. The conversion script remains the
# sole owner of the registration plan, backup, and registry operations.
$root = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$sourceScript = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot 'qiewer-dev-conversion.ps1'))
$runRoot = [IO.Path]::GetFullPath((Join-Path $root 'out\dev-conversion-desktop'))

function Test-UnderPath([string]$Path, [string]$Base) {
    $fullPath = [IO.Path]::GetFullPath($Path)
    $basePath = [IO.Path]::GetFullPath($Base).TrimEnd('\')
    return $fullPath.Equals($basePath, [StringComparison]::OrdinalIgnoreCase) -or
        $fullPath.StartsWith($basePath + '\', [StringComparison]::OrdinalIgnoreCase)
}

function Assert-ProjectPath([string]$Path, [string]$Description) {
    $fullPath = [IO.Path]::GetFullPath($Path)
    if (-not (Test-UnderPath $fullPath $root)) {
        throw "$Description must stay inside the Qiewer project: $fullPath"
    }
    return $fullPath
}

function Assert-NoReparsePath([string]$Path, [string]$Boundary) {
    $fullPath = [IO.Path]::GetFullPath($Path)
    $boundaryPath = [IO.Path]::GetFullPath($Boundary).TrimEnd('\')
    if (-not (Test-UnderPath $fullPath $boundaryPath)) {
        throw "Path is outside its allowed project boundary: $fullPath"
    }
    $cursor = $fullPath
    while ($true) {
        if (Test-Path -LiteralPath $cursor) {
            $item = Get-Item -LiteralPath $cursor -Force
            if (($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -ne 0) {
                throw "Refusing a linked transport path: $cursor"
            }
        }
        if ($cursor.Equals($boundaryPath, [StringComparison]::OrdinalIgnoreCase)) { break }
        $parent = [IO.Path]::GetDirectoryName($cursor)
        if ([string]::IsNullOrEmpty($parent) -or $parent.Equals($cursor, [StringComparison]::OrdinalIgnoreCase)) {
            throw "Could not validate the project path boundary for $fullPath"
        }
        $cursor = $parent
    }
}

function ConvertTo-WindowsCommandLineArgument([string]$Value) {
    if ($null -eq $Value -or $Value.Length -eq 0) { return '""' }

    # Quote using the CommandLineToArgvW rules. In particular, trailing
    # backslashes must be doubled before the closing quote.
    $builder = New-Object Text.StringBuilder
    [void]$builder.Append([char]34)
    $backslashes = 0
    foreach ($character in $Value.ToCharArray()) {
        if ($character -eq [char]92) {
            ++$backslashes
            continue
        }
        if ($character -eq [char]34) {
            for ($i = 0; $i -lt (2 * $backslashes + 1); ++$i) {
                [void]$builder.Append([char]92)
            }
            [void]$builder.Append([char]34)
            $backslashes = 0
            continue
        }
        for ($i = 0; $i -lt $backslashes; ++$i) {
            [void]$builder.Append([char]92)
        }
        $backslashes = 0
        [void]$builder.Append($character)
    }
    for ($i = 0; $i -lt (2 * $backslashes); ++$i) {
        [void]$builder.Append([char]92)
    }
    [void]$builder.Append([char]34)
    return $builder.ToString()
}

if (-not (Test-Path -LiteralPath $sourceScript -PathType Leaf)) {
    throw "Missing registration owner script: $sourceScript"
}
Assert-NoReparsePath $root $root
Assert-NoReparsePath $sourceScript $root
Assert-NoReparsePath $runRoot $root
New-Item -ItemType Directory -Path $runRoot -Force | Out-Null
Assert-NoReparsePath $runRoot $root

$runDir = $null
for ($attempt = 0; $attempt -lt 3 -and $null -eq $runDir; ++$attempt) {
    $candidate = Join-Path $runRoot ([Guid]::NewGuid().ToString('N'))
    if (Test-Path -LiteralPath $candidate) { continue }
    New-Item -ItemType Directory -Path $candidate -ErrorAction Stop | Out-Null
    $runDir = [IO.Path]::GetFullPath($candidate)
}
if ($null -eq $runDir) { throw 'Could not allocate a fresh desktop transport directory.' }
Assert-NoReparsePath $runDir $root

$workerPath = Join-Path $runDir 'worker.ps1'
$resultPath = Join-Path $runDir 'result.clixml'
$tempPath = Join-Path $runDir 'temp'
New-Item -ItemType Directory -Path $tempPath -ErrorAction Stop | Out-Null
Assert-NoReparsePath $runDir $root

$identity = [Security.Principal.WindowsIdentity]::GetCurrent()
if ($null -eq $identity.User) { throw 'The current process has no user SID.' }
$expectedSid = $identity.User.Value

if (-not [Environment]::Is64BitOperatingSystem) {
    throw 'The desktop transport requires a 64-bit Windows operating system.'
}
$systemDirectory = if ([Environment]::Is64BitProcess) {
    Join-Path $env:WINDIR 'System32'
} else {
    Join-Path $env:WINDIR 'Sysnative'
}
$powershellPath = Join-Path $systemDirectory 'WindowsPowerShell\v1.0\powershell.exe'
if (-not (Test-Path -LiteralPath $powershellPath -PathType Leaf)) {
    throw "Missing the 64-bit Windows PowerShell host: $powershellPath"
}

# Keep this source fixed. All run-specific data is passed as worker parameters;
# it is never interpolated into the generated script.
$workerSource = @'
param(
    [Parameter(Mandatory = $true)]
    [string]$OriginalScriptPath,
    [Parameter(Mandatory = $true)]
    [ValidateSet('Enable', 'Disable', 'Status')]
    [string]$Mode,
    [Parameter(Mandatory = $true)]
    [string]$ExpectedSid,
    [Parameter(Mandatory = $true)]
    [string]$ResultPath
)

$ErrorActionPreference = 'Stop'
$runDir = [IO.Path]::GetFullPath([IO.Path]::GetDirectoryName($ResultPath))
$startedUtc = [DateTime]::UtcNow
$result = [ordered]@{
    Version = 1
    Mode = $Mode
    WorkerPid = $PID
    ExpectedSid = $ExpectedSid
    CurrentSid = $null
    Is64BitProcess = [Environment]::Is64BitProcess
    TokenElevated = $null
    AdministratorRole = $null
    TempPath = $null
    Success = $false
    Output = @()
    ErrorType = $null
    ErrorMessage = $null
    StartedUtc = $startedUtc
    FinishedUtc = $null
}

function Write-AtomicResult($Value) {
    $temporary = Join-Path $runDir ('result.' + [Guid]::NewGuid().ToString('N') + '.tmp')
    try {
        $Value | Export-Clixml -LiteralPath $temporary -Depth 8 -Force
        # The temporary file and the final file are in the same fresh directory,
        # so this is a single-volume rename. Do not overwrite an existing result.
        [IO.File]::Move($temporary, $ResultPath)
    } finally {
        if (Test-Path -LiteralPath $temporary) {
            Remove-Item -LiteralPath $temporary -Force -ErrorAction SilentlyContinue
        }
    }
}

try {
    $projectRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..\..'))
    $sourcePath = [IO.Path]::GetFullPath($OriginalScriptPath)
    $resultFullPath = [IO.Path]::GetFullPath($ResultPath)
    if (-not $runDir.Equals([IO.Path]::GetFullPath($PSScriptRoot), [StringComparison]::OrdinalIgnoreCase)) {
        throw 'The result path must belong to this generated worker directory.'
    }
    $expectedResultPath = [IO.Path]::GetFullPath((Join-Path $runDir 'result.clixml'))
    if (-not $resultFullPath.Equals($expectedResultPath, [StringComparison]::OrdinalIgnoreCase)) {
        throw 'The worker result path must be the fixed result.clixml in its generated directory.'
    }
    if (-not $sourcePath.StartsWith($projectRoot.TrimEnd('\') + '\', [StringComparison]::OrdinalIgnoreCase)) {
        throw 'The registration owner script must stay inside the Qiewer project.'
    }
    if (-not (Test-Path -LiteralPath $sourcePath -PathType Leaf)) {
        throw "Missing registration owner script: $sourcePath"
    }
    if (-not $ExpectedSid -or $ExpectedSid -notmatch '^S-\d-\d+(-\d+)+$') {
        throw 'The expected SID is invalid.'
    }
    $identity = [Security.Principal.WindowsIdentity]::GetCurrent()
    if ($null -eq $identity.User) { throw 'The worker token has no user SID.' }
    $result.CurrentSid = $identity.User.Value
    if (-not $result.CurrentSid.Equals($ExpectedSid, [StringComparison]::OrdinalIgnoreCase)) {
        throw "Worker SID mismatch: expected $ExpectedSid, got $($result.CurrentSid)."
    }
    if (-not [Environment]::Is64BitOperatingSystem -or -not [Environment]::Is64BitProcess) {
        throw 'The desktop worker is not running as a 64-bit process.'
    }

    $temporaryDirectory = Join-Path $runDir 'temp'
    New-Item -ItemType Directory -Path $temporaryDirectory -Force | Out-Null
    $env:TEMP = $temporaryDirectory
    $env:TMP = $temporaryDirectory
    $result.TempPath = $temporaryDirectory

    if (-not ([System.Management.Automation.PSTypeName]'QiewerDesktopTokenProbe').Type) {
        $tokenSource = @(
            'using System;',
            'using System.ComponentModel;',
            'using System.Runtime.InteropServices;',
            'public static class QiewerDesktopTokenProbe {',
            '    [StructLayout(LayoutKind.Sequential)]',
            '    private struct TOKEN_ELEVATION {',
            '        public int TokenIsElevated;',
            '    }',
            '',
            '    [DllImport("advapi32.dll", SetLastError = true)]',
            '    private static extern bool GetTokenInformation(',
            '        IntPtr tokenHandle,',
            '        int tokenInformationClass,',
            '        IntPtr tokenInformation,',
            '        int tokenInformationLength,',
            '        out int returnLength);',
            '',
            '    public static bool IsElevated(IntPtr tokenHandle) {',
            '        if (tokenHandle == IntPtr.Zero) {',
            '            throw new ArgumentException("The token handle is null.", "tokenHandle");',
            '        }',
            '        int size = Marshal.SizeOf(typeof(TOKEN_ELEVATION));',
            '        IntPtr buffer = Marshal.AllocHGlobal(size);',
            '        try {',
            '            int returnLength;',
            '            if (!GetTokenInformation(tokenHandle, 20, buffer, size, out returnLength)) {',
            '                throw new Win32Exception(Marshal.GetLastWin32Error());',
            '            }',
            '            TOKEN_ELEVATION elevation = (TOKEN_ELEVATION)Marshal.PtrToStructure(',
            '                buffer, typeof(TOKEN_ELEVATION));',
            '            return elevation.TokenIsElevated != 0;',
            '        } finally {',
            '            Marshal.FreeHGlobal(buffer);',
            '        }',
            '    }',
            '}'
        ) -join [Environment]::NewLine
        Add-Type -TypeDefinition $tokenSource
    }
    $result.TokenElevated = [QiewerDesktopTokenProbe]::IsElevated($identity.Token)
    $principal = New-Object Security.Principal.WindowsPrincipal($identity)
    $result.AdministratorRole = $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
    if ($result.TokenElevated -or $result.AdministratorRole) {
        throw 'The desktop worker token is elevated or has an enabled administrator role.'
    }

    # The owner script is the only component allowed to perform registration.
    # DesktopWorker is supplied by that owner; this transport does not duplicate
    # its plan, backup, or registry access.
    $output = @(& $sourcePath -Mode $Mode -DesktopWorker 2>&1)
    $result.Output = @($output | ForEach-Object { [string]$_ })
    $result.Success = $true
} catch {
    $result.ErrorType = $_.Exception.GetType().FullName
    $result.ErrorMessage = $_.Exception.Message
    if ($_.ScriptStackTrace) {
        $result.ErrorMessage = $result.ErrorMessage + "`n" + $_.ScriptStackTrace
    }
}

$result.FinishedUtc = [DateTime]::UtcNow
try {
    Write-AtomicResult $result
} catch {
    [Console]::Error.WriteLine('Could not publish the desktop worker result: ' + $_.Exception.Message)
    exit 2
}
if (-not $result.Success) { exit 1 }
exit 0
'@

$utf8NoBom = New-Object Text.UTF8Encoding($false)
[IO.File]::WriteAllText($workerPath, $workerSource, $utf8NoBom)
Assert-NoReparsePath $workerPath $root

$commandParts = @(
    $powershellPath,
    '-NoLogo',
    '-NoProfile',
    '-NonInteractive',
    '-ExecutionPolicy',
    'Bypass',
    '-File',
    $workerPath,
    '-OriginalScriptPath',
    $sourceScript,
    '-Mode',
    $Mode,
    '-ExpectedSid',
    $expectedSid,
    '-ResultPath',
    $resultPath
)
$commandLine = ($commandParts | ForEach-Object { ConvertTo-WindowsCommandLineArgument ([string]$_) }) -join ' '

try {
    $startup = New-CimInstance -ClassName Win32_ProcessStartup -ClientOnly -Property @{ShowWindow=[uint16]0}
    $createResult = Invoke-CimMethod -ClassName Win32_Process -MethodName Create -Arguments @{
        CommandLine=$commandLine; CurrentDirectory=$runDir; ProcessStartupInformation=$startup
    } -OperationTimeoutSec 5
    $childPid = [int]$createResult.ProcessId
} catch {
    throw "Win32_Process.Create was rejected or failed; no elevation or fallback was attempted: $($_.Exception.Message)"
}
$returnValue = [int]$createResult.ReturnValue
if ($returnValue -ne 0 -or $childPid -le 0) {
    throw "Win32_Process.Create was rejected (ReturnValue=$returnValue, PID=$childPid); no elevation or fallback was attempted."
}

$deadline = [DateTime]::UtcNow.AddSeconds(30)
while (-not (Test-Path -LiteralPath $resultPath -PathType Leaf) -and [DateTime]::UtcNow -lt $deadline) {
    Start-Sleep -Milliseconds 200
}
if (-not (Test-Path -LiteralPath $resultPath -PathType Leaf)) {
    throw "Desktop worker PID $childPid did not publish a result within 30 seconds; it was not terminated. RunDir=$runDir"
}

try {
    $result = Import-Clixml -LiteralPath $resultPath
} catch {
    throw "Desktop worker result was not valid CLIXML: $($_.Exception.Message)"
}
if ($null -eq $result -or $result.Version -ne 1) { throw 'Desktop worker result has an unsupported version.' }
if ([int]$result.WorkerPid -ne $childPid) { throw 'Desktop worker result PID mismatch.' }
if ([string]$result.Mode -cne $Mode) { throw 'Desktop worker result mode mismatch.' }
if ([string]$result.CurrentSid -cne $expectedSid) {
    throw "Desktop worker ran under a different SID: expected $expectedSid, got $($result.CurrentSid)."
}
if (-not [bool]$result.Is64BitProcess) { throw 'Desktop worker did not run as a 64-bit process.' }
if ([bool]$result.TokenElevated -or [bool]$result.AdministratorRole) {
    throw 'Desktop worker reported an elevated or administrator token.'
}

foreach ($line in @($result.Output)) { Write-Output ([string]$line) }
if (-not [bool]$result.Success) {
    $message = [string]$result.ErrorMessage
    if ([string]::IsNullOrWhiteSpace($message)) { $message = 'The desktop worker failed without an error message.' }
    throw "Desktop worker failed: $message"
}
Write-Output "Desktop worker completed in $runDir (PID=$childPid, SID=$expectedSid, x64=$($result.Is64BitProcess), TokenElevated=$($result.TokenElevated))."
