# Shared MIDI In timing test (12-02): when do played keys come out of the player, with "Live notes skip the song's
# queue" UNticked (shared: keys should join the song's queue, so wait about as long as the song is behind) versus TICKED (keys
# should come out at once), and while stopped or paused (at once, on MIDI In's own engine).
# The user's words: "unchecking Live notes skip the song's queue was always intended to be a mode where MIDI In shares the
# same engine"; "if the song is 30 seconds behind then it'll take going through that 30 second queue before it pauses or
# seeks ... Except this time, we'd be inserting midi-in events into the playback queue."; 12-02 "Maybe Loopmidi can be temporarily
# opened for that test".
#
# Rig: loopMIDI (started for the test if it is not running, ended again at the end; only the PID started here is ended). Its
# saved ports "loopMIDI Port" (the player's MIDI In) and "loopMIDI Port 1" (the player's OUTPUT) are used; SlTimer.exe sends
# marker keys (channel 16) into the first and listens on the second, so it sees when the player sent each marker and how far the
# song had got (make-sltime-song.js: our own dense song with a song-position clock every 100 ms). The backlog is made by the
# player's own Rate model "Processing time per event" (the same engine queue an FM or slow output fills; FM itself has no
# per-message observable without an audio recording, which this test must not use). No real MIDI driver is opened; the user's
# MIDI files are not used; no audio device is recorded. Player: private copy of settings (--settings <file in OutDir>), hidden
# desktop, window messages only (no mouse, no keyboard).
#
#   powershell -NoProfile -ExecutionPolicy Bypass -File v2\tools\device\shared-live-timing.ps1 [-Exe <midibn-win32.exe>]
#       [-ProcessingMs 3[,4]] [-Repeats 1] [-Modes unticked,ticked] [-NoPause] [-OutDir <dir>] [-Visible]
#   Dry run (about 3 minutes): defaults.   Timed run (about 10 minutes, quiet PC): -ProcessingMs 3,4 -Repeats 2
# Writes <OutDir>\results.csv (one row per marker) and summary.txt; ends with SLTIME: DONE or SLTIME: FAILED.
[CmdletBinding()]
param(
    [string]$Exe = '',                                          # default: the x64 build's player
    [string]$Work = '',                                         # SlTimer.exe and the song are made here when missing (default v2\out\tool-data\sltime)
    [string]$OutDir = '',
    [double[]]$ProcessingMs = @(3),
    [int]$Repeats = 1,
    [string[]]$Modes = @('unticked', 'ticked'),
    [switch]$NoPause,
    [switch]$Visible,
    [switch]$Inner
)
$ErrorActionPreference = 'Stop'; $ProgressPreference = 'SilentlyContinue'
. (Join-Path $PSScriptRoot '../nofocus.ps1')   # Start-ProcessNoFocus (window launches that do not take the focus)
$here = $PSScriptRoot
$repo = (Resolve-Path (Join-Path $here '..\..\..')).Path
if (-not $Exe) { $Exe = Join-Path $repo 'v2\out\builds\build-x64\Release\midibn-win32.exe' }
if (-not $Work) { $Work = Join-Path $repo 'v2\out\tool-data\sltime' }
if (-not $OutDir) { $OutDir = Join-Path $Work ('run-' + (Get-Date -Format 'yyyyMMdd-HHmmss')) }
New-Item -ItemType Directory -Force -Path $OutDir, $Work | Out-Null
$OutDir = (Resolve-Path $OutDir).Path
$Exe = (Resolve-Path -LiteralPath $Exe).Path
$timer = Join-Path $Work 'SlTimer.exe'; $song = Join-Path $Work 'sltime-song.mid'

