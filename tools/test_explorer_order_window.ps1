param([string]$BuildDir = "build/b1", [int]$Count = 1025, [string]$Suffix = "live", [switch]$Descending)
$ErrorActionPreference = 'Stop'
$root = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$fixture = Join-Path $root ('test_artifacts/b15-order-live-' + $Suffix)
New-Item -ItemType Directory -Path $fixture -ErrorAction Stop | Out-Null
foreach ($i in 0..($Count - 1)) { [IO.File]::WriteAllBytes((Join-Path $fixture ('{0:D4}.jpg' -f $i)), [byte[]]@(0)) }
# Fixtures are path-order probes, not decoder/visual sample evidence.
$shell = New-Object -ComObject Shell.Application
$oldHandles = @($shell.Windows() | ForEach-Object { $_.HWND })
$shell.Explore($fixture)
$window = $null
$other = $null
try {
    $until = (Get-Date).AddSeconds(15)
    do {
        foreach ($candidate in @($shell.Windows())) {
            if ($oldHandles -contains $candidate.HWND) { continue }
            try { if ($candidate.Document.Folder.Self.Path -eq $fixture) { $window = $candidate; break } } catch {}
        }
        if ($window) { break }
        Start-Sleep -Milliseconds 200
    } while ((Get-Date) -lt $until)
    if (-not $window) { throw 'No owned Explorer test window became available' }
    $window.Document.SortColumns = if ($Descending) { 'prop:-System.ItemNameDisplay;' } else { 'prop:System.ItemNameDisplay;' }
    Start-Sleep -Milliseconds 500
    # A second same-directory window must not override the captured source HWND.
    $beforeOther = @($shell.Windows() | ForEach-Object { $_.HWND })
    $shell.Explore($fixture)
    $until = (Get-Date).AddSeconds(10)
    do {
        foreach ($candidate in @($shell.Windows())) {
            if ($beforeOther -contains $candidate.HWND) { continue }
            try { if ($candidate.Document.Folder.Self.Path -eq $fixture) { $other = $candidate; break } } catch {}
        }
        if ($other) { break }
        Start-Sleep -Milliseconds 200
    } while ((Get-Date) -lt $until)
    if (-not $other) { throw 'No second owned Explorer test window became available' }
    $other.Document.SelectItem($other.Document.Folder.ParseName(('{0:D4}.jpg' -f ($Count - 1))), 29)
    $env:QIEWER_TEST_ORDER_MUTATE_SORT = '1'
    foreach ($name in @(('{0:D4}.jpg' -f 0), ('{0:D4}.jpg' -f [int]($Count / 2)), ('{0:D4}.jpg' -f ($Count - 1)))) {
        $item = $window.Document.Folder.ParseName($name)
        $window.Document.SelectItem($item, 29)
        Start-Sleep -Milliseconds 250
        $env:QIEWER_TEST_ORDER_PATH = Join-Path $fixture $name
        $env:QIEWER_TEST_ORDER_HWND = [string]$window.HWND
        & (Join-Path $root (Join-Path $BuildDir 'QiewerFolderBrowseRuntimeTests.exe'))
        if ($LASTEXITCODE -ne 0) { throw "Live Explorer order test failed for $name" }
    }
    $env:QIEWER_TEST_ORDER_DIRECTORY = '1'
    $env:QIEWER_TEST_ORDER_AMBIGUOUS = '1'
    & (Join-Path $root (Join-Path $BuildDir 'QiewerFolderBrowseRuntimeTests.exe'))
    if ($LASTEXITCODE -ne 0) { throw 'Ambiguous directory fallback failed' }
    Remove-Item Env:QIEWER_TEST_ORDER_AMBIGUOUS
    $other.Quit()
    $other = $null
    Start-Sleep -Milliseconds 300
    $env:QIEWER_TEST_ORDER_PATH = Join-Path $fixture '0000.jpg'
    & (Join-Path $root (Join-Path $BuildDir 'QiewerFolderBrowseRuntimeTests.exe'))
    if ($LASTEXITCODE -ne 0) { throw 'Internal Open directory current-item location failed' }
    Remove-Item Env:QIEWER_TEST_ORDER_DIRECTORY
    $window.Quit()
    $window = $null
    Start-Sleep -Milliseconds 250
    $env:QIEWER_TEST_ORDER_CLOSED = '1'
    & (Join-Path $root (Join-Path $BuildDir 'QiewerFolderBrowseRuntimeTests.exe'))
    if ($LASTEXITCODE -ne 0) { throw 'Closed source fallback failed' }
} finally {
    Remove-Item Env:QIEWER_TEST_ORDER_DIRECTORY -ErrorAction SilentlyContinue
    Remove-Item Env:QIEWER_TEST_ORDER_AMBIGUOUS -ErrorAction SilentlyContinue
    Remove-Item Env:QIEWER_TEST_ORDER_PATH -ErrorAction SilentlyContinue
    Remove-Item Env:QIEWER_TEST_ORDER_HWND -ErrorAction SilentlyContinue
    Remove-Item Env:QIEWER_TEST_ORDER_CLOSED -ErrorAction SilentlyContinue
    Remove-Item Env:QIEWER_TEST_ORDER_MUTATE_SORT -ErrorAction SilentlyContinue
    if ($window) { $window.Quit() }
    if ($other) { $other.Quit() }
}
