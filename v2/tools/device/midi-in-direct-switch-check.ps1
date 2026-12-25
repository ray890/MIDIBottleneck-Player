# MIDI In while the output path changes (the user's finding of 2026-10-31): loopMIDI Port as MIDI In, a real
# output (OmniMIDI), and the "Direct WinMM" box ticked and unticked while a lot of MIDI is arriving. Before the fix this
# crashed the player. Checks: the player survives every switch, live MIDI still arrives and is played after the switches,
# the loopMIDI input is released when the player closes, and a second player started afterwards receives MIDI again.
#
#   .\v2\tools\device\midi-in-direct-switch-check.ps1 -Exe <player> -Device OmniMIDI -AllowSound [-Switches 12] [-OutDir <dir>]
#   -Kill   end the first player with TerminateProcess while MIDI is arriving (the state a crash leaves) before the second start
#
# Safety: only "loopMIDI Port" is opened by the sender (LoopSender refuses every other name); the player's output is the device
# given with -Device and needs -AllowSound. Never a port named MS-1 ... MS-4. Runs on a hidden desktop; every player launch
# passes --position 3880,1133 (Internal Display) and --no-settings. Ends with MIDIIN-DIRECT: PASS or FAIL.
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$Exe,
    [string]$Device = 'OmniMIDI',
    [switch]$AllowSound,
    [int]$Switches = 12,
    [switch]$Kill,
    [string]$Sender = '',
    [string]$OutDir = '',
    [switch]$Inner
)
$ErrorActionPreference = 'Stop'; $ProgressPreference = 'SilentlyContinue'
. (Join-Path $PSScriptRoot '../nofocus.ps1')   # Start-ProcessNoFocus (window launches that do not take the focus)
$here = $PSScriptRoot
$repo = (Resolve-Path (Join-Path $here '..\..\..')).Path
if (-not $AllowSound) { throw 'This check plays live MIDI through a real output. Add -AllowSound.' }
if ($Device -match '^MS-\d') { throw 'Never the MS-1 ... MS-4 ports.' }
if (-not $OutDir) { $OutDir = Join-Path $repo ("v2\out\tool-data\windows-driver-bugs\midiin-direct-{0}" -f (Get-Date -Format 'HHmmss')) }
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$OutDir = (Resolve-Path $OutDir).Path
$Exe = (Resolve-Path -LiteralPath $Exe).Path
if (-not $Sender) { $Sender = Join-Path $repo 'v2\out\tool-data\windows-driver-bugs\tools\LoopSender.exe' }
if (-not (Test-Path $Sender)) { throw "LoopSender.exe not found: $Sender (compile v2\tools\device\LoopSender.cs, see its header)" }

if (-not $Inner) {
    $q = { param($s) "'" + ($s -replace "'", "''") + "'" }
    $a = "-Inner -AllowSound -Exe $(& $q $Exe) -Device $(& $q $Device) -Switches $Switches -Sender $(& $q $Sender) -OutDir $(& $q $OutDir)"
    if ($Kill) { $a += ' -Kill' }
    & (Join-Path $repo 'v2\tools\visual\run-hidden.ps1') -File $MyInvocation.MyCommand.Path -Arguments $a -LogFile (Join-Path $OutDir 'run.log') -WorkingDirectory $repo -TimeoutMinutes 10
    exit $LASTEXITCODE
}

Add-Type -Path (Join-Path $repo 'v2\tools\visual\VisualCapture.cs'), (Join-Path $repo 'v2\tools\visual\VisualDriver.cs'), (Join-Path $here 'E2eDriver.cs') -ReferencedAssemblies System.Drawing
[VisualDriver]::MakeDpiAware()

$script:Fails = New-Object System.Collections.ArrayList
$script:H = [IntPtr]::Zero
$script:Proc = $null
function Pass([string]$s) { Write-Host "PASS $s" }
function Fail([string]$s, [string]$why) { Write-Host "FAIL ${s}: $why"; [void]$script:Fails.Add("${s}: $why") }
function Check([string]$s, [bool]$ok, [string]$why = '') { if ($ok) { Pass $s } else { Fail $s $why } }
function Info([string]$s) { Write-Host "     $s" }
function Wait-Ms([int]$ms) { Start-Sleep -Milliseconds $ms }

