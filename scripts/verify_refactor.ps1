$ErrorActionPreference='Stop'
$projectRoot=Split-Path -Parent $PSScriptRoot
$baselines=Get-Content -LiteralPath (Join-Path $projectRoot 'reference\legacy_scenario_metrics.json') -Raw | ConvertFrom-Json
$cases=@(Import-Csv -LiteralPath (Join-Path $projectRoot 'results\verification_summary.csv'))
$fields=0
foreach($baseline in $baselines){
    $row=@($cases | Where-Object {$_.case -eq $baseline.case})
    if($row.Count -ne 1 -or $row[0].status -ne 'PASS'){throw "Missing or failed legacy job: $($baseline.case)"}
    $text=[IO.File]::ReadAllText((Join-Path $projectRoot $row[0].log))
    foreach($metric in $baseline.metrics){
        $match=[regex]::Match($text,$metric.pattern,[Text.RegularExpressions.RegexOptions]::Multiline)
        if(-not $match.Success -or [decimal]$match.Groups[1].Value -ne [decimal]$metric.value){
            throw "Refactor changed $($baseline.case): $($metric.name)"
        }
        $fields++
    }
}
$message="PASS: all $(@($baselines).Count) legacy scenario jobs retained; $fields numerical regression fields match before refactoring."
$message | Set-Content -LiteralPath (Join-Path $projectRoot 'results\REFACTOR_VERIFICATION.txt') -Encoding UTF8
Write-Host $message
