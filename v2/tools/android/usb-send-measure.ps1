<#
.SYNOPSIS
  Measures the three ways of USB sending (Honest, Adaptive, Large batches with its three numbers) on the phone, one USB
  MIDI device at a time. Run by the main session (it uses the phone and a real USB MIDI device); nothing else may use them.

.DESCRIPTION
  For every set ("honest", "adaptive", "large:<messages per transfer>:<wait ms>:<transfers in flight>") it
    1. makes a dense test file (generated here, type 0, 960 ticks per second, -EventsPerSecond note events per second),
    2. sets the remembered USB sending choice and the output (the keys usb.sendMode and output.item in the player's
       preferences, through run-as: the player must be a debug build), switches the write trace on,
    3. starts the player with the file, waits until it is loaded, taps Play (uiautomator is used only before the playback
       starts: it cannot read the screen while the player plays), then reads the statistics every second from the line the
       player writes to logcat (tag MIDIBN-stats, written once a second while the trace switch is on) until the playback ends,
    4. reads the write trace from logcat (tag MIDIBN-route: transfers, bytes per transfer, time inside each transfer),
    5. optionally counts what really arrives on a Windows MIDI input (-CapturePort), which is the only way to see how much
       the device itself hides (see below).
  Results: <OutDir>\results.csv (one row per set), and per set the raw screen texts, the trace and the capture log.

  How much does the device hide?  Three views, from the cheapest:
    a. Honest set first. The rate it shows IS the device's own speed (the device pushes back). Every other set is compared with it.
    b. "implied wire time": events sent divided by the speed of a MIDI cable (about 1,040 three-byte messages per second at
       31,250 bit/s). For a DIN device (the "USB2.0-MIDI" cable) a set whose accept time is far below the implied wire time
       was accepted into the cable's buffer faster than it can leave: the difference is either still sitting in the device
       (drain time after the player says it is done) or lost. Column hidden_s = implied wire time - accept time.
    c. Loopback / capture (-CapturePort "<Windows MIDI input name part>"): connect the device's MIDI OUT to a MIDI IN of
       the PC (for the cable: its DIN OUT to a PC MIDI interface input; for a device with its own MIDI In/Out sockets, OUT
       to a PC input). The script opens that input with winmm, counts the messages and the time of the first and last one.
       received/sent gives the loss, last-arrival minus play-end gives the drain time. This opens a real MIDI driver (an
       input of the PC), so no other MIDI program may be running; never name one of the MS-1..MS-4 ports.

  Per-set limits are time-bound (-MaxSeconds); the script never waits more than that for the player. If the permission
  dialog for the USB device is showing, tap Allow on the phone ("use by default" makes it permanent) and run again.

.PARAMETER Serial          adb serial (default: the only device)
.PARAMETER DeviceName      name part of the output entry, e.g. "USB2.0-MIDI" or "DreamBlaster"; the entry is "<name> (direct USB)"
.PARAMETER OutputItem      the exact output entry text when it differs (see the Output list in the player)
.PARAMETER Sets            sets to measure; with powershell -File write them as one comma list: -Sets "honest,adaptive,large:8:0:1" (it is split here)
.PARAMETER EventsPerSecond note events per second of the test file (default 3000; above 1,040 a DIN cable must push back)
.PARAMETER Seconds         length of the test file in seconds of music (default 15)
.PARAMETER MaxSeconds      longest wait for one set to finish (default 120; honest sending of a dense file takes longer than the file)
.PARAMETER TotalMaxSeconds  longest time for the whole run (default 1800 s); the run stops after the current wait, writes the final line and restores the preferences
.PARAMETER CapturePort     Windows MIDI input to count (optional)
.PARAMETER OutDir          default v2\out\tool-data\usb-send-measure\<date-time>
.PARAMETER SelfCheck       only test the script's own parts (file generator, preference edit, screen parsing); needs no phone
#>
param(
    [string]$Serial = '',
    [string]$DeviceName = 'USB2.0-MIDI',
    [string]$OutputItem = '',
    [string[]]$Sets = @('honest', 'adaptive', 'large:1:0:1', 'large:4:0:1', 'large:8:0:1', 'large:8:2:1', 'large:8:0:4', 'large:1:0:4'),
    [int]$EventsPerSecond = 3000,
    [int]$Seconds = 15,
    [int]$MaxSeconds = 120,
    [int]$TotalMaxSeconds = 1800,
    [string]$CapturePort = '',
    [string]$OutDir = '',
    [switch]$SelfCheck
)
$ErrorActionPreference = 'Stop'
# powershell -File passes -Sets 'a,b,c' as ONE string ("a,b,c"): split it (and tolerate spaces and empty parts).
function ConvertTo-SetList($sets) {
    return @($sets | ForEach-Object { ([string]$_) -split ',' } | ForEach-Object { $_.Trim() } | Where-Object { $_ -ne '' })
}
$Sets = ConvertTo-SetList $Sets
$package = 'org.midibottleneck.player'
$WireRate = 1040.0   # three-byte messages per second on a 31,250 bit/s line

