param([ValidateSet('both','xy','west_first')][string]$Routing='both')
$ErrorActionPreference='Stop'
$root=Split-Path -Parent $PSScriptRoot
function Read-PacketTraces($path){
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
$modes=if($Routing -eq 'both'){@('xy','west_first')}else{@($Routing)}
foreach($mode in $modes){
    $data=Read-PacketTraces (Join-Path $root "results\waveforms\packet_r6_r4_$($mode)_mechanisms.vcd")
    for($hop=0;$hop -lt 3;$hop++){
        $router=@(6,7,4)[$hop];$scope="r$router";$inputPort=@('LOCAL','WEST','NORTH')[$hop];$outputPort=@('EAST','SOUTH','LOCAL')[$hop]
        $accept=@($data["$scope.observed_input_FIFO_to_staging"]|Where-Object {$_.Value -eq 1})
        $core=@($data["$scope.inferred_crossbar_transfer"]|Where-Object {$_.Value -eq 1})
        $send=@($data["$scope.observed_$($outputPort)_channel_write"]|Where-Object {$_.Value -eq 1})
        if($accept.Count -ne 4 -or $core.Count -ne 4 -or $send.Count -ne 4){throw "Incomplete source events: $mode R$router"}
        $signals=New-Object 'System.Collections.Generic.List[object]'
        function Add-Signal($name,$kind,$width,$initial){
            $values=New-Object 'object[]' 201
            for($t=0;$t -le 200;$t++){$values[$t]=$initial}
            $signals.Add([pscustomobject]@{Name=$name;Kind=$kind;Width=$width;Values=$values})
            return ($signals.Count-1)
        }
        function Hold-Value($id,$time,$value){for($t=[int]$time;$t -le 200;$t++){$signals[$id].Values[$t]=$value}}
        $clock=Add-Signal 'clk' 'wire' 1 0
        $route=Add-Signal 'direction' 'string' 1 '-'
        for($t=0;$t -le 200;$t++){$signals[$clock].Values[$t]=[int]($t%10 -lt 5)}
        Hold-Value $route $core[0].Time $outputPort
        foreach($seq in 0..3){
            $label=@('HEAD_0_stage','BODY_1_stage','BODY_2_stage','TAIL_3_stage')[$seq]
            $id=Add-Signal $label 'string' 1 '-'
            Hold-Value $id $accept[$seq].Time 'FIFO'
            Hold-Value $id $core[$seq].Time 'CORE*'
            Hold-Value $id $send[$seq].Time 'SENT'
            Hold-Value $id ($send[$seq].Time+10) '-'
        }
        $mapping=@(
            @('HEAD_routing_i','inferred_HEAD_routing',1),
            @('request_output_i','inferred_output_request',1),
            @('arbiter_grant_i','inferred_arbiter_grant',1),
            @('crossbar_transfer_i','inferred_crossbar_transfer',1),
            @('output_reserved_i','inferred_output_reserved',1),
            @('FIFO_used_s',"sampled_$($inputPort)_FIFO_occupancy",3),
            @('credits_free_s',"sampled_$($outputPort)_credits",3),
            @('credit_back_s','sampled_returned_credit_available',1)
        )
        foreach($entry in $mapping){
            $id=Add-Signal $entry[0] 'wire' $entry[2] $null
            foreach($change in $data["$scope.$($entry[1])"]){Hold-Value $id $change.Time $change.Value}
        }
        $base=Join-Path $root "results\waveforms\packet_clear_$($mode)_r$router"
        $lines=New-Object 'System.Collections.Generic.List[string]'
        $lines.Add('$timescale 1 ns $end');$lines.Add('$comment Educational stages: CORE* and _i are inferred; _s are sampled. FIFO and SENT boundaries are observed channel events. Event pulses are 1 ns markers. $end')
        $lines.Add("`$scope module R$router `$end")
        for($i=0;$i -lt $signals.Count;$i++){
            $s=$signals[$i];$lines.Add("`$var $($s.Kind) $($s.Width) q$i $($s.Name) `$end")
        }
        $lines.Add('$upscope $end');$lines.Add('$enddefinitions $end')
        for($t=0;$t -le 200;$t++){
            $lines.Add("#$t")
            for($i=0;$i -lt $signals.Count;$i++){
                $s=$signals[$i];$value=$s.Values[$t]
                if($t -gt 0 -and $value -eq $s.Values[$t-1]){continue}
                if($s.Kind -eq 'string'){$lines.Add("s$value q$i")}
                elseif($s.Width -eq 1){$bit=if($null -eq $value){'x'}else{[string]$value};$lines.Add("$($bit)q$i")}
                else{$bits=if($null -eq $value){'x'*$s.Width}else{[Convert]::ToString([int]$value,2).PadLeft($s.Width,'0')};$lines.Add("b$bits q$i")}
            }
        }
        [IO.File]::WriteAllLines("$base.vcd",$lines)
        $layout=New-Object 'System.Collections.Generic.List[string]'
        $layout.Add('[size] 1500 800');$layout.Add('[timestart] 0');$layout.Add('[sst_width] 120');$layout.Add('[signals_width] 245')
        for($i=0;$i -lt $signals.Count;$i++){
            $s=$signals[$i]
            $layout.Add($(if($s.Width -eq 1 -and $s.Kind -ne 'string'){'@28'}else{'@22'}))
            $suffix=if($s.Width -gt 1){"[$($s.Width-1):0]"}else{''}
            $layout.Add("R$router.$($s.Name)$suffix")
        }
        [IO.File]::WriteAllLines("$base.gtkw",$layout)
        Write-Host "[PASS] Clear 14-row teaching waveform: $base.vcd"
    }
}
