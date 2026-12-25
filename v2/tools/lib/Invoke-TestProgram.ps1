# Shared launcher for test, build-check and measurement programs (the project's working rules "Test and measurement scripts").
# Why: the same launcher faults cost many runs 12-12..12-17 (chat2/script-fault-cycle-2026-12-17.md): arguments split at the space
# in "MIDI Player", the wrong working folder, an empty ExitCode, a time limit that killed the wrong process, "could not run" printed as FAIL.
#
# Use:   . "$PSScriptRoot\lib\Invoke-TestProgram.ps1"
#        $r = Invoke-TestProgram -Program 'D:\x\y.exe' -Arguments @('--flag','a value') -TimeoutSeconds 120 -Name mytest
#        $r.Status  -> PASS | FAIL | ERROR | TIMEOUT | SKIPPED     $r.Detail  -> the last result line or the reason
#        $r.ExitCode, $r.StdoutFile, $r.StderrFile, $r.Seconds
# Meaning:
#   PASS     the program ran, exited 0 and printed something
#   FAIL     the program ran and exited non-zero (Detail = its last output line)
#   ERROR    it could not be started, was not found, or produced no output at all (Detail = why). Never FAIL: nothing was tested.
#   TIMEOUT  it ran past -TimeoutSeconds; only its own process tree (by process ID) was stopped
#   SKIPPED  -SkipReason was given; nothing was run (the reason is in Detail)
# Run Test-TestLauncher.ps1 (this folder) before first use and after any change.

Set-StrictMode -Version 2

function ConvertTo-WindowsArgument {
    # Quotes one argument by the Windows command-line rules (CommandLineToArgvW), so Start-Process cannot split it at spaces.
    param([AllowEmptyString()][string]$Value)
    if ($Value -eq '') { return '""' }
    if ($Value -notmatch '[\s"]') { return $Value }
    $s = $Value -replace '(\\*)"', '$1$1\"'
    $s = $s -replace '(\\+)$', '$1$1'
    return '"' + $s + '"'
}

function Get-TestRepoRoot {
    # The repository (or worktree) root this file lives in: <root>\v2\tools\lib.
    return [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..\..'))
}

function Invoke-TestProgram {
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Program,
        [string[]]$Arguments = @(),
        [string]$WorkingDirectory,          # default: the repository root
        [int]$TimeoutSeconds = 300,
        [string]$OutDir,                    # default: a new folder under the temp folder
        [string]$Name,                      # file name stem for the output files; default: the program's name
        [switch]$AllowNoOutput,             # a program that legitimately prints nothing may pass
        [string]$SkipReason                 # given: return SKIPPED without running
    )
    $res = [ordered]@{ Status = 'ERROR'; Detail = ''; ExitCode = $null; StdoutFile = ''; StderrFile = ''; Seconds = 0.0; ProcessId = 0; Program = $Program }
    $fin = { param($st, $d) $res.Status = $st; $res.Detail = $d; return [pscustomobject]$res }

    if ($SkipReason) { return (& $fin 'SKIPPED' $SkipReason) }
    if ($TimeoutSeconds -lt 1) { return (& $fin 'ERROR' 'TimeoutSeconds must be at least 1') }

    # Find the program: a path must exist; a bare name is looked up on PATH.
    $exe = $null
    if ($Program -match '[\\/]') {
        if (Test-Path -LiteralPath $Program -PathType Leaf) { $exe = (Resolve-Path -LiteralPath $Program).ProviderPath }
    } else {
        $cmd = Get-Command $Program -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($cmd) { $exe = $cmd.Source }
    }
    if (-not $exe) { return (& $fin 'ERROR' "program not found: $Program") }
    $res.Program = $exe

    if (-not $WorkingDirectory) { $WorkingDirectory = Get-TestRepoRoot }
    if (-not (Test-Path -LiteralPath $WorkingDirectory -PathType Container)) { return (& $fin 'ERROR' "working folder not found: $WorkingDirectory") }

    if (-not $OutDir) { $OutDir = Join-Path ([IO.Path]::GetTempPath()) ('testprog-' + [guid]::NewGuid().ToString('N').Substring(0, 8)) }
    if (-not (Test-Path -LiteralPath $OutDir)) { $null = New-Item -ItemType Directory -Force -Path $OutDir }
    if (-not $Name) { $Name = [IO.Path]::GetFileNameWithoutExtension($exe) }
    $outFile = Join-Path $OutDir ($Name + '.out.txt')
    $errFile = Join-Path $OutDir ($Name + '.err.txt')
    # Remove files left from an earlier run so an old result can never be read as this one's.
    foreach ($f in @($outFile, $errFile)) { if (Test-Path -LiteralPath $f) { Remove-Item -LiteralPath $f -Force } }
    $res.StdoutFile = $outFile; $res.StderrFile = $errFile

    $argLine = (@($Arguments | ForEach-Object { ConvertTo-WindowsArgument ([string]$_) })) -join ' '
    $started = Get-Date
    try {
        $sp = @{ FilePath = $exe; WorkingDirectory = $WorkingDirectory; RedirectStandardOutput = $outFile; RedirectStandardError = $errFile; WindowStyle = 'Hidden'; PassThru = $true; ErrorAction = 'Stop' }
        if ($argLine -ne '') { $sp.ArgumentList = $argLine }
        $p = Start-Process @sp
    } catch {
        return (& $fin 'ERROR' ("could not start: " + $_.Exception.Message))
    }
    $null = $p.Handle                         # keep the handle, or ExitCode can come back empty (Windows PowerShell 5.1)
    $res.ProcessId = $p.Id
    try { $p.PriorityClass = [Diagnostics.ProcessPriorityClass]::BelowNormal } catch { }   # the program may already have ended

    $done = $p.WaitForExit($TimeoutSeconds * 1000)
    $res.Seconds = [math]::Round(((Get-Date) - $started).TotalSeconds, 2)
    if (-not $done) {
        # Stop only our own process tree, by the ID we started.
        & "$env:SystemRoot\System32\taskkill.exe" /PID $p.Id /T /F *> $null
        $null = $p.WaitForExit(10000)
        return (& $fin 'TIMEOUT' "still running after $TimeoutSeconds s; process $($res.ProcessId) and its children stopped")
    }
    $p.WaitForExit()                          # lets the output files finish
    $res.ExitCode = $p.ExitCode
    if ($null -eq $res.ExitCode) { return (& $fin 'ERROR' 'exit code could not be read') }

    $last = ''
    foreach ($f in @($outFile, $errFile)) {
        if (Test-Path -LiteralPath $f) {
            $lines = @(Get-Content -LiteralPath $f -ErrorAction SilentlyContinue | Where-Object { $_ -and $_.Trim() })
            if ($lines.Count -gt 0 -and -not $last) { $last = [string]$lines[-1] }
        }
    }
    if (-not $last -and -not $AllowNoOutput) { return (& $fin 'ERROR' "no output (exit code $($res.ExitCode)); nothing to judge") }
    # A program that says it could not test (last line "ERROR ..." or "NOT RUN ...", e.g. ui_tests without its tables folder) is ERROR, never FAIL and never PASS.
    if ($last -cmatch '^\s*((RESULT|[A-Z-]*CHECK):?\s+)?(ERROR|NOT RUN)\b') { return (& $fin 'ERROR' ("exit code $($res.ExitCode): $last")) }
    if ($res.ExitCode -eq 0) { return (& $fin 'PASS' $last) }
    return (& $fin 'FAIL' ("exit code $($res.ExitCode): $last"))
}
