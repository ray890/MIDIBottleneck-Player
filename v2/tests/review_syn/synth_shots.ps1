# pictures of the MIDIBottleneck Synth's windows on the hidden desktop: the main window, About, "Advanced...", a Help topic and a tip.
#   run-hidden.ps1 -File synth_shots.ps1 -Arguments "-App <MIDIBottleneckSynth.exe> -Out <folder> -Name <first part of the file names> [...]"
# The program is copied into <Out>\run-<Name> with a settings file of its own and volume 0; the option build only (--text-size, --ui-scale, --screen).
# Never opens a menu and sends no key. Last line "SHOTS OK <n>" (exit 0) or "ERROR ..." (exit 2).
param([string]$App, [string]$Out, [string]$Name, [string]$Mode = 'sonivox', [int]$Scale = 100, [int]$Text = 100, [string]$Screen = '', [string]$Show = 'main,about,advanced',
      [string]$Font = '', [string]$Bass = '', [int]$Width = 0, [int]$Height = 0, [string]$Size = '', [int]$Wait = 3)
$ErrorActionPreference = 'Stop'
if (-not $App -or -not (Test-Path -LiteralPath $App)) { "ERROR no program: $App"; exit 2 }
if (-not $Out -or -not $Name) { 'ERROR say -Out and -Name'; exit 2 }
$fonts = @($Font -split '\|' | Where-Object { $_ })   # several: a|b
foreach ($f in $fonts) { if (-not (Test-Path -LiteralPath $f)) { "ERROR no soundfont: $f"; exit 2 } }
if (Get-Process -Name 'MIDIBottleneckSynth*' -ErrorAction SilentlyContinue) { 'ERROR a Synth is running; it is left alone'; exit 2 }
Add-Type -AssemblyName System.Drawing
Add-Type @"
using System; using System.Text; using System.Collections.Generic; using System.Runtime.InteropServices;
public static class S8 {
  public delegate bool E(IntPtr h, IntPtr l);
  [StructLayout(LayoutKind.Sequential)] public struct R { public int L, T, Rr, B; }
  [DllImport("user32.dll")] static extern bool EnumWindows(E e, IntPtr l);
  [DllImport("user32.dll")] static extern bool EnumChildWindows(IntPtr p, E e, IntPtr l);
  [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
  [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint p);
  [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetClassNameW(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out R r);
  [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr d, uint f);
  [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr a, int x, int y, int w, int g, uint f);
  [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern bool PostMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
  [DllImport("user32.dll", CharSet = CharSet.Unicode, EntryPoint = "SendMessageW")] public static extern IntPtr SendText(IntPtr h, uint m, IntPtr w, string l);
  [DllImport("user32.dll")] public static extern int GetDlgCtrlID(IntPtr h);
  [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetWindowTextW(IntPtr h, StringBuilder s, int n);
  public static string Title(IntPtr h) { var s = new StringBuilder(200); GetWindowTextW(h, s, 200); return s.ToString(); }
  [DllImport("user32.dll", CharSet = CharSet.Unicode, EntryPoint = "SendMessageW")] static extern IntPtr GetText(IntPtr h, uint m, IntPtr w, StringBuilder l);
  [DllImport("user32.dll", EntryPoint = "SendMessageW")] public static extern IntPtr Send(IntPtr h, uint m, IntPtr w, IntPtr l);
  [DllImport("user32.dll")] public static extern IntPtr GetParent(IntPtr h);
  public static string Text(IntPtr h) { var s = new StringBuilder(300); GetText(h, 13, (IntPtr)300, s); return s.ToString(); }
  public static string Class(IntPtr h) { var s = new StringBuilder(80); GetClassNameW(h, s, 80); return s.ToString(); }
  public static List<IntPtr> Of(int pid) { var r = new List<IntPtr>(); EnumWindows((h, l) => { uint p; GetWindowThreadProcessId(h, out p); if (p == pid) r.Add(h); return true; }, IntPtr.Zero); return r; }
  public static List<IntPtr> Children(IntPtr w) { var r = new List<IntPtr>(); EnumChildWindows(w, (h, l) => { r.Add(h); return true; }, IntPtr.Zero); return r; }
}
"@
$script:n = 0
function Save-Window([IntPtr]$h, [string]$what) {
    $r = New-Object S8+R; [void][S8]::GetWindowRect($h, [ref]$r); $w = $r.Rr - $r.L; $g2 = $r.B - $r.T
    $b = New-Object System.Drawing.Bitmap $w, $g2; $g = [System.Drawing.Graphics]::FromImage($b); $dc = $g.GetHdc()
    $ok = [S8]::PrintWindow($h, $dc, 2); $g.ReleaseHdc($dc); $g.Dispose()
    if (-not $ok) { throw "no picture of $what" }
    $first = $b.GetPixel([Math]::Min(40, $w - 1), [Math]::Min(40, $g2 - 1)).ToArgb(); $same = $true; for ($y = 40; $y -lt $g2 - 10 -and $same; $y += 7) { for ($x = 10; $x -lt $w - 10; $x += 7) { if ($b.GetPixel($x, $y).ToArgb() -ne $first) { $same = $false; break } } }
    if ($same) { throw "the picture of $what shows one colour only (window class $([S8]::Class($h)))" }
    $b.Save((Join-Path $Out "$Name-$what.png"), [System.Drawing.Imaging.ImageFormat]::Png); $b.Dispose(); $script:n++; "$Name-$what.png $w x $g2 at $($r.L),$($r.T)"
}
function Find-New([object[]]$before, [int]$processId) { for ($i = 0; $i -lt 50; $i++) { foreach ($h in [S8]::Of($processId)) { if ($before -notcontains $h -and [S8]::IsWindowVisible($h) -and [S8]::Class($h) -ne 'tooltips_class32') { return $h } }; Start-Sleep -Milliseconds 100 }; throw 'the window did not open' }
$d = Join-Path $Out "run-$Name"; New-Item -ItemType Directory -Force $d | Out-Null
Copy-Item -LiteralPath $App $d -Force
$ini = @('volume=0', 'sonivox.volume=0', 'own.volume=0'); if ($Font -and $Mode -eq 'own') { $ini += "own.soundfont=$Font" }
[IO.File]::WriteAllLines("$d\MIDIBottleneckSynth.ini", $ini)
$a = @('--stay-in-back', '--mode', $Mode, '--ui-scale', "$Scale", '--text-size', "$Text")
if ($Screen) { $a += '--screen', $Screen }
if ($Bass) { $a += '--bass-folder', "`"$Bass`"" }
if ($Mode -ne 'own') { foreach ($f in $fonts) { $a += '--soundfont', "`"$f`"" } }
$p = Start-Process "$d\MIDIBottleneckSynth.exe" -ArgumentList $a -PassThru; $null = $p.Handle
try {
    if ($Show -match 'early') { $e = [IntPtr]::Zero; for ($i = 0; $i -lt 100 -and $e -eq [IntPtr]::Zero; $i++) { foreach ($h in [S8]::Of($p.Id)) { if ([S8]::IsWindowVisible($h) -and [S8]::Title($h) -like 'MIDIBottleneck Synth - *') { $e = $h } }; Start-Sleep -Milliseconds 30 }; Save-Window $e 'early' }
    Start-Sleep $Wait
    if ($p.HasExited) { throw "the program ended ($($p.ExitCode))" }
    $hidden = @([S8]::Of($p.Id) | Where-Object { [S8]::Class($_) -eq 'MIDIBottleneckSynthWindow' })[0]
    $panel = @([S8]::Of($p.Id) | Where-Object { [S8]::IsWindowVisible($_) -and $_ -ne $hidden -and [S8]::Title($_) -like 'MIDIBottleneck Synth - *' })[0]
    if (-not $hidden -or -not $panel) { throw 'the main window did not come' }
    if ($Width -and $Height) { [void][S8]::SetWindowPos($panel, [IntPtr]::Zero, 0, 0, $Width, $Height, 0x14); Start-Sleep -Milliseconds 700 }
    if ($Size) {   # a typed event buffer size (never applied): the text under the box
        $boxes = @([S8]::Children($panel) | Where-Object { [S8]::Class($_) -eq 'Edit' }); foreach ($c in $boxes) { if ([S8]::Text($c) -eq '4096') { [void][S8]::SendText($c, 12, [IntPtr]::Zero, $Size); $typed = $true } }
        if (-not $typed) { throw 'the event buffer size box was not found' }
        Start-Sleep -Milliseconds 500
    }
    foreach ($s in $Show -split ',') {
        $before = @([S8]::Of($p.Id) | Where-Object { [S8]::IsWindowVisible($_) })
        if ($s -eq 'main') { Save-Window $panel 'main' }
        elseif ($s -match '^engine([0-2])$') {   # the "Sound engine:" box, as a choice in it does (no list is opened)
            $pick = [int]$Matches[1]; $c = @([S8]::Children($panel) | Where-Object { [S8]::Class($_) -eq 'ComboBox' -and [S8]::Text($_) -match '^(Sonivox|BASSMIDI|MIDIBottleneck)' })[0]
            if (-not $c) { throw 'the sound engine box was not found' }
            [void][S8]::Send($c, 0x14E, [IntPtr]$pick, [IntPtr]::Zero); [void][S8]::PostMessageW([S8]::GetParent($c), 0x111, [IntPtr]([S8]::GetDlgCtrlID($c) + 65536), $c); Start-Sleep 3
            $panel = @([S8]::Of($p.Id) | Where-Object { [S8]::IsWindowVisible($_) -and $_ -ne $hidden -and [S8]::Title($_) -like 'MIDIBottleneck Synth - *' })[0]   # a longer state text rebuilds the page as a new window
            if (-not $panel) { throw 'no main window after the engine change' } }
        elseif ($s -eq 'tip') { [void][S8]::PostMessageW($hidden, 0x111, [IntPtr](121 + 65536 * 9), [IntPtr]::Zero); Start-Sleep 1
            $x = @([S8]::Of($p.Id) | Where-Object { [S8]::Class($_) -eq 'tooltips_class32' -and [S8]::IsWindowVisible($_) })[0]; if (-not $x) { throw 'no tip shows' }; Save-Window $x 'tip' }
        elseif ($s -eq 'about') { [void][S8]::PostMessageW($hidden, 0x111, [IntPtr]108, [IntPtr]::Zero); $x = Find-New $before $p.Id; Start-Sleep -Milliseconds 300; Save-Window $x 'about'; [void][S8]::PostMessageW($x, 0x10, [IntPtr]::Zero, [IntPtr]::Zero); Start-Sleep -Milliseconds 300 }
        elseif ($s -eq 'advanced') {
            [void][S8]::PostMessageW($hidden, 0x111, [IntPtr]120, [IntPtr]::Zero); $x = Find-New $before $p.Id; Start-Sleep -Milliseconds 300; Save-Window $x 'advanced'
            [void][S8]::PostMessageW($x, 0x115, [IntPtr]7, [IntPtr]::Zero); Start-Sleep -Milliseconds 300; Save-Window $x 'advanced-end'
            [void][S8]::PostMessageW($x, 0x10, [IntPtr]::Zero, [IntPtr]::Zero); Start-Sleep -Milliseconds 300 }
        elseif ($s -match '^help([1-7])$') { [void][S8]::PostMessageW($hidden, 0x111, [IntPtr](121 + 65536 * [int]$Matches[1]), [IntPtr]::Zero); $x = Find-New $before $p.Id; Start-Sleep -Milliseconds 300; Save-Window $x $s; [void][S8]::PostMessageW($x, 0x10, [IntPtr]::Zero, [IntPtr]::Zero); Start-Sleep -Milliseconds 300 }
        elseif ($s -ne 'early') { throw "no picture called $s" }
    }
    "SHOTS OK $script:n"
} catch { "ERROR $_"; exit 2 } finally { if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force -Confirm:$false; [void]$p.WaitForExit(5000) }; Start-Sleep -Milliseconds 300; Remove-Item -Recurse -Force $d -Confirm:$false -ErrorAction SilentlyContinue }