if (-not $Inner) {
    if (-not (Test-Path $timer)) {
        & "$env:WINDIR\Microsoft.NET\Framework64\v4.0.30319\csc.exe" /nologo /platform:x64 "/out:$timer" (Join-Path $here 'SlTimer.cs') | Out-Null
        if (-not (Test-Path $timer)) { throw 'SlTimer.exe did not compile' }
    }
    if (-not (Test-Path $song)) { & node (Join-Path $here 'make-sltime-song.js') $song 28 | Out-Null }
    $lmExe = 'C:\Program Files (x86)\Tobias Erichsen\loopMIDI\loopMIDI.exe'
    $startedLm = $null
    $before = @(Get-Process -Name loopMIDI -ErrorAction SilentlyContinue)
    if ($before.Count -eq 0) {
        $startedLm = Start-ProcessNoFocus -FilePath $lmExe -Show MinNoActivate -PassThru
        Write-Host "loopMIDI started for the test (pid $($startedLm.Id))"
    } else { Write-Host "loopMIDI was already running (pid $($before[0].Id)); it is left running" }
    $code = 1
    try {
        $sw = [Diagnostics.Stopwatch]::StartNew()
        while ($true) {
            $l = (& $timer list) -join "`n"
            if ($l -match 'out \d+: loopMIDI Port\r?(\n|$)' -and $l -match 'in  \d+: loopMIDI Port 1') { break }
            if ($sw.Elapsed.TotalSeconds -gt 20) { throw "the ports 'loopMIDI Port' and 'loopMIDI Port 1' did not appear in 20 s:`n$l" }
            Start-Sleep -Milliseconds 500
        }
        $pm = ($ProcessingMs | ForEach-Object { [string]$_ }) -join ','
        $md = $Modes -join ','
        if ($Visible) {
            $ErrorActionPreference = 'Continue'; & powershell.exe -NoProfile -ExecutionPolicy Bypass -Command "& '$($MyInvocation.MyCommand.Path)' -Inner -Exe '$Exe' -Work '$Work' -OutDir '$OutDir' -ProcessingMs $pm -Repeats $Repeats -Modes $md $(if ($NoPause) { '-NoPause' })" 2>&1 | Tee-Object (Join-Path $OutDir 'run.log'); $ErrorActionPreference = 'Stop'
            $code = $LASTEXITCODE
        } else {
            $a = "-Inner -Exe '$Exe' -Work '$Work' -OutDir '$OutDir' -ProcessingMs $pm -Repeats $Repeats -Modes $md" + $(if ($NoPause) { ' -NoPause' } else { '' })
            & (Join-Path $repo 'v2\tools\visual\run-hidden.ps1') -File $MyInvocation.MyCommand.Path -Arguments $a -LogFile (Join-Path $OutDir 'run.log') -WorkingDirectory $repo -TimeoutMinutes 40
            $code = $LASTEXITCODE
        }
    } finally {
        if ($startedLm) {
            Stop-Process -Id $startedLm.Id -Force -ErrorAction SilentlyContinue
            [void]$startedLm.WaitForExit(10000)
            Start-Sleep -Milliseconds 1000
            $left = (& $timer list) -join '; '
            Write-Host ("loopMIDI ended (pid {0}); ports left: {1}" -f $startedLm.Id, $(if ($left -match 'loopMIDI') { $left } else { 'none named loopMIDI' }))
        }
    }
    exit $code
}

