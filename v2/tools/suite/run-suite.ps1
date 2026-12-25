# Kept test-suite runner for Windows (README.md in this folder). Every test program goes through the shared starter,
# v2/tools/lib/Invoke-TestProgram.ps1, so the old runners' faults (the space in "MIDI Player", the wrong working folder,
# an empty exit code, "could not run" printed as FAIL) are handled in one tried place instead of in a new script each time.
# Why: the lead's desktop audit of 12-19 (direction 2): 23 scratch runners, 7 of the 17 script faults of 12-12..12-17.
#
# Start (from the repository root, Windows PowerShell):
#   powershell -NoProfile -ExecutionPolicy Bypass -File v2\tools\suite\run-suite.ps1 -Suite desktop [-Build x64] [-Out DIR]
#   powershell -NoProfile -ExecutionPolicy Bypass -File v2\tools\suite\run-suite.ps1 -Tests midibn-tests,midibn-ui-tests
# Options: -ExeDir DIR (default <Repo>\v2\out\builds\build-<Build>\Release), -Repo DIR (default: the repository this file is
# in; the tests run there), -SuiteFile FILE (default suites.txt here), -TimeoutSeconds N (for -Tests; default 300),
# -List (print the plan, run nothing).
# Writes <Out>\summary.txt: one line per test, "PASS | FAIL | ERROR | NOT RUN  name (seconds) | detail", then one OVERALL
# line; each test's output in <Out>\<name>.out.txt / .err.txt. Exit code 0 PASS, 1 FAIL, 2 ERROR (something did not run).
#   PASS     ran, exited 0 and printed something
#   FAIL     ran and failed (exit code not 0)
#   ERROR    could not start, printed nothing, said it could not test, or ran past its time limit (stopped)
#   NOT RUN  the program is not in the output folder (not built)
param(
    [string]$Suite,
    [string[]]$Tests = @(),
    [string]$Build = 'x64',
    [string]$ExeDir,
    [string]$Repo,
    [string]$Out,
    [string]$SuiteFile,
    [int]$TimeoutSeconds = 300,
    [switch]$List
)
. (Join-Path $PSScriptRoot '..\lib\Invoke-TestProgram.ps1')    # also sets StrictMode 2
$ErrorActionPreference = 'Continue'

if (-not $Repo) { $Repo = Get-TestRepoRoot }
$Repo = [IO.Path]::GetFullPath($Repo)
if (-not $ExeDir) { $ExeDir = Join-Path $Repo "v2\out\builds\build-$Build\Release" }
if (-not $SuiteFile) { $SuiteFile = Join-Path $PSScriptRoot 'suites.txt' }
if (-not $Out) { $Out = Join-Path ([IO.Path]::GetTempPath()) ('run-suite-' + (Get-Date -Format 'yyyyMMdd-HHmmss')) }
if (-not (Test-Path -LiteralPath $Out)) { $null = New-Item -ItemType Directory -Force -Path $Out }
$sum = Join-Path $Out 'summary.txt'
$utf8 = New-Object Text.UTF8Encoding $false
[IO.File]::WriteAllText($sum, '', $utf8)
function Write-SummaryLine([string]$s) { [IO.File]::AppendAllText($sum, $s + "`r`n", $utf8); Write-Host $s }
function Stop-WithError([string]$why) { Write-SummaryLine "OVERALL ERROR: $why"; exit 2 }

# Through powershell -File, "a,b" arrives as one argument (a known trap of the 12-18 runner).
$Tests = @($Tests | ForEach-Object { $_ -split ',' } | Where-Object { $_ -and $_.Trim() } | ForEach-Object { $_.Trim() })
if (-not $Suite -and $Tests.Count -eq 0) { Stop-WithError 'give -Suite NAME or -Tests a,b,c' }
if ($Suite -and $Tests.Count -gt 0) { Stop-WithError 'give -Suite or -Tests, not both' }
if (-not (Test-Path -LiteralPath $Repo -PathType Container)) { Stop-WithError "repository folder not found: $Repo" }

# The plan: a list of @{ Name; Program; Limit; Args }.
$plan = @()
$suiteDir = Split-Path -Parent ([IO.Path]::GetFullPath($SuiteFile))
function Expand-Word([string]$w) { return $w.Replace('{root}', $Repo).Replace('{exedir}', $ExeDir).Replace('{suitedir}', $suiteDir) }
if ($Suite) {
    if (-not (Test-Path -LiteralPath $SuiteFile -PathType Leaf)) { Stop-WithError "suite file not found: $SuiteFile" }
    $n = 0
    foreach ($line in [IO.File]::ReadAllLines($SuiteFile)) {
        $n++
        $t = ($line -replace '#.*$', '').Trim()
        if (-not $t) { continue }
        $f = @($t -split '\s+')
        if ($f[0] -ne $Suite) { continue }
        if ($f.Count -lt 3 -or $f[2] -notmatch '^\d+$') { Stop-WithError "suite file line ${n}: expected SUITE PROGRAM LIMIT-SECONDS [ARGUMENT ...]: $line" }
        $a = @(); if ($f.Count -gt 3) { $a = @($f[3..($f.Count - 1)] | ForEach-Object { Expand-Word $_ }) }
        $plan += , @{ Name = ''; Program = (Expand-Word $f[1]); Limit = [int]$f[2]; Args = $a }
    }
    if ($plan.Count -eq 0) { Stop-WithError "no tests named '$Suite' in $SuiteFile" }
} else {
    foreach ($t in $Tests) { $plan += , @{ Name = ''; Program = $t; Limit = $TimeoutSeconds; Args = @() } }
}

