# pixel-font-shots.ps1 - prototype pictures: the main window, the Sonivox window and the MIDI Channel
# Monitor at 50 % Application scale, with the pixel font (the default) and without it (--no-pixel-font), plus one side-by-side sheet.
# Usage: powershell -NoProfile -File v2\tools\pixel-font-shots.ps1 -Exe <midibn-win32.exe> -OutDir <folder> [-Position 3880,1113]
# Every launch is placed explicitly on the Internal Display; each window's rectangle is logged and checked to lie
# inside x 3840..5760 (the Internal Display), never on the 4K screen. Each launch has a 25-second limit.
param([Parameter(Mandatory)][string]$Exe, [Parameter(Mandatory)][string]$OutDir, [string]$Position = '3880,1113',
      [string]$Song = '', [switch]$SheetOnly)
$ErrorActionPreference = 'Stop'
# Analysis, Routing, the large-file warning and Channels need a loaded song; without -Song the player has none and
# writes no picture ("NO PICTURE"). Default: a small committed fixture, never a user file.
if (-not $Song) { $Song = Join-Path (Split-Path -Parent (Split-Path -Parent $PSScriptRoot)) 'v2\harness\fixtures\tempo-changes.mid' }
. (Join-Path $PSScriptRoot 'nofocus.ps1')   # Start-ProcessNoFocus (window launches that do not take the focus)
New-Item -ItemType Directory -Force $OutDir | Out-Null
Add-Type -AssemblyName System.Drawing
Add-Type @'
using System; using System.Text; using System.Runtime.InteropServices; using System.Collections.Generic;
public static class PfWin {
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
  public delegate bool EnumProc(IntPtr h, IntPtr p);
  [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc f, IntPtr p);
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
  [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassName(IntPtr h, StringBuilder s, int n);
  public static List<string> Rects(uint pid) {
    var list = new List<string>();
    EnumWindows((h, p) => { uint q; GetWindowThreadProcessId(h, out q);
      if (q == pid && IsWindowVisible(h)) { RECT r; GetWindowRect(h, out r); var c = new StringBuilder(80); GetClassName(h, c, 80); list.Add(r.L + "," + r.T + "," + r.R + "," + r.B + " [" + c + "]"); }
      return true; }, IntPtr.Zero);
    return list;
  }
}
'@
$log = Join-Path $OutDir 'shots.log'
"pixel-font pictures $(Get-Date -Format 'yyyy-MM-dd h:mm tt')" | Set-Content -Encoding utf8 $log
$bad = 0
$shots = @()
foreach ($kind in $(if ($SheetOnly) { @() } else { @('main', 'sonivox', 'channels', 'analysis', 'routing', 'paced', 'about', 'speed', 'midiin', 'kdmapi', 'largefile') })) {
  foreach ($font in 'normal', 'pixel') {
    $bmp = Join-Path $OutDir "$kind-50-$font.bmp"
    if (Test-Path $bmp) { Remove-Item $bmp }
    $a = @('--no-settings', '--stay-in-back', '--scale', '50', '--position', $Position, '--auto-close-ms', '15000')
    if ($Song) { $a += @('--open', $Song) }
    if ($font -eq 'normal') { $a += '--no-pixel-font' }   # the pixel font is the 50 % default
    switch ($kind) { 'main' { $a += @('--screenshot', $bmp, '--screenshot-delay-ms', '1500') }
                     'sonivox' { $a += @('--sonivox-shot', $bmp) }
                     'channels' { $a += @('--channels-shot', $bmp) }
                     default { $a += @('--window-shot', $kind, $bmp); if ($kind -eq 'largefile') { $a += '--force-large-warning-32' } } }
    $p = Start-ProcessNoFocus -FilePath $Exe -ArgumentList ($a | ForEach-Object { if ($_ -match ' ') { '"' + $_ + '"' } else { $_ } }) -PassThru
    $seen = @{}
    $deadline = (Get-Date).AddSeconds(25)
    while (-not $p.HasExited -and (Get-Date) -lt $deadline) {
      foreach ($r in [PfWin]::Rects([uint32]$p.Id)) { $seen[$r] = 1 }
      Start-Sleep -Milliseconds 200
    }
    if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force; "$kind $font : TIMEOUT (stopped)" | Add-Content $log; $bad++ }
    foreach ($r in $seen.Keys) {
      $v = ($r -split ' ')[0] -split ','; $inside = [int]$v[0] -ge 3832 -and [int]$v[2] -le 5768
      "$kind $font window $r $(if ($inside) {'inside Internal Display'} else {'OUTSIDE'})" | Add-Content $log
      if (-not $inside) { $bad++ }
    }
    if (Test-Path $bmp) {
      $png = [IO.Path]::ChangeExtension($bmp, '.png')
      $img = [Drawing.Image]::FromFile($bmp); $img.Save($png, [Drawing.Imaging.ImageFormat]::Png); $img.Dispose()
      Remove-Item $bmp
      $shots += $png; "$kind $font : $png" | Add-Content $log
    } else { "$kind $font : NO PICTURE" | Add-Content $log; $bad++ }
  }
}
# The sheet: one row per window, without the font on the left, with it on the right, at 1:1 and doubled below
# (doubled with nearest-neighbour so the pixels stay visible).
$rows = @()
foreach ($kind in 'main', 'sonivox', 'channels', 'analysis', 'routing', 'paced', 'about', 'speed', 'midiin', 'kdmapi', 'largefile') {
  $l = Join-Path $OutDir "$kind-50-normal.png"; $r = Join-Path $OutDir "$kind-50-pixel.png"
  if ((Test-Path $l) -and (Test-Path $r)) { $rows += ,@([Drawing.Image]::FromFile($l), [Drawing.Image]::FromFile($r), $kind) }
}
if ($rows.Count -gt 0) {
  $gap = 24; $label = 22
  $w = 0; $h = $gap
  foreach ($row in $rows) { $w = [Math]::Max($w, ($row[0].Width + $row[1].Width) * 2 + $gap * 3); $h += [Math]::Max($row[0].Height, $row[1].Height) * 2 + $label + $gap }
  $sheet = New-Object Drawing.Bitmap $w, $h
  $g = [Drawing.Graphics]::FromImage($sheet)
  $g.Clear([Drawing.Color]::FromArgb(64, 64, 64))
  $g.InterpolationMode = [Drawing.Drawing2D.InterpolationMode]::NearestNeighbor
  $g.PixelOffsetMode = [Drawing.Drawing2D.PixelOffsetMode]::Half
  $font = New-Object Drawing.Font 'Segoe UI', 11
  $y = $gap
  foreach ($row in $rows) {
    $g.DrawString("$($row[2]) window, 50 % Application scale, shown doubled: left the current fonts, right the FM1 pixel font (--pixel-font)", $font, [Drawing.Brushes]::White, $gap, $y)
    $y += $label
    $x = $gap
    foreach ($img in $row[0], $row[1]) { $g.DrawImage($img, $x, $y, $img.Width * 2, $img.Height * 2); $x += $img.Width * 2 + $gap }
    $y += [Math]::Max($row[0].Height, $row[1].Height) * 2 + $gap
  }
  $g.Dispose()
  $out = Join-Path $OutDir 'pixel-font-comparison.png'
  $sheet.Save($out, [Drawing.Imaging.ImageFormat]::Png); $sheet.Dispose()
  foreach ($row in $rows) { $row[0].Dispose(); $row[1].Dispose() }
  "sheet: $out" | Add-Content $log
}
"problems: $bad" | Add-Content $log
Get-Content $log
exit $bad
