@echo off
setlocal
cd /d "%~dp0"
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0scripts\generate_teaching_waveforms.ps1" %*
exit /b %ERRORLEVEL%