# ------------------------------------------------------------------------------------------ the test file
function New-DenseMidi([string]$Path, [int]$EventsPerSecond, [int]$Seconds) {
    # Type 0, 480 ticks per quarter, tempo 500000 us = 960 ticks per second. Each tick carries perTick events, in note on/off
    # pairs on channel 1 (low velocity, so the sound is faint on a device that plays them).
    $perTick = [math]::Max(2, [int][math]::Round($EventsPerSecond / 960.0 / 2.0) * 2)
    $track = New-Object System.Collections.Generic.List[byte]
    $track.AddRange([byte[]](0x00, 0xFF, 0x51, 0x03, 0x07, 0xA1, 0x20))
    $ticks = 960 * $Seconds
    for ($t = 0; $t -lt $ticks; $t++) {
        for ($e = 0; $e -lt $perTick; $e += 2) {
            $note = [byte](36 + (($t * 7 + $e) % 48))
            $delta = if ($e -eq 0) { 1 } else { 0 }   # one tick after the last event of the previous tick (a tick 0 start is fine)
            $track.Add([byte]$delta); $track.AddRange([byte[]](0x90, $note, 20))
            $track.Add(0); $track.AddRange([byte[]](0x80, $note, 0))
        }
    }
    $track.AddRange([byte[]](0x00, 0xFF, 0x2F, 0x00))
    $len = $track.Count
    $head = [byte[]](0x4D, 0x54, 0x68, 0x64, 0, 0, 0, 6, 0, 0, 0, 1, 0x01, 0xE0, 0x4D, 0x54, 0x72, 0x6B,
        [byte](($len -shr 24) -band 255), [byte](($len -shr 16) -band 255), [byte](($len -shr 8) -band 255), [byte]($len -band 255))
    $all = New-Object System.Collections.Generic.List[byte]
    $all.AddRange($head); $all.AddRange($track)
    [System.IO.File]::WriteAllBytes($Path, $all.ToArray())
    return [pscustomobject]@{ Path = $Path; Events = $ticks * $perTick; PerTick = $perTick; Bytes = $all.Count }
}

# ------------------------------------------------------------------------------------- preferences (run-as)
function Set-PrefXml([string]$xml, [hashtable]$values) {
    if ([string]::IsNullOrWhiteSpace($xml)) { $xml = "<?xml version='1.0' encoding='utf-8' standalone='yes' ?>`n<map>`n</map>" }
    foreach ($k in $values.Keys) {
        $v = [System.Security.SecurityElement]::Escape([string]$values[$k])
        $entry = "<string name=`"$k`">$v</string>"
        $pattern = "<string name=`"$([regex]::Escape($k))`">.*?</string>|<string name=`"$([regex]::Escape($k))`"\s*/>"
        if ($xml -match $pattern) { $xml = [regex]::Replace($xml, $pattern, [System.Text.RegularExpressions.MatchEvaluator]{ param($m) $entry }) }
        else { $xml = $xml -replace '</map>', "    $entry`n</map>" }
    }
    return $xml
}

# ------------------------------------------------------------------------------------- the screen (uiautomator)
function ConvertFrom-ScreenXml([string]$xml) {
    # Returns the nodes in document order: text, content description, enabled, centre x/y.
    $nodes = @()
    foreach ($m in [regex]::Matches($xml, '<node [^>]*>')) {
        $s = $m.Value
        $text = if ($s -match ' text="([^"]*)"') { [System.Net.WebUtility]::HtmlDecode($Matches[1]) } else { '' }
        $desc = if ($s -match ' content-desc="([^"]*)"') { [System.Net.WebUtility]::HtmlDecode($Matches[1]) } else { '' }
        $en = $s -match ' enabled="true"'
        $x = 0; $y = 0
        if ($s -match 'bounds="\[(\d+),(\d+)\]\[(\d+),(\d+)\]"') { $x = ([int]$Matches[1] + [int]$Matches[3]) / 2; $y = ([int]$Matches[2] + [int]$Matches[4]) / 2 }
        $nodes += [pscustomobject]@{ Text = $text; Desc = $desc; Enabled = $en; X = [int]$x; Y = [int]$y }
    }
    return $nodes
}

