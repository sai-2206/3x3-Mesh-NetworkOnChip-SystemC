$ErrorActionPreference='Stop'
$projectRoot=Split-Path -Parent $PSScriptRoot
Set-Location -LiteralPath $projectRoot
Add-Type -AssemblyName System.Windows.Forms
Add-Type -AssemblyName System.Windows.Forms.DataVisualization
Add-Type -AssemblyName System.Drawing
$rows=@(Import-Csv -LiteralPath 'results\analysis\single_runs.csv')
$jobs=@(Import-Csv -LiteralPath 'results\single_analysis_summary.csv')
if($rows.Count -ne 6 -or $jobs.Count -ne 6 -or @($jobs|Where-Object {$_.status -ne 'PASS'}).Count){throw 'Expected six passing single-setting traffic runs.'}
foreach($pattern in @('uniform','hotspot','transpose')){
    $pair=@($rows|Where-Object {$_.traffic_pattern -eq $pattern})
    if($pair.Count -ne 2 -or @($pair.routing_mode|Select-Object -Unique).Count -ne 2 -or
       $pair[0].manifest_hash -ne $pair[1].manifest_hash -or $pair[0].packets -ne $pair[1].packets -or
       $pair[0].flits -ne $pair[1].flits){throw "Unmatched routing pair: $pattern"}
}
foreach($property in @('injection_probability','seed','generation_cycles')){
    if(@($rows.$property|Select-Object -Unique).Count -ne 1){throw "Single-setting run has multiple $property values"}
}
$table=$rows|Select-Object @{n='Traffic';e={$_.traffic_pattern}},@{n='Routing';e={$_.routing_mode}},packets,
    @{n='Avg cycles';e={$_.average_latency_cycles}},@{n='P95';e={$_.p95_latency_cycles}},@{n='Drain';e={$_.drain_cycles}}
Write-Host "`nSIX COMBINATIONS: p=$($rows[0].injection_probability), seed=$($rows[0].seed), cycles=$($rows[0].generation_cycles)"
Write-Host (($table|Format-Table -AutoSize|Out-String -Width 160).TrimEnd())
$report=@(
    '# Six combinations at one repeatable setting','',
    "Packet-start probability: $($rows[0].injection_probability); seed: $($rows[0].seed); generation cycles: $($rows[0].generation_cycles). Four-flit packets, 10 ns clock, hotspot PE4.",'',
    '| Traffic | Routing | Packets | Average cycles | P95 cycles | Drain cycles | Manifest backpressure |',
    '|---|---|---:|---:|---:|---:|---:|'
)
foreach($row in $rows){$report+='| '+(($row.traffic_pattern,$row.routing_mode,$row.packets,$row.average_latency_cycles,$row.p95_latency_cycles,$row.drain_cycles,$row.manifest_backpressure_events)-join ' | ')+' |'}
$report+=@('',
    'Each routing pair replays an identical offered manifest. This one-seed, one-probability experiment is suitable for demonstration and a comparison at the stated setting. It does not establish performance across random seeds, loads, packet lengths or traffic applications.',
    'Latency measures successful PE HEAD injection to destination TAIL delivery and excludes earlier source-queue waiting. Inspect drain duration and backpressure too. The figures are finite-run results, not steady-state saturation throughput.',
    'The separate run_analysis.bat -Extended command retains the optional multi-seed, multi-load study. The old multi-seed report remains ANALYSIS.md; this report is SINGLE_ANALYSIS.md to keep the two result sets distinct.')
$report|Set-Content -LiteralPath 'results\analysis\SINGLE_ANALYSIS.md' -Encoding UTF8
foreach($item in @(@('average_latency_cycles','Average packet latency (cycles)','average_latency'),@('p95_latency_cycles','P95 packet latency (cycles)','p95_latency'),@('drain_cycles','Drain duration (cycles)','drain_cycles'))){
    $chart=New-Object System.Windows.Forms.DataVisualization.Charting.Chart
    try{
        $chart.Width=1100;$chart.Height=680;$chart.BackColor=[Drawing.Color]::White
        $chart.Font=New-Object Drawing.Font('Segoe UI',11)
        $area=New-Object System.Windows.Forms.DataVisualization.Charting.ChartArea('Plot')
        $area.AxisX.Interval=1;$area.AxisX.MajorGrid.Enabled=$false;$area.AxisX.Title='Traffic pattern'
        $area.AxisY.Minimum=0;$area.AxisY.Title=$item[1];$area.AxisY.MajorGrid.LineColor=[Drawing.Color]::FromArgb(225,230,235)
        $chart.ChartAreas.Add($area)
        $title=$chart.Titles.Add($item[1]);$title.Font=New-Object Drawing.Font('Segoe UI',17,[Drawing.FontStyle]::Bold)
        $null=$chart.Titles.Add("One setting: p=$($rows[0].injection_probability), seed=$($rows[0].seed); matched manifest within each pair")
        $legend=New-Object System.Windows.Forms.DataVisualization.Charting.Legend('Modes');$legend.Docking='Bottom';$chart.Legends.Add($legend)
        $index=0
        foreach($mode in @('XY','West-First')){
            $series=New-Object System.Windows.Forms.DataVisualization.Charting.Series($mode)
            $series.ChartType='Column';$series.IsValueShownAsLabel=$true;$series.LabelFormat='0.####'
            $series.Color=if($index -eq 0){[Drawing.Color]::FromArgb(37,99,166)}else{[Drawing.Color]::FromArgb(211,113,36)}
            $x=1
            foreach($pattern in @('uniform','hotspot','transpose')){
                $row=$rows|Where-Object {$_.routing_mode -eq $mode -and $_.traffic_pattern -eq $pattern}
                $point=$series.Points.AddXY([double]$x,[double]$row.($item[0]));$series.Points[$point].AxisLabel=$pattern;$x++
            }
            $chart.Series.Add($series);$index++
        }
        $filename="single_$($item[2]).png"
        $chart.SaveImage((Join-Path $projectRoot "results\graphs\$filename"),'Png')
        Write-Host "[PASS] Generated $filename"
    }finally{$chart.Dispose()}
}
'PASS: six single-setting simulations and three matched routing pairs; probability and seed common to all six runs.'|
    Set-Content -LiteralPath 'results\SINGLE_ANALYSIS_VERIFICATION.txt' -Encoding UTF8
