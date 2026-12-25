# Real-device checks of MIDI In on Windows with the virtual loopback port "loopMIDI Port" instead of a keyboard.
#
#   .\v2\tools\device\midi-in-loopback-check.ps1 -Part Main  -OutDir <dir>     checks (a)-(f): counts, flood, SysEx, clock, song + live, Stop
#   .\v2\tools\device\midi-in-loopback-check.ps1 -Part Warn  -OutDir <dir>     same device as In and Out: the Yes/No question (answered No)
#   .\v2\tools\device\midi-in-loopback-check.ps1 -Part Scale -Scale 100|200 -OutDir <dir>   the "Live in" label at an application scale
#   -Exe <player>   the player (default: the build)   -Visible: run on "Internal Display" instead of the hidden desktop
#
# Safety (rules 5 and 8): the player's OUTPUT is None in every part except Warn, where the loopback output is only CHOSEN (nothing
# is opened, MIDI In is not turned on) to see the question; the question is answered No. The only MIDI device ever opened (by
# LoopSender and by the player's MIDI In) is the one named exactly "loopMIDI Port". Runs on a hidden desktop, the player placed with --position
# 3880,1133 (inside Internal Display). The player is driven with window messages only (no mouse, no keyboard focus is used).
# NEEDS THE FOREGROUND AND THE REAL MOUSE: -Part Tip with -Visible only (project decision of 12-10, about test launches
# "stealing focus from my typing every time"). That part moves the real mouse cursor over the player's window on the real screen and
# is started without --stay-in-back, so it is never run while a person is at the PC; every other part runs on the hidden desktop
# (v2\tools\visual\run-hidden.ps1) and passes --stay-in-back.
# Ends with MIDIIN-LOOPBACK: PASS or FAIL.
[CmdletBinding()]
param(
    [ValidateSet('Main', 'Warn', 'Scale', 'Tip')][string]$Part = 'Main',
    [int]$Scale = 100,
    [string]$Exe = '',
    [string]$OutDir = '',
    [switch]$Visible,
    [switch]$Inner
)
$ErrorActionPreference = 'Stop'; $ProgressPreference = 'SilentlyContinue'
. (Join-Path $PSScriptRoot '../nofocus.ps1')   # Start-ProcessNoFocus (window launches that do not take the focus)
$here = $PSScriptRoot
$repo = (Resolve-Path (Join-Path $here '..\..\..')).Path
$work = Join-Path $repo 'v2\out\tool-data\P14-WINCHK'
if (-not $Exe) { $Exe = Join-Path $work 'build-x64\Release\midibn-win32.exe' }
if (-not $OutDir) { $OutDir = Join-Path $work ("run-{0}-{1}" -f $Part.ToLower(), (Get-Date -Format 'HHmmss')) }
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$OutDir = (Resolve-Path $OutDir).Path
$Exe = (Resolve-Path -LiteralPath $Exe).Path
$sender = Join-Path $work 'LoopSender.exe'
if (-not (Test-Path $sender)) { throw "LoopSender.exe not found: $sender (compile v2\tools\device\LoopSender.cs, see its header)" }

if (-not $Inner) {
    $q = { param($s) "'" + ($s -replace "'", "''") + "'" }
    $a = "-Inner -Part $Part -Scale $Scale -Exe $(& $q $Exe) -OutDir $(& $q $OutDir)"
    if ($Visible) { $ErrorActionPreference = 'Continue'; & powershell.exe -NoProfile -ExecutionPolicy Bypass -File $MyInvocation.MyCommand.Path -Inner -Part $Part -Scale $Scale -Exe $Exe -OutDir $OutDir -Visible 2>&1 | Tee-Object (Join-Path $OutDir 'run.log'); exit $LASTEXITCODE }
    & (Join-Path $repo 'v2\tools\visual\run-hidden.ps1') -File $MyInvocation.MyCommand.Path -Arguments $a -LogFile (Join-Path $OutDir 'run.log') -WorkingDirectory $repo -TimeoutMinutes 12
    exit $LASTEXITCODE
}

