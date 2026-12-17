@echo off
setlocal
cd /d "%~dp0"
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0scripts\draw_packet_explanation.ps1" %*
exit /b %ERRORLEVEL%
