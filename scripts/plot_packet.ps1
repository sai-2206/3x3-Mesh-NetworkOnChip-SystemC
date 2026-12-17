param([ValidateSet('both','xy','west_first')][string]$Routing='both')
$ErrorActionPreference='Stop'
$projectRoot=Split-Path -Parent $PSScriptRoot
Add-Type -AssemblyName System.Windows.Forms.DataVisualization
Add-Type -AssemblyName System.Drawing
$modes=if($Routing -eq 'both'){@('xy','west_first')}else{@($Routing)}
$labels=@('PE6 injects','R6 EAST -> R7 WEST','R7 SOUTH -> R4 NORTH','R4 LOCAL -> PE4','PE4 receive FIFO')
$colors=@('#2563EB','#059669','#D97706','#9333EA')
foreach($mode in $modes){
    $rows=@(Import-Csv -LiteralPath (Join-Path $projectRoot "results\analysis\packet_r6_r4_$mode.csv"))
    if($rows.Count -ne 20){throw 'Expected 20 measured packet timing points.'}
    $chart=New-Object System.Windows.Forms.DataVisualization.Charting.Chart
    try{
        $chart.Width=1400;$chart.Height=800;$chart.BackColor=[Drawing.Color]::White
        $chart.Font=New-Object Drawing.Font('Segoe UI',12)
        $area=New-Object System.Windows.Forms.DataVisualization.Charting.ChartArea('Journey')
        $area.AxisX.Title='Simulation time (ns)';$area.AxisX.Minimum=20;$area.AxisX.Maximum=170;$area.AxisX.Interval=10
        $area.AxisY.Title='Measured channel event';$area.AxisY.Minimum=0.5;$area.AxisY.Maximum=5.5;$area.AxisY.Interval=1
        $area.AxisX.MajorGrid.LineColor=[Drawing.Color]::FromArgb(230,234,240)
        $area.AxisY.MajorGrid.LineColor=[Drawing.Color]::FromArgb(230,234,240)
        for($i=0;$i -lt 5;$i++){
            $null=$area.AxisY.CustomLabels.Add([double]($i+0.5),[double]($i+1.5),$labels[$i])
        }
        $chart.ChartAreas.Add($area)
        $display=if($mode -eq 'xy'){'XY'}else{'West-First'}
        $title=$chart.Titles.Add("R6 -> R4 packet journey | $display")
        $title.Font=New-Object Drawing.Font('Segoe UI',21,[Drawing.FontStyle]::Bold)
        $null=$chart.Titles.Add('Packet 66 | R6 -> R7 -> R4 -> PE4 | no background traffic | 10 ns clock')
        $legend=New-Object System.Windows.Forms.DataVisualization.Charting.Legend('Flits')
        $legend.Docking='Bottom';$chart.Legends.Add($legend)
        $inject=($rows|Where-Object { $_.sequence -eq '0' -and $_.stage -eq '1' }).time_ns
        $deliver=($rows|Where-Object { $_.sequence -eq '3' -and $_.stage -eq '5' }).time_ns
        $latency=([double]$deliver-[double]$inject)/10
        $footer=$chart.Titles.Add("HEAD injection $inject ns -> TAIL delivery $deliver ns = $latency cycles. Points are measured; lines only connect each flit's events.")
        $footer.Docking='Bottom';$footer.Font=New-Object Drawing.Font('Segoe UI',11)
        for($seq=0;$seq -lt 4;$seq++){
            $points=@($rows|Where-Object {[int]$_.sequence -eq $seq}|Sort-Object {[int]$_.stage})
            if($points.Count -ne 5 -or @($points.stage|Select-Object -Unique).Count -ne 5){throw 'Missing or duplicate packet stage.'}
            $series=New-Object System.Windows.Forms.DataVisualization.Charting.Series($points[0].flit)
            $series.ChartType='Line';$series.BorderWidth=3;$series.MarkerStyle='Circle';$series.MarkerSize=10
            $series.Color=[Drawing.ColorTranslator]::FromHtml($colors[$seq])
            foreach($point in $points){
                $index=$series.Points.AddXY([double]$point.time_ns,[double]$point.stage)
                $series.Points[$index].Label="$($point.time_ns) ns"
            }
            $chart.Series.Add($series)
        }
        $target=Join-Path $projectRoot "results\graphs\packet_r6_r4_$mode.png"
        $chart.SaveImage($target,'Png')
        Write-Host "[PASS] Packet timing graph: $target"
    }finally{$chart.Dispose()}
}
