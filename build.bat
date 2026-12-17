@echo off
setlocal
cd /d "%~dp0"
echo Building the verification, traffic-analysis, and packet-walkthrough testbenches...
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0build.ps1" %*
set "RESULT=%ERRORLEVEL%"
if not "%RESULT%"=="0" echo [FAIL] Build failed. Check results\logs\build_*.log
exit /b %RESULT%