# The statistics tiles show a small capital caption (PLAYBACK, EVENTS SENT / DROPPED ...) over the value. The caption is
# matched without regard to case and spacing, and the value is the next node that has text (the tile's value line).
function Get-StatValue($nodes, [string]$caption) {
    $want = ($caption.Trim() -replace '\s+', ' ').ToLowerInvariant()
    for ($i = 0; $i -lt $nodes.Count - 1; $i++) {
        $have = ($nodes[$i].Text.Trim() -replace '\s+', ' ').ToLowerInvariant()
        if ($have -ne $want) { continue }
        for ($j = $i + 1; $j -lt [math]::Min($nodes.Count, $i + 4); $j++) {
            if ($nodes[$j].Text.Trim() -ne '') { return $nodes[$j].Text }
        }
    }
    return ''
}

# While the player plays, uiautomator cannot read the screen ("ERROR: could not get idle state"). With the write trace on (this
# script switches it on) the player writes one line a second to logcat, tag MIDIBN-stats:
#   playback=Playing | timeline=... | queue=... | sent=1,234 / 0 | rate=1,950 events/s | speed=... | lag=3 ms / 9 ms | maxrate=... | pertransfer=1.0/1.0 | state=2
# This turns the latest such line (logcat text) into the same fields the screen reading gave, or $null when there is none.
function ConvertFrom-StatsLog([string]$logText) {
    $last = $null
    foreach ($line in ($logText -split "`r?`n")) { if ($line -match 'MIDIBN-stats:\s*(playback=.*)$') { $last = $Matches[1] } }
    if ($null -eq $last) { return $null }
    $f = @{}
    foreach ($part in ($last -split '\s\|\s')) {
        if ($part -match '^\s*(\w+)=(.*?)\s*$') { $f[$Matches[1]] = $Matches[2] }
    }
    $pt = if ($f.ContainsKey('pertransfer')) { $f['pertransfer'] } else { '' }
    return [ordered]@{
        playback = $f['playback']; sent = $f['sent']; rate = $f['rate']; speed = $f['speed']; lag = $f['lag']; maxrate = $f['maxrate']
        pertransfer = $pt
    }
}

# A button by its label, matched without regard to case, on its text or its content description.
function Find-Button($nodes, [string]$label, [bool]$needEnabled = $true) {
    foreach ($n in $nodes) {
        if (($n.Text.Trim() -ieq $label -or $n.Desc.Trim() -ieq $label) -and ($n.Enabled -or -not $needEnabled)) { return $n }
    }
    return $null
}

# Safety: this script must never choose, or play to, one of the MS-1 .. MS-4 ports (another app's ports, they control a real mixer).
function Test-OutputAllowed([string]$item) {
    if ([string]::IsNullOrWhiteSpace($item)) { return $false }
    return ($item -notmatch '(?i)(^|[^A-Za-z0-9])MS-\d')
}

# True when any text on the screen shows an MS-n port (the Output line of the player); the run stops before Play.
function Test-ScreenShowsMsPort($nodes) {
    foreach ($n in $nodes) { if ($n.Text -match '(?i)(^|[^A-Za-z0-9])MS-\d') { return $true } }
    return $false
}

# The player's preferences as they were before the run (null = the file did not exist) and how to put them back.
function Test-TimeLeft([datetime]$deadline) { return ((Get-Date) -lt $deadline) }

function Get-RestoreAction($original) {
    if ($null -eq $original) { return 'delete' } else { return 'write' }
}


