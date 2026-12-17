@echo off
setlocal
cd /d "%~dp0"
echo Running the NoC workflow: quick by default; run_full.bat selects full regression.
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0run_all.ps1" %*
set "RESULT=%ERRORLEVEL%"
if "%RESULT%"=="0" (
  echo.
  echo [PASS] Finished. Graphs: results\graphs   Waveforms: results\waveforms
  echo To view the traces, run: open_waveforms.bat
) else (
  echo [FAIL] Workflow failed. Read the terminal output and results\logs.
)
exit /b %RESULT%
