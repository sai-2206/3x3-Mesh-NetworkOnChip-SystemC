param([switch]$SkipBuild,[ValidateSet('quick','full')][string]$Mode='quick')
$ErrorActionPreference = 'Stop'
Set-Location -LiteralPath $PSScriptRoot
$env:PATH = 'C:\msys64\ucrt64\bin;' + $env:PATH
if (-not $SkipBuild) { & "$PSScriptRoot\build.ps1" }
foreach ($name in @('noc_verification_tb','noc_manifest_tb','noc_packet_walkthrough_tb')) {
    if (-not (Test-Path -LiteralPath "bin/$name.exe")) { throw "Missing executable: $name. Run build.ps1 first." }
}
& "$PSScriptRoot\scripts\verify_headers.ps1"
. "$PSScriptRoot\scripts\run_native.ps1"
$arguments=if($Mode -eq 'full'){'--all'}else{'--quick'}
Write-Host "Workflow mode: $Mode"
$run = Invoke-NoCExecutable -Executable "$PSScriptRoot\bin\noc_verification_tb.exe" -Arguments $arguments -WorkingDirectory $PSScriptRoot
$runExit = $run.ExitCode
$plain = $run.Text
[IO.File]::WriteAllText((Join-Path $PSScriptRoot "results\logs\run_$Mode.log"),$plain)
Write-Host $plain
if ($runExit -ne 0) { throw 'Verification failed. Inspect the per-case logs. Graph generation was not run.' }
if($Mode -eq 'full'){
    # Original numerical regression and optional extended-study graphs.
    & "$env:WINDIR\System32\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -ExecutionPolicy Bypass -File "$PSScriptRoot\scripts\generate_results.ps1"
    if ($LASTEXITCODE -ne 0) { throw 'Legacy graph generation failed.' }
    & "$env:WINDIR\System32\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -ExecutionPolicy Bypass -File "$PSScriptRoot\scripts\analyze_traffic.ps1"
    if ($LASTEXITCODE -ne 0) { throw 'Extended traffic analysis failed.' }
    & "$PSScriptRoot\scripts\verify_results.ps1"
    & "$PSScriptRoot\scripts\verify_refactor.ps1"
}
# Everyday defaults: one probability and seed, evaluator packet walk, original VCDs.
& "$PSScriptRoot\scripts\run_analysis.ps1" -SkipBuild
& "$PSScriptRoot\scripts\packet_demo.ps1" -SkipBuild
& "$PSScriptRoot\scripts\generate_waveforms.ps1" -SkipBuild
& "$PSScriptRoot\scripts\verify_headers.ps1"
"PASS: $Mode workflow, single-setting analysis, XY/West-First packet walkthrough and VCD generation completed." |
    Set-Content -LiteralPath (Join-Path $PSScriptRoot "results\WORKFLOW_$($Mode.ToUpperInvariant()).txt") -Encoding UTF8
Write-Host "`nCompleted. CSV and PNG graphs: $PSScriptRoot\results\graphs"
