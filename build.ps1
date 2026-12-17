param(
    [string]$Gxx = 'C:\msys64\ucrt64\bin\g++.exe',
    [string]$SystemCRoot = 'C:\Users\thali\OneDrive\Desktop\systemc-3.0.2\install',
    [ValidateSet('noc_verification_tb','noc_manifest_tb','noc_packet_walkthrough_tb')]
    [string[]]$Targets = @('noc_verification_tb','noc_manifest_tb','noc_packet_walkthrough_tb')
)
$ErrorActionPreference = 'Stop'
Set-Location -LiteralPath $PSScriptRoot
if ($env:SYSTEMC_ROOT) { $SystemCRoot = $env:SYSTEMC_ROOT }
foreach ($path in @($Gxx, (Join-Path $SystemCRoot 'include\systemc'), (Join-Path $SystemCRoot 'lib\libsystemc.a'))) {
    if (-not (Test-Path -LiteralPath $path)) { throw "Required build dependency missing: $path" }
}
New-Item -ItemType Directory -Force -Path bin,results\logs | Out-Null
$env:PATH = (Split-Path -Parent $Gxx) + ';' + $env:PATH
foreach ($target in $Targets) {
    Write-Host "Building $target ..."
    $compileArgs = @('-std=c++20','-O0','-Iinclude',('-I' + (Join-Path $SystemCRoot 'include')),
        "src/$target.cpp",(Join-Path $SystemCRoot 'lib\libsystemc.a'),'-o',"bin/$target.exe")
    $ErrorActionPreference = 'Continue'
    $messages = & $Gxx @compileArgs 2>&1
    $exitCode = $LASTEXITCODE
    $ErrorActionPreference = 'Stop'
    $logPath = Join-Path $PSScriptRoot "results\logs\build_$target.log"
    [IO.File]::WriteAllText($logPath, (($messages | ForEach-Object { $_.ToString() }) -join [Environment]::NewLine))
    if ($exitCode -ne 0) { Get-Content -LiteralPath $logPath -Tail 60; throw "Compilation failed: $target (exit $exitCode)" }
    Write-Host "[PASS] Built bin/$target.exe"
}
& "$PSScriptRoot\scripts\verify_headers.ps1"
if ($LASTEXITCODE -ne 0) { throw 'Header verification failed' }
