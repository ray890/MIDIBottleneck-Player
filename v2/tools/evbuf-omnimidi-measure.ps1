# How much does OmniMIDI slow the player down under sustained overload? (prompt 015 Step 6)
#
# Plays generated dense files (never user files) through the real engine into OmniMIDI, by KDMAPI and by standard WinMM,
# with the engine in Queue mode (it never skips: when OmniMIDI makes a send wait, the player falls behind, which is what
# the player's statistics show as lag and effective speed). One row of the comparison matrix per call: the user's
# OmniMIDI settings at the time of the call are READ (never changed) and written next to the results.
#
# REAL DRIVER: only one program may use OmniMIDI at a time (crash-safety rule). Sound is allowed: the note files are loud.
# This script never mutes, never changes a volume, a device or an OmniMIDI setting.
#
# Usage (Windows PowerShell, from anywhere):
#   .\v2\tools\evbuf-omnimidi-measure.ps1 -Row "current"                    # all files, KDMAPI and WinMM
#   .\v2\tools\evbuf-omnimidi-measure.ps1 -Row "dmn-on-evb2" -Outputs kdmapi -Quick
#   -Exe      midibn-device-measure.exe (default: v2\out\builds\build-x64\Release of the main checkout)
#   -GenExe   midibn-evbuf-tests.exe, which writes the note files (--gen-notes; default: v2\out\builds\evbuf-build-x64\Release)
#   -OutRoot  where results go (default: v2\out\tool-data\evbuf-omnimidi); summary.csv there collects every row
#   -Quick    2-second files instead of 4-second ones
#   -CapExtra seconds of real time allowed beyond a file's length before the run is stopped and marked capped (default 20)
# Files (generated once into <OutRoot>\fixtures):
#   ctrl-50k / ctrl-200k / ctrl-1m   controllers 20..31 only (almost no synth work): the buffer hand-over itself
#   notes-4k / notes-40k             note on + note off pairs (2,000 and 20,000 notes per second, 20 ms long, all
#                                    16 channels, velocity 100): a synth that really has to work (sustained overload)
param(
    [Parameter(Mandatory = $true)][string]$Row,
    [string]$Exe = '',
    [string]$GenExe = '',
    [string]$OutRoot = '',
    [string[]]$Outputs = @('kdmapi', 'winmm'),
    [string[]]$Files = @('ctrl-50k', 'ctrl-200k', 'ctrl-1m', 'notes-4k', 'notes-40k'),
    [switch]$Quick,
    [double]$CapExtra = 20,
    [int]$TimeoutSeconds = 240
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path))
if ($repo -match '\\\.claude\\worktrees\\') { $repo = ($repo -split '\\\.claude\\worktrees\\')[0] }   # a helper worktree: use the main checkout's builds and out folder
if (-not $Exe) { $Exe = Join-Path $repo 'v2\out\builds\build-x64\Release\midibn-device-measure.exe' }
if (-not $OutRoot) { $OutRoot = Join-Path $repo 'v2\out\tool-data\evbuf-omnimidi' }
if (-not $GenExe) { $GenExe = Join-Path $repo 'v2\out\builds\evbuf-build-x64\Release\midibn-evbuf-tests.exe' }
if (-not (Test-Path $Exe)) { throw "midibn-device-measure.exe not found: $Exe" }
if (-not (Test-Path $GenExe)) { throw "midibn-evbuf-tests.exe (the note-file generator, --gen-notes) not found: $GenExe" }
$seconds = if ($Quick) { 2 } else { 4 }
$fixDir = Join-Path $OutRoot 'fixtures'
$runDir = Join-Path $OutRoot ("runs\" + $Row + '-' + (Get-Date -Format 'yyyyMMdd-HHmmss'))
New-Item -ItemType Directory -Force $fixDir, $runDir | Out-Null

# ---- OmniMIDI settings, read only ----------------------------------------------------------------------------------------
$names = 'EvBufferSize', 'EvBufferMultRatio', 'GetEvBuffSizeFromRAM', 'DontMissNotes', 'NotesCatcherWithAudio', 'HyperPlayback',
         'CurrentEngine', 'AudioFrequency', 'BufferLength', 'MaxVoices', 'MaxRenderingTime', 'WASAPIExclusive', 'KDMAPIEnabled'
$cfg = Get-ItemProperty 'HKCU:\Software\OmniMIDI\Configuration' -ErrorAction SilentlyContinue
$set = [ordered]@{}
foreach ($n in $names) { $set[$n] = if ($cfg -and ($cfg.PSObject.Properties.Name -contains $n)) { $cfg.$n } else { 'missing' } }
$engineNames = @{ 0 = '.WAV mode'; 1 = 'BASS internal output'; 2 = 'ASIO'; 3 = 'WASAPI'; 4 = 'XAudio2' }
$effective = if ("$($set.GetEvBuffSizeFromRAM)" -eq '1') { 'from RAM' } elseif ($set.EvBufferMultRatio -is [int] -and $set.EvBufferMultRatio -gt 0) { [math]::Floor([double]$set.EvBufferSize / $set.EvBufferMultRatio) } else { $set.EvBufferSize }
$dll = Get-Item "$env:WINDIR\System32\OmniMIDI.dll" -ErrorAction SilentlyContinue
$settingsText = @("row=$Row", "time=$(Get-Date -Format 'yyyy-MM-dd h:mm tt') (local)", "omnimidi_dll=$($dll.VersionInfo.FileVersion)")
foreach ($k in $set.Keys) { $settingsText += "$k=$($set[$k])" }
$settingsText += "effective_evbuffer=$effective"
$settingsText += "engine_name=$($engineNames[[int]$set.CurrentEngine])"
$settingsText | Set-Content -Encoding utf8 (Join-Path $runDir 'omnimidi-settings.txt')
Write-Host ("OmniMIDI {0}: EVBuffer {1}, DontMissNotes {2}, same thread {3}, engine {4}" -f $dll.VersionInfo.FileVersion, $effective, $set.DontMissNotes, $set.NotesCatcherWithAudio, $engineNames[[int]$set.CurrentEngine])

# ---- fixtures --------------------------------------------------------------------------------------------------------------
$fixtures = [ordered]@{}
foreach ($f in $Files) {
    $path = Join-Path $fixDir "$f-$($seconds)s.mid"
    if (-not (Test-Path $path)) {
        switch ($f) {
            'ctrl-50k'  { & $Exe gen $path clustered 50000 $seconds | Out-Null }
            'ctrl-200k' { & $Exe gen $path clustered 200000 $seconds | Out-Null }
            'ctrl-1m'   { & $Exe gen $path clustered 1000000 $seconds | Out-Null }
            'notes-4k'  { & $GenExe --gen-notes $path 2000 $seconds | Out-Null }
            'notes-40k' { & $GenExe --gen-notes $path 20000 $seconds | Out-Null }
            default { throw "unknown file $f" }
        }
    }
    $fixtures[$f] = $path
}

# ---- runs (one at a time: one program on the real driver) ------------------------------------------------------------------
$summary = Join-Path $OutRoot 'summary.csv'
if (-not (Test-Path $summary)) {
    'row,time,output,file,evbuffer,dontmissnotes,same_thread,engine,events,song_ms,ended_ms,speed,max_lag_ms,capped,sends_per_s,end_reason' | Set-Content -Encoding utf8 $summary
}
foreach ($out in $Outputs) {
    foreach ($f in $fixtures.Keys) {
        $label = "$out-$f"
        $runArgs = @('run', '--output', $out, '--fixture', ('"' + $fixtures[$f] + '"'), '--out', ('"' + $runDir + '"'), '--label', $label, '--repeats', '1', '--instr', 'none',
                  '--warm', '0', '--settle-ms', '500', '--start', '0', '--seconds', "$seconds", '--cap-extras', "$CapExtra", '--device-name', 'OmniMIDI')
        Write-Host "run $label ..."
        $p = Start-Process -FilePath $Exe -ArgumentList $runArgs -NoNewWindow -PassThru -RedirectStandardOutput (Join-Path $runDir "$label.stdout.txt") -RedirectStandardError (Join-Path $runDir "$label.stderr.txt")
        if (-not $p.WaitForExit($TimeoutSeconds * 1000)) {
            # Never kill a process that may be inside the driver: report and stop the series.
            Write-Host "TIMEOUT: $label still running after $TimeoutSeconds s (process $($p.Id) left alone; the series stops here)"
            return
        }
        $runFile = Get-ChildItem $runDir -Filter "$label*.run.txt" | Select-Object -First 1
        if (-not $runFile) { Write-Host "  no result file (see $label.stdout.txt)"; continue }
        $kv = @{}
        foreach ($line in Get-Content $runFile.FullName) { $i = $line.IndexOf('='); if ($i -gt 0) { $kv[$line.Substring(0, $i)] = $line.Substring($i + 1) } }
        $songMs = if ($kv['window_end_s']) { 1000.0 * ([double]$kv['window_end_s'] - [double]$kv['window_start_s']) } else { [double]$kv['fixture_duration_ms'] }
        $endedMs = [double]$kv['ended_ms']
        $capped = $kv['capped']
        $lagMs = [double]$kv['engine_max_lag_us'] / 1000.0
        $sends = [double]$kv['window_sends']
        # Effective speed as the player shows it: song time played / real time. A capped run did not finish: the song time
        # reached is the real time minus the lag reached.
        $speed = if ($endedMs -gt 0) { if ($capped -eq 'yes') { [math]::Max(0, $endedMs - $lagMs) / $endedMs } else { [math]::Min(1.0, $songMs / $endedMs) } } else { 0 }
        $rate = if ($endedMs -gt 0) { $sends / ($endedMs / 1000.0) } else { 0 }
        $line = '{0},{1},{2},{3},{4},{5},{6},{7},{8},{9:F0},{10:F0},{11:F3},{12:F1},{13},{14:F0},{15}' -f $Row, (Get-Date -Format 'yyyy-MM-dd HH:mm'), $out, $f, $effective,
            $set.DontMissNotes, $set.NotesCatcherWithAudio, $engineNames[[int]$set.CurrentEngine], $kv['window_events'], $songMs, $endedMs, $speed, $lagMs, $capped, $rate, $kv['end_reason']
        Add-Content -Encoding utf8 $summary $line
        Write-Host ("  speed {0:F3}, max lag {1:F1} ms, {2:F0} sends/s, capped {3}" -f $speed, $lagMs, $rate, $capped)
        Start-Sleep -Milliseconds 500
    }
}
Write-Host "results: $runDir ; summary: $summary"
