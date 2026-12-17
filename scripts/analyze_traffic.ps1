$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
Set-Location -LiteralPath $projectRoot
Add-Type -AssemblyName System.Windows.Forms
Add-Type -AssemblyName System.Windows.Forms.DataVisualization
Add-Type -AssemblyName System.Drawing
$runs = @(Import-Csv -LiteralPath 'results\analysis\traffic_study_runs.csv')
$jobs = @(Import-Csv -LiteralPath 'results\study_summary.csv')
if ($runs.Count -ne 150 -or $jobs.Count -ne 150 -or @($jobs | Where-Object {$_.status -ne 'PASS'}).Count) {
    throw 'Expected 150 passing study simulations and 150 result rows.'
}
$patterns = @('uniform','hotspot','transpose')
$probabilities = @(0.02,0.05,0.10,0.20,0.30)
$seeds = @(101,202,303,404,505)
$metrics = @('average_latency_cycles','p95_latency_cycles','drain_cycles','manifest_backpressure_events')
function Stats($Values) {
    $values = @($Values | ForEach-Object {[double]$_})
    $mean = ($values | Measure-Object -Average).Average
    $squared = 0.0
    foreach ($value in $values) { $squared += ($value-$mean)*($value-$mean) }
    return [pscustomobject]@{Mean=$mean;SD=[math]::Sqrt($squared/($values.Count-1));Min=($values|Measure-Object -Minimum).Minimum;Max=($values|Measure-Object -Maximum).Maximum}
}
$summary = @(); $paired = @()
foreach ($pattern in $patterns) {
    foreach ($p in $probabilities) {
        $pairRows = @($runs | Where-Object {$_.traffic_pattern -eq $pattern -and [double]$_.injection_probability -eq $p})
        foreach ($seed in $seeds) {
            $pair = @($pairRows | Where-Object {[int]$_.seed -eq $seed})
            if ($pair.Count -ne 2 -or @($pair.routing_mode | Select-Object -Unique).Count -ne 2 -or
                $pair[0].manifest_hash -ne $pair[1].manifest_hash -or $pair[0].packets -ne $pair[1].packets -or
                $pair[0].flits -ne $pair[1].flits -or $pair[0].generation_cycles -ne '2000' -or $pair[1].generation_cycles -ne '2000') {
                throw "Unmatched or incomplete study pair: $pattern p=$p seed=$seed"
            }
        }
        foreach ($mode in @('XY','West-First')) {
            $group = @($pairRows | Where-Object {$_.routing_mode -eq $mode})
            if ($group.Count -ne 5) { throw 'Incorrect number of seeds in study group' }
            $record = [ordered]@{traffic_pattern=$pattern;injection_probability=$p;routing_mode=$mode;seed_count=5;generation_cycles=2000}
            foreach ($metric in $metrics) {
                $s = Stats @($group | ForEach-Object {$_.$metric})
                $record[$metric+'_mean']=$s.Mean
                $record[$metric+'_sample_sd']=$s.SD
                $record[$metric+'_min']=$s.Min
                $record[$metric+'_max']=$s.Max
            }
            $summary += [pscustomobject]$record
        }
        $deltas = @(); $xyWins=0; $wfWins=0; $ties=0
        foreach ($seed in $seeds) {
            $xy = $pairRows | Where-Object {[int]$_.seed -eq $seed -and $_.routing_mode -eq 'XY'}
            $wf = $pairRows | Where-Object {[int]$_.seed -eq $seed -and $_.routing_mode -eq 'West-First'}
            $delta=[double]$wf.average_latency_cycles-[double]$xy.average_latency_cycles
            $deltas += $delta
            if ($delta -gt 0) {$xyWins++} elseif ($delta -lt 0) {$wfWins++} else {$ties++}
        }
        $xs = $summary | Where-Object {$_.traffic_pattern -eq $pattern -and $_.injection_probability -eq $p -and $_.routing_mode -eq 'XY'}
        $ws = $summary | Where-Object {$_.traffic_pattern -eq $pattern -and $_.injection_probability -eq $p -and $_.routing_mode -eq 'West-First'}
        $deltaStats = Stats $deltas
        $paired += [pscustomobject][ordered]@{
            traffic_pattern=$pattern;injection_probability=$p;seed_count=5
            xy_mean_latency_cycles=$xs.average_latency_cycles_mean
            west_first_mean_latency_cycles=$ws.average_latency_cycles_mean
            mean_delta_west_first_minus_xy_cycles=$deltaStats.Mean
            paired_delta_sample_sd=$deltaStats.SD
            xy_lower_latency_seed_count=$xyWins;west_first_lower_latency_seed_count=$wfWins;equal_latency_seed_count=$ties
        }
    }
}
$summary | Export-Csv -LiteralPath 'results\analysis\traffic_study_summary.csv' -NoTypeInformation -Encoding UTF8
$paired | Export-Csv -LiteralPath 'results\analysis\paired_routing_comparison.csv' -NoTypeInformation -Encoding UTF8