# ------------------------------------------------------------------ inner part (hidden desktop)
Add-Type -Path (Join-Path $repo 'v2\tools\visual\VisualCapture.cs'), (Join-Path $repo 'v2\tools\visual\VisualDriver.cs'), (Join-Path $repo 'v2\tools\device\E2eDriver.cs') -ReferencedAssemblies System.Drawing
[VisualDriver]::MakeDpiAware()
Add-Type -TypeDefinition 'using System; using System.Text; using System.Runtime.InteropServices; public static class SlWin { [DllImport("user32.dll")] public static extern IntPtr SendMessage(IntPtr h, uint m, IntPtr w, IntPtr l); [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern IntPtr SendMessage(IntPtr h, uint m, IntPtr w, StringBuilder l); [DllImport("user32.dll")] public static extern int GetWindowLong(IntPtr h, int i); public static string Get(IntPtr h) { var sb = new StringBuilder(256); SendMessage(h, 0x000D, (IntPtr)256, sb); return sb.ToString(); } }'
$Id = @{ Output = 111; Kdmapi = 112; State = 113; Rate = 120; ProcValue = 122; Play = 127; Stop = 128; Live = 138 }
$CmdMidiInWindow = 0x20B0
$script:H = [IntPtr]::Zero; $script:Proc = $null; $script:Fails = 0
function Info([string]$s) { Write-Host ("{0}  {1}" -f (Get-Date -Format 'h:mm:ss tt'), $s) }
function Now-Ms { return [Diagnostics.Stopwatch]::GetTimestamp() * 1000.0 / [Diagnostics.Stopwatch]::Frequency }
function Ctl([string]$name) {
    foreach ($d in [VisualDriver]::Descendants($script:H, $false)) { if ([VisualDriver]::CtrlId($d) -eq $Id[$name] -and [VisualDriver]::Cls($d) -notmatch 'Caption') { return $d } }
    return [IntPtr]::Zero
}
function Txt([string]$name) { $c = Ctl $name; if ($c -eq [IntPtr]::Zero) { return '?' }; return ([VisualDriver]::Txt($c)).Trim() }
function Combo-Text([string]$name) { $c = Ctl $name; $i = [VisualDriver]::ComboSel($c); if ($i -lt 0) { return '' }; return [VisualDriver]::ComboItem($c, $i) }
function Wait-State([string]$pattern, [int]$ms) {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    while ($sw.ElapsedMilliseconds -lt $ms) { $s = Txt 'State'; if ($s -match $pattern) { return $s }; Start-Sleep -Milliseconds 100 }
    return (Txt 'State')
}
function Answer-Boxes([string]$where) {   # a question box from the player (for example the same-device warning): log it and answer Yes
    foreach ($w in [VisualDriver]::ProcessTopWindows($script:Proc.Id, $true)) {
        if ($w -ne $script:H -and [VisualDriver]::Cls($w) -eq '#32770') {
            Info "  question at ${where}: $([E2eDriver]::TextOf($w))"
            $b = [VisualDriver]::Find($w, 'Button', '&Yes', -1); if ($b -eq [IntPtr]::Zero) { $b = [VisualDriver]::Find($w, 'Button', 'OK', -1) }
            if ($b -ne [IntPtr]::Zero) { [VisualDriver]::Click($b); Start-Sleep -Milliseconds 400 }
        }
    }
}

