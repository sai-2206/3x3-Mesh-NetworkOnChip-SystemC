param([ValidateSet('both','xy','west_first')][string]$Routing='both')
$ErrorActionPreference='Stop'
$root=Split-Path -Parent $PSScriptRoot
Add-Type -AssemblyName System.Drawing
function Read-Traces($path){
    $ids=@{};$traces=@{};$scope='';$time=0
    foreach($line in [IO.File]::ReadLines($path)){
        if($line -match '^\$scope module (\S+) '){$scope=$Matches[1]}
        elseif($line -match '^\$upscope'){$scope=''}
        elseif($line -match '^\$var wire \d+ (\S+) (\S+) '){
            $key="$scope.$($Matches[2])";$ids[$Matches[1]]=$key
            $traces[$key]=New-Object 'System.Collections.Generic.List[object]'
        }elseif($line -match '^#(\d+)'){$time=[int]$Matches[1]}
        elseif($line -match '^b([01]+) (\S+)$'){
            $traces[$ids[$Matches[2]]].Add([pscustomobject]@{Time=$time;Value=[Convert]::ToInt32($Matches[1],2)})
        }elseif($line -match '^([01])(s\d+)$'){
            $traces[$ids[$Matches[2]]].Add([pscustomobject]@{Time=$time;Value=[int]::Parse($Matches[1])})
        }
    }
    return $traces
}
function Text($text,$x,$y,$size=17,$color='#183047',$bold=$false){
    $style=if($bold){[Drawing.FontStyle]::Bold}else{[Drawing.FontStyle]::Regular}
    $font=New-Object Drawing.Font('Segoe UI',$size,$style,[Drawing.GraphicsUnit]::Pixel)
    $brush=New-Object Drawing.SolidBrush([Drawing.ColorTranslator]::FromHtml($color))
    try{$g.DrawString([string]$text,$font,$brush,[single]$x,[single]$y)}finally{$font.Dispose();$brush.Dispose()}
}
function Box($x,$y,$w,$h,$fill,$border='#DFE6EF'){
    $brush=New-Object Drawing.SolidBrush([Drawing.ColorTranslator]::FromHtml($fill))
    $pen=New-Object Drawing.Pen([Drawing.ColorTranslator]::FromHtml($border),1)
    try{$g.FillRectangle($brush,[single]$x,[single]$y,[single]$w,[single]$h);$g.DrawRectangle($pen,[single]$x,[single]$y,[single]$w,[single]$h)}finally{$brush.Dispose();$pen.Dispose()}
}
$modes=if($Routing -eq 'both'){@('xy','west_first')}else{@($Routing)}
$routers=@(6,7,4);$inputs=@('LOCAL','WEST','NORTH');$outputs=@('EAST','SOUTH','LOCAL')
$colors=@('#2563EB','#078666','#B76608','#873BB7')
foreach($mode in $modes){
    $data=Read-Traces (Join-Path $root "results\waveforms\packet_r6_r4_$($mode)_mechanisms.vcd")
    $csv=@(Import-Csv (Join-Path $root "results\analysis\packet_r6_r4_$mode.csv"))
    $modeName=if($mode -eq 'xy'){'XY'}else{'West-First'}
    for($hop=0;$hop -lt 3;$hop++){
        $router=$routers[$hop];$prefix="r$router";$inputPort=$inputs[$hop];$outputPort=$outputs[$hop]
        $accept=@($data["$prefix.observed_input_FIFO_to_staging"]|Where-Object {$_.Value -eq 1})
        $core=@($data["$prefix.inferred_crossbar_transfer"]|Where-Object {$_.Value -eq 1})
        $credits=$data["$prefix.sampled_$($outputPort)_credits"].ToArray()
        if($accept.Count -ne 4 -or $core.Count -ne 4 -or $credits.Count -ne 9){throw "Incomplete data for $mode R$router"}
        $bitmap=New-Object Drawing.Bitmap(1680,1250)
        $g=[Drawing.Graphics]::FromImage($bitmap)
        try{
            $g.Clear([Drawing.Color]::White);$g.SmoothingMode='AntiAlias';$g.TextRenderingHint='AntiAliasGridFit'
            Text "PACKET 66  /  $modeName  /  ROUTER R$router" 60 30 32 '#183047' $true
            Text "INPUT: $inputPort     ->     OUTPUT: $outputPort" 60 78 24 '#2563EB' $true
            $reason=if($hop -eq 0){if($mode -eq 'xy'){'XY changes X first: EAST is the only legal choice.'}else{'EAST and SOUTH are legal, both have 4 credits; EAST wins the tie.'}}elseif($hop -eq 1){'X already matches the destination. SOUTH reaches destination Y.'}else{'Destination router reached. LOCAL sends the packet to PE4.'}
            Text $reason 60 118 20
            Box 60 162 1560 56 '#EFF5FC'
            Text 'Read each flit row LEFT -> RIGHT. Times are simulation ns; actions inside one core tick are not extra cycles.' 78 176 19
            Text 'FLIT' 60 240 18 '#53657A' $true
            Text '1. INPUT BUFFERING' 195 240 18 '#53657A' $true
            Text '2. ROUTER CORE: REQUEST -> GRANT -> TRANSFER' 565 240 18 '#53657A' $true
            Text '3. OUTPUT CHANNEL' 1320 240 18 '#53657A' $true
            for($seq=0;$seq -lt 4;$seq++){
                $y=280+$seq*125;$name=if($seq -eq 0){'HEAD[0]'}elseif($seq -eq 3){'TAIL[3]'}else{"BODY[$seq]"}
                $a=$accept[$seq].Time;$c=$core[$seq].Time
                $fifoSamples=@($data["$prefix.sampled_$($inputPort)_FIFO_occupancy"]|Where-Object {$_.Time -le $a+5})
                $occupancy=$fifoSamples[-1].Value
                $after=@($credits|Where-Object {$_.Time -eq $c+5})
                if($after.Count -ne 1 -or $after[0].Value -ne 3-$seq){throw 'Invalid sampled credit transition.'}
                $send=@($csv|Where-Object {[int]$_.sequence -eq $seq -and [int]$_.stage -eq $hop+2})
                if($send.Count -ne 1 -or [int]$send[0].time_ns -ne $c+10){throw 'Invalid output event timing.'}
                $sent=$send[0].time_ns
                Text $name 60 ($y+35) 23 $colors[$seq] $true
                Box 195 $y 300 105 '#F4F8FD'
                Text "$a ns | $inputPort input" 212 ($y+10) 21 '#183047' $true
                Text 'Transport -> staging -> FIFO*' 212 ($y+43) 18
                Text "FIFO: $occupancy/4 sampled at $($a+5) ns" 212 ($y+71) 17
                Text '->' 512 ($y+37) 27 '#718096' $true
                Box 565 $y 690 105 '#F4F8FD'
                Text "$c ns | $inputPort -> $outputPort *" 582 ($y+9) 21 '#183047' $true
                Text "Credit: $(4-$seq) -> $(3-$seq)*" 1040 ($y+11) 18 '#2563EB' $true
                $route=if($seq -eq 0){"Route $outputPort; check free output + credit"}else{"Follow $outputPort reservation; check credit"}
                Text "$route -> request" 582 ($y+40) 18
                Text 'Arbiter grants input -> crossbar transfers -> pop FIFO' 582 ($y+66) 18
                Text '->' 1270 ($y+37) 27 '#718096' $true
                Box 1320 $y 300 105 '#F4F8FD'
                Text "$sent ns | SEND" 1337 ($y+10) 21 $colors[$seq] $true
                $destination=if($hop -eq 0){'R6 EAST -> R7 WEST'}elseif($hop -eq 1){'R7 SOUTH -> R4 NORTH'}else{'R4 LOCAL -> PE4'}
                Text $destination 1337 ($y+46) 18
                Text 'Measured channel write' 1337 ($y+73) 17 '#53657A'
            }
            Box 60 795 1560 76 '#EDF7F1'
            Text 'OUTPUT RESERVATION*' 78 806 18 '#216346' $true
            Text "HEAD locks $outputPort at $($core[0].Time) ns; BODY flits keep it; TAIL releases it at $($core[3].Time) ns." 78 835 21 '#216346'
            Text "$outputPort CREDIT HISTORY (observed samples)" 60 894 21 '#183047' $true
            Text 'Sending spends credit; downstream slot removal returns permission through registered stages.' 60 925 18 '#53657A'
            $start=35;$end=195;$left=210;$width=1350;$top=972;$height=115
            $pen=New-Object Drawing.Pen([Drawing.ColorTranslator]::FromHtml('#2563EB'),3)
            $grid=New-Object Drawing.Pen([Drawing.ColorTranslator]::FromHtml('#DDE5EF'),1)
            try{
                foreach($v in @(0,2,4)){
                    $yy=$top+(4-$v)*$height/4
                    $g.DrawLine($grid,[single]$left,[single]$yy,[single]($left+$width),[single]$yy)
                    Text "$v/4" 145 ($yy-12) 18 '#53657A'
                }
                for($j=0;$j -lt $credits.Count;$j++){
                    $point=$credits[$j];$x=$left+($point.Time-$start)*$width/($end-$start);$yy=$top+(4-$point.Value)*$height/4
                    if($j -gt 0){
                        $prev=$credits[$j-1];$px=$left+($prev.Time-$start)*$width/($end-$start);$py=$top+(4-$prev.Value)*$height/4
                        $g.DrawLine($pen,[single]$px,[single]$py,[single]$x,[single]$py);$g.DrawLine($pen,[single]$x,[single]$py,[single]$x,[single]$yy)
                    }
                    Text "$($point.Value)" ($x-7) ($yy-28) 18 '#2563EB' $true
                    Text "$($point.Time)" ($x-17) 1104 16 '#53657A'
                }
            }finally{$pen.Dispose();$grid.Dispose()}
            Text 'Sample time (ns)' 60 1104 17 '#53657A'
            Text '* Core actions are code-based reconstructions, checked against observed transfers and credits; not separate internal probes.' 60 1156 18 '#53657A'
            Text 'Credit observations are 5 ns after core edges. Each core transfer also queues one upstream input-slot credit return.*' 60 1184 18 '#53657A'
            $file=Join-Path $root "results\graphs\packet_explained_$($mode)_r$router.png"
            $bitmap.Save($file,[Drawing.Imaging.ImageFormat]::Png)
            Write-Host "[PASS] Router explanation: $file"
        }finally{$g.Dispose();$bitmap.Dispose()}
    }
}
$html=@'
<!doctype html><html><head><meta charset="utf-8"><title>R6 to R4: router explanations</title>
<style>body{margin:0;background:#edf2f7;font:18px system-ui;color:#183047}header{position:sticky;top:0;background:white;padding:15px 25px;border-bottom:1px solid #cbd5e1}select{font:inherit;padding:8px;margin:0 15px 0 5px}img{display:block;width:min(100%,1680px);margin:20px auto;background:white}p{margin:8px 0;font-size:15px}</style></head>
<body><header><b>R6 -> R4 | one router at a time</b>
<select id="mode"><option value="xy">XY</option><option value="west_first">West-First</option></select>
<select id="router"><option value="r6">R6: LOCAL -> EAST</option><option value="r7">R7: WEST -> SOUTH</option><option value="r4">R4: NORTH -> LOCAL</option></select>
<p>Read each flit row left to right. Both modes take the same path here because there is no background congestion. Generate both modes before switching.</p></header>
<img id="diagram" alt="Router mechanism explanation">
<script>function update(){document.getElementById('diagram').src='packet_explained_'+document.getElementById('mode').value+'_'+document.getElementById('router').value+'.png'}document.querySelectorAll('select').forEach(s=>s.onchange=update);update();</script></body></html>
'@
[IO.File]::WriteAllText((Join-Path $root 'results\graphs\packet_explained.html'),$html)

