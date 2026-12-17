param([switch]$SkipBuild,[switch]$Extended,[double]$Probability=0.10,[uint32]$Seed=101,[uint32]$Cycles=2000)
$ErrorActionPreference='Stop'
$projectRoot=Split-Path -Parent $PSScriptRoot
Set-Location -LiteralPath $projectRoot
$env:PATH='C:\msys64\ucrt64\bin;'+$env:PATH
if(-not $SkipBuild){& "$projectRoot\build.ps1"}
. "$PSScriptRoot\run_native.ps1"
$probabilityText=$Probability.ToString('G',[Globalization.CultureInfo]::InvariantCulture)
$arguments=if($Extended){'--study'}else{"--single $probabilityText $Seed $Cycles"}
$name=if($Extended){'six_combination_study'}else{'single_analysis'}
$run=Invoke-NoCExecutable -Executable "$projectRoot\bin\noc_manifest_tb.exe" -Arguments $arguments -WorkingDirectory $projectRoot
[IO.File]::WriteAllText((Join-Path $projectRoot "results\logs\$name.log"),$run.Text)
Write-Host $run.Text
if($run.ExitCode -ne 0){throw 'Traffic study failed; inspect per-run logs.'}
$script=if($Extended){'analyze_traffic.ps1'}else{'analyze_single.ps1'}
& "$env:WINDIR\System32\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -ExecutionPolicy Bypass -File "$PSScriptRoot\$script"
if($LASTEXITCODE -ne 0){throw 'Traffic analysis failed.'}