Add-Type -Path (Join-Path $repo 'v2\tools\visual\VisualCapture.cs'), (Join-Path $repo 'v2\tools\visual\VisualDriver.cs'), (Join-Path $here 'E2eDriver.cs') -ReferencedAssemblies System.Drawing
[VisualDriver]::MakeDpiAware()

$script:Fails = New-Object System.Collections.ArrayList
$script:Shot = 0
$script:H = [IntPtr]::Zero
$script:PlayerPid = 0
$script:Proc = $null
function Pass([string]$s) { Write-Host "PASS $s" }
function Fail([string]$s, [string]$why) { Write-Host "FAIL ${s}: $why"; [void]$script:Fails.Add("${s}: $why") }
function Check([string]$s, [bool]$ok, [string]$why = '') { if ($ok) { Pass $s } else { Fail $s $why } }
function Info([string]$s) { Write-Host "     $s" }
function Wait-Ms([int]$ms) { Start-Sleep -Milliseconds $ms }
function Snap([string]$name, [IntPtr]$h = [IntPtr]::Zero) {
    if ($h -eq [IntPtr]::Zero) { $h = $script:H }
    $script:Shot++
    $png = Join-Path $OutDir ('{0:00}-{1}.png' -f $script:Shot, ($name -replace '[^A-Za-z0-9_-]', '-'))
    try { [void][VisualDriver]::PopupShot($h, $png) } catch { $png = "(capture failed: $($_.Exception.Message))" }
    Info "picture: $png"
    return $png
}

# control ids (main_window.h; IdLiveState is the last one)
$Id = @{ Output = 111; Kdmapi = 112; State = 113; Queue = 114; QueueValue = 115; Overflow = 118; Rate = 120; ProcValue = 122; Timeline = 126; Play = 127; Stop = 128; Direct = 134; Live = 138 }
$Cmd = @{ MidiInOn = 0x20B0; MidiInDevice0 = 0x2100 }
function Ctl([string]$name) {
    foreach ($d in [VisualDriver]::Descendants($script:H, $false)) {
        if ([VisualDriver]::CtrlId($d) -eq $Id[$name] -and [VisualDriver]::Cls($d) -notmatch 'Caption') { return $d }
    }
    return [IntPtr]::Zero
}
function Txt([string]$name) { $c = Ctl $name; if ($c -eq [IntPtr]::Zero) { return '?' }; return ([VisualDriver]::Txt($c)).Trim() }

