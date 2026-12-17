function Invoke-NoCExecutable {
    param([string]$Executable,[string]$Arguments,[string]$WorkingDirectory)
    $start = New-Object Diagnostics.ProcessStartInfo
    $start.FileName = $Executable
    $start.Arguments = $Arguments
    $start.WorkingDirectory = $WorkingDirectory
    $start.UseShellExecute = $false
    $start.CreateNoWindow = $true
    $start.RedirectStandardOutput = $true
    $start.RedirectStandardError = $true
    $process = New-Object Diagnostics.Process
    $process.StartInfo = $start
    try {
        if (-not $process.Start()) { throw "Could not start $Executable" }
        $stdout = $process.StandardOutput.ReadToEndAsync()
        $stderr = $process.StandardError.ReadToEndAsync()
        $process.WaitForExit()
        # SystemC's informational banner is written to stderr. Preserve its text
        # without Windows PowerShell converting it into a NativeCommandError.
        $text = $stderr.Result.TrimEnd() + [Environment]::NewLine + $stdout.Result
        return [pscustomobject]@{ExitCode=$process.ExitCode; Text=$text}
    } finally { $process.Dispose() }
}
