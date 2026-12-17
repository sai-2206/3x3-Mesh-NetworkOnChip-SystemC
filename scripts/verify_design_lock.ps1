$ErrorActionPreference='Stop'
$root=Split-Path -Parent $PSScriptRoot
$manifest=Join-Path $root 'DESIGN_LOCK_SHA256.json'
if(-not (Test-Path -LiteralPath $manifest)){throw 'Design-lock manifest is missing.'}
$entries=Get-Content -LiteralPath $manifest -Raw|ConvertFrom-Json
foreach($entry in $entries){
    $path=Join-Path $root $entry.path
    if(-not (Test-Path -LiteralPath $path)){throw "Frozen file is missing: $($entry.path)"}
    $sha=[Security.Cryptography.SHA256]::Create()
    $stream=[IO.File]::OpenRead($path)
    try{$actual=([BitConverter]::ToString($sha.ComputeHash($stream))).Replace('-','').ToLowerInvariant()}
    finally{$stream.Dispose();$sha.Dispose()}
    if($actual -ne $entry.sha256){throw "Frozen file changed: $($entry.path)"}
}
# Also catch added source/workflow files, not just edits and removals.
$current=@()
foreach($folder in @('include','src','scripts','reference','.vscode')){
    $current+=@(Get-ChildItem -LiteralPath (Join-Path $root $folder) -File -Recurse|Where-Object {$_.FullName -notmatch '[\\/]__pycache__[\\/]'})
}
$current+=@(Get-ChildItem -LiteralPath $root -File|Where-Object {$_.Extension -in @('.ps1','.bat','.md') -or $_.Name -eq 'include_sha256.json'})
if($current.Count -ne $entries.Count){throw 'The frozen source/workflow file set changed.'}
Write-Host "[PASS] Design v1.0: all $($entries.Count) frozen source, workflow, reference and documentation files match."
Write-Host 'Runtime bin/results files may be regenerated; they are not part of this source manifest.'
