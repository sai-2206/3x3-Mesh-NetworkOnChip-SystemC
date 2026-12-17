@echo off
setlocal
cd /d "%~dp0"
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0scripts\packet_demo.ps1" %*
exit /b %ERRORLEVEL%
