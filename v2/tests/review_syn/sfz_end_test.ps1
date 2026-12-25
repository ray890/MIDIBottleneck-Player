# .sfz files that ended the MIDIBottleneck Synth in BASSMIDI mode, tried with the real program. Each case: a copy of the program in a
# throwaway folder, volume 0, on the hidden desktop: the .sfz is loaded, the engine is changed to Sonivox and back (the soundfont is let go and
# opened again), the soundfont list is applied, the window is closed. A running Synth is left alone: then ERROR.
#   powershell -File sfz_end_test.ps1 -App <MIDIBottleneckSynth.exe> -Bass <folder with bass.dll and bassmidi.dll> -Work <folder> [-Cases plain,long]
# PASS: the program answers throughout, ends with exit code 0, and its window says what the case expects. Last line "RESULT PASS|FAIL|ERROR"; exit 0, 1, 2.
param([string]$App, [string]$Bass, [string]$Work, [string]$Cases = 'plain,missing,global,master,long', [switch]$Inner)
$ErrorActionPreference = 'Stop'
if (-not $App -or -not $Bass) { 'RESULT ERROR -App and -Bass are needed'; exit 2 }
foreach ($f in @($App, "$Bass\bass.dll", "$Bass\bassmidi.dll")) { if (-not (Test-Path -LiteralPath $f)) { "RESULT ERROR missing input: $f"; exit 2 } }
if (-not $Work) { 'RESULT ERROR no work folder'; exit 2 }
if (-not $Inner) {
    if (Get-Process -Name 'MIDIBottleneckSynth*' -ErrorAction SilentlyContinue) { 'RESULT ERROR a Synth is running; it is left alone'; exit 2 }
    & (Join-Path $PSScriptRoot '..\..\tools\visual\run-hidden.ps1') -Command "& '$PSCommandPath' -App '$App' -Bass '$Bass' -Work '$Work' -Cases '$Cases' -Inner" -TimeoutMinutes 4
    exit $LASTEXITCODE
}
Add-Type @"
using System; using System.Text; using System.Collections.Generic; using System.Runtime.InteropServices;
public static class Z {
  public delegate bool E(IntPtr h, IntPtr l);
  [DllImport("user32.dll")] static extern bool EnumThreadWindows(uint t, E e, IntPtr l);
  [DllImport("user32.dll")] static extern bool EnumChildWindows(IntPtr p, E e, IntPtr l);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern int GetClassName(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern IntPtr SendMessageTimeout(IntPtr h, uint m, IntPtr w, StringBuilder l, uint f, uint ms, out IntPtr r);
  [DllImport("user32.dll")] static extern IntPtr SendMessageTimeout(IntPtr h, uint m, IntPtr w, IntPtr l, uint f, uint ms, out IntPtr r);
  [DllImport("user32.dll")] public static extern IntPtr GetParent(IntPtr h);
  [DllImport("user32.dll")] public static extern int GetDlgCtrlID(IntPtr h);
  [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
  [DllImport("kernel32.dll")] public static extern uint SetErrorMode(uint m);
  public static List<IntPtr> All(System.Diagnostics.Process p) { var r = new List<IntPtr>(); try { p.Refresh(); foreach (System.Diagnostics.ProcessThread t in p.Threads) EnumThreadWindows((uint)t.Id, (h, l) => { r.Add(h); EnumChildWindows(h, (c, m) => { r.Add(c); return true; }, l); return true; }, IntPtr.Zero); } catch (InvalidOperationException) {} return r; }
  public static string Class(IntPtr h) { var s = new StringBuilder(80); GetClassName(h, s, 80); return s.ToString(); }
  public static string Text(IntPtr h) { var s = new StringBuilder(4000); IntPtr r; SendMessageTimeout(h, 13, (IntPtr)4000, s, 2, 5000, out r); return s.ToString(); }
  public static string Item(IntPtr h, int i) { var s = new StringBuilder(500); IntPtr r; SendMessageTimeout(h, 0x148, (IntPtr)i, s, 2, 5000, out r); return s.ToString(); }
  public static void Pick(IntPtr h, int i) { IntPtr r; SendMessageTimeout(h, 0x14E, (IntPtr)i, IntPtr.Zero, 2, 20000, out r); PostMessage(GetParent(h), 0x111, (IntPtr)((GetDlgCtrlID(h) & 0xFFFF) | (1 << 16)), h); }
}
"@
[void][Z]::SetErrorMode(3)   # the program under test takes it over: no Windows box when it ends by itself
New-Item -ItemType Directory -Force $Work | Out-Null; $Work = (Resolve-Path -LiteralPath $Work).Path
# a short tone, 16 bits, 44,100 Hz, one channel
$ms = New-Object IO.MemoryStream; $w = New-Object IO.BinaryWriter $ms
$w.Write([Text.Encoding]::ASCII.GetBytes('RIFF')); $w.Write([int]44136); $w.Write([Text.Encoding]::ASCII.GetBytes('WAVEfmt ')); $w.Write([int]16); $w.Write([int16]1); $w.Write([int16]1); $w.Write([int]44100); $w.Write([int]88200); $w.Write([int16]2); $w.Write([int16]16)
$w.Write([Text.Encoding]::ASCII.GetBytes('data')); $w.Write([int]44100); for ($i = 0; $i -lt 22050; $i++) { $w.Write([int16](($i % 100) * 200 - 10000)) }
$wav = $ms.ToArray(); $fonts = Join-Path $Work 'fonts'; New-Item -ItemType Directory -Force "$fonts\s" | Out-Null; [IO.File]::WriteAllBytes("$fonts\s\a.wav", $wav)
$n = [Math]::Max(1, 300 - $fonts.Length - 2 - 4 - 100)
$texts = @{ plain = "<region> sample=s/a.wav key=60`n"; missing = "<region> sample=s/a.wav key=60`n<region> sample=s/gone.wav key=61`n"; global = "<global> sample=s/a.wav`n<region> key=60`n"
    master = "<master> sample=s/a.wav`n<region> key=60`n"; long = "<region> sample=s/a.wav key=60`n<region> sample=" + ('n' * $n) + '/' + ('n' * 100) + ".wav key=61`n" }
$says = @{ plain = ''; missing = 'This SFZ names the sound file "gone.wav", which was not found; its sounds are silent.'; global = 'is silent: BASSMIDI does not use a sound file named under <global>'; master = 'is silent: BASSMIDI does not use a sound file named under <global>'; long = 'was not loaded: BASSMIDI cannot open sound files whose path has 260 characters or more' }
$bad = 0; $could = $true
foreach ($c in $Cases.Split(',')) {
    if (-not $texts.ContainsKey($c)) { "ERROR no case $c"; $could = $false; continue }
    $d = Join-Path $Work $c; New-Item -ItemType Directory -Force $d | Out-Null; Copy-Item -LiteralPath $App "$d\MIDIBottleneckSynth.exe" -Force
    [IO.File]::WriteAllText("$fonts\$c.sfz", $texts[$c]); [IO.File]::WriteAllLines("$d\MIDIBottleneckSynth.ini", @('sonivox.volume=0', 'volume=0', 'own.volume=0'))
    $p = Start-Process "$d\MIDIBottleneckSynth.exe" -ArgumentList '--stay-in-back', '--no-save', '--mode', 'bassmidi', '--bass-folder', "`"$Bass`"", '--soundfont', "`"$fonts\$c.sfz`"" -PassThru; $null = $p.Handle
    $step = 'while loading'; $text = ''; $box = $null
    try {
        if (-not $p.WaitForExit(5000)) {
            $all = [Z]::All($p); $box = $all | Where-Object { [Z]::Class($_) -eq 'ComboBox' -and [Z]::Item($_, 1) -like '*BASSMIDI*' } | Select-Object -First 1
            $text = ($all | Where-Object { [Z]::Class($_) -eq 'Static' } | ForEach-Object { [Z]::Text($_) } | Where-Object { $_ -match '^(Ready \(|BASS|bass)' } | Select-Object -First 1)
            if (-not $box) { "ERROR ${c}: no sound engine list"; $could = $false; continue }
            if ($text -notmatch '^Ready \(BASSMIDI') { "ERROR ${c}: BASSMIDI mode is not running: $text"; $could = $false; continue }
            $step = 'changing the engine'; [Z]::Pick($box, 0); $gone = $p.WaitForExit(3000)
            if (-not $gone) { $step = 'changing the engine back'; [Z]::Pick($box, 1); $gone = $p.WaitForExit(4000) }
            if (-not $gone) { $step = 'closing'; foreach ($h in [Z]::All($p)) { if ([Z]::Class($h) -eq 'MIDIBottleneckSynthWindow') { [void][Z]::PostMessage($h, 0x10, [IntPtr]::Zero, [IntPtr]::Zero) } }; $gone = $p.WaitForExit(15000) }
            if (-not $gone) { "FAIL ${c}: the program did not close"; $bad++; continue }
        }
        if ($p.ExitCode -ne 0) { 'FAIL {0}: the program ended by itself {1} (exit code 0x{2:X8})' -f $c, $step, $p.ExitCode; $bad++; continue }
        if ($step -ne 'closing') { "FAIL ${c}: the program closed too early ($step)"; $bad++; continue }
        $line = ($text -replace '\r?\n', ' | ')
        if ($says[$c] -and -not $text.Contains($says[$c])) { "FAIL ${c}: runs, but the window does not say so: $line"; $bad++; continue }
        if (-not $says[$c] -and $text -match 'Soundfont|No soundfont') { "FAIL ${c}: the window reports a problem: $line"; $bad++; continue }
        "PASS ${c}: $line"
    } finally { if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force -Confirm:$false } }
}
if (-not $could) { 'RESULT ERROR'; exit 2 }; if ($bad) { 'RESULT FAIL'; exit 1 }; 'RESULT PASS'; exit 0
