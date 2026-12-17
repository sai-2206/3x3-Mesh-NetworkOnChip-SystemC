$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
Set-Location -LiteralPath $projectRoot
Add-Type -AssemblyName System.Windows.Forms
Add-Type -AssemblyName System.Windows.Forms.DataVisualization
Add-Type -AssemblyName System.Drawing
function Read-Metric([string]$Text,[string]$Pattern) {
    $match = [regex]::Match($Text,$Pattern)
    if (-not $match.Success) { throw "Result field missing: $Pattern" }
    return $match.Groups[1].Value
}
function Read-PassedLog([string]$Path) {
    $text = [IO.File]::ReadAllText((Join-Path $projectRoot $Path))
    if ($text -notmatch 'Total Failed:\s*0' -or $text -match '\[FAIL\]') { throw "Log does not report a clean pass: $Path" }
    return $text
}
$fixed = @()
foreach ($mode in @('xy','west_first')) {
    $text = Read-PassedLog "results\logs\fixed_manifest_${mode}_020.log"
    $fixed += [pscustomobject][ordered]@{
        routing_mode = $(if ($mode -eq 'xy') {'XY'} else {'West-First'})
        manifest_hash = (Read-Metric $text 'Manifest FNV-1a hash: (0x[0-9a-fA-F]+)')
        packets = [int](Read-Metric $text 'Manifest packets: (\d+)')
        flits = [int](Read-Metric $text 'Manifest flits: (\d+)')
        average_latency_cycles = [double](Read-Metric $text 'Average latency: ([0-9.]+) cycles')
        p95_latency_cycles = [double](Read-Metric $text '95th percentile latency \(P95\): ([0-9.]+) cycles')
        drain_cycles = [int](Read-Metric $text 'Drain cycles: (\d+)')
        manifest_backpressure_events = [int](Read-Metric $text 'Manifest FIFO-forward backpressure events: (\d+)')
    }
}
if ($fixed[0].manifest_hash -ne $fixed[1].manifest_hash -or $fixed[0].packets -ne $fixed[1].packets -or $fixed[0].flits -ne $fixed[1].flits) {
    throw 'The controlled workloads do not match.'
}
$fixed | Export-Csv -LiteralPath 'results\graphs\fixed_manifest_comparison.csv' -NoTypeInformation -Encoding UTF8
$dynamic = @()
foreach ($point in @(@('010',0.10),@('020',0.20),@('030',0.30))) {
    $rows = @()
    foreach ($mode in @('xy','west_first')) {
        $text = Read-PassedLog "results\logs\uniform_$($point[0])_${mode}.log"
        $rows += [pscustomobject][ordered]@{
            injection_probability = $point[1]
            routing_mode = $(if ($mode -eq 'xy') {'XY'} else {'West-First'})
            completed_packets = [int](Read-Metric $text 'Complete packets: (\d+)')
            average_latency_cycles = [double](Read-Metric $text 'Average latency: ([0-9.]+) cycles')
            p95_latency_cycles = [double](Read-Metric $text '95th percentile latency \(P95\): ([0-9.]+) cycles')
            drain_cycles = [int](Read-Metric $text 'Drain cycles: (\d+)')
            comparison_note = ''
        }
    }
    $note = if ($rows[0].completed_packets -eq $rows[1].completed_packets) {'Packet counts match; offered schedules not independently checked'} else {'Packet counts differ; exploratory only'}
    foreach ($row in $rows) { $row.comparison_note = $note; $dynamic += $row }
}
$dynamic | Export-Csv -LiteralPath 'results\graphs\dynamic_uniform_sweep.csv' -NoTypeInformation -Encoding UTF8
Write-Host "`nCONTROLLED FIXED-MANIFEST RESULTS"
Write-Host (($fixed | Select-Object routing_mode,packets,flits,average_latency_cycles,p95_latency_cycles,drain_cycles,manifest_backpressure_events | Format-Table -AutoSize | Out-String).TrimEnd())
Write-Host "`nDYNAMIC UNIFORM SWEEP (p=0.30 WORKLOAD COUNTS DIFFER)"
Write-Host (($dynamic | Select-Object injection_probability,routing_mode,completed_packets,average_latency_cycles,p95_latency_cycles,drain_cycles | Format-Table -AutoSize | Out-String).TrimEnd())