function Save-StudyChart([string]$Pattern,[string]$Metric,[string]$Label,[string]$FileName) {
    $chart = New-Object System.Windows.Forms.DataVisualization.Charting.Chart
    try {
        $chart.Width=1100; $chart.Height=680; $chart.BackColor=[Drawing.Color]::White
        $chart.Font=New-Object Drawing.Font('Segoe UI',11)
        $area=New-Object System.Windows.Forms.DataVisualization.Charting.ChartArea('Plot')
        $area.AxisX.Title='Packet-start probability at an idle opportunity'
        $area.AxisX.Minimum=0; $area.AxisX.Maximum=0.32; $area.AxisX.Interval=0.05; $area.AxisX.LabelStyle.Format='0.00'
        $area.AxisY.Title=$Label; $area.AxisY.Minimum=0
        $area.AxisX.MajorGrid.Enabled=$false; $area.AxisY.MajorGrid.LineColor=[Drawing.Color]::FromArgb(225,230,235)
        $chart.ChartAreas.Add($area)
        $title=$chart.Titles.Add("$Pattern traffic: $Label")
        $title.Font=New-Object Drawing.Font('Segoe UI',17,[Drawing.FontStyle]::Bold)
        $null=$chart.Titles.Add('Mean of 5 seeds; paired manifests; 2000 generation cycles; finite workload')
        $legend=New-Object System.Windows.Forms.DataVisualization.Charting.Legend('Modes'); $legend.Docking='Bottom'; $chart.Legends.Add($legend)
        $colors=@([Drawing.Color]::FromArgb(37,99,166),[Drawing.Color]::FromArgb(211,113,36))
        $index=0
        foreach ($mode in @('XY','West-First')) {
            $series=New-Object System.Windows.Forms.DataVisualization.Charting.Series($mode)
            $series.ChartType='Line'; $series.BorderWidth=3; $series.Color=$colors[$index]
            $series.MarkerStyle=if($index -eq 0){'Circle'}else{'Square'}; $series.MarkerSize=8
            $series.SmartLabelStyle.Enabled=$true
            foreach ($row in ($summary | Where-Object {$_.traffic_pattern -eq $Pattern -and $_.routing_mode -eq $mode})) {
                $value=[double]$row.($Metric+'_mean')
                $point=$series.Points.AddXY([double]$row.injection_probability,$value)
                $series.Points[$point].Label=$value.ToString('0.00',[Globalization.CultureInfo]::InvariantCulture)
            }
            $chart.Series.Add($series); $index++
        }
        $chart.SaveImage((Join-Path $projectRoot "results\graphs\$FileName"),'Png')
        Write-Host "[PASS] Generated $FileName"
    } finally {$chart.Dispose()}
}
foreach ($pattern in $patterns) {
    Save-StudyChart $pattern 'average_latency_cycles' 'Mean packet latency (cycles)' "study_${pattern}_average_latency.png"
    Save-StudyChart $pattern 'p95_latency_cycles' 'Mean of per-run P95 latencies (cycles)' "study_${pattern}_p95_latency.png"
    Save-StudyChart $pattern 'drain_cycles' 'Mean drain duration (cycles)' "study_${pattern}_drain_cycles.png"
}

