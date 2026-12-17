param([switch]$SkipBuild,[ValidateSet('both','xy','west_first')][string]$Routing='both',[switch]$Compact,[switch]$Timeline,[switch]$Explain)
$ErrorActionPreference='Stop'
if(([int]$Compact.IsPresent + [int]$Timeline.IsPresent + [int]$Explain.IsPresent) -gt 1){throw 'Choose one view: -Compact, -Timeline or -Explain.'}
$projectRoot=Split-Path -Parent $PSScriptRoot
Set-Location -LiteralPath $projectRoot
$env:PATH='C:\msys64\ucrt64\bin;'+$env:PATH
if(-not $SkipBuild){& "$projectRoot\build.ps1" -Targets noc_packet_walkthrough_tb}
. "$PSScriptRoot\run_native.ps1"
$arguments=$Routing
if($Compact){$arguments+=' --compact'}
if($Timeline){$arguments+=' --timeline'}
if($Explain){$arguments+=' --explain'}
$run=Invoke-NoCExecutable -Executable "$projectRoot\bin\noc_packet_walkthrough_tb.exe" -Arguments $arguments -WorkingDirectory $projectRoot
$suffix=if($Compact){'_compact'}elseif($Timeline){'_timeline'}elseif($Explain){'_explain'}else{''}
$log=Join-Path $projectRoot "results\logs\packet_walkthrough_$Routing$suffix.log"
[IO.File]::WriteAllText($log,$run.Text)
Write-Host $run.Text
if($run.ExitCode -ne 0 -or $run.Text -match '\[FAIL\]'){throw 'Packet walkthrough failed.'}
& "$env:WINDIR\System32\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -ExecutionPolicy Bypass -File "$PSScriptRoot\plot_packet.ps1" -Routing $Routing
if($LASTEXITCODE -ne 0){throw 'Packet graph generation failed.'}
& "$env:WINDIR\System32\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -ExecutionPolicy Bypass -File "$PSScriptRoot\generate_teaching_waveforms.ps1" -Routing $Routing
if($LASTEXITCODE -ne 0){throw 'Teaching waveform generation failed.'}
Write-Host "Walkthrough log: $log"
