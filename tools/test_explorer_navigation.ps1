param([string]$BuildDir = 'build/b1/blurfix', [Parameter(Mandatory=$true)][string]$Sample,
      [string]$Suffix = 'live')
$ErrorActionPreference = 'Stop'
$root = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$artifacts = Join-Path $root ('test_artifacts/b15-explorer-navigation-' + $Suffix)
$images = Join-Path $artifacts 'images'
New-Item -ItemType Directory -Path $images -ErrorAction Stop | Out-Null
0..8 | ForEach-Object { Copy-Item -LiteralPath $Sample -Destination (Join-Path $images ('{0:D4}.jpg' -f $_)) }
$shell = New-Object -ComObject Shell.Application
$oldHandles = @($shell.Windows() | ForEach-Object { $_.HWND })
$window = $null
$probe = $null
try {
    $shell.Explore($images)
    $until = (Get-Date).AddSeconds(15)
    do {
        foreach ($candidate in @($shell.Windows())) {
            if ($oldHandles -contains $candidate.HWND) { continue }
            try { if ($candidate.Document.Folder.Self.Path -eq $images) { $window = $candidate; break } } catch {}
        }
        if ($window) { break }
        Start-Sleep -Milliseconds 100
    } while ((Get-Date) -lt $until)
    if (-not $window) { throw 'Owned Explorer window unavailable' }
    $window.Document.SortColumns = 'prop:System.ItemNameDisplay;'
    $window.Document.SelectItem($window.Document.Folder.ParseName('0003.jpg'), 29)
    Start-Sleep -Milliseconds 400
    $env:QIEWER_TEST_ORDER_HWND = [string]$window.HWND
    $exe = Join-Path $root (Join-Path $BuildDir 'Qiewer.exe')
    $driver = Join-Path $PSScriptRoot 'test_explorer_navigation.py'
    $probe = Start-Process -FilePath 'python' -ArgumentList @(('"' + $driver + '"'), ('"' + $exe + '"'),
        ('"' + $artifacts + '"'), ('"' + $images + '"')) -WindowStyle Hidden -PassThru `
        -RedirectStandardOutput (Join-Path $artifacts 'stdout.log') -RedirectStandardError (Join-Path $artifacts 'stderr.log')
    $serial = 0
    $until = (Get-Date).AddSeconds(120)
    while (-not $probe.HasExited) {
        if ((Get-Date) -gt $until) { throw 'Bounded navigation probe exceeded its deadline' }
        $requestPath = Join-Path $artifacts 'sort-request.json'
        if (Test-Path -LiteralPath $requestPath) {
            try { $request = Get-Content -LiteralPath $requestPath -Raw | ConvertFrom-Json } catch { $request = $null }
            if ($request -and $request.serial -gt $serial) {
                $window.Document.SortColumns = if ($request.direction -eq 'descending') {
                    'prop:-System.ItemNameDisplay;'
                } else { 'prop:System.ItemNameDisplay;' }
                Start-Sleep -Milliseconds 400
                $serial = $request.serial
                [IO.File]::WriteAllText((Join-Path $artifacts 'sort-complete.txt'), [string]$serial)
            }
        }
        Start-Sleep -Milliseconds 50
        $probe.Refresh()
    }
    $probe.WaitForExit()
    Get-Content -LiteralPath (Join-Path $artifacts 'stdout.log')
    Get-Content -LiteralPath (Join-Path $artifacts 'stderr.log')
    $resultPath = Join-Path $artifacts 'result.json'
    if ((Get-Item -LiteralPath (Join-Path $artifacts 'stderr.log')).Length -gt 0 -or
        ($null -ne $probe.ExitCode -and $probe.ExitCode -ne 0) -or
        -not (Test-Path -LiteralPath $resultPath) -or
        (Get-Content -LiteralPath $resultPath -Raw | ConvertFrom-Json).result -ne 'PASS') {
        throw "Navigation probe failed: $($probe.ExitCode)"
    }
} finally {
    Remove-Item Env:QIEWER_TEST_ORDER_HWND -ErrorAction SilentlyContinue
    if ($window) { $window.Quit() }
}
