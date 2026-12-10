function slice {
    param(
        [Parameter(Mandatory, Position = 0)]
        [string] $File,

        [Parameter(Mandatory, Position = 1)]
        [string] $StartRegex,

        [Parameter(Mandatory, Position = 2)]
        [string] $EndRegex,

        [Parameter(Mandatory, Position = 3)]
        [string] $OutputPath
    )

    # the header names the file as it was typed (relative, forward slashes): a model copies that path into
    # FILE:, and apply.ps1 -Allow compares it as written. it used to name the resolved absolute path
    $originalFile = ($File -replace '\\', '/') -replace '^\./', ''

    # Resolve relative paths using PowerShell's current location.
    $psPath = $ExecutionContext.SessionState.Path
    $File = $psPath.GetUnresolvedProviderPathFromPSPath($File)
    $OutputPath = $psPath.GetUnresolvedProviderPathFromPSPath($OutputPath)

    # gawk.exe on Windows, gawk elsewhere
    $gawkCmd = Get-Command gawk.exe, gawk -CommandType Application -ErrorAction Ignore | Select-Object -First 1
    if ($null -eq $gawkCmd) { throw 'slice needs gawk on PATH (gawk.exe on Windows)' }
    $gawk = $gawkCmd.Source

    $output = $null

    try {
        $output = [System.IO.File]::Open(
            $OutputPath,
            [System.IO.FileMode]::Create,
            [System.IO.FileAccess]::Write,
            [System.IO.FileShare]::None
        )

        # Equivalent to shell echo.
        $header = "// CUT-OUT of $($args[0]). Only this part of the file is shown. Give changes against $($args[0]).`n"

        # Use the original argument, not the resolved absolute path.
        $header = "// CUT-OUT of $originalFile. Only this part of the file is shown. Give changes against $originalFile.`n"

        $bytes = [System.Text.Encoding]::UTF8.GetBytes($header)
        $output.Write($bytes, 0, $bytes.Length)

        $psi = [System.Diagnostics.ProcessStartInfo]::new()
        $psi.FileName = $gawk
        $psi.UseShellExecute = $false
        $psi.RedirectStandardOutput = $true

        $awkProgram = @'
$0 ~ s {on=1}
on {print}
on && $0 ~ e && !($0 ~ s) {exit}
'@

        foreach ($arg in @(
            '-v', 'BINMODE=3',
            '-v', "s=$StartRegex",
            '-v', "e=$EndRegex",
            $awkProgram,
            $File
        )) {
            $psi.ArgumentList.Add($arg)
        }

        $process = [System.Diagnostics.Process]::new()

        try {
            $process.StartInfo = $psi

            [void] $process.Start()
            $process.StandardOutput.BaseStream.CopyTo($output)
            $process.WaitForExit()

            $global:LASTEXITCODE = $process.ExitCode
        }
        finally {
            $process.Dispose()
        }
    }
    finally {
        if ($null -ne $output) {
            $output.Dispose()
        }
    }
}