if ($SelfCheck) {
    $tmp = Join-Path $env:TEMP 'usb-send-measure-selfcheck'
    New-Item -ItemType Directory -Force $tmp | Out-Null
    $f = New-DenseMidi (Join-Path $tmp 'dense.mid') 3000 2
    $b = [System.IO.File]::ReadAllBytes($f.Path)
    $ok = ($b.Length -eq $f.Bytes) -and ([System.Text.Encoding]::ASCII.GetString($b, 0, 4) -eq 'MThd') -and ([System.Text.Encoding]::ASCII.GetString($b, 14, 4) -eq 'MTrk')
    $declared = ([int]$b[18] * 16777216) + ([int]$b[19] * 65536) + ([int]$b[20] * 256) + [int]$b[21]
    $ok = $ok -and ($declared -eq $b.Length - 22) -and ($f.Events -eq 2 * 960 * $f.PerTick)
    Write-Host ("file: {0} events, {1} bytes, header ok = {2}" -f $f.Events, $f.Bytes, $ok)
    $x = Set-PrefXml "<?xml version='1.0' encoding='utf-8' standalone='yes' ?>`n<map>`n    <string name=`"menu.t0`">1</string>`n    <string name=`"usb.sendMode`">honest</string>`n</map>" @{ 'usb.sendMode' = 'large:8:0:4'; 'output.item' = 'USB2.0-MIDI (direct USB)' }
    $ok2 = ($x -match 'name="usb.sendMode">large:8:0:4<') -and ($x -match 'name="output.item">USB2.0-MIDI \(direct USB\)<') -and ($x -match 'menu.t0') -and ($x -notmatch 'honest')
    Write-Host "prefs edit ok = $ok2"
    # The Live tab now shows upper-case tile captions over the value; the old mixed-case captions must keep working too.
    $sample = '<hierarchy><node text="EVENTS SENT / DROPPED" enabled="true" bounds="[0,0][10,10]"/><node text="12,345 / 0" enabled="true" bounds="[0,10][10,20]"/><node text="Play" enabled="true" bounds="[100,200][300,260]"/>' +
        '<node text="PLAYBACK" enabled="true" bounds="[0,0][10,10]"/><node text="Playing" enabled="true" bounds="[0,10][10,20]"/>' +
        '<node text="LAG CURRENT / MAXIMUM" enabled="true" bounds="[0,0][10,10]"/><node text="" enabled="true" bounds="[0,10][10,20]"/><node text="3 ms / 9 ms" enabled="true" bounds="[0,10][10,20]"/>' +
        '<node text="" content-desc="Stop" enabled="false" bounds="[0,0][10,10]"/><node text="Events sent / dropped" enabled="true" bounds="[0,0][10,10]"/><node text="OUTPUT RATE" enabled="true" bounds="[0,0][10,10]"/><node text="1,950 / s" enabled="true" bounds="[0,0][10,10]"/></hierarchy>'
    $n = ConvertFrom-ScreenXml $sample
    $ok3 = ((Get-StatValue $n 'Events sent / dropped') -eq '12,345 / 0') -and ($n[2].X -eq 200) -and ($n[2].Y -eq 230)
    $ok3 = $ok3 -and ((Get-StatValue $n 'Playback') -eq 'Playing') -and ((Get-StatValue $n 'Output rate') -eq '1,950 / s') -and ((Get-StatValue $n 'Lag current / maximum') -eq '3 ms / 9 ms')
    $ok3 = $ok3 -and ((Get-StatValue $n 'Effective speed') -eq '') -and ($null -ne (Find-Button $n 'play')) -and ($null -eq (Find-Button $n 'Stop')) -and ($null -ne (Find-Button $n 'stop' $false))
    Write-Host "screen parsing (upper-case captions, buttons) ok = $ok3"
    # Safety and run control
    $ok4 = (-not (Test-OutputAllowed 'MS-1')) -and (-not (Test-OutputAllowed 'ms-4 - port 1')) -and (-not (Test-OutputAllowed '')) -and (Test-OutputAllowed 'USB2.0-MIDI (direct USB)') -and (Test-OutputAllowed 'DreamBlaster X2 (direct USB)')
    $msScreen = ConvertFrom-ScreenXml '<hierarchy><node text="No file loaded  ·  MS-1" enabled="true" bounds="[0,0][10,10]"/></hierarchy>'
    $ok4 = $ok4 -and (Test-ScreenShowsMsPort $msScreen) -and (-not (Test-ScreenShowsMsPort $n))
    Write-Host "MS-port guard ok = $ok4"
    $ok5 = ((Get-RestoreAction $null) -eq 'delete') -and ((Get-RestoreAction '<map/>') -eq 'write')
    $before = "<?xml version='1.0' encoding='utf-8' standalone='yes' ?>`n<map>`n    <string name=`"usb.sendMode`">honest</string>`n    <string name=`"output.item`">None</string>`n</map>"
    $changed = Set-PrefXml $before @{ 'usb.sendMode' = 'large:8:0:4'; 'output.item' = 'USB2.0-MIDI (direct USB)' }
    $ok5 = $ok5 -and ($changed -ne $before) -and ($before -match 'honest') -and ($before -match '>None<')   # the original text is kept as it was and is what gets written back
    Write-Host "preferences restore plan ok = $ok5"
    $limit = Test-TimeLeft ((Get-Date).AddSeconds(-1))
    $ok6 = (-not $limit) -and (Test-TimeLeft ((Get-Date).AddSeconds(60)))
    Write-Host "total time limit ok = $ok6"
    # -Sets given through powershell -File arrives as one comma string; and the statistics come from the log line while playing
    $one = ConvertTo-SetList @('honest,adaptive, large:8:0:1 ,,large:4:2:4')
    $two = ConvertTo-SetList @('honest', 'large:8:0:1')
    $ok7 = ($one.Count -eq 4) -and ($one[0] -eq 'honest') -and ($one[2] -eq 'large:8:0:1') -and ($one[3] -eq 'large:4:2:4') -and ($two.Count -eq 2) -and ($two[1] -eq 'large:8:0:1')
    Write-Host "-Sets split ok = $ok7"
    $log = "11-01 02:10:01.100 I/MIDIBN-stats( 123): playback=Stopped | sent=0 / 0`n" +
        "11-01 02:10:02.100 I MIDIBN-stats: playback=Playing | timeline=1 | queue=0 / 0 | sent=12,345 / 0 | rate=1,950 events/s | speed=100 % | lag=3 ms / 9 ms | maxrate=2,000 events/s | pertransfer=7.9/6.2 | state=2`n" +
        "11-01 02:10:03.100 I MIDIBN-route: something else`n"
    $sl = ConvertFrom-StatsLog $log
    $ok8 = ($null -ne $sl) -and ($sl.playback -eq 'Playing') -and ($sl.sent -eq '12,345 / 0') -and ($sl.rate -eq '1,950 events/s') -and ($sl.lag -eq '3 ms / 9 ms') -and ($sl.maxrate -eq '2,000 events/s') -and ($sl.pertransfer -eq '7.9/6.2') -and ($null -eq (ConvertFrom-StatsLog 'nothing here'))
    Write-Host "statistics from the log line ok = $ok8"
    if ($ok -and $ok2 -and $ok3 -and $ok4 -and $ok5 -and $ok6 -and $ok7 -and $ok8) { Write-Host 'SELFCHECK OK'; exit 0 } else { Write-Host 'SELFCHECK FAILED'; exit 1 }
}

