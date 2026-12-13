param([string]$Root = (Split-Path -Parent $PSScriptRoot))
$ErrorActionPreference = 'Stop'
if ($PSVersionTable.PSEdition -ne 'Desktop' -or $PSVersionTable.PSVersion.Major -ne 5 -or $PSVersionTable.PSVersion.Minor -ne 1) { throw 'Windows PowerShell 5.1 required' }
$utf8 = New-Object System.Text.UTF8Encoding($false, $true)
foreach ($relative in @('installer\Qiewer_core.iss','installer\qiewer-shell-user-cleanup.ps1')) {
    $path = Join-Path $Root $relative
    $bytes = [IO.File]::ReadAllBytes($path)
    if ($bytes.Length -lt 3 -or $bytes[0] -ne 0xef -or $bytes[1] -ne 0xbb -or $bytes[2] -ne 0xbf) { throw "Missing UTF-8 BOM: $relative" }
    $text = $utf8.GetString($bytes,3,$bytes.Length-3)
    if ($text.Contains([char]0xfffd)) { throw "Damaged text: $relative" }
    if ($relative.EndsWith('.ps1')) {
        $tokens = $null; $errors = $null
        [void][System.Management.Automation.Language.Parser]::ParseFile($path,[ref]$tokens,[ref]$errors)
        if ($errors.Count) { throw ($errors | Out-String) }
    }
}
Write-Host '[PASS] Installer UTF-8 BOM and Windows PowerShell 5.1 AST'
