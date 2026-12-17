$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
$manifest = Get-Content -LiteralPath (Join-Path $projectRoot 'include_sha256.json') -Raw | ConvertFrom-Json
foreach ($entry in $manifest) {
    $path = Join-Path $projectRoot ('include\' + $entry.file)
    # .NET hashing works even when Windows PowerShell's Get-FileHash module is unavailable.
    $sha = [Security.Cryptography.SHA256]::Create()
    $stream = [IO.File]::OpenRead($path)
    try {
        $actual = ([BitConverter]::ToString($sha.ComputeHash($stream))).Replace('-','').ToLowerInvariant()
    } finally { $stream.Dispose(); $sha.Dispose() }
    if ($actual -ne $entry.sha256) { throw "Header differs from original ZIP: $($entry.file)" }
}
$headers = @(Get-ChildItem -LiteralPath (Join-Path $projectRoot 'include') -Filter '*.h' -File)
if ($headers.Count -ne @($manifest).Count) { throw 'Unexpected header inventory' }
Write-Host "[PASS] All $(@($manifest).Count) include headers match the original ZIP byte for byte."