# Find each program: a path (from the repository root unless absolute), or a name in the output folder. XP builds add -xp or
# -xp-ia32 to the name, so the folder is listed instead of assuming the name (the project's working rules known traps).
foreach ($p in $plan) {
    $prog = $p.Program
    if ($prog -match '[\\/]') {
        if (-not [IO.Path]::IsPathRooted($prog)) { $prog = Join-Path $Repo $prog }
        $p.Path = [IO.Path]::GetFullPath($prog)
        $p.Name = [IO.Path]::GetFileNameWithoutExtension($prog)
    } else {
        $base = $prog -replace '\.exe$', ''
        $p.Name = $base
        $p.Path = Join-Path $ExeDir ($base + '.exe')
        if (-not (Test-Path -LiteralPath $p.Path -PathType Leaf) -and (Test-Path -LiteralPath $ExeDir -PathType Container)) {
            $hit = @(Get-ChildItem -LiteralPath $ExeDir -Filter ($base + '*.exe') -File | Where-Object { $_.Name -match ('^' + [regex]::Escape($base) + '(-xp|-xp-ia32)\.exe$') } | Sort-Object Name)
            if ($hit.Count -gt 0) { $p.Path = $hit[0].FullName }
        }
    }
}
# Names must be unique: they name the output files.
$seen = @{}
foreach ($p in $plan) { $k = $p.Name; $i = 2; while ($seen.ContainsKey($p.Name)) { $p.Name = "$k-$i"; $i++ }; $seen[$p.Name] = 1 }

Write-SummaryLine ("START " + (Get-Date -Format 'h:mm:ss tt MM-dd') + " | " + $(if ($Suite) { "suite $Suite" } else { 'tests ' + ($Tests -join ',') }) + " | repo $Repo | programs $ExeDir")
if ($List) {
    foreach ($p in $plan) { Write-SummaryLine ("PLAN    {0} | limit {1} s | {2} {3}" -f $p.Name, $p.Limit, $p.Path, ($p.Args -join ' ')) }
    Write-SummaryLine 'OVERALL NOT RUN: -List printed the plan only'
    exit 2
}

$count = @{ 'PASS' = 0; 'FAIL' = 0; 'ERROR' = 0; 'NOT RUN' = 0 }
foreach ($p in $plan) {
    if (-not (Test-Path -LiteralPath $p.Path -PathType Leaf)) {
        $v = 'NOT RUN'; $d = "program not found: $($p.Path)"; $secs = 0
    } else {
        $r = Invoke-TestProgram -Program $p.Path -Arguments $p.Args -WorkingDirectory $Repo -TimeoutSeconds $p.Limit -OutDir $Out -Name $p.Name
        $secs = $r.Seconds; $d = $r.Detail
        switch ($r.Status) {
            'PASS' { $v = 'PASS' }
            'FAIL' { $v = 'FAIL' }
            'TIMEOUT' {
                $v = 'ERROR'
                # Read back that the process we started is gone.
                $left = Get-Process -Id $r.ProcessId -ErrorAction SilentlyContinue
                if ($left) { $d = "time limit $($p.Limit) s passed; process $($r.ProcessId) is STILL RUNNING (not stopped)" }
                else { $d = "time limit $($p.Limit) s passed; process $($r.ProcessId) stopped and read back as gone" }
            }
            default { $v = 'ERROR' }   # ERROR, SKIPPED or anything new: nothing was judged
        }
    }
    $count[$v]++
    Write-SummaryLine ("{0,-7} {1} ({2} s) | {3}" -f $v, $p.Name, $secs, $d)
}

$parts = @(foreach ($k in 'PASS', 'FAIL', 'ERROR', 'NOT RUN') { if ($count[$k]) { "$($count[$k]) $k" } }) -join ', '
$end = ' | END ' + (Get-Date -Format 'h:mm:ss tt MM-dd')
if ($count['FAIL'] -gt 0) {
    $extra = ''; if ($count['ERROR'] + $count['NOT RUN'] -gt 0) { $extra = '; not everything ran' }
    Write-SummaryLine "OVERALL FAIL ($parts$extra)$end"; exit 1
}
if ($count['ERROR'] + $count['NOT RUN'] -gt 0) { Write-SummaryLine "OVERALL ERROR ($parts; not everything ran)$end"; exit 2 }
Write-SummaryLine "OVERALL PASS ($parts)$end"; exit 0
