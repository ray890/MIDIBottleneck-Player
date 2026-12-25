# Slow single-processor PC stand-in for the engine comparison harness (prompt 015).
# Runs midibn-engine-harness.exe on the two scenarios that failed on the Pentium 75 / Pentium MMX 300 test PCs
# ("LockStepScheduler: worker neither parked nor exited (hang)"), pinned to ONE logical processor together with
# busy-loop programs of normal priority on that same processor, so the worker gets only a small share of it.
# It touches no system setting: only the affinity of the processes it starts itself, which it ends afterwards.
#   .\v2\harness\slow-pc-check.ps1                       # x64 build, 14 busy loops (about 15 times slower)
#   .\v2\harness\slow-pc-check.ps1 -Hogs 40 -Scenarios gate-output-rate-limit-pause-seek-resume   # one wait longer than 30 s
# Ends with SLOW-PC-CHECK: PASS when the harness reports RESULT: PASS (the recordings equal v1's and v2's baseline).
# An older harness (fixed 20 s limit) fails here with the message above; it needs Hogs 14 or more.
param(
    [string]$Exe = '',
    [int]$Hogs = 14,
    [int]$Cpu = 3,
    [string]$Scenarios = 'gate-output-rate-limit-pause-seek-resume,ordered-output-paced-gate-output-rate-limit',
    [int]$TimeoutSeconds = 600
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path))
if ($Exe -eq '') { $Exe = Join-Path $repo 'v2\out\builds\build-x64\Release\midibn-engine-harness.exe' }
if (-not (Test-Path $Exe)) { throw "harness not built: $Exe" }
$mask = [IntPtr]([int64]1 -shl $Cpu)
$outDir = Join-Path $repo 'v2\out\tool-data\slow-pc-check'
New-Item -ItemType Directory -Force $outDir | Out-Null
$outFile = Join-Path $outDir 'harness-output.txt'
$procs = New-Object System.Collections.ArrayList
try {
    for ($i = 0; $i -lt $Hogs; $i++) {
        [void]$procs.Add((Start-Process -FilePath "$env:SystemRoot\System32\cmd.exe" -ArgumentList '/c', 'for /l %i in (1,1,2000000000) do @rem' -WindowStyle Hidden -PassThru))
    }
    Start-Sleep -Milliseconds 500
    foreach ($p in $procs) { try { $p.ProcessorAffinity = $mask } catch {} }
    $arguments = @('--fixtures', "`"$repo\v2\harness\fixtures`"", '--scenarios', "`"$repo\v2\harness\engine-scenarios.txt`"",
        '--expected', "`"$repo\v2\harness\expected\engine`"", '--baseline', "`"$repo\v2\harness\expected-v2\engine`"",
        '--only', $Scenarios, '--verbose', 'many-events-segments.mid')
    $watch = [Diagnostics.Stopwatch]::StartNew()
    $harness = Start-Process -FilePath $Exe -ArgumentList $arguments -PassThru -WindowStyle Hidden -RedirectStandardOutput $outFile -RedirectStandardError "$outFile.err"
    $harness.ProcessorAffinity = $mask
    if (-not $harness.WaitForExit($TimeoutSeconds * 1000)) { $harness.Kill(); Write-Host 'harness did not finish in time; stopped' }
    Write-Host ("finished in {0:N0} s on processor {1} with {2} busy loops" -f $watch.Elapsed.TotalSeconds, $Cpu, $Hogs)
}
finally {
    foreach ($p in $procs) { try { Stop-Process -Id $p.Id -Force } catch {} }
}
$text = Get-Content $outFile
$text | Select-String 'realMs=|^FAIL|^RESULT' | ForEach-Object { $_.Line.Substring(0, [Math]::Min(300, $_.Line.Length)) }
if ($text -contains 'RESULT: PASS') { Write-Host 'SLOW-PC-CHECK: PASS' } else { Write-Host 'SLOW-PC-CHECK: FAIL'; exit 1 }