# "Live in: 1,234 received, 1,200 played, 34 dropped" -> @{R;P;D} or $null (label empty = MIDI In off)
function Live-Figures {
    $t = Txt 'Live'
    $m = [regex]::Match($t, '^Live in: ([\d,]+) received, ([\d,]+) played, ([\d,]+) dropped')
    if (-not $m.Success) { return $null }
    return [pscustomobject]@{ R = [long]($m.Groups[1].Value -replace ',', ''); P = [long]($m.Groups[2].Value -replace ',', ''); D = [long]($m.Groups[3].Value -replace ',', ''); Text = $t }
}
# waits until received has not changed for $quietMs (and for at least $minMs); returns the figures
function Live-Settled([int]$quietMs = 700, [int]$maxMs = 40000) {
    $sw = [Diagnostics.Stopwatch]::StartNew(); $last = $null; $lastChange = [Diagnostics.Stopwatch]::StartNew()
    while ($sw.ElapsedMilliseconds -lt $maxMs) {
        $f = Live-Figures
        if ($f) {
            $key = "$($f.R)/$($f.P)/$($f.D)"
            if ($key -ne $last) { $last = $key; $lastChange.Restart() }
            elseif ($lastChange.ElapsedMilliseconds -ge $quietMs) { return $f }
        }
        Wait-Ms 150
    }
    return (Live-Figures)
}
function Run-Sender([string[]]$a) {
    $ErrorActionPreference = 'Continue'; $out = & $sender @a 2>&1 | Out-String; $ErrorActionPreference = 'Stop'
    $out = $out.Trim()
    Info ("sender " + ($a -join ' ') + " -> " + $out)
    return [pscustomobject]@{ Ok = ($out -match 'LOOPSENDER-OK'); Text = $out }
}
# one experiment: send, wait, report the change in the figures
function Experiment([string]$name, [string[]]$senderArgs, [long]$expectReceived, [bool]$expectAllPlayed) {
    $b = Live-Settled 500 8000
    if (-not $b) { Fail $name 'no live figures (MIDI In is not on?)'; return $null }
    $s = Run-Sender $senderArgs
    if (-not $s.Ok) { Fail "$name sender" $s.Text; return $null }
    $a = Live-Settled 900
    $dR = $a.R - $b.R; $dP = $a.P - $b.P; $dD = $a.D - $b.D
    Info ("$name : received +$dR, played +$dP, dropped +$dD   [label: $($a.Text)]")
    Check "$name : received +$expectReceived" ($dR -eq $expectReceived) "received changed by $dR, expected $expectReceived"
    Check "$name : received = played + dropped (nothing silent)" ($dR -eq ($dP + $dD)) "received +$dR but played +$dP and dropped +$dD"
    if ($expectAllPlayed) { Check "$name : dropped 0" ($dD -eq 0) "dropped +$dD" }
    return [pscustomobject]@{ R = $dR; P = $dP; D = $dD; After = $a }
}

function Combo-IndexOf([IntPtr]$combo, [string]$text) {
    $n = [VisualDriver]::ComboCount($combo)
    for ($i = 0; $i -lt $n; $i++) { if ([VisualDriver]::ComboItem($combo, $i) -eq $text) { return $i } }
    return -1
}
function Set-Field([IntPtr]$field, [string]$text) {   # scrub field: Return starts typing, set the text, Return commits
    [VisualDriver]::Key($field, 0x0D); Wait-Ms 200
    [VisualDriver]::SetText($field, $text); Wait-Ms 100
    [VisualDriver]::Key($field, 0x0D); Wait-Ms 500
}