# ------------------------------------------------------------------------------------------ the real run
$repo = Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $PSScriptRoot))
if ($OutDir -eq '') { $OutDir = Join-Path $repo ('v2\out\tool-data\usb-send-measure\' + (Get-Date -Format 'yyyyMMdd-HHmmss')) }
New-Item -ItemType Directory -Force $OutDir | Out-Null
$androidHome = if ($env:ANDROID_HOME) { $env:ANDROID_HOME } else { 'D:\Android\Sdk' }
$adbExe = Join-Path $androidHome 'platform-tools\adb.exe'
$adbArgs = if ($Serial -ne '') { @('-s', $Serial) } else { @() }
function Adb { & $adbExe @adbArgs @args }
if ($OutputItem -eq '') { $OutputItem = "$DeviceName (direct USB)" }
# Safety first: never an MS-1 .. MS-4 port (another app's ports, they control a real mixer), not even by a typing mistake.
if (-not (Test-OutputAllowed $OutputItem) -or -not (Test-OutputAllowed $DeviceName)) { throw "The output '$OutputItem' is not allowed: an MS-1 .. MS-4 port, or empty. Nothing was changed." }

# The player's preferences are put back exactly as they were found, at the end, on an error and on Ctrl+C.
$script:origPrefs = $null        # text of shared_prefs/midibn_player.xml before the run; $null = the file did not exist
$script:prefsSeen = $false       # the original has been read (restoring is then allowed)
$script:finalLine = 'The run did not finish.'
$runDeadline = (Get-Date).AddSeconds($TotalMaxSeconds)

function Restore-Player {
    try { Adb shell am force-stop $package | Out-Null } catch { }
    if ($script:prefsSeen) {
        try {
            if ((Get-RestoreAction $script:origPrefs) -eq 'delete') {
                Adb shell "run-as $package rm -f shared_prefs/midibn_player.xml" | Out-Null
            } else {
                $back = Join-Path $OutDir 'prefs-restore.xml'
                [System.IO.File]::WriteAllText($back, $script:origPrefs, (New-Object System.Text.UTF8Encoding($false)))
                Adb push $back '/data/local/tmp/midibn_player.xml' | Out-Null
                Adb shell "run-as $package sh -c 'cp /data/local/tmp/midibn_player.xml shared_prefs/midibn_player.xml'" | Out-Null
            }
            Write-Host 'The player''s preferences are back as they were.'
        } catch { Write-Host ("COULD NOT RESTORE THE PLAYER'S PREFERENCES: " + $_.Exception.Message + ' (the original is in ' + (Join-Path $OutDir 'prefs-original.xml') + ')') }
    }
    try { Adb shell "run-as $package rm -f files/route-trace.on files/usb-send-measure.mid" | Out-Null } catch { }
    try { Adb shell rm -f /data/local/tmp/usb-send-measure.mid /data/local/tmp/midibn_player.xml /sdcard/usb-send-screen.xml | Out-Null } catch { }
}

# Read the original preferences before anything is changed.
$cur = (Adb shell "run-as $package cat shared_prefs/midibn_player.xml") -join "`n"
if ($cur -match 'No such file') { $script:origPrefs = $null; $script:prefsSeen = $true }
elseif ($cur -match 'run-as:|not debuggable|Unknown package|error:') { throw "Could not read the player's preferences (is the debug build installed and the phone connected?): $cur" }
else { $script:origPrefs = $cur; $script:prefsSeen = $true; [System.IO.File]::WriteAllText((Join-Path $OutDir 'prefs-original.xml'), $cur, (New-Object System.Text.UTF8Encoding($false))) }

$file = New-DenseMidi (Join-Path $OutDir 'dense.mid') $EventsPerSecond $Seconds
Write-Host ("Test file: {0} note events in {1} s of music ({2} per second)" -f $file.Events, $Seconds, $EventsPerSecond)
# The file goes into the player's own files folder (made if the app never ran) and is checked there; an ENOENT before came
# from a missing folder. The player opens it through the file:// address of that path.
Adb push $file.Path '/data/local/tmp/usb-send-measure.mid' | Out-Null
Adb shell "run-as $package sh -c 'mkdir -p files; cp /data/local/tmp/usb-send-measure.mid files/usb-send-measure.mid; chmod 644 files/usb-send-measure.mid'" | Out-Null
$check = (Adb shell "run-as $package ls -l files/usb-send-measure.mid") -join ' '
if ($check -notmatch 'usb-send-measure\.mid' -or $check -match 'No such file') { Restore-Player; throw "The test file could not be put into the player's files folder: $check" }
$fileUri = "file:///data/data/$package/files/usb-send-measure.mid"

function Get-Screen {
    Adb shell uiautomator dump /sdcard/usb-send-screen.xml | Out-Null
    $xml = (Adb exec-out cat /sdcard/usb-send-screen.xml) -join "`n"
    return ,(ConvertFrom-ScreenXml $xml)
}
function Tap($node) { Adb shell input tap $node.X $node.Y | Out-Null }

# Windows MIDI input counter (optional), winmm midiIn; opened only when -CapturePort is given.
if ($CapturePort -ne '') {
    Add-Type -TypeDefinition @'
using System; using System.Runtime.InteropServices; using System.Diagnostics; using System.Text;
public static class MidiCount {
    delegate void Proc(IntPtr h, uint msg, IntPtr inst, IntPtr p1, IntPtr p2);
    [DllImport("winmm.dll")] static extern int midiInGetNumDevs();
    [DllImport("winmm.dll", CharSet = CharSet.Auto)] static extern int midiInGetDevCaps(IntPtr id, ref Caps c, int size);
    [DllImport("winmm.dll")] static extern int midiInOpen(out IntPtr h, int id, Proc cb, IntPtr inst, int flags);
    [DllImport("winmm.dll")] static extern int midiInStart(IntPtr h);
    [DllImport("winmm.dll")] static extern int midiInStop(IntPtr h);
    [DllImport("winmm.dll")] static extern int midiInClose(IntPtr h);
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Auto)] struct Caps { public ushort m, p; public uint v; [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string name; public uint s; }
    static IntPtr h; static Proc keep; static Stopwatch sw = new Stopwatch();
    public static long Count, FirstMs = -1, LastMs = -1;
    static void Cb(IntPtr hh, uint msg, IntPtr inst, IntPtr p1, IntPtr p2) {
        if (msg != 0x3C3) return;   // MIM_DATA only (short messages); real-time bytes (clock, active sensing) are not counted
        int status = (int)p1 & 0xFF;
        if (status >= 0xF8) return;
        Count++; long t = sw.ElapsedMilliseconds; if (FirstMs < 0) FirstMs = t; LastMs = t;
    }
    public static string Open(string part) {
        int n = midiInGetNumDevs();
        for (int i = 0; i < n; i++) {
            Caps c = new Caps(); midiInGetDevCaps((IntPtr)i, ref c, Marshal.SizeOf(c));
            if (c.name != null && c.name.IndexOf(part, StringComparison.OrdinalIgnoreCase) >= 0) {
                keep = Cb; if (midiInOpen(out h, i, keep, IntPtr.Zero, 0x30000) != 0) return null;
                sw.Restart(); Count = 0; FirstMs = LastMs = -1; midiInStart(h); return c.name;
            }
        }
        return null;
    }
    public static long ElapsedMs() { return sw.ElapsedMilliseconds; }
    public static void Reset() { Count = 0; FirstMs = LastMs = -1; sw.Restart(); }
    public static void Close() { if (h != IntPtr.Zero) { midiInStop(h); midiInClose(h); h = IntPtr.Zero; } }
}
'@
    $opened = [MidiCount]::Open($CapturePort)
    if (-not $opened) { throw "No Windows MIDI input matching '$CapturePort' could be opened." }
    Write-Host "Counting messages on the Windows MIDI input: $opened"
}

$rows = @()
try {
foreach ($set in $Sets) {
    if (-not (Test-TimeLeft $runDeadline)) {
        Write-Host "Total time limit ($TotalMaxSeconds s) reached: the remaining sets are skipped."
        $rows += [pscustomobject]@{ set = $set; note = 'total time limit reached' }
        continue
    }
    $name = ($set -replace '[^A-Za-z0-9]+', '_')
    Write-Host "=== $set ==="
    Adb shell am force-stop $package | Out-Null
    $current = (Adb shell "run-as $package cat shared_prefs/midibn_player.xml") -join "`n"
    if ($current -match 'run-as:|No such file') { $current = '' }
    $new = Set-PrefXml $current @{ 'usb.sendMode' = $set; 'output.item' = $OutputItem }
    $tmpLocal = Join-Path $OutDir 'prefs.xml'
    [System.IO.File]::WriteAllText($tmpLocal, $new, (New-Object System.Text.UTF8Encoding($false)))
    Adb push $tmpLocal '/data/local/tmp/midibn_player.xml' | Out-Null
    Adb shell "run-as $package sh -c 'mkdir -p shared_prefs; cp /data/local/tmp/midibn_player.xml shared_prefs/midibn_player.xml; touch files/route-trace.on'" | Out-Null
    Adb logcat -c | Out-Null
    if ($CapturePort -ne '') { [MidiCount]::Reset() }
    Adb shell am start -a android.intent.action.VIEW -d $fileUri -t audio/midi -n "$package/org.midibottleneck.player.MainActivity" | Out-Null
    # wait for the file to load and the Play button to be usable (the Live tab shows the statistics tiles)
    $deadline = (Get-Date).AddSeconds(40); $play = $null; $screen = @(); $liveTried = $false
    while ((Get-Date) -lt $deadline -and -not $play) {
        Start-Sleep -Seconds 2
        $screen = Get-Screen
        if (Test-ScreenShowsMsPort $screen) { break }
        $play = Find-Button $screen 'Play'
        if (-not $play -and -not $liveTried) {
            $tab = Find-Button $screen 'Live'
            if ($tab) { Tap $tab; $liveTried = $true }
        }
    }
    # Safety: the Output line must never show an MS port; the run stops before Play, and the chosen entry must really be selected.
    if (Test-ScreenShowsMsPort $screen) {
        Write-Host "  STOP: the screen shows an MS port as the output. Nothing was played."
        $rows += [pscustomobject]@{ set = $set; note = 'MS port shown as output: stopped before Play' }
        $script:finalLine = 'Stopped: an MS port was shown as the output.'
        break
    }
    $outputShown = $false
    foreach ($nd in $screen) { if ($nd.Text.IndexOf($OutputItem, [StringComparison]::OrdinalIgnoreCase) -ge 0) { $outputShown = $true } }
    if (-not $play) { Write-Host "  Play never became available (is the USB permission dialog open, is the device plugged in?). Skipped."; $rows += [pscustomobject]@{ set = $set; note = 'Play not available' }; continue }
    if (-not $outputShown) { Write-Host "  The output '$OutputItem' is not shown as the selected output (device not connected? the player then uses None). Skipped."; $rows += [pscustomobject]@{ set = $set; note = "output '$OutputItem' not selected" }; continue }
    $t0 = Get-Date
    if ($CapturePort -ne '') { [MidiCount]::Reset() }
    Tap $play
    $log = Join-Path $OutDir "$name-screen.txt"
    $last = $null; $playEnd = $null; $samples = 0
    while (((Get-Date) - $t0).TotalSeconds -lt $MaxSeconds -and (Test-TimeLeft $runDeadline)) {
        Start-Sleep -Seconds 1
        # uiautomator cannot read the screen while the player plays ("could not get idle state"): read the line the player
        # writes to logcat once a second (tag MIDIBN-stats, written because the trace switch is on)
        $stat = ConvertFrom-StatsLog ((Adb logcat -d -s MIDIBN-stats) -join "`n")
        if ($null -eq $stat) { $stat = [ordered]@{ playback = ''; sent = ''; rate = ''; speed = ''; lag = ''; maxrate = ''; pertransfer = '' } }
        $t = [math]::Round(((Get-Date) - $t0).TotalSeconds, 1)
        Add-Content $log ("{0}s {1}" -f $t, ($stat.GetEnumerator() | ForEach-Object { $_.Key + '=' + $_.Value } | Out-String).Replace("`r`n", ' | '))
        $last = $stat; $samples++
        if ($stat.playback -match 'Stopped|Finished|Ready' -and $samples -gt 3) { $playEnd = (Get-Date); break }
    }
    $acceptSeconds = if ($playEnd) { ($playEnd - $t0).TotalSeconds } else { ((Get-Date) - $t0).TotalSeconds }
    # A set that timed out is stopped by the force-stop at the end of the loop body (no screen reading while it plays).
    Start-Sleep -Seconds 3   # the last messages leave the device
    $captured = ''; $drain = ''
    if ($CapturePort -ne '') {
        $captured = [MidiCount]::Count
        if ([MidiCount]::LastMs -ge 0) { $drain = [math]::Round(([MidiCount]::LastMs / 1000.0) - $acceptSeconds, 2) }
    }
    # the player writes the trace to logcat by itself when the playback ends (PlayerHost, trace switch on)
    $trace = (Adb logcat -d -s MIDIBN-route) -join "`n"
    Set-Content (Join-Path $OutDir "$name-trace.txt") $trace
    $sentCount = 0
    if ($last -and $last.sent -match '^\s*([\d,\. ]+)') { $sentCount = [double](($Matches[1] -replace '[^\d]', '')) }
    $writes = ''; $maxUs = ''
    if ($trace -match '(\d+) writes') { $writes = $Matches[1] }
    if ($trace -match 'max (\d+) us') { $maxUs = $Matches[1] }
    $impliedWire = if ($sentCount -gt 0) { [math]::Round($sentCount / $WireRate, 1) } else { '' }
    $hidden = if ($impliedWire -ne '') { [math]::Round($impliedWire - $acceptSeconds, 1) } else { '' }
    $rows += [pscustomobject]@{
        set = $set; accept_seconds = [math]::Round($acceptSeconds, 1); events_sent_and_dropped = $last.sent; output_rate = $last.rate
        effective_speed = $last.speed; lag = $last.lag; max_rate = $last.maxrate; messages_per_transfer_now_overall = $last.pertransfer; trace_writes = $writes; trace_max_transfer_us = $maxUs
        implied_wire_seconds = $impliedWire; hidden_s_if_din = $hidden; captured_messages = $captured
        captured_vs_sent_percent = $(if ($captured -ne '' -and $sentCount -gt 0) { [math]::Round(100.0 * $captured / $sentCount, 1) } else { '' })
        capture_drain_seconds = $drain; note = $(if ($playEnd) { '' } else { 'did not finish within the time limit' })
    }
    Adb shell am force-stop $package | Out-Null
}
if ($script:finalLine -eq 'The run did not finish.') { $script:finalLine = 'Finished: all sets done or skipped.' }
} catch {
    $script:finalLine = 'Stopped by an error: ' + $_.Exception.Message
    Write-Host $script:finalLine
} finally {
    # also reached on Ctrl+C: the player's preferences are put back, the test file and trace switch removed, the capture closed
    if ($CapturePort -ne '') { try { [MidiCount]::Close() } catch { } }
    Restore-Player
    if ($rows.Count -gt 0) {
        $rows | Export-Csv -NoTypeInformation -Encoding UTF8 (Join-Path $OutDir 'results.csv')
        $rows | Format-Table -AutoSize | Out-String | Write-Host
    }
    $elapsed = [math]::Round(((Get-Date) - $runDeadline.AddSeconds(-$TotalMaxSeconds)).TotalSeconds, 0)
    $line = "FINAL: $($script:finalLine) Sets measured: $(@($rows | Where-Object { $_.PSObject.Properties.Name -contains 'accept_seconds' }).Count) of $($Sets.Count). Elapsed $elapsed s. Results: $(Join-Path $OutDir 'results.csv')"
    Set-Content (Join-Path $OutDir 'final.txt') $line
    Write-Host $line
}
