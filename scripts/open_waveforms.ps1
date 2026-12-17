param(
    [Parameter(Position=0)]
    [ValidateSet('all','mesh_packet','mesh_credit','congestion','router_packet','router_credit','packet_xy','packet_west_first','packet_xy_r6','packet_xy_r7','packet_xy_r4','packet_west_first_r6','packet_west_first_r7','packet_west_first_r4','packet_xy_transfers','packet_west_first_transfers','clear_xy_r6','clear_xy_r7','clear_xy_r4','clear_west_first_r6','clear_west_first_r7','clear_west_first_r4')]
    [string]$View = 'all',
    [string]$GtkWave = '',
    [switch]$DryRun
)
$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
$waveDirectory = Join-Path $projectRoot 'results\waveforms'
if (-not $GtkWave) { $GtkWave = $env:GTKWAVE_EXE }
if (-not $GtkWave) {
    $command = Get-Command gtkwave.exe -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($command -and $command.Source -and (Test-Path -LiteralPath $command.Source)) { $GtkWave = $command.Source }
}
if (-not $GtkWave) {
    foreach ($candidate in @('C:\msys64\ucrt64\bin\gtkwave.exe','C:\msys64\mingw64\bin\gtkwave.exe','C:\Program Files\GTKWave\bin\gtkwave.exe','C:\gtkwave\bin\gtkwave.exe')) {
        if (Test-Path -LiteralPath $candidate) { $GtkWave=$candidate; break }
    }
}
if (-not $GtkWave -or -not (Test-Path -LiteralPath $GtkWave)) {
    throw 'GTKWave was not found. Set GTKWAVE_EXE to its executable path, or pass -GtkWave C:\path\to\gtkwave.exe.'
}
$views = @{
    mesh_packet = 'mesh_packet_transmission'
    mesh_credit = 'mesh_credit_flow_control'
    congestion = 'congestion_routing'
    router_packet = 'packet_transmission'
    router_credit = 'credit_flow_control'
    clear_xy_r6 = 'packet_clear_xy_r6'
    clear_xy_r7 = 'packet_clear_xy_r7'
    clear_xy_r4 = 'packet_clear_xy_r4'
    clear_west_first_r6 = 'packet_clear_west_first_r6'
    clear_west_first_r7 = 'packet_clear_west_first_r7'
    clear_west_first_r4 = 'packet_clear_west_first_r4'
    packet_xy = 'packet_r6_r4_xy_mechanisms'
    packet_west_first = 'packet_r6_r4_west_first_mechanisms'
    packet_xy_r6 = 'packet_r6_r4_xy_mechanisms_r6'
    packet_xy_r7 = 'packet_r6_r4_xy_mechanisms_r7'
    packet_xy_r4 = 'packet_r6_r4_xy_mechanisms_r4'
    packet_west_first_r6 = 'packet_r6_r4_west_first_mechanisms_r6'
    packet_west_first_r7 = 'packet_r6_r4_west_first_mechanisms_r7'
    packet_west_first_r4 = 'packet_r6_r4_west_first_mechanisms_r4'
    packet_xy_transfers = 'packet_r6_r4_xy'
    packet_west_first_transfers = 'packet_r6_r4_west_first'
}
$selected = if ($View -eq 'all') {@('mesh_packet','mesh_credit','congestion')} else {@($View)}
Write-Host "GTKWave: $GtkWave"
foreach ($key in $selected) {
    $name = $views[$key]
    $dumpName = $name -replace '_mechanisms_r[674]$','_mechanisms'
    $dump = Join-Path $waveDirectory "$dumpName.vcd"
    if (-not (Test-Path -LiteralPath $dump)) { throw "Missing $dumpName.vcd. Run packet_demo.bat for packet views, or generate_waveforms.bat for original views." }
    $layout = Join-Path $waveDirectory "$name.gtkw"
    $arguments = @('--dump',('"' + $dump + '"'))
    if (Test-Path -LiteralPath $layout) { $arguments += @('--save',('"' + $layout + '"')) }
    if ($DryRun) {
        Write-Host "[CHECK] $name : VCD found; saved layout present: $(Test-Path -LiteralPath $layout)"
        Write-Host ('        ' + $GtkWave + ' ' + ($arguments -join ' '))
    } else {
        # This launcher is explicitly invoked to display interactive waveform windows.
        Start-Process -FilePath $GtkWave -ArgumentList $arguments -WorkingDirectory $waveDirectory -WindowStyle Normal | Out-Null
        Write-Host "Opened $name"
    }
}
if (-not $DryRun) { Write-Host 'If needed, press F in GTKWave to fit the complete time range.' }