function Start-Player([int]$scale, [string[]]$extra = @()) {
    $a = @('--no-settings', '--position', '3880,1133', '--scale', [string]$scale, '--auto-close-ms', '1500000') + $extra
    if ($Part -ne 'Tip') { $a = @('--stay-in-back') + $a }   # never takes the keyboard; the Tip part is left as it was (see the top of this file)
    $a = $a | ForEach-Object { if ($_ -match '\s') { '"' + $_ + '"' } else { $_ } }   # paths with spaces
    $script:Proc = Start-ProcessNoFocus -FilePath $Exe -ArgumentList $a -PassThru
    $script:PlayerPid = $script:Proc.Id
    $script:H = [VisualDriver]::WaitWindow($script:PlayerPid, [IntPtr]::Zero, 'MIDIBottleneckPlayerV2', '', 20000)
    if ($script:H -eq [IntPtr]::Zero) { throw 'the player main window did not appear' }
    Wait-Ms 1500
    Info "player pid $($script:PlayerPid), window $([E2eDriver]::Describe($script:H))"
    # the output must be None before anything else (the player starts with the first real device selected)
    $o = Ctl 'Output'
    [VisualDriver]::ComboSelect($o, 0); Wait-Ms 500
    Assert-NoneOutput
}
function Assert-NoneOutput {
    $o = Ctl 'Output'; $k = Ctl 'Kdmapi'; $d = Ctl 'Direct'
    $sel = [VisualDriver]::ComboSel($o)
    $item = if ($sel -ge 0) { [VisualDriver]::ComboItem($o, $sel) } else { '(none)' }
    if ($item -ne 'None' -or [VisualDriver]::CheckState($k) -ne 0 -or [VisualDriver]::CheckState($d) -ne 0) { throw "OUTPUT GATE: output is '$item', KDMAPI $([VisualDriver]::CheckState($k)), Direct $([VisualDriver]::CheckState($d)); not turning MIDI In on" }
}
function Stop-Player {
    if ($script:Proc -and -not $script:Proc.HasExited) {
        if ($script:H -ne [IntPtr]::Zero) { [VisualDriver]::Close($script:H) }
        if (-not $script:Proc.WaitForExit(10000)) { Fail 'player exits after WM_CLOSE' 'still running after 10 s; killing it'; $script:Proc.Kill(); $script:Proc.WaitForExit(5000) | Out-Null }
        else { Pass "player exits after WM_CLOSE (exit code $($script:Proc.ExitCode))" }
    }
    $script:H = [IntPtr]::Zero
}
function Midi-In-On {
    Assert-NoneOutput
    [VisualDriver]::SysCommand($script:H, $Cmd.MidiInDevice0); Wait-Ms 600     # tick the first input ("loopMIDI Port", checked below)
    [VisualDriver]::SysCommand($script:H, $Cmd.MidiInOn); Wait-Ms 1200
}
function Midi-In-Off { [VisualDriver]::SysCommand($script:H, $Cmd.MidiInOn); Wait-Ms 800 }
function Released-Check([string]$where) {
    $r = Run-Sender @('openin')
    Check "$where : loopMIDI Port input is free again" $r.Ok $r.Text
    $r = Run-Sender @('open')
    Check "$where : loopMIDI Port output opens" $r.Ok $r.Text
}
function Unexpected-Windows([string]$where) {
    foreach ($w in [VisualDriver]::ProcessTopWindows($script:PlayerPid, $true)) {
        if ($w -eq $script:H) { continue }
        Fail "$where : no unexpected window" ("$([E2eDriver]::Describe($w)); text: $([E2eDriver]::AllText($w))")
        [void](Snap "unexpected-$where" $w)
    }
}