function Start-Player([string]$mode, [double]$procMs, [bool]$preserve, [string]$tag) {
    $ini = Join-Path $OutDir "settings-$tag.ini"
    $lines = @('format=1', 'output=loopMIDI Port 1', 'kdmapi=0', 'midi_in=loopMIDI Port', 'always_on_top=0', 'scale_percent=100',
        ('live_skips_queue=' + $(if ($mode -eq 'ticked') { '1' } else { '0' })), ('preserve_queue=' + $(if ($preserve) { '1' } else { '0' })))
    [IO.File]::WriteAllLines($ini, $lines)
    $a = @('--stay-in-back', '--settings', "`"$ini`"", '--open', "`"$song`"", '--position', '3880,1133', '--auto-close-ms', '600000')
    $script:Proc = Start-ProcessNoFocus -FilePath $Exe -ArgumentList $a -PassThru
    $script:H = [VisualDriver]::WaitWindow($script:Proc.Id, [IntPtr]::Zero, 'MIDIBottleneckPlayerV2', '', 20000)
    if ($script:H -eq [IntPtr]::Zero) { throw 'the player window did not appear' }
    $s = Wait-State '^(Stopped|Ready)' 20000; Start-Sleep -Milliseconds 800
    # Output gate: the only output allowed is the virtual port "loopMIDI Port 1" (never a real driver)
    $out = Combo-Text 'Output'
    if ($out -ne 'loopMIDI Port 1' -or [VisualDriver]::CheckState((Ctl 'Kdmapi')) -ne 0) { throw "OUTPUT GATE: output is '$out' (must be 'loopMIDI Port 1', KDMAPI off)" }
    $rc = Ctl 'Rate'
    for ($i = 0; $i -lt [VisualDriver]::ComboCount($rc); $i++) { if ([VisualDriver]::ComboItem($rc, $i) -match '^Processing time') { [VisualDriver]::ComboSelect($rc, $i); [void][SlWin]::SendMessage($script:H, 0x0111, [IntPtr](65536 + $Id.Rate), $rc); break } }   # CBN_SELCHANGE to the main window too (the combo's parent may be a frame)
    Start-Sleep -Milliseconds 400
    $rate = Combo-Text 'Rate'
    if ($rate -notmatch '^Processing time') { throw "rate model is '$rate', not Processing time per event" }
    $f = Ctl 'ProcValue'
    # F2 starts typing. (A posted Return does not: the message loop's IsDialogMessage takes Return while the field is not typing,
    # so the earlier script only replaced the shown text and the value stayed 0.100 ms.) Once typing, Return commits.
    $want = '{0:0.000}' -f $procMs
    [VisualDriver]::Key($f, 0x71); Start-Sleep -Milliseconds 300
    if (([SlWin]::GetWindowLong($f, -16) -band 0x800) -ne 0) { throw 'the processing-time field did not start typing' }
    [VisualDriver]::SetText($f, $want); Start-Sleep -Milliseconds 100
    [VisualDriver]::Key($f, 0x0D); Start-Sleep -Milliseconds 500
    # Read back the value the field holds now (F2 shows it for editing, Escape leaves typing without a change)
    [VisualDriver]::Key($f, 0x71); Start-Sleep -Milliseconds 300
    $got = [SlWin]::Get($f); [VisualDriver]::Key($f, 0x1B); Start-Sleep -Milliseconds 300
    if ($got -ne $want) { throw "processing time is '$got' ms, wanted $want" }
    # MIDI In on: the MIDI In window's first box ("Use MIDI In ..."); "loopMIDI Port" is already ticked by the settings file
    [VisualDriver]::SysCommand($script:H, $CmdMidiInWindow); Start-Sleep -Milliseconds 800
    $mw = [IntPtr]::Zero
    foreach ($w in [VisualDriver]::ProcessTopWindows($script:Proc.Id, $false)) { if ($w -ne $script:H -and [E2eDriver]::TextOf($w) -like 'MIDI In*') { $mw = $w } }
    if ($mw -eq [IntPtr]::Zero) { throw 'the MIDI In window did not open' }
    $use = [IntPtr]::Zero; $skip = [IntPtr]::Zero
    foreach ($d in [VisualDriver]::Descendants($mw, $false)) {
        $t = [VisualDriver]::Txt($d)
        if ($t -like 'Use MIDI In*') { $use = $d } elseif ($t -like "Live notes skip the song*") { $skip = $d }
    }
    if ($use -eq [IntPtr]::Zero -or $skip -eq [IntPtr]::Zero) { throw 'MIDI In window boxes not found' }
    if ([VisualDriver]::CheckState($use) -eq 0) { [VisualDriver]::Click($use); Start-Sleep -Milliseconds 1200; Answer-Boxes 'MIDI In on' }
    $skipState = [VisualDriver]::CheckState($skip)
    $want = $(if ($mode -eq 'ticked') { 1 } else { 0 })
    if ($skipState -ne $want) { throw "'Live notes skip the song's queue' is $skipState, wanted $want" }
    [VisualDriver]::Close($mw); Start-Sleep -Milliseconds 400
    $live = Txt 'Live'
    if ($live -notmatch '^Live in') { throw "MIDI In is not on (label '$live')" }
    Info "  player pid $($script:Proc.Id): state '$s', output '$out', rate '$rate' $got ms, skip box $skipState, preserve queue $([int]$preserve), '$live'"
}
function Stop-Player {
    if ($script:Proc -and -not $script:Proc.HasExited) {
        [VisualDriver]::Close($script:H)
        if (-not $script:Proc.WaitForExit(15000)) { Info '  player did not close in 15 s; ending it'; $script:Proc.Kill(); [void]$script:Proc.WaitForExit(5000) }
    }
    $script:H = [IntPtr]::Zero
}
function Start-Timer([string]$csv, [int]$maxMs, [int]$quietMs, [string[]]$spec) {
    $p = Start-Process -FilePath $timer -ArgumentList (@('run', "`"$csv`"", $maxMs, $quietMs) + $spec) -PassThru -WindowStyle Hidden -RedirectStandardOutput "$csv.out"
    Start-Sleep -Milliseconds 300
    return $p
}
function Wait-Timer($p, [int]$ms, [string]$csv) { if (-not $p.WaitForExit($ms)) { $p.Kill(); [void]$p.WaitForExit(3000); Info '  SlTimer timed out; ended' }; Info ("  " + ((Get-Content "$csv.out" -ErrorAction SilentlyContinue) -join ' ')) }

# ------------------------------------------------------------------ analysis
$Results = New-Object System.Collections.ArrayList
function Analyse([string]$csv, [string]$evFile, [string]$run, [string]$mode, [double]$procMs, [string]$part) {
    $rows = @(Get-Content $csv | ForEach-Object { $c = $_ -split ','; [pscustomobject]@{ K = $c[0]; T = [double]$c[1]; V = [long]$c[2] } })
    $ev = @{}; foreach ($l in (Get-Content $evFile)) { $c = $l -split ','; $ev[$c[0]] = [double]$c[1] }
    $clk = @($rows | Where-Object K -eq 'clock')
    $T0 = $(if ($clk.Count) { $clk[0].T } else { -1 })
    $lastClk = $(if ($clk.Count) { $clk[-1].T } else { -1 })
    $recv = @{}; foreach ($r in ($rows | Where-Object K -eq 'recv')) { if (-not $recv.ContainsKey($r.V)) { $recv[$r.V] = $r.T } }
    foreach ($s in ($rows | Where-Object K -eq 'send')) {
        $t = $s.T; $got = $recv[$s.V]
        $delay = $(if ($got) { [math]::Round($got - $t, 1) } else { $null })
        $phase = 'stopped'; $backlog = $null; $expect = $null
        if ($T0 -ge 0 -and $t -ge $T0) {
            $phase = 'playing'
            if ($ev.ContainsKey('pause') -and $t -ge $ev['pause']) { $phase = 'after Pause pressed' }
            if ($ev.ContainsKey('stop') -and $t -ge $ev['stop']) { $phase = 'after Stop' }
            if ($phase -eq 'playing') {
                $tp = $t - $T0   # the song position the transport shows at the send (speed 1)
                $pos = 0.0       # how far the output had got at the send: the clocks, interpolated
                for ($i = 0; $i -lt $clk.Count; $i++) { if ($clk[$i].T -le $t) { $pos = $clk[$i].V; if ($i + 1 -lt $clk.Count) { $n = $clk[$i + 1]; $pos += ($t - $clk[$i].T) / [math]::Max(0.001, $n.T - $clk[$i].T) * ($n.V - $clk[$i].V) } } }
                $backlog = [math]::Round($tp - [math]::Min($pos, $tp), 1)
                for ($i = 0; $i -lt $clk.Count; $i++) {   # when the output reached the send's song position = the queue's tail at the send
                    if ($clk[$i].V -ge $tp) {
                        $a = $clk[$i].T
                        if ($i -gt 0) { $p = $clk[$i - 1]; $a = $p.T + ($tp - $p.V) / [math]::Max(0.001, $clk[$i].V - $p.V) * ($clk[$i].T - $p.T) }
                        $expect = [math]::Round([math]::Max(0, $a - $t), 1); break
                    }
                }
            }
        }
        $drainEnd = $(if ($phase -eq 'after Pause pressed' -and $lastClk -gt 0) { [math]::Round($lastClk - $t, 1) } else { $null })
        [void]$Results.Add([pscustomobject]@{ run = $run; mode = $mode; processing_ms = $procMs; part = $part; marker = $s.V; phase = $phase
            sent_after_play_ms = $(if ($T0 -ge 0) { [math]::Round($t - $T0, 0) } else { $null }); backlog_ms = $backlog; queue_tail_delay_ms = $expect
            measured_delay_ms = $delay; song_output_ended_after_ms = $drainEnd })
    }
    Info ("  {0}: {1} clocks, last song position {2} ms, markers sent {3}, received {4}, other messages {5}" -f $run, $clk.Count, $(if ($clk.Count) { $clk[-1].V } else { 0 }), @($rows | Where-Object K -eq 'send').Count, $recv.Count, (@($rows | Where-Object K -eq 'other')[0].V))
}

# ------------------------------------------------------------------ the runs
$n = 0
try {
    for ($rep = 1; $rep -le $Repeats; $rep++) {
        foreach ($pm in $ProcessingMs) {
            $order = $(if (($rep + [array]::IndexOf($ProcessingMs, $pm)) % 2) { $Modes } else { @($Modes[($Modes.Count - 1)..0]) })
            foreach ($mode in $order) {
                $n++; $tag = "r$rep-p$pm-$mode-main"; Info "run $tag"
                Start-Player $mode $pm $false $tag
                $csv = Join-Path $OutDir "$tag.csv"; $evf = Join-Path $OutDir "$tag-events.csv"
                $spec = @('S700:1', 'S1300:2') + @(0..6 | ForEach-Object { 'T{0}:{1}' -f (2000 + 3000 * $_), (10 + $_) })
                $p = Start-Timer $csv 120000 2500 $spec
                Start-Sleep -Milliseconds 2200
                "play,$(Now-Ms)" | Add-Content $evf; [VisualDriver]::Click((Ctl 'Play'))
                Info "  state after Play: $(Wait-State '^Play' 3000)"
                Wait-Timer $p 125000 $csv
                "stop,$(Now-Ms)" | Add-Content $evf; [VisualDriver]::Click((Ctl 'Stop')); Start-Sleep -Milliseconds 500
                Stop-Player
                Analyse $csv $evf $tag $mode $pm 'main'
                if ($NoPause) { continue }
                $tag = "r$rep-p$pm-$mode-pause"; Info "run $tag (preserve queue on Pause and Seek ticked)"
                Start-Player $mode $pm $true $tag
                $csv = Join-Path $OutDir "$tag.csv"; $evf = Join-Path $OutDir "$tag-events.csv"
                $p = Start-Timer $csv 60000 2500 @('T2000:30', 'T10400:31', 'T17000:32', 'T20500:33')
                Start-Sleep -Milliseconds 500
                $t0 = Now-Ms; "play,$t0" | Add-Content $evf; [VisualDriver]::Click((Ctl 'Play')); [void](Wait-State '^Play' 3000)
                while ((Now-Ms) -lt $t0 + 10000) { Start-Sleep -Milliseconds 20 }
                "pause,$(Now-Ms)" | Add-Content $evf; [VisualDriver]::Click((Ctl 'Play'))
                Start-Sleep -Milliseconds 300; Info "  state 0.3 s after Pause: $(Txt 'State')"
                while ((Now-Ms) -lt $t0 + 19000) { Start-Sleep -Milliseconds 50 }
                Info "  state before Stop: $(Txt 'State')"
                "stop,$(Now-Ms)" | Add-Content $evf; [VisualDriver]::Click((Ctl 'Stop'))
                Wait-Timer $p 65000 $csv
                Stop-Player
                Analyse $csv $evf $tag $mode $pm 'pause'
            }
        }
    }
} catch { Info "ERROR: $($_.Exception.Message)"; $script:Fails++ } finally { Stop-Player }

$Results | Export-Csv -NoTypeInformation -Path (Join-Path $OutDir 'results.csv')
$sum = $Results | Format-Table run, phase, marker, sent_after_play_ms, backlog_ms, queue_tail_delay_ms, measured_delay_ms, song_output_ended_after_ms -AutoSize | Out-String -Width 200
Set-Content -Path (Join-Path $OutDir 'summary.txt') -Value $sum
Write-Host $sum
if ($script:Fails) { Write-Host 'SLTIME: FAILED'; exit 1 } else { Write-Host 'SLTIME: DONE'; exit 0 }
