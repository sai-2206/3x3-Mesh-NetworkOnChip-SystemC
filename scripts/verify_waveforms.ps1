$ErrorActionPreference='Stop'
$projectRoot=Split-Path -Parent $PSScriptRoot
$expected=Get-Content -LiteralPath (Join-Path $projectRoot 'reference\waveform_sha256.json') -Raw|ConvertFrom-Json
foreach($item in $expected){
    $file=Join-Path $projectRoot ('results\waveforms\'+$item.file)
    $text=[IO.File]::ReadAllText($file).Replace("`r`n","`n")
    $normalized=[regex]::Replace($text,'(?s)\$date.*?\$end','').Trim()
    $sha=[Security.Cryptography.SHA256]::Create()
    try{$hash=([BitConverter]::ToString($sha.ComputeHash([Text.Encoding]::UTF8.GetBytes($normalized)))).Replace('-','').ToLowerInvariant()}
    finally{$sha.Dispose()}
    if($hash -ne $item.sha256){throw "Original waveform mismatch: $($item.file)"}
}
Write-Host '[PASS] All five original VCD traces match (creation date excluded).'
