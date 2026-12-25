# FM-1 baseline: how many MIDI messages per second the M-VAVE FM-1 takes from the Windows player's engine, for each
# Windows send mode, and what the computer can (and cannot) tell about lost messages. Run it once per firmware
# (FM1 Open V14 now; V15 and V16 after you flash them yourself; later the custom firmware) with the same settings, and
# compare the "history" file. This script flashes nothing and changes no setting, driver or audio device.
#
# Send modes of the Windows player and whether they reach the FM-1:
#   winmm         normal WinMM (Windows' own MIDI service, midiOutShortMsg): the FM-1's usual path. Measured.
#   winmm-direct  Direct WinMM (the "Direct WinMM" box): talks to an installed synthesizer driver directly. Windows' own
#                 driver for USB MIDI devices cannot be driven that way, so for the FM-1 this mode is normally not
#                 available; the script asks the measuring tool and skips it, saying why.
#   kdmapi        goes to OmniMIDI (a software synthesizer), never to the FM-1: not measured.
#   Direct USB (WinUSB) exists only in the private player and needs the FM-1's driver switched to WinUSB by you (Zadig);
#                 the measuring tool has no such output: not measured. On Android, "USB sending" (Honest, Adaptive, Large
#                 batches, Classic) is measured on the phone, not by this script.
#
# What is measured for each mode (all with silent messages: controllers 20..31, which the MIDI standard leaves undefined,
# so the synthesizer makes no sound), through the same engine as the player (midibn-device-measure):
#   1. the raw rate: the player's output object sends as fast as it can for 2 s (3 times);
#   2. playback at each rate in -Rates (events per second, -Seconds long each): the delivered rate and how late the end
#      came. "Kept up" = the last message went out within 0.25 s of its time;
#   3. an over-capacity file (-OverRate events per second, 5 s): the highest rate the mode sustains with this device.
#   4. the loss probe (unless -SkipLossProbe): silent traffic at about twice the measured rate plus an audible pulse
#      (one note every 0.25 s) and 2 s of silence at the end. You listen and answer the question the script asks.
#
# Loss, honestly: with the stock firmware the computer CANNOT count what the FM-1 lost. A USB MIDI device has no way
# to report it. What the computer sees: whether a send failed, and how fast sends were accepted. When the device makes
# the computer wait while its input is full (the USB "not ready yet" answer), sending simply slows down to the
# device's real speed and nothing is lost. When a device accepts messages and then throws some away, sending looks
# FASTER than the device can play, and only listening shows it (missing pulses, a note left sounding). The script
# flags a mode whose sustained rate is far above the playback rate it could keep up with. Counting losses exactly needs
# the custom firmware's received-message counters (see v2/docs/FM1_CUSTOM_FIRMWARE.md).
#
# Usage (from the repository root, Windows PowerShell; close the player and anything else using the FM-1 first):
#   .\v2\tools\fm1\fm1-baseline.ps1 -ListDevices
#   .\v2\tools\fm1\fm1-baseline.ps1 -DeviceName "FM-1" -Firmware "FM1 Open V14"
#   .\v2\tools\fm1\fm1-baseline.ps1 -DryRun                     # the whole script on output None: no device, no sound
# Results: v2\out\tool-data\fm1\baseline\<time stamp>\summary.md and runs.csv, plus one line per measurement appended to
# v2\out\tool-data\fm1\baseline-history.csv (firmware, mode, figures), so firmware versions can be compared. Not committed.
# Time: about 3 to 5 minutes per mode with the default settings.
param(
    [string]$DeviceName = '',
    [string]$Firmware = '',
    [string[]]$Modes = @('winmm', 'winmm-direct'),
    [int[]]$Rates = @(2000, 4000, 6000, 8000, 9000, 10000, 12000, 16000),
    [double]$Seconds = 10,
    [int]$OverRate = 50000,
    [string]$Exe = '',
    [string]$OutDir = '',
    [switch]$DryRun,
    [switch]$SkipLossProbe,
    [switch]$NoPrompt,
    [switch]$ListDevices,
    [int]$TimeoutSeconds = 240
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
if (-not $Exe) { $Exe = Join-Path $root 'v2\out\builds\build-x64\Release\midibn-device-measure.exe' }
if (-not $OutDir) { $OutDir = Join-Path $root 'v2\out\tool-data\fm1' }
if (-not (Test-Path $Exe)) { throw "Measuring tool not found: $Exe (build it with v2\tools\build-player.ps1, or pass -Exe)" }
if ($ListDevices) { & $Exe devices; return }
if ($DryRun) { $Modes = @('null'); if (-not $Firmware) { $Firmware = 'dry run (output None)' } }
elseif (-not $DeviceName -or -not $Firmware) { throw 'Give -DeviceName (see -ListDevices) and -Firmware (for example "FM1 Open V14").' }
if (-not ('Fm1Fixtures' -as [type])) { Add-Type -Path (Join-Path $PSScriptRoot 'Fm1Fixtures.cs') }
$inv = [Globalization.CultureInfo]::InvariantCulture

$stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
$runDir = Join-Path $OutDir "baseline\$stamp"
$fixDir = Join-Path $OutDir 'fixtures'
New-Item -ItemType Directory -Force $runDir, $fixDir | Out-Null
$rows = New-Object System.Collections.Generic.List[object]
$notes = New-Object System.Collections.Generic.List[string]

function Invoke-Tool([string[]]$ToolArgs, [string]$Name) {
    $log = Join-Path $runDir "$Name.txt"
    $quoted = $ToolArgs | ForEach-Object { if ($_ -match '\s') { '"' + $_ + '"' } else { $_ } }
    $p = Start-Process -FilePath $Exe -ArgumentList $quoted -NoNewWindow -PassThru -RedirectStandardOutput $log -RedirectStandardError "$log.err"
    if (-not $p.WaitForExit($TimeoutSeconds * 1000)) { $p.Kill(); throw "The measuring tool did not finish within $TimeoutSeconds s (stopped): $Name" }
    return $log
}
function Read-Keys([string]$Path) {
    $h = @{}
    foreach ($l in Get-Content $Path) { $i = $l.IndexOf('='); if ($i -gt 0) { $h[$l.Substring(0, $i)] = $l.Substring($i + 1) } }
    return $h
}
function Get-Fixture([int]$Rate, [double]$Len) {
    $f = Join-Path $fixDir ("silent-uniform-{0}eps-{1}s.mid" -f $Rate, $Len)
    if (-not (Test-Path $f)) { [void](Invoke-Tool @('gen', $f, 'uniform', "$Rate", $Len.ToString($inv)) "gen-$Rate") }
    return $f
}
function Measure-Play([string]$Mode, [string]$Fixture, [string]$Label, [double]$RequestedRate) {
    $dir = Join-Path $runDir $Label
    New-Item -ItemType Directory -Force $dir | Out-Null
    $a = @('run', '--output', $Mode, '--fixture', $Fixture, '--out', $dir, '--label', $Label, '--repeats', '1', '--warm', '0', '--instr', 'count')
    if ($Mode -ne 'null') { $a += @('--device-name', $DeviceName) }
    [void](Invoke-Tool $a "tool-$Label")
    $rf = Get-ChildItem $dir -Filter '*.run.txt' | Select-Object -First 1
    if (-not $rf) { return [pscustomobject]@{ firmware = $Firmware; mode = $Mode; test = $Label; requested_eps = $RequestedRate; delivered_eps = ''; late_end_s = ''; max_lag_ms = ''; kept_up = 'no run file'; failed = 'yes' } }
    $r = Read-Keys $rf.FullName
    $eps = [double]::Parse($r['throughput_first_to_last_send_meps'], $inv) * 1e6
    $late = ([double]::Parse($r['ended_ms'], $inv) - [double]::Parse($r['fixture_duration_ms'], $inv)) / 1000.0
    return [pscustomobject]@{
        firmware = $Firmware; mode = $Mode; test = $Label; requested_eps = $RequestedRate
        delivered_eps = [Math]::Round($eps); late_end_s = [Math]::Round([Math]::Max(0, $late), 2)
        max_lag_ms = [Math]::Round([double]::Parse($r['engine_max_lag_us'], $inv) / 1000.0, 1)
        kept_up = $(if ($late -le 0.25) { 'yes' } else { 'no' }); failed = $r['playback_failed'] }
}

# Which modes can reach the device at all.
$devText = Get-Content (Invoke-Tool @('devices') 'devices')
foreach ($mode in @($Modes)) {
    if ($mode -eq 'winmm-direct') {
        $idx = [Array]::FindIndex([string[]]$devText, [Predicate[string]] { param($l) $l -match "^device \d+ name=$([regex]::Escape($DeviceName))$" })
        if ($idx -lt 0 -or $devText[$idx + 1] -notmatch 'direct=yes') {
            $why = if ($idx -ge 0) { $devText[$idx + 1].Trim() } else { 'device not listed' }
            $notes.Add("Direct WinMM skipped: $why")
            $Modes = @($Modes | Where-Object { $_ -ne 'winmm-direct' })
        }
    }
}

foreach ($mode in $Modes) {
    Write-Host "== $mode"
    $raw = Get-Content (Invoke-Tool (@('raw', '--output', $mode, '--layer', 'output', '--seconds', '2', '--repeats', '3') + $(if ($mode -ne 'null') { @('--device-name', $DeviceName) } else { @() })) "raw-$mode")
    $rawLine = $raw | Where-Object { $_ -like 'RAW *' } | Select-Object -First 1
    $rawEps = if ($rawLine -match 'meps=([\d.,]+)') { ($Matches[1].Split(',') | ForEach-Object { [double]::Parse($_, $inv) * 1e6 } | Sort-Object)[1] } else { 0 }
    $rows.Add([pscustomobject]@{ firmware = $Firmware; mode = $mode; test = 'raw 2 s (median of 3)'; requested_eps = 'as fast as possible'; delivered_eps = [Math]::Round($rawEps); late_end_s = ''; max_lag_ms = ''; kept_up = ''; failed = '' })
    foreach ($rate in $Rates) {
        Write-Host "   $rate events per second"
        $rows.Add((Measure-Play $mode (Get-Fixture $rate $Seconds) ("$mode-$rate") $rate))
    }
    Write-Host "   over capacity ($OverRate events per second)"
    $over = Measure-Play $mode (Get-Fixture $OverRate 5) ("$mode-over") $OverRate
    $rows.Add($over)
    $keptUp = @($rows | Where-Object { $_.mode -eq $mode -and $_.kept_up -eq 'yes' } | ForEach-Object { [double]$_.requested_eps } | Sort-Object)
    $bestKept = if ($keptUp.Count) { $keptUp[-1] } else { 0 }
    if ($bestKept -gt 0 -and $over.delivered_eps -ne '' -and [double]$over.delivered_eps -gt 3 * $bestKept -and $mode -ne 'null') {
        $notes.Add("$($mode): sends were accepted at $($over.delivered_eps) events per second, more than 3 times the highest rate that played on time ($bestKept). Messages may be queued in Windows or lost in the device: listen to the loss probe.")
    }
    if (-not $SkipLossProbe) {
        $filler = [int]([Math]::Max(2000, [Math]::Min(2 * [Math]::Max($bestKept, [double]$over.delivered_eps), 40000)))
        $lp = Join-Path $fixDir ("loss-probe-{0}eps-20s.mid" -f $filler)
        if (-not (Test-Path $lp)) { [void][Fm1Fixtures]::LossProbe($lp, $filler, 20) }
        Write-Host "   loss probe: listen to the FM-1 now (a short note every 0.25 s for 20 s, then silence)"
        $row = Measure-Play $mode $lp ("$mode-lossprobe") $filler
        $heard = 'not asked'
        if (-not $NoPrompt -and $mode -ne 'null') {
            $heard = Read-Host 'Were pulses missing, or did a note keep sounding after the end? (y = yes / n = no / ? = not sure)'
        }
        $row.kept_up = "$($row.kept_up); heard loss: $heard"
        $rows.Add($row)
    }
}

$rows | Export-Csv -NoTypeInformation -Encoding UTF8 (Join-Path $runDir 'runs.csv')
$hist = Join-Path $OutDir 'baseline-history.csv'
$rows | Select-Object @{ n = 'when'; e = { $stamp } }, @{ n = 'device'; e = { if ($DryRun) { 'none' } else { $DeviceName } } }, * |
    Export-Csv -NoTypeInformation -Encoding UTF8 -Append $hist
$md = New-Object System.Collections.Generic.List[string]
$md.Add("# FM-1 baseline, $Firmware")
$md.Add('')
$md.Add("Measured $(Get-Date -Format 'yyyy-MM-dd h:mm tt') on device '$(if ($DryRun) { 'none (dry run)' } else { $DeviceName })' with the engine in $Exe. Rates are MIDI events per second; 'late at end' is how many seconds after its time the last message went out; 'kept up' = within 0.25 s.")
$md.Add('')
$md.Add('| Mode | Test | Requested | Delivered | Late at end (s) | Largest lag (ms) | Kept up | Failed |')
$md.Add('|---|---|---|---|---|---|---|---|')
foreach ($x in $rows) { $md.Add("| $($x.mode) | $($x.test) | $($x.requested_eps) | $($x.delivered_eps) | $($x.late_end_s) | $($x.max_lag_ms) | $($x.kept_up) | $($x.failed) |") }
$md.Add('')
foreach ($n in $notes) { $md.Add("- $n") }
$md.Add('- Loss cannot be counted from the computer with this firmware: see the comment at the top of fm1-baseline.ps1.')
$md | Set-Content -Encoding utf8 (Join-Path $runDir 'summary.md')
$md | ForEach-Object { Write-Host $_ }
Write-Host "Results: $runDir   History: $hist"
