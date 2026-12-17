@echo off
setlocal
cd /d "%~dp0"
rem Examples: open_waveforms.bat mesh_packet  /  mesh_credit  /  congestion
rem With no argument, opens the three views used for the original screenshots.
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0scripts\open_waveforms.ps1" %*
exit /b %ERRORLEVEL%