$report = [Collections.Generic.List[string]]::new()
$report.Add('# Six traffic combinations across loads and seeds')
$report.Add('')
$report.Add('This study ran XY and West-First with uniform, hotspot and transpose traffic. It used probabilities 0.02, 0.05, 0.10, 0.20 and 0.30; seeds 101, 202, 303, 404 and 505; 2000 generation cycles; four-flit packets; 10 ns clock; and hotspot PE4. There are 150 simulation runs and 75 matched routing pairs. Each pair has an identical offered manifest hash, packet count and flit count.')
$report.Add('')
$report.Add('These settings are an explicit exploratory design, not an established optimum. Five seeds expose some run-to-run variation but do not prove all-seed behavior or statistical significance. Longer simulation is not by itself a convergence proof. Original 500-cycle regression results are retained separately.')
$report.Add('')
$report.Add('| Traffic | Probability | XY mean cycles | West-First mean cycles | WF minus XY | XY lower in seeds | WF lower in seeds |')
$report.Add('|---|---:|---:|---:|---:|---:|---:|')
foreach($row in $paired) {
    $report.Add(('| {0} | {1:F2} | {2:F4} | {3:F4} | {4:F4} | {5}/5 | {6}/5 |' -f $row.traffic_pattern,$row.injection_probability,$row.xy_mean_latency_cycles,$row.west_first_mean_latency_cycles,$row.mean_delta_west_first_minus_xy_cycles,$row.xy_lower_latency_seed_count,$row.west_first_lower_latency_seed_count))
}
$report.Add('')
$report.Add('Mean latency is the arithmetic mean of the five per-seed packet-average latencies, giving each seed equal weight. P95 graphs average the five per-run P95 values; they are not a pooled percentile. The summary CSV contains sample standard deviations, minima and maxima across seeds. Paired differences are West-First minus XY: negative means West-First had lower mean latency. No confidence or significance claim is inferred from these five seeds.')
$report.Add('')
$report.Add('Probability is a packet-start chance only at an idle source opportunity, not a direct flits/node/cycle rate. Seed chooses a reproducible pseudorandom sequence; it is not a routing-quality control. Do not choose seeds to make an algorithm look better. Light traffic is useful for basic latency; heavier traffic reveals queueing and backpressure. A best setting depends on the question being measured.')
$report.Add('')
$report.Add('Latency starts at successful PE HEAD injection, so waiting in the offered traffic queue before HEAD injection is excluded. At heavy offered loads, latency alone can hide growing source backlog; inspect drain duration and manifest backpressure too. These are finite-workload results with drain, not steady-state saturation throughput measurements. Transpose includes local packets from the three diagonal endpoints, and hotspot includes local traffic from PE4; local packet counts and mean minimal hops are exported per run. Cross-pattern latency differences therefore do not isolate routing quality.')
$report.Add('')
$report.Add('Source context: the model implements the constrained turn-routing idea described by [Glass and Ni](https://www.csl.cornell.edu/courses/ece5750/glass.isca92.pdf), whose evaluation also distinguishes performance by traffic pattern. The conclusions here come from this project''s generated CSV data, not from transferring numerical results from that paper.')
$report | Set-Content -LiteralPath 'results\analysis\ANALYSIS.md' -Encoding UTF8
@(
    'PASS: 150 study simulations completed successfully.',
    'PASS: all 75 XY/West-First pairs match manifest hash, packet count, flit count and generation duration.',
    'PASS: all six routing/traffic combinations cover five probabilities and five seeds.',
    'PASS: 30 aggregate groups and 15 paired routing comparisons computed from actual runs.',
    'PASS: nine additional study PNG graphs generated.',
    'Mean and sample standard deviation are across per-seed results; no significance or universal-optimum claim.'
) | Set-Content -LiteralPath 'results\ANALYSIS_VERIFICATION.txt' -Encoding UTF8
Write-Host "`nSIX COMBINATIONS AT p=0.10 (MEAN OF FIVE SEEDS)"
$table = $summary | Where-Object {$_.injection_probability -eq 0.10} | Select-Object @{n='Traffic';e={$_.traffic_pattern}},@{n='Routing';e={$_.routing_mode}},@{n='Avg cycles';e={[math]::Round($_.average_latency_cycles_mean,4)}},@{n='Mean P95';e={[math]::Round($_.p95_latency_cycles_mean,2)}},@{n='Mean drain';e={[math]::Round($_.drain_cycles_mean,2)}}
Write-Host (($table | Format-Table -AutoSize | Out-String -Width 160).TrimEnd())
Write-Host '[PASS] 150 study runs, 75 matched pairs, 30 aggregate groups; report: results/analysis/ANALYSIS.md'
