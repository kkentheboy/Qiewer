$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
& cmd.exe /d /c 'tools\vscode_build.bat build'
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
