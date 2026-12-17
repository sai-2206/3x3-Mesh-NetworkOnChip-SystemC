param([switch]$SkipBuild)
$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
Set-Location -LiteralPath $projectRoot
$env:PATH = 'C:\msys64\ucrt64\bin;' + $env:PATH
. "$PSScriptRoot\run_native.ps1"
if (-not $SkipBuild) { & "$projectRoot\build.ps1" }
$executable = Join-Path $projectRoot 'bin\noc_verification_tb.exe'
if (-not (Test-Path -LiteralPath $executable)) { throw 'Build the testbenches first with build.bat.' }
foreach ($case in @('systemc_mesh_waveform_demo','systemc_waveform_demo')) {
    Write-Host "Generating traces with $case ..."
    $run = Invoke-NoCExecutable -Executable $executable -Arguments "--case $case" -WorkingDirectory $projectRoot
    $exitCode = $run.ExitCode
    $plain = $run.Text
    [IO.File]::WriteAllText((Join-Path $projectRoot "results\logs\$case.log"),$plain)
    Write-Host $plain
    if ($exitCode -ne 0 -or $plain -match '\[FAIL\]') { throw "Waveform generation failed: $case" }
}
Write-Host "`n[PASS] Five VCD traces generated in results\waveforms."
& "$PSScriptRoot\verify_waveforms.ps1"
Write-Host 'Run .\open_waveforms.bat to display the three main GTKWave views.'
