@echo off
setlocal
cd /d "%~dp0"
if not exist "%~dp0results\graphs\packet_explained.html" (
  echo Run packet_demo.bat first to generate the diagrams.
  exit /b 1
)
start "" "%~dp0results\graphs\packet_explained.html"
