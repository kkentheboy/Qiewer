$ErrorActionPreference = "SilentlyContinue"
Stop-Process -Name explorer -Force
Start-Sleep -Milliseconds 500
Get-ChildItem "$env:LOCALAPPDATA\Microsoft\Windows\Explorer" -Filter "thumbcache_*.db" |
    Remove-Item -Force
Start-Process explorer.exe
Write-Host "[OK] Windows thumbnail cache cleared."
