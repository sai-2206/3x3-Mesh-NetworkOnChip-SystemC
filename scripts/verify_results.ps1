$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
$messages = @()
$rows = @(Import-Csv -LiteralPath (Join-Path $projectRoot 'results\verification_summary.csv'))
if ($rows.Count -eq 0 -or @($rows | Where-Object {$_.status -ne 'PASS' -or $_.exit_code -ne '0'}).Count -gt 0) {
    throw 'Suite summary contains failures or no cases.'
}
$messages += "PASS: $($rows.Count) top-level scenario jobs; zero failed jobs."
foreach ($filename in @('fixed_manifest_comparison.csv','dynamic_uniform_sweep.csv')) {
    $expected = @(Import-Csv -LiteralPath (Join-Path $projectRoot "reference\$filename"))
    $actual = @(Import-Csv -LiteralPath (Join-Path $projectRoot "results\graphs\$filename"))
    if ($actual.Count -ne $expected.Count) { throw "Row count changed: $filename" }
    foreach ($row in $expected) {
        $matches = @($actual | Where-Object { $_.routing_mode -eq $row.routing_mode -and
            ($filename -eq 'fixed_manifest_comparison.csv' -or [decimal]$_.injection_probability -eq [decimal]$row.injection_probability) })
        if ($matches.Count -ne 1) { throw "Missing or ambiguous result: $filename $($row.routing_mode)" }
        foreach ($property in $row.PSObject.Properties.Name) {
            if ($property -eq 'comparison_note') { continue }
            $a = $matches[0].$property; $b = $row.$property
            if ($property -eq 'routing_mode' -or $property -eq 'manifest_hash') {
                if ($a -ne $b) { throw "Baseline mismatch: $filename $property" }
            } elseif ([decimal]$a -ne [decimal]$b) {
                throw "Baseline mismatch: $filename $($row.routing_mode) $property expected $b actual $a"
            }
        }
    }
    $messages += "PASS: $filename matches every original numerical field and identity field."
}
foreach ($name in @('mesh_packet_transmission','mesh_credit_flow_control','packet_transmission','credit_flow_control','congestion_routing')) {
    $path = Join-Path $projectRoot "results\waveforms\$name.vcd"
    if (-not (Test-Path -LiteralPath $path) -or (Get-Item -LiteralPath $path).Length -eq 0) { throw "Missing waveform: $name" }
}
$waveforms = Get-Content -LiteralPath (Join-Path $projectRoot 'reference\waveform_sha256.json') -Raw | ConvertFrom-Json
foreach ($waveform in $waveforms) {
    $path = Join-Path $projectRoot ('results\waveforms\' + $waveform.file)
    $text = [IO.File]::ReadAllText($path).Replace("`r`n","`n")
    $normalized = [regex]::Replace($text,'(?s)\$date.*?\$end','').Trim()
    $sha = [Security.Cryptography.SHA256]::Create()
    try {
        $bytes = [Text.Encoding]::UTF8.GetBytes($normalized)
        $actualHash = ([BitConverter]::ToString($sha.ComputeHash($bytes))).Replace('-','').ToLowerInvariant()
    } finally { $sha.Dispose() }
    if ($actualHash -ne $waveform.sha256) { throw "Waveform changed from original: $($waveform.file)" }
}
$messages += 'PASS: all five generated VCD traces match the originals after excluding creation date and normalizing line endings.'
$graphs = @(Get-ChildItem -LiteralPath (Join-Path $projectRoot 'results\graphs') -Filter '0*.png' -File)
if ($graphs.Count -ne 7) { throw "Expected seven PNG comparison graphs, found $($graphs.Count)." }
$messages += 'PASS: seven PNG comparison graphs generated.'
$studyGraphs = @(Get-ChildItem -LiteralPath (Join-Path $projectRoot 'results\graphs') -Filter 'study_*.png' -File)
if ($studyGraphs.Count -ne 9) { throw 'Expected nine multi-seed traffic study graphs.' }
$messages += 'PASS: nine extended-study graphs generated; sixteen legacy/extended PNGs, with single-setting graphs separate.'
& "$PSScriptRoot\verify_headers.ps1"
$messages += 'PASS: all 21 headers match the original ZIP SHA256 manifest.'
$messages += 'The top-level suite includes a legacy manifest comparison and a separate six-combination study.'
$messages | Set-Content -LiteralPath (Join-Path $projectRoot 'results\BASELINE_VERIFICATION.txt') -Encoding UTF8
$messages | ForEach-Object { Write-Host $_ }
