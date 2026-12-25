# Self-test of Invoke-TestProgram.ps1. Run before first use and after any change:
#   powershell -NoProfile -ExecutionPolicy Bypass -File v2\tools\lib\Test-TestLauncher.ps1     (from the repository root)
# Prints one line per case ("OK" when the launcher gave the expected answer, "WRONG" when not) and a final line
# SELFTEST PASS or SELFTEST WRONG. Exit code 0 only when every case gave the expected answer.
. "$PSScriptRoot\Invoke-TestProgram.ps1"
$ps = "$env:SystemRoot\System32\WindowsPowerShell\v1.0\powershell.exe"
$prog = Join-Path $PSScriptRoot 'selftest-prog.ps1'          # the path has the space of "MIDI Player"
$base = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $prog)
$out = Join-Path ([IO.Path]::GetTempPath()) ('testlauncher-' + [guid]::NewGuid().ToString('N').Substring(0, 8))
$bad = 0
function Check($label, $ok, $shown) {
    if ($ok) { $t = 'OK   ' } else { $t = 'WRONG'; $script:bad++ }
    "{0} {1}: {2}" -f $t, $label, $shown
}

$r = Invoke-TestProgram -Program $ps -Arguments ($base + 'pass') -OutDir $out -Name pass
Check '1 passing program -> PASS' ($r.Status -eq 'PASS' -and $r.ExitCode -eq 0) "$($r.Status) exit=$($r.ExitCode) '$($r.Detail)'"

$r = Invoke-TestProgram -Program $ps -Arguments ($base + 'fail') -OutDir $out -Name fail
Check '2 failing program -> FAIL with last result line' ($r.Status -eq 'FAIL' -and $r.ExitCode -eq 3 -and $r.Detail -like '*RESULT bad*') "$($r.Status) exit=$($r.ExitCode) '$($r.Detail)'"

$r = Invoke-TestProgram -Program (Join-Path $out 'no such program.exe') -OutDir $out -Name missing
Check '3 path that does not exist -> ERROR' ($r.Status -eq 'ERROR') "$($r.Status) '$($r.Detail)'"
$r = Invoke-TestProgram -Program 'no-such-program-xyz' -OutDir $out -Name missing2
Check '3b bare name that does not exist -> ERROR' ($r.Status -eq 'ERROR') "$($r.Status) '$($r.Detail)'"

$arg = 'a b  c'
$r = Invoke-TestProgram -Program $ps -Arguments ($base + 'echo' + $arg) -OutDir $out -Name echo
Check '4 argument with a space, program path with a space, arrives intact' ($r.Status -eq 'PASS' -and $r.Detail -eq "ARG=[$arg]") "$($r.Status) '$($r.Detail)' (program path: $prog)"
$arg2 = 'C:\dir with space\sub dir\'
$r = Invoke-TestProgram -Program $ps -Arguments ($base + 'echo' + $arg2) -OutDir $out -Name echo2
Check '4b argument with spaces ending in a backslash arrives intact' ($r.Status -eq 'PASS' -and $r.Detail -eq "ARG=[$arg2]") "$($r.Status) '$($r.Detail)'"

$root = Get-TestRepoRoot
$r = Invoke-TestProgram -Program $ps -Arguments ($base + 'cwd') -OutDir $out -Name cwd
Check '5 starts in the repository root by default' ($r.Status -eq 'PASS' -and $r.Detail -eq "CWD=[$root]") "$($r.Status) '$($r.Detail)'"

$r = Invoke-TestProgram -Program $ps -Arguments ($base + 'silent') -OutDir $out -Name silent
Check '6 exit 0 but no output -> ERROR' ($r.Status -eq 'ERROR' -and $r.Detail -like 'no output*') "$($r.Status) '$($r.Detail)'"
$r = Invoke-TestProgram -Program $ps -Arguments ($base + 'notrun') -OutDir $out -Name notrun
Check '6c last line "NOT RUN ..." with exit 2 -> ERROR, not FAIL' ($r.Status -eq 'ERROR' -and $r.Detail -like '*unknown option*') "$($r.Status) '$($r.Detail)'"
$r = Invoke-TestProgram -Program $ps -Arguments ($base + 'notrun0') -OutDir $out -Name notrun0
Check '6d last line "RESULT: NOT RUN" with exit 0 -> ERROR, not PASS' ($r.Status -eq 'ERROR') "$($r.Status) '$($r.Detail)'"
$r = Invoke-TestProgram -Program $ps -Arguments ($base + 'error') -OutDir $out -Name errline
Check '6b last line "ERROR ..." with exit 2 -> ERROR, not FAIL' ($r.Status -eq 'ERROR' -and $r.Detail -like '*nothing was tested*') "$($r.Status) '$($r.Detail)'"

$r = Invoke-TestProgram -Program $ps -Arguments ($base + 'pass') -OutDir $out -Name skip -SkipReason 'not part of this run'
Check '7 SkipReason -> SKIPPED, nothing run' ($r.Status -eq 'SKIPPED' -and $r.ProcessId -eq 0) "$($r.Status) '$($r.Detail)'"

# Past the limit: the program and its child must be gone, an unrelated process of ours must still be alive.
$sentinel = Start-Process -FilePath $ps -ArgumentList '-NoProfile', '-Command', 'Start-Sleep 120' -PassThru -WindowStyle Hidden
$childFile = Join-Path $out 'child.pid'
$r = Invoke-TestProgram -Program $ps -Arguments ($base + 'sleep' + $childFile) -TimeoutSeconds 20 -OutDir $out -Name sleep
$childId = $null
if (Test-Path -LiteralPath $childFile) { $childId = [int](Get-Content -LiteralPath $childFile -Raw) }
Start-Sleep -Milliseconds 700
$mainGone = -not (Get-Process -Id $r.ProcessId -ErrorAction SilentlyContinue)
$childGone = ($null -ne $childId) -and -not (Get-Process -Id $childId -ErrorAction SilentlyContinue)
$sentinelAlive = [bool](Get-Process -Id $sentinel.Id -ErrorAction SilentlyContinue)
Check '8 runs past the limit -> TIMEOUT, its tree stopped, others untouched' ($r.Status -eq 'TIMEOUT' -and $r.Seconds -lt 60 -and $mainGone -and $childGone -and $sentinelAlive) "$($r.Status) after $($r.Seconds) s; program gone=$mainGone child($childId) gone=$childGone other process alive=$sentinelAlive"
Stop-Process -Id $sentinel.Id -Force -ErrorAction SilentlyContinue
if ($childId) { Stop-Process -Id $childId -Force -ErrorAction SilentlyContinue }

Remove-Item -LiteralPath $out -Recurse -Force -ErrorAction SilentlyContinue
if ($bad -eq 0) { 'SELFTEST PASS (all cases gave the expected answer)'; exit 0 }
"SELFTEST WRONG ($bad case(s) gave an unexpected answer)"; exit 1