function Save-Chart([string]$Filename,[string]$Title,[string]$YLabel,[string]$Property,[bool]$Sweep) {
    $chart = New-Object System.Windows.Forms.DataVisualization.Charting.Chart
    try {
        $chart.Width = 1100; $chart.Height = 680
        $chart.BackColor = [Drawing.Color]::White
        $chart.Font = New-Object Drawing.Font('Segoe UI',11)
        $area = New-Object System.Windows.Forms.DataVisualization.Charting.ChartArea('Plot')
        $area.AxisY.Title = $YLabel
        $area.AxisY.Minimum = 0
        $area.AxisY.MajorGrid.LineColor = [Drawing.Color]::FromArgb(225,230,235)
        $area.AxisX.MajorGrid.Enabled = $false
        $area.AxisX.Title = if ($Sweep) {'Packet-start probability at an idle opportunity'} else {'Routing mode'}
        $area.AxisX.Interval = if ($Sweep) {0.10} else {1}
        if ($Sweep) { $area.AxisX.Minimum = 0.08; $area.AxisX.Maximum = 0.32; $area.AxisX.IntervalOffset = 0.02; $area.AxisX.LabelStyle.Format = '0.00' }
        $chart.ChartAreas.Add($area)
        $titleObject = $chart.Titles.Add($Title)
        $titleObject.Font = New-Object Drawing.Font('Segoe UI',17,[Drawing.FontStyle]::Bold)
        $subtitle = if ($Sweep) {'Dynamic traffic: p=0.30 workloads differ; exploratory comparison'} else {"Same offered manifest: $($fixed[0].packets) packets, $($fixed[0].flits) flits"}
        $null = $chart.Titles.Add($subtitle)
        $colors = @([Drawing.Color]::FromArgb(37,99,166),[Drawing.Color]::FromArgb(211,113,36))
        if ($Sweep) {
            $legend = New-Object System.Windows.Forms.DataVisualization.Charting.Legend('Modes')
            $legend.Docking = 'Bottom'; $chart.Legends.Add($legend)
            for ($index=0;$index -lt 2;$index++) {
                $mode = @('XY','West-First')[$index]
                $series = New-Object System.Windows.Forms.DataVisualization.Charting.Series($mode)
                $series.ChartType = 'Line'; $series.BorderWidth = 3
                $series.MarkerStyle = 'Circle'; $series.MarkerSize = 9; $series.Color = $colors[$index]
                foreach ($row in ($dynamic | Where-Object {$_.routing_mode -eq $mode})) {
                    $idx = $series.Points.AddXY([double]$row.injection_probability,[double]$row.$Property)
                    $series.Points[$idx].Label = ([double]$row.$Property).ToString('0.####',[Globalization.CultureInfo]::InvariantCulture)
                }
                $chart.Series.Add($series)
            }
        } else {
            $series = New-Object System.Windows.Forms.DataVisualization.Charting.Series('Measured value')
            $series.ChartType = 'Column'; $series.IsValueShownAsLabel = $true; $series.LabelFormat = '0.####'
            for ($index=0;$index -lt $fixed.Count;$index++) {
                $idx = $series.Points.AddXY([double]($index+1),[double]$fixed[$index].$Property)
                $series.Points[$idx].AxisLabel = $fixed[$index].routing_mode
                $series.Points[$idx].Color = $colors[$index]
            }
            $chart.Series.Add($series)
        }
        $chart.SaveImage((Join-Path $projectRoot "results\graphs\$Filename"),'Png')
        Write-Host "[PASS] Generated $Filename"
    } finally { $chart.Dispose() }
}
Save-Chart '01_fixed_manifest_average_latency.png' 'Average packet latency under a fixed manifest' 'HEAD injection to TAIL delivery (cycles)' 'average_latency_cycles' $false
Save-Chart '02_fixed_manifest_p95_latency.png' '95th percentile packet latency under a fixed manifest' 'P95 latency (cycles)' 'p95_latency_cycles' $false
Save-Chart '03_fixed_manifest_drain_cycles.png' 'Drain duration under a fixed manifest' 'Additional drain cycles after generation window' 'drain_cycles' $false
Save-Chart '04_fixed_manifest_backpressure.png' 'Manifest FIFO handoff backpressure' 'Failed FIFO handoff attempts' 'manifest_backpressure_events' $false
Save-Chart '05_dynamic_sweep_average_latency.png' 'Dynamic uniform traffic average packet latency' 'Average packet latency (cycles)' 'average_latency_cycles' $true
Save-Chart '06_dynamic_sweep_p95_latency.png' 'Dynamic uniform traffic 95th percentile latency' 'P95 packet latency (cycles)' 'p95_latency_cycles' $true
Save-Chart '07_dynamic_sweep_drain_cycles.png' 'Dynamic uniform traffic drain duration' 'Additional drain cycles after generation window' 'drain_cycles' $true
@'
Graphs and CSV files are regenerated from the actual passing run logs.
Fixed manifest: same offered schedule; delivery/injection can be delayed by network backpressure.
Latency: successful PE HEAD injection to successful destination PE TAIL delivery.
Drain: cycles after the generation window until the workload completes.
Manifest backpressure: failed generator-to-traffic-FIFO handoffs, not dropped packets.
Dynamic traffic: matching packet counts alone do not prove identical schedules.
The p=0.30 saved workload counts differ and the sweep is exploratory.
PNG styling differs from the original ZIP; plotted numerical values are checked against its CSV baselines.
No steady-state throughput, synthesis area, hardware timing or power claim is made.
'@ | Set-Content -LiteralPath 'results\graphs\README.txt' -Encoding UTF8
Write-Host '[PASS] Updated two CSV files and seven PNG graphs from actual logs.'