$Id = @{ Output = 111; Kdmapi = 112; State = 113; Direct = 134; Live = 138 }
$Cmd = @{ MidiInOn = 0x20B0; MidiInDevice0 = 0x2100 }
function Ctl([string]$name) {
    foreach ($d in [VisualDriver]::Descendants($script:H, $false)) {
        if ([VisualDriver]::CtrlId($d) -eq $Id[$name] -and [VisualDriver]::Cls($d) -notmatch 'Caption') { return $d }
    }
    return [IntPtr]::Zero
}
function Txt([string]$name) { $c = Ctl $name; if ($c -eq [IntPtr]::Zero) { return '?' }; return ([VisualDriver]::Txt($c)).Trim() }
function Live-Figures {
    $t = Txt 'Live'
    $m = [regex]::Match($t, '^Live in: ([\d,]+) received, ([\d,]+) played, ([\d,]+) dropped')
    if (-not $m.Success) { return $null }
    return [pscustomobject]@{ R = [long]($m.Groups[1].Value -replace ',', ''); P = [long]($m.Groups[2].Value -replace ',', ''); D = [long]($m.Groups[3].Value -replace ',', ''); Text = $t }
}
function Live-Settled([int]$quietMs = 900, [int]$maxMs = 30000) {
    $sw = [Diagnostics.Stopwatch]::StartNew(); $last = $null; $lastChange = [Diagnostics.Stopwatch]::StartNew()
    while ($sw.ElapsedMilliseconds -lt $maxMs) {
        if (-not (Alive)) { return $null }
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
    $ErrorActionPreference = 'Continue'; $out = (& $Sender @a 2>&1 | Out-String).Trim(); $ErrorActionPreference = 'Stop'
    Info ("sender " + ($a -join ' ') + " -> " + $out)
    return [pscustomobject]@{ Ok = ($out -match 'LOOPSENDER-OK'); Text = $out }
}
function Alive { return ($script:Proc -ne $null -and -not $script:Proc.HasExited) }
function Unexpected-Windows([string]$where) {
    if (-not (Alive)) { return }
    foreach ($w in [VisualDriver]::ProcessTopWindows($script:Proc.Id, $true)) {
        if ($w -eq $script:H) { continue }
        Fail "$where : no unexpected window" ("$([E2eDriver]::Describe($w)); text: $([E2eDriver]::AllText($w))")
        [VisualDriver]::Close($w)
    }
}
function Start-Player {
    $a = @('--no-settings', '--stay-in-back', '--position', '3880,1133', '--auto-close-ms', '900000')
    $script:Proc = Start-ProcessNoFocus -FilePath $Exe -ArgumentList $a -PassThru
    $script:H = [VisualDriver]::WaitWindow($script:Proc.Id, [IntPtr]::Zero, 'MIDIBottleneckPlayerV2', '', 20000)
    if ($script:H -eq [IntPtr]::Zero) { throw 'the player main window did not appear' }
    Wait-Ms 1500
    $o = Ctl 'Output'
    $index = -1
    for ($i = 0; $i -lt [VisualDriver]::ComboCount($o); $i++) { if ([VisualDriver]::ComboItem($o, $i) -like "*$Device*") { $index = $i; break } }
    if ($index -lt 0) { throw "output '$Device' not in the list" }
    $name = [VisualDriver]::ComboItem($o, $index)
    if ($name -match '^MS-\d' -or $name -match 'loopMIDI') { throw "refusing output '$name'" }
    [VisualDriver]::ComboSelect($o, $index); Wait-Ms 800
    if ([VisualDriver]::CheckState((Ctl 'Kdmapi')) -ne 0) { throw 'KDMAPI is ticked' }
    if ([VisualDriver]::CheckState((Ctl 'Direct')) -ne 0) { throw 'Direct WinMM is ticked at the start (--no-settings)' }
    Info "player pid $($script:Proc.Id); output '$name'"
}
function Midi-In-On {
    [VisualDriver]::SysCommand($script:H, $Cmd.MidiInDevice0); Wait-Ms 600
    [VisualDriver]::SysCommand($script:H, $Cmd.MidiInOn); Wait-Ms 1500
}
function Responsive([string]$where) {
    if (-not (Alive)) { Fail "$where : player alive" "the player process ended (exit code $($script:Proc.ExitCode))"; return $false }
    $ms = [E2eDriver]::Ping($script:H, 3000)
    Check "$where : main window answers" ($ms -ge 0) 'the main window did not answer within 3000 ms'
    return ($ms -ge 0)
}
function Arrival-Check([string]$where) {
    $b = Live-Settled
    if (-not $b) { Fail "$where : live figures" "no 'Live in' figures (label '$(Txt 'Live')')"; return }
    $s = Run-Sender @('notes', '100', '200')
    $a = Live-Settled
    if (-not $a) { Fail "$where : live figures" 'gone after sending'; return }
    $dR = $a.R - $b.R; $dP = $a.P - $b.P; $dD = $a.D - $b.D
    Info "$where : received +$dR, played +$dP, dropped +$dD  [$($a.Text)]"
    Check "$where : 200 messages received" ($dR -eq 200) "received +$dR"
    Check "$where : received = played + dropped" ($dR -eq $dP + $dD) "played +$dP, dropped +$dD"
}

try {
    Write-Host ("midi-in-direct-switch-check: player {0}, output {1}, {2} switches; results in {3}" -f $Exe, $Device, $Switches, $OutDir)
    $pre = Run-Sender @('openin')
    Check 'before the player starts, the loopMIDI Port input is free' $pre.Ok $pre.Text

    Start-Player
    Midi-In-On
    $f = Live-Figures
    Check 'MIDI In is on' ($f -ne $null) "label '$(Txt 'Live')'"
    Arrival-Check 'before switching'

    # heavy input in the background (about 8,000 messages per second for 60 s at most), then switch Direct WinMM back and forth
    $flood = Start-Process -FilePath $Sender -ArgumentList @('notes', '240000', '4000') -PassThru -WindowStyle Hidden
    Wait-Ms 1000
    $direct = Ctl 'Direct'
    for ($i = 1; $i -le $Switches; $i++) {
        if (-not (Alive)) { break }
        [VisualDriver]::Click($direct)
        Wait-Ms 700
        $state = if (Alive) { [VisualDriver]::CheckState($direct) } else { -1 }
        Info ("switch {0}: Direct WinMM {1}; {2}" -f $i, $state, $(if (Alive) { Txt 'Live' } else { 'player gone' }))
        if (-not (Responsive "switch $i")) { break }
        Unexpected-Windows "switch $i"
    }
    if (-not $flood.HasExited) { $flood.Kill() }
    Check 'the player survived every switch under heavy input' (Alive) "the player ended (exit code $(if ($script:Proc.HasExited) { $script:Proc.ExitCode } else { '' }))"
    if (Alive) {
        Wait-Ms 1500
        Arrival-Check 'after switching'
        [VisualDriver]::Click($direct); Wait-Ms 1000
        Arrival-Check 'after one more switch'
    }

    if ($Kill -and (Alive)) {
        $flood = Start-Process -FilePath $Sender -ArgumentList @('notes', '40000', '4000') -PassThru -WindowStyle Hidden
        Wait-Ms 1500
        $script:Proc.Kill(); [void]$script:Proc.WaitForExit(5000)
        Info 'first player ended with TerminateProcess while MIDI was arriving (the state a crash leaves)'
        if (-not $flood.HasExited) { $flood.Kill() }
    }
    elseif (Alive) {
        [VisualDriver]::Close($script:H)
        if (-not $script:Proc.WaitForExit(15000)) { Fail 'player exits after WM_CLOSE' 'still running after 15 s'; $script:Proc.Kill() }
        else { Pass "player exits after WM_CLOSE (exit code $($script:Proc.ExitCode))" }
    }
    Wait-Ms 1000
    $r = Run-Sender @('openin')
    Check 'after the first player: the loopMIDI Port input is free again' $r.Ok $r.Text

    # the restart: a second player must receive live MIDI again
    Start-Player
    Midi-In-On
    Arrival-Check 'second player (standard WinMM)'
    [VisualDriver]::Click((Ctl 'Direct')); Wait-Ms 1000
    Arrival-Check 'second player (Direct WinMM ticked)'
    [VisualDriver]::Close($script:H)
    if (-not $script:Proc.WaitForExit(15000)) { Fail 'second player exits after WM_CLOSE' 'still running after 15 s'; $script:Proc.Kill() }
    else { Pass "second player exits (exit code $($script:Proc.ExitCode))" }
}
catch { Fail 'script' $_.Exception.Message }
finally {
    if ($script:Proc -and -not $script:Proc.HasExited) { $script:Proc.Kill() }
    # stop only the sender this script started itself ($flood), never other LoopSender processes
    if ($flood -and -not $flood.HasExited) { try { $flood.Kill() } catch { } }
}
if ($script:Fails.Count -eq 0) { Write-Host 'MIDIIN-DIRECT: PASS'; exit 0 }
Write-Host ("MIDIIN-DIRECT: FAIL ({0} problems)" -f $script:Fails.Count)
$script:Fails | ForEach-Object { Write-Host "  - $_" }
exit 1
