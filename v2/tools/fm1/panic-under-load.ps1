# "Panic under load" test: plays a generated MIDI file with bursts of all-notes-off, all-sound-off and sustain-off
# messages in the middle of heavy note traffic, through the v2 engine, into any output, and reports what happened.
# Written for the M-VAVE FM-1 (its stock firmware V15 seemed to change programs by itself after an "all notes off"
# under load) and as a regression test for the planned custom firmware; it works on any output.
#
# The file (made by Fm1Fixtures.cs, never one of your own files):
#   - a different program on each of the 16 channels, then a "probe": one note on each channel 1..16 in turn;
#   - -Seconds of real notes on all 16 channels at -NotesPerSecond (default 9,000 notes = about 18,000 messages per
#     second, about twice what the FM-1 took on FM1 Open V14), with a modulation sweep;
#   - every -BurstEvery seconds a burst, five kinds in turn: the player's full panic (48 messages), all notes off only,
#     all sound off only, sustain off only, and the full panic twice; the sustain pedal is pressed on all channels
#     0.6 s before each burst so that sustain off has something to do;
#   - a final full panic, 1.5 s of silence, the same probe again, 1 s of silence.
# THE FILE HAS NOTES: on a real synthesizer it SOUNDS (at your volume; this script changes no audio setting).
#
# What the script checks by itself:
#   - output "count" (no sound): every message of the file was sent, in the file's order (count and order check value
#     against the .expected.txt written next to the file). This is the check of the player's engine.
#   - every output: whether playback failed, how much longer than the song it took (a slow device makes the engine wait:
#     nothing is lost on the computer's side), and the largest lag.
# What only you can check, by ear (real devices; the script prints the checklist): after the final panic everything is
# silent; nothing keeps sounding at the very end; the second probe sounds like the first (a different sound on a
# channel = the device changed a program or setting by itself).
#
# Usage (from the repository root, Windows PowerShell):
#   .\v2\tools\fm1\panic-under-load.ps1 -Output count                        # engine check, no device, no sound
#   .\v2\tools\fm1\panic-under-load.ps1 -Output null                         # output "None" (as the player's None)
#   .\v2\tools\fm1\panic-under-load.ps1 -Output winmm -DeviceName "FM-1"     # a real device through normal WinMM
#   .\v2\tools\fm1\panic-under-load.ps1 -Output winmm-direct -DeviceName "FM-1"
#   .\v2\tools\fm1\panic-under-load.ps1 -GenerateOnly                        # only write the file (to open it in the player)
#   .\v2\tools\fm1\panic-under-load.ps1 -ListDevices
# Only one program may use a real MIDI device at a time: close the player (and anything else using the device) first.
# Results: v2\out\tool-data\fm1\panic\<time stamp>-<output>\ (summary.txt and the measuring tool's run file; not committed).
# The file: v2\out\tool-data\fm1\fixtures\panic-under-load-<notes>nps-<seconds>s.mid (made again only when missing).
param(
    [ValidateSet('null', 'count', 'winmm', 'winmm-direct', 'kdmapi')][string]$Output = 'count',
    [string]$DeviceName = '',
    [double]$NotesPerSecond = 9000,
    [double]$Seconds = 30,
    [double]$BurstEvery = 2.5,
    [string]$Exe = '',
    [string]$OutDir = '',
    [switch]$GenerateOnly,
    [switch]$ListDevices,
    [int]$TimeoutSeconds = 600
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
if (-not $Exe) { $Exe = Join-Path $root 'v2\out\builds\build-x64\Release\midibn-device-measure.exe' }
if (-not $OutDir) { $OutDir = Join-Path $root 'v2\out\tool-data\fm1' }

if (-not ('Fm1Fixtures' -as [type])) { Add-Type -Path (Join-Path $PSScriptRoot 'Fm1Fixtures.cs') }
$fixDir = Join-Path $OutDir 'fixtures'
New-Item -ItemType Directory -Force $fixDir | Out-Null
$fixture = Join-Path $fixDir ("panic-under-load-{0}nps-{1}s-every{2}s.mid" -f $NotesPerSecond, $Seconds, $BurstEvery)
if (-not (Test-Path $fixture) -or -not (Test-Path "$fixture.expected.txt")) {
    [void][Fm1Fixtures]::PanicUnderLoad($fixture, $NotesPerSecond, $Seconds, $BurstEvery)
    Write-Host "Wrote $fixture"
}
$expected = @{}
foreach ($l in Get-Content "$fixture.expected.txt") { $i = $l.IndexOf('='); if ($i -gt 0) { $expected[$l.Substring(0, $i)] = $l.Substring($i + 1) } }
if ($GenerateOnly) { Get-Content "$fixture.expected.txt"; return }

if (-not (Test-Path $Exe)) { throw "Measuring tool not found: $Exe (build it with v2\tools\build-player.ps1, or pass -Exe)" }
if ($ListDevices) { & $Exe devices; return }
if ($Output -in 'winmm', 'winmm-direct' -and -not $DeviceName) { throw "Name the device with -DeviceName (see -ListDevices)." }

$stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
$runDir = Join-Path $OutDir ("panic\{0}-{1}" -f $stamp, $Output)
New-Item -ItemType Directory -Force $runDir | Out-Null
$args2 = @('run', '--output', $Output, '--fixture', $fixture, '--out', $runDir, '--label', 'panic', '--repeats', '1', '--warm', '0', '--instr', 'none')
if ($DeviceName) { $args2 += @('--device-name', $DeviceName) }
$log = Join-Path $runDir 'tool-output.txt'
$p = Start-Process -FilePath $Exe -ArgumentList ($args2 | ForEach-Object { if ($_ -match '\s') { '"' + $_ + '"' } else { $_ } }) -NoNewWindow -PassThru -RedirectStandardOutput $log -RedirectStandardError "$log.err"
$null = $p.Handle   # keeps hold of the process so ExitCode is not empty in Windows PowerShell 5.1
if (-not $p.WaitForExit($TimeoutSeconds * 1000)) { $p.Kill(); throw "The measuring tool did not finish within $TimeoutSeconds s (stopped). See $log" }

$runFile = Get-ChildItem $runDir -Filter 'panic.r*.run.txt' | Select-Object -First 1
if (-not $runFile) { throw "No run file was written (exit code $($p.ExitCode)). See $log and $log.err" }
$r = @{}
foreach ($l in Get-Content $runFile.FullName) { $i = $l.IndexOf('='); if ($i -gt 0) { $r[$l.Substring(0, $i)] = $l.Substring($i + 1) } }

$songS = [double]$expected['length_s']
$lines = New-Object System.Collections.Generic.List[string]
$lines.Add("Panic-under-load test, $(Get-Date -Format 'yyyy-MM-dd h:mm tt')")
$lines.Add("Output: $Output $(if ($DeviceName) { "($DeviceName)" })   identity: $($r['identity'])")
$lines.Add("File: $fixture ($($expected['channel_messages']) channel messages, $songS s long, $NotesPerSecond notes per second for $Seconds s, a burst every $BurstEvery s)")
$lines.Add("Messages handled by the engine: $($r['processed_events']) of $($r['events']); dropped by the engine: $($r['dropped_events']); playback failed: $($r['playback_failed']); end: $($r['end_reason'])")
$endedS = [double]$r['ended_ms'] / 1000.0
$lastS = [double]$expected['last_message_s']
$lines.Add(("The last message is due at {0:0.0} s and was sent at {1:0.0} s ({2:0.0} s late); largest lag during the song {3:0.0} ms" -f $lastS, $endedS, [Math]::Max(0, $endedS - $lastS), ([double]$r['engine_max_lag_us'] / 1000.0)))
$verdict = 'PASS'
if ($r['playback_failed'] -ne 'no' -or $r['end_reason'] -ne 'completed') { $verdict = 'FAIL' }
if ([int64]$r['dropped_events'] -ne 0) { $verdict = 'FAIL' }
if ($Output -eq 'count') {
    $okCount = [int64]$r['output_shorts'] -eq [int64]$expected['channel_messages']
    $okHash = $r['output_hash'] -eq $expected['order_hash']
    $lines.Add("Count check: $($r['output_shorts']) messages arrived, $($expected['channel_messages']) expected: $(if ($okCount) { 'same' } else { 'DIFFERENT' })")
    $lines.Add("Order check: $($r['output_hash']) arrived, $($expected['order_hash']) expected: $(if ($okHash) { 'same order' } else { 'DIFFERENT (missing, extra or reordered messages)' })")
    if (-not ($okCount -and $okHash)) { $verdict = 'FAIL' }
}
$lines.Add("Result (computer side): $verdict")
if ($Output -in 'winmm', 'winmm-direct', 'kdmapi') {
    $lines.Add('')
    $lines.Add('Listening checklist (only you can judge these):')
    $lines.Add('  1. After each burst the held notes stop (bursts at the times listed in the .expected.txt file).')
    $lines.Add('  2. After the final panic there is silence, and nothing keeps sounding after the last probe note.')
    $lines.Add('  3. The second probe (16 notes, one per channel) sounds the same as the first, at the start.')
    $lines.Add('     A different sound on a channel means the device changed a program or setting by itself.')
    $lines.Add('  4. Check the device screen for a changed program number.')
}
$lines | Set-Content -Encoding utf8 (Join-Path $runDir 'summary.txt')
$lines | ForEach-Object { Write-Host $_ }
Write-Host "Results: $runDir"
if ($verdict -ne 'PASS') { exit 1 }