try {
    Write-Host ("midi-in-loopback-check: part {0}, scale {1}, player {2}; results in {3}" -f $Part, $Scale, $Exe, $OutDir)
    $l = & $sender list | Out-String
    Info ("devices (names only):`n" + $l.Trim())
    if ($l -notmatch 'in\s+\d+: loopMIDI Port') { throw 'the input "loopMIDI Port" does not exist' }
    $inNames = @(($l -split "`n") | Where-Object { $_ -match '^in\s' })
    Check 'the first (only) MIDI input is "loopMIDI Port"' ($inNames.Count -ge 1 -and $inNames[0] -match 'in\s+0: loopMIDI Port') "inputs: $($inNames -join '; ')"
    $pre = Run-Sender @('openin')
    Check 'before the player starts, the loopMIDI Port input is free' $pre.Ok $pre.Text

    if ($Part -eq 'Main') {
        Start-Player 100 @('--open', (Join-Path $work 'tune.mid'))
        $ids = foreach ($d in [VisualDriver]::Descendants($script:H, $false)) { '{0}:{1}' -f [VisualDriver]::CtrlId($d), [VisualDriver]::Cls($d) }
        Info ("control ids: " + (($ids | Where-Object { $_ -notmatch '^(0|-1):' }) -join ' '))
        Check 'the Live label has id 138 and the Queue box 114' ((Ctl 'Queue') -ne [IntPtr]::Zero -and (Ctl 'Live') -ne [IntPtr]::Zero) 'a control id is not where the tools expect it'
        $o = Ctl 'Output'
        Info ("output list: " + ((0..([VisualDriver]::ComboCount($o) - 1) | ForEach-Object { [VisualDriver]::ComboItem($o, $_) }) -join ' | '))
        Check 'the song is loaded' ((Txt 'State') -ne '?') 'no state label'

        Midi-In-On
        $f = Live-Figures
        Check 'MIDI In on: "Live in: 0 received, 0 played, 0 dropped"' ($f -and $f.R -eq 0 -and $f.P -eq 0 -and $f.D -eq 0) "label is '$(Txt 'Live')'"
        [void](Snap '1-midi-in-on-empty')
        Unexpected-Windows 'MIDI In on'

        # (a) 200 note on/off pairs = 400 messages at 50 pairs per second
        [void](Experiment '(a) 200 note pairs, 50 per second' @('notes', '200', '50') 400 $true)
        [void](Snap '2-after-200-pairs')

        # (c) SysEx
        [void](Experiment '(c) SysEx 20 bytes in one piece' @('sysex', '20') 1 $true)
        [void](Experiment '(c) SysEx 300 bytes in one piece' @('sysex', '300') 1 $true)

        # (d) clock and active sensing: ignored, not received
        $b = Live-Settled 500 8000
        [void](Run-Sender @('clock', '100')); [void](Run-Sender @('sensing', '100'))
        $a = Live-Settled 900
        Check '(d) 100 clock + 100 active-sensing messages: received unchanged (counted as ignored)' ($a.R -eq $b.R -and $a.P -eq $b.P -and $a.D -eq $b.D) "figures changed: $($b.Text) -> $($a.Text)"
        [void](Experiment '(d) mix: 50 note pairs with clock/sensing between' @('mix', '50') 100 $true)

        # (b) flood, first with no processing limit, then with queue limit 10 and a low Events/sec model
        $fl = Experiment '(b0) flood 20,000 messages, no limits' @('flood', '20000') 20000 $false
        [void](Snap '3-after-flood-no-limit')
        $q = Ctl 'Queue'
        [VisualDriver]::Click($q); Wait-Ms 700
        Set-Field (Ctl 'QueueValue') '10'
        $rate = Ctl 'Rate'
        $ri = Combo-IndexOf $rate 'Events per second'
        Info ("Rate model combo: " + ((0..([VisualDriver]::ComboCount($rate) - 1) | ForEach-Object { [VisualDriver]::ComboItem($rate, $_) }) -join ' | ') + "; Events per second = index $ri")
        [VisualDriver]::ComboSelect($rate, $ri); Wait-Ms 800
        Set-Field (Ctl 'ProcValue') '1000'
        Info ("queue limit ticked: $([VisualDriver]::CheckState($q)); queue value text: " + ([VisualDriver]::Txt((Ctl 'QueueValue'))) + "; events/s text: " + ([VisualDriver]::Txt((Ctl 'ProcValue'))))
        Wait-Ms 1500
        $fl = Experiment '(b) flood 20,000 messages, queue limit 10, 1000 events/s' @('flood', '20000') 20000 $false
        if ($fl) { Check '(b) the limits did drop messages (dropped > 0)' ($fl.D -gt 0) "dropped +$($fl.D)" }
        [void](Snap '4-after-flood-queue-limit-10')
        # tooltip (best effort): lost at the input, waiting, lag, ignored counts
        Add-Type -MemberDefinition '[DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, int m, IntPtr w, IntPtr l);' -Name Win -Namespace Native -ErrorAction SilentlyContinue
        [VisualDriver]::PostPoint((Ctl 'Live'), 0x0200, 20, 6); Wait-Ms 700
        foreach ($t in @([VisualDriver]::ProcessTopWindows($script:PlayerPid, $false) | Where-Object { [VisualDriver]::Cls($_) -like 'tooltips_class32*' })) { [void][Native.Win]::PostMessage($t, 0x0422, [IntPtr]::Zero, [IntPtr]::Zero) }   # TTM_POPUP
        Wait-Ms 1000
        $tips = @([VisualDriver]::ProcessTopWindows($script:PlayerPid, $true) | Where-Object { [VisualDriver]::Cls($_) -like 'tooltips_class32*' })
        Info ("tooltip windows visible: $($tips.Count)")
        foreach ($t in $tips) { [void](Snap 'tooltip-of-live-figures' $t) }

        # back to unlimited
        [VisualDriver]::Click($q); Wait-Ms 700
        [VisualDriver]::ComboSelect($rate, 0); Wait-Ms 800
        Check 'queue limit and rate model cleared' ([VisualDriver]::CheckState($q) -eq 0 -and [VisualDriver]::ComboSel($rate) -eq 0) 'not cleared'
        Wait-Ms 1000

        # (e) a song plays to None while MIDI In is on
        Assert-NoneOutput
        [VisualDriver]::Click((Ctl 'Play')); Wait-Ms 2500
        Check '(e) the song is Playing' ((Txt 'State') -eq 'Playing') "state is '$(Txt 'State')'"
        $tl = Ctl 'Timeline'
        $h1 = [E2eDriver]::RegionHash($script:H, $tl); Wait-Ms 1500; $h2 = [E2eDriver]::RegionHash($script:H, $tl)
        Check '(e) the timeline moves' ($h1 -ne $h2) 'the timeline picture did not change in 1.5 s'
        $e = Experiment '(e) 200 note pairs while the song plays' @('notes', '200', '50') 400 $true
        Check '(e) the song is still Playing after the live notes' ((Txt 'State') -eq 'Playing') "state is '$(Txt 'State')'"
        [void](Snap '5-song-playing-with-midi-in')
        $h3 = [E2eDriver]::RegionHash($script:H, $tl); Wait-Ms 1200; $h4 = [E2eDriver]::RegionHash($script:H, $tl)
        Check '(e) the timeline still moves' ($h3 -ne $h4) 'the timeline stood still'

        # (f) Stop with MIDI In on
        [VisualDriver]::Click((Ctl 'Stop')); Wait-Ms 1500
        Check '(f) state is Stopped' ((Txt 'State') -eq 'Stopped') "state is '$(Txt 'State')'"
        Check '(f) the Live figures are still shown after Stop' ($null -ne (Live-Figures)) 'label empty'
        [void](Experiment '(f) 100 note pairs after Stop (output stays open)' @('notes', '100', '50') 200 $true)
        [void](Snap '6-stopped-live-still-plays')
        Unexpected-Windows 'after Stop'

        # MIDI In off, then close
        Midi-In-Off
        Check 'MIDI In off: the Live label is empty' ((Txt 'Live') -eq '') "label is '$(Txt 'Live')'"
        [void](Snap '7-midi-in-off')
        Stop-Player
        Released-Check 'after closing the player (MIDI In was off)'
    }

    if ($Part -eq 'Warn') {
        Start-Player 100
        $o = Ctl 'Output'
        $li = Combo-IndexOf $o 'loopMIDI Port'
        Check 'the output list offers "loopMIDI Port"' ($li -ge 0) 'not in the list'
        [VisualDriver]::SysCommand($script:H, $Cmd.MidiInDevice0); Wait-Ms 600
        [VisualDriver]::ComboSelect($o, $li); Wait-Ms 700
        Info ("output is now: " + [VisualDriver]::ComboItem($o, [VisualDriver]::ComboSel($o)) + " (chosen only to see the question; MIDI In is still off, nothing is opened)")
        $known = @{}; foreach ($w in [VisualDriver]::ProcessTopWindows($script:PlayerPid, $true)) { $known[$w.ToInt64()] = $true }
        [VisualDriver]::SysCommand($script:H, $Cmd.MidiInOn)
        $dlg = [IntPtr]::Zero; $sw = [Diagnostics.Stopwatch]::StartNew()
        while ($dlg -eq [IntPtr]::Zero -and $sw.ElapsedMilliseconds -lt 8000) {
            foreach ($w in [VisualDriver]::ProcessTopWindows($script:PlayerPid, $true)) { if (-not $known.ContainsKey($w.ToInt64())) { $dlg = $w; break } }
            if ($dlg -eq [IntPtr]::Zero) { Wait-Ms 100 }
        }
        Check 'the Yes/No question appears' ($dlg -ne [IntPtr]::Zero) 'no new window within 8 s'
        if ($dlg -ne [IntPtr]::Zero) {
            Wait-Ms 600
            Info ("dialog: " + [E2eDriver]::Describe($dlg) + "; text: " + [E2eDriver]::AllText($dlg))
            [void](Snap 'same-device-question' $dlg)
            $btnNo = [VisualDriver]::Find($dlg, 'Button', '', 7)   # IDNO
            $btnYes = [VisualDriver]::Find($dlg, 'Button', '', 6)
            Check 'the question has Yes and No buttons' ($btnNo -ne [IntPtr]::Zero -and $btnYes -ne [IntPtr]::Zero) 'a button was not found'
            # the default button (the one with BS_DEFPUSHBUTTON) must be No
            $style = [E2eDriver]::Describe($btnNo)
            Info ("No button: $style; Yes button: $([E2eDriver]::Describe($btnYes))")
            [VisualDriver]::Click($btnNo)       # answer No (never Yes)
            Check 'the question closes after No' ([E2eDriver]::WaitGone($dlg, 5000)) 'still open'
        }
        Wait-Ms 800
        Check 'after No: MIDI In is not on (no Live label)' ((Txt 'Live') -eq '') "label is '$(Txt 'Live')'"
        [void](Snap 'after-answering-no')
        [VisualDriver]::ComboSelect($o, 0); Wait-Ms 500      # back to None
        Assert-NoneOutput
        Stop-Player
        Released-Check 'after the question (answered No)'
    }

    if ($Part -eq 'Tip') {
        # Visible run (needs -Visible): hover over the "Live in" label with the real cursor (saved and restored) and photograph the screen region.
        Add-Type -TypeDefinition 'using System; using System.Runtime.InteropServices; public static class Cur2 { [StructLayout(LayoutKind.Sequential)] public struct PT { public int X, Y; } [DllImport("user32.dll")] public static extern bool GetCursorPos(out PT p); [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y); }' -ErrorAction SilentlyContinue
        Start-Player 100
        Midi-In-On
        [void](Run-Sender @('notes', '20', '50'))
        [void](Run-Sender @('clock', '120')); [void](Run-Sender @('sensing', '80'))
        $f = Live-Settled 700
        Info "figures: $($f.Text)"
        $lr = [VisualDriver]::Rect((Ctl 'Live'))
        $saved = New-Object Cur2+PT; [void][Cur2]::GetCursorPos([ref]$saved)
        $cx = [int](($lr[0] + $lr[2]) / 2); $cy = [int](($lr[1] + $lr[3]) / 2)
        for ($dx = -60; $dx -le 60; $dx += 12) { [void][Cur2]::SetCursorPos($cx + $dx, $cy); Wait-Ms 60 }   # several small moves so that Windows sees the mouse over the label
        Wait-Ms 3000
        $wr = [VisualDriver]::Rect($script:H)
        [VisualDriver]::ScreenGrab($wr[0], $wr[1], ($wr[2] - $wr[0]) + 40, ($wr[3] - $wr[1]) + 60, (Join-Path $OutDir 'tooltip-screen.png'))   # the player's region only
        Info "picture: $(Join-Path $OutDir 'tooltip-screen.png') (the tooltip is near the label)"
        # control experiment: the same hover over "Reset stats" (a control that has a tooltip) shows whether this method can show a tooltip at all
        $rr = $null; foreach ($d in [VisualDriver]::Descendants($script:H, $false)) { if ([VisualDriver]::CtrlId($d) -eq 132 -and [VisualDriver]::Cls($d) -eq 'Button') { $rr = [VisualDriver]::Rect($d) } }
        if ($rr) {
            $cx = [int](($rr[0] + $rr[2]) / 2); $cy = [int](($rr[1] + $rr[3]) / 2)
            for ($dx = -20; $dx -le 20; $dx += 5) { [void][Cur2]::SetCursorPos($cx + $dx, $cy); Wait-Ms 60 }
            Wait-Ms 3000
            [VisualDriver]::ScreenGrab($wr[0], $wr[1], ($wr[2] - $wr[0]) + 40, ($wr[3] - $wr[1]) + 60, (Join-Path $OutDir 'tooltip-control-reset-button.png'))
            Info "picture: $(Join-Path $OutDir 'tooltip-control-reset-button.png')"
        }
        [void][Cur2]::SetCursorPos($saved.X, $saved.Y)
        Midi-In-Off
        Stop-Player
        Released-Check 'tooltip run done'
    }

    if ($Part -eq 'Scale') {
        Start-Player $Scale
        $r = [VisualDriver]::ClientSize($script:H)
        Info ("client size $($r[0]) x $($r[1]); window rect " + (([VisualDriver]::Rect($script:H)) -join ','))
        Midi-In-On
        [void](Snap "scale$Scale-live-empty")
        [void](Experiment "scale $Scale : 200 pairs" @('notes', '200', '100') 400 $true)
        [void](Experiment "scale $Scale : flood 20,000" @('flood', '20000') 20000 $false)
        $lab = Ctl 'Live'
        $lr = [VisualDriver]::Rect($lab); $st = [VisualDriver]::Rect((Ctl 'State'))
        Info ("Live label rect $($lr -join ','); state label rect $($st -join ','); text '$(Txt 'Live')'")
        $png = Snap "scale$Scale-live-big-numbers"
        # width the text needs against the room the label has
        Add-Type -AssemblyName System.Windows.Forms
        $font = [System.Drawing.SystemFonts]::MessageBoxFont
        $needed = [System.Windows.Forms.TextRenderer]::MeasureText((Txt 'Live'), $font).Width * [VisualDriver]::SystemDpi() / 96 * $Scale / 100
        Info ("estimated text width $([int]$needed) px, label width $($lr[2] - $lr[0]) px (an estimate: the real font is read from the picture)")
        # the narrowest window the player allows (client width 416 at 100 %, times the scale)
        $cs = [VisualDriver]::ClientSize($script:H)
        [VisualDriver]::SetClientSize($script:H, [int](416 * $Scale / 100), $cs[1]); Wait-Ms 1500
        $cs2 = [VisualDriver]::ClientSize($script:H)
        $lr = [VisualDriver]::Rect((Ctl 'Live')); $st = [VisualDriver]::Rect((Ctl 'State'))
        Info ("narrowest: client $($cs2[0]) x $($cs2[1]); Live label rect $($lr -join ','); state label rect $($st -join ','); text '$(Txt 'Live')'")
        [void](Snap "scale$Scale-live-narrowest")
        Midi-In-Off
        Stop-Player
        Released-Check "scale $Scale done"
    }
}
catch {
    Fail 'run' ("exception: " + $_.Exception.Message + " @ " + $_.InvocationInfo.ScriptLineNumber)
    try { [void](Snap 'exception-state') } catch { }
}
finally {
    try {
        if ($script:Proc -and -not $script:Proc.HasExited) {
            # make sure MIDI In is off and the player ends
            try { if ($script:H -ne [IntPtr]::Zero) { [VisualDriver]::Close($script:H) } } catch { }
            if (-not $script:Proc.WaitForExit(8000)) { $script:Proc.Kill() }
        }
    } catch { }
}
if ($script:Fails.Count -eq 0) { Write-Host 'MIDIIN-LOOPBACK: PASS'; exit 0 }
Write-Host ("MIDIIN-LOOPBACK: FAIL ({0})" -f $script:Fails.Count); $script:Fails | ForEach-Object { Write-Host "  - $_" }; exit 1


