@echo off
setlocal EnableExtensions
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0clear_thumbnail_cache.ps1"
if errorlevel 1 exit /b %ERRORLEVEL%
pause
