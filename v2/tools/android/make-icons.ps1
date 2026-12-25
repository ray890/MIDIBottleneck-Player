<#
  make-icons.ps1 - regenerates the Android launcher icons (player, self-test, BASSMIDI companion).

  Run:  powershell -NoProfile -ExecutionPolicy Bypass -File v2\tools\android\make-icons.ps1
        (add -PreviewOnly to redraw only the preview sheet, -NoPreview to skip it)

  The artwork is a simple vector trace of assets\icon\MIDIBottleneck-Player-master.png (note bars flowing through a
  funnel into a play button). The geometry below is the single source: it is written out as Android vector drawables
  (adaptive icon layers, plus the monochrome layer for Android 13 themed icons) AND drawn with System.Drawing into the
  legacy PNG icons (mdpi..xxxhdpi, 48..192 px, square and round) for Android 6 and 7. Nothing is installed; only
  Windows PowerShell 5.1 and the built-in System.Drawing are used.

  Output (all under v2\android):
    player\src\main\res        player icon (modern flavour; also the base of the android6 flavour)
    player\src\android6\res    android6 flavour: same icon with a small "6" badge (its own foreground, monochrome, PNGs)
    selftest\src\main\res      self-test: green background and a check-mark badge
    companion-bass\src\main\res  BASSMIDI companion: violet background, bell-shaped bars and a sine wave in the circle
    v2\out\tool-data\P14-ICON\icons-preview.png   every icon under circle / squircle / rounded-square masks, light and dark
#>
param([switch]$PreviewOnly, [switch]$NoPreview, [string]$PreviewPath = '')

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
$inv = [Globalization.CultureInfo]::InvariantCulture
$V2 = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$Android = Join-Path $V2 'android'
if ($PreviewPath -eq '') { $PreviewPath = Join-Path $V2 'out\tool-data\P14-ICON\icons-preview.png' }

# ---------------------------------------------------------------- path helpers (absolute M/L/C/Z strings)
function N($v) { ([math]::Round([double]$v, 2)).ToString($inv) }
$K = 0.5522847498
function P-Circle($cx, $cy, $r) {
    $k = $r * $K
    "M$(N ($cx+$r)),$(N $cy)C$(N ($cx+$r)),$(N ($cy+$k)),$(N ($cx+$k)),$(N ($cy+$r)),$(N $cx),$(N ($cy+$r))" +
    "C$(N ($cx-$k)),$(N ($cy+$r)),$(N ($cx-$r)),$(N ($cy+$k)),$(N ($cx-$r)),$(N $cy)" +
    "C$(N ($cx-$r)),$(N ($cy-$k)),$(N ($cx-$k)),$(N ($cy-$r)),$(N $cx),$(N ($cy-$r))" +
    "C$(N ($cx+$k)),$(N ($cy-$r)),$(N ($cx+$r)),$(N ($cy-$k)),$(N ($cx+$r)),$(N $cy)Z"
}
function P-RRect($x1, $y1, $x2, $y2, $r) {
    $k = $r * (1 - $K)
    "M$(N ($x1+$r)),$(N $y1)L$(N ($x2-$r)),$(N $y1)C$(N ($x2-$k)),$(N $y1),$(N $x2),$(N ($y1+$k)),$(N $x2),$(N ($y1+$r))" +
    "L$(N $x2),$(N ($y2-$r))C$(N $x2),$(N ($y2-$k)),$(N ($x2-$k)),$(N $y2),$(N ($x2-$r)),$(N $y2)" +
    "L$(N ($x1+$r)),$(N $y2)C$(N ($x1+$k)),$(N $y2),$(N $x1),$(N ($y2-$k)),$(N $x1),$(N ($y2-$r))" +
    "L$(N $x1),$(N ($y1+$r))C$(N $x1),$(N ($y1+$k)),$(N ($x1+$k)),$(N $y1),$(N ($x1+$r)),$(N $y1)Z"
}
function Parse-Path([string]$d) {
    $out = New-Object System.Collections.ArrayList
    $cmd = $null; $nums = New-Object System.Collections.ArrayList
    foreach ($m in [regex]::Matches($d, '[MLCZ]|-?\d*\.?\d+')) {
        if ($m.Value -match '^[MLCZ]$') {
            if ($cmd) { [void]$out.Add(@{ c = $cmd; n = $nums.ToArray() }) }
            $cmd = $m.Value; $nums = New-Object System.Collections.ArrayList
        } else { [void]$nums.Add([double]::Parse($m.Value, $inv)) }
    }
    if ($cmd) { [void]$out.Add(@{ c = $cmd; n = $nums.ToArray() }) }
    return , $out
}
function Xf-Path([string]$d, [double]$s, [double]$ox, [double]$oy) {
    $sb = New-Object Text.StringBuilder
    foreach ($t in (Parse-Path $d)) {
        [void]$sb.Append($t.c)
        $parts = @()
        for ($i = 0; $i -lt $t.n.Count; $i += 2) { $parts += ((N ($t.n[$i] * $s + $ox)) + ',' + (N ($t.n[$i + 1] * $s + $oy))) }
        [void]$sb.Append(($parts -join ','))
    }
    $sb.ToString()
}
# shapes: @{ d; fill (string colour | gradient hashtable | $null); stroke; sw }
function Sh($d, $fill, $stroke = $null, $sw = 0) { @{ d = $d; fill = $fill; stroke = $stroke; sw = $sw } }
function Grad($x1, $y1, $x2, $y2, $c1, $c2) { @{ g = @($x1, $y1, $x2, $y2); c1 = $c1; c2 = $c2 } }

# ---------------------------------------------------------------- artwork (master PNG pixels -> 108 dp viewport)
$Fit = 56.0 / 995.0                       # artwork is 995 px wide in the master; 56 dp wide in the 108 dp canvas
$Ox = 54 - 657.5 * $Fit; $Oy = 54 - 627.5 * $Fit
function M2V($d) { Xf-Path $d $Fit $Ox $Oy }
function MG($x1, $y1, $x2, $y2, $c1, $c2) { Grad (($x1 * $Fit) + $Ox) (($y1 * $Fit) + $Oy) (($x2 * $Fit) + $Ox) (($y2 * $Fit) + $Oy) $c1 $c2 }

$FunnelOutline = 'M800,535C740,535,690,525,610,440C520,330,470,225,400,225L205,225C180,225,160,245,160,270L160,985C160,1010,180,1030,205,1030L400,1030C470,1030,520,925,610,815C690,730,740,720,800,720'
$FunnelFilled = $FunnelOutline + 'L840,720L840,535Z'
$PlayerBars = @(
    @(190,262,235,515), @(310,230,345,392), @(262,422,305,676), @(392,392,430,520), @(497,447,537,607),
    @(448,537,485,720), @(185,628,228,905), @(333,606,377,850), @(262,826,307,1000), @(392,788,433,980),
    @(497,707,540,808), @(567,534,610,692), @(616,574,645,694), @(690,596,715,670), @(738,606,762,662))
# bell-shaped bars for the companion (centre line y = 627.5)
$SynthBars = @(); $hh = @(110, 215, 330, 285, 205, 140, 85); $cx0 = 215
for ($i = 0; $i -lt 7; $i++) { $x = $cx0 + 70 * $i; $SynthBars += , @(($x - 22), (627.5 - $hh[$i]), ($x + 22), (627.5 + $hh[$i])) }
$Ccx = 970; $Ccy = 627.5

function Badge($kind, $cx, $cy, $mono) {
    # a small round badge in the lower right (inside the 66 dp safe circle); local glyph coordinates for radius 7
    $r = 7.0
    $sh = @()
    if ($kind -eq 'six') { $fillc = '#FFB300'; $glyph = '#2A1800' } else { $fillc = '#2ECC71'; $glyph = '#FFFFFF' }
    if ($mono) { $sh += Sh (P-Circle $cx $cy $r) $null '#FFFFFFFF' 1.3 } else { $sh += Sh (P-Circle $cx $cy $r) $fillc '#0A1220' 1.2 }
    $gc = if ($mono) { '#FFFFFFFF' } else { $glyph }
    if ($kind -eq 'six') {
        $d = 'M1.5,-3.4C-0.8,-3.3,-2.2,-1.6,-2.2,1.1C-2.2,2.3,-1.2,3.3,0,3.3C1.2,3.3,2.2,2.3,2.2,1.1C2.2,-0.1,1.2,-1.1,0,-1.1C-1.2,-1.1,-2.2,-0.1,-2.2,1.1'
        $sh += Sh '' $null $gc 1.5; $sh[-1].d = (Xf-Path $d 0.9 $cx $cy); $sh[-1].sw = 1.5
    } else {
        $d = 'M-3.2,0.3L-0.9,2.7L3.4,-2.4'
        $sh += Sh (Xf-Path $d 1.0 $cx $cy) $null $gc 1.9
    }
    $sh
}

function PlayerSet($bgFrom, $bgTo, $badge, $name) {
    $bg = @((Sh 'M0,0L108,0L108,108L0,108Z' (Grad 0 0 108 108 $bgFrom $bgTo)))
    $fg = @(); $mono = @()
    $fg += Sh (M2V $FunnelFilled) (MG 160 0 800 0 '#0A34A0' '#1B6FE0') '#33A0FF' (20 * $Fit)
    foreach ($b in $PlayerBars) { $fg += Sh (M2V (P-RRect $b[0] $b[1] $b[2] $b[3] 14)) (MG 160 0 760 0 '#34B6FF' '#A8F0FF') }
    $fg += Sh (M2V (P-Circle $Ccx $Ccy 175)) (MG 800 440 1150 815 '#2D90FF' '#0A46C0') '#2D90FF' (22 * $Fit)
    $fg += Sh (M2V (P-Circle $Ccx $Ccy 152)) (MG 800 440 1150 815 '#0A3290' '#072468')
    $tri = 'M898,540L898,724L1058,632Z'
    $fg += Sh (M2V $tri) '#7BE4FF' '#7BE4FF' (26 * $Fit)
    $mono += Sh (M2V $FunnelOutline) $null '#FFFFFFFF' (30 * $Fit)
    foreach ($b in $PlayerBars) { $mono += Sh (M2V (P-RRect $b[0] $b[1] $b[2] $b[3] 14)) '#FFFFFFFF' }
    $mono += Sh (M2V (P-Circle $Ccx $Ccy 168)) $null '#FFFFFFFF' (30 * $Fit)
    $mono += Sh (M2V $tri) '#FFFFFFFF' '#FFFFFFFF' (26 * $Fit)
    if ($badge) { $fg += Badge $badge 72.5 72.5 $false; $mono += Badge $badge 72.5 72.5 $true }
    @{ name = $name; bg = $bg; fg = $fg; mono = $mono }
}

function SynthSet($name) {
    $bg = @((Sh 'M0,0L108,0L108,108L0,108Z' (Grad 0 0 108 108 '#5A22B8' '#190733')))
    $fg = @(); $mono = @()
    $fg += Sh (M2V $FunnelFilled) (MG 160 0 800 0 '#2C1280' '#5A2CC4') '#C79BFF' (20 * $Fit)
    foreach ($b in $SynthBars) { $fg += Sh (M2V (P-RRect $b[0] $b[1] $b[2] $b[3] 16)) (MG 0 300 0 950 '#FFE9A0' '#FFB830') }
    $fg += Sh (M2V (P-Circle $Ccx $Ccy 175)) (MG 800 440 1150 815 '#D9A8FF' '#7A4DFF') '#D9A8FF' (22 * $Fit)
    $fg += Sh (M2V (P-Circle $Ccx $Ccy 152)) (MG 800 440 1150 815 '#1F0B52' '#12063A')
    $wave = 'M878,627.5C908,527,938,527,970,627.5C1002,728,1032,728,1062,627.5'
    $fg += Sh (M2V $wave) $null '#FFD266' (28 * $Fit)
    $mono += Sh (M2V $FunnelOutline) $null '#FFFFFFFF' (30 * $Fit)
    foreach ($b in $SynthBars) { $mono += Sh (M2V (P-RRect $b[0] $b[1] $b[2] $b[3] 16)) '#FFFFFFFF' }
    $mono += Sh (M2V (P-Circle $Ccx $Ccy 168)) $null '#FFFFFFFF' (30 * $Fit)
    $mono += Sh (M2V $wave) $null '#FFFFFFFF' (28 * $Fit)
    @{ name = $name; bg = $bg; fg = $fg; mono = $mono }
}

# ---------------------------------------------------------------- colour + GDI drawing
function ToColor([string]$s, $alpha = 255) {
    $h = $s.TrimStart('#')
    if ($h.Length -eq 8) { $a = [Convert]::ToInt32($h.Substring(0, 2), 16); $h = $h.Substring(2) } else { $a = 255 }
    [Drawing.Color]::FromArgb($a, [Convert]::ToInt32($h.Substring(0, 2), 16), [Convert]::ToInt32($h.Substring(2, 2), 16), [Convert]::ToInt32($h.Substring(4, 2), 16))
}
function To-GdiPath([string]$d) {
    $gp = New-Object Drawing.Drawing2D.GraphicsPath
    $cx = 0.0; $cy = 0.0
    foreach ($t in (Parse-Path $d)) {
        $n = $t.n
        switch ($t.c) {
            'M' { $gp.StartFigure(); $cx = $n[0]; $cy = $n[1] }
            'L' { $gp.AddLine([float]$cx, [float]$cy, [float]$n[0], [float]$n[1]); $cx = $n[0]; $cy = $n[1] }
            'C' { $gp.AddBezier([float]$cx, [float]$cy, [float]$n[0], [float]$n[1], [float]$n[2], [float]$n[3], [float]$n[4], [float]$n[5]); $cx = $n[4]; $cy = $n[5] }
            'Z' { $gp.CloseFigure() }
        }
    }
    $gp
}
function Draw-Shapes($g, $shapes, $override = $null) {
    foreach ($s in $shapes) {
        $gp = To-GdiPath $s.d
        if ($s.fill) {
            if ($override) { $br = New-Object Drawing.SolidBrush (ToColor $override) }
            elseif ($s.fill -is [hashtable]) {
                $q = $s.fill.g
                $br = New-Object Drawing.Drawing2D.LinearGradientBrush (New-Object Drawing.PointF([float]$q[0], [float]$q[1])), (New-Object Drawing.PointF([float]$q[2], [float]$q[3])), (ToColor $s.fill.c1), (ToColor $s.fill.c2)
            } else { $br = New-Object Drawing.SolidBrush (ToColor $s.fill) }
            $g.FillPath($br, $gp); $br.Dispose()
        }
        if ($s.stroke) {
            $col = if ($override) { ToColor $override } else { ToColor $s.stroke }
            $pen = New-Object Drawing.Pen $col, ([float]$s.sw)
            $pen.LineJoin = [Drawing.Drawing2D.LineJoin]::Round
            $pen.StartCap = [Drawing.Drawing2D.LineCap]::Round; $pen.EndCap = [Drawing.Drawing2D.LineCap]::Round
            $g.DrawPath($pen, $gp); $pen.Dispose()
        }
        $gp.Dispose()
    }
}
function Mask-Path([string]$kind, [double]$left, [double]$box) {
    $gp = New-Object Drawing.Drawing2D.GraphicsPath
    switch -Wildcard ($kind) {
        '*circle' { $gp.AddEllipse([float]$left, [float]$left, [float]$box, [float]$box) }
        'squircle' {
            $pts = @(); $c = $left + $box / 2; $a = $box / 2
            for ($i = 0; $i -lt 180; $i++) {
                $t = 2 * [math]::PI * $i / 180; $co = [math]::Cos($t); $si = [math]::Sin($t)
                $x = $c + $a * [math]::Sign($co) * [math]::Pow([math]::Abs($co), 0.5)
                $y = $c + $a * [math]::Sign($si) * [math]::Pow([math]::Abs($si), 0.5)
                $pts += New-Object Drawing.PointF([float]$x, [float]$y)
            }
            $gp.AddPolygon([Drawing.PointF[]]$pts)
        }
        default {
            $rr = if ($kind -eq 'legacy-rsq') { 0.18 * $box } else { 0.22 * $box }
            $dd = [float](2 * $rr); $l = [float]$left; $r = [float]($left + $box - $dd); $b = $r
            $gp.AddArc($l, $l, $dd, $dd, 180, 90); $gp.AddArc($r, $l, $dd, $dd, 270, 90)
            $gp.AddArc($r, $b, $dd, $dd, 0, 90); $gp.AddArc($l, $b, $dd, $dd, 90, 90); $gp.CloseFigure()
        }
    }
    $gp
}
function Render-Masked($set, [string]$kind, [int]$px, $mono = $false, $monoBg = $null, $monoFg = $null) {
    $ss = 4; $big = $px * $ss
    $bmp = New-Object Drawing.Bitmap $big, $big, ([Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [Drawing.Graphics]::FromImage($bmp)
    $g.SmoothingMode = 'AntiAlias'; $g.PixelOffsetMode = 'HighQuality'
    $inset = if ($kind -like 'legacy*') { 0.92 } else { 1.0 }
    $box = $big * $inset; $left = ($big - $box) / 2
    $clip = Mask-Path $kind $left $box
    $g.SetClip($clip)
    $sc = $box / 72.0                                  # the visible 72 dp of the 108 dp adaptive canvas fills the mask
    $g.Transform = New-Object Drawing.Drawing2D.Matrix ([float]$sc), 0, 0, ([float]$sc), ([float]($left - 18 * $sc)), ([float]($left - 18 * $sc))
    if ($mono) {
        $bb = New-Object Drawing.SolidBrush (ToColor $monoBg); $g.FillRectangle($bb, 0, 0, 108, 108); $bb.Dispose()
        Draw-Shapes $g $set.mono $monoFg
    } else { Draw-Shapes $g $set.bg; Draw-Shapes $g $set.fg }
    $g.Dispose(); $clip.Dispose()
    $out = New-Object Drawing.Bitmap $px, $px, ([Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g2 = [Drawing.Graphics]::FromImage($out)
    $g2.InterpolationMode = 'HighQualityBicubic'; $g2.PixelOffsetMode = 'HighQuality'
    $ia = New-Object Drawing.Imaging.ImageAttributes; $ia.SetWrapMode([Drawing.Drawing2D.WrapMode]::TileFlipXY)
    $g2.DrawImage($bmp, (New-Object Drawing.Rectangle 0, 0, $px, $px), 0, 0, $big, $big, [Drawing.GraphicsUnit]::Pixel, $ia)
    $g2.Dispose(); $bmp.Dispose()
    $out
}

# ---------------------------------------------------------------- Android XML output
function Write-Text($path, $text) {
    $dir = Split-Path $path -Parent
    if (-not (Test-Path $dir)) { New-Item -ItemType Directory -Force $dir | Out-Null }
    [IO.File]::WriteAllText($path, ($text -replace "`r`n", "`n"), (New-Object Text.UTF8Encoding($false)))
}
function Vector-Xml($shapes, [string]$comment) {
    $sb = New-Object Text.StringBuilder
    [void]$sb.AppendLine('<?xml version="1.0" encoding="utf-8"?>')
    [void]$sb.AppendLine("<!-- $comment Generated by v2/tools/android/make-icons.ps1; edit the script, not this file. -->")
    [void]$sb.AppendLine('<vector xmlns:android="http://schemas.android.com/apk/res/android"')
    [void]$sb.AppendLine('    xmlns:aapt="http://schemas.android.com/aapt"')
    [void]$sb.AppendLine('    android:width="108dp"')
    [void]$sb.AppendLine('    android:height="108dp"')
    [void]$sb.AppendLine('    android:viewportWidth="108"')
    [void]$sb.AppendLine('    android:viewportHeight="108">')
    foreach ($s in $shapes) {
        $attrs = '        android:pathData="' + $s.d + '"'
        if ($s.stroke) {
            $attrs += "`n        android:strokeColor=`"$($s.stroke)`"`n        android:strokeWidth=`"$(N $s.sw)`"`n        android:strokeLineJoin=`"round`"`n        android:strokeLineCap=`"round`""
        }
        if ($s.fill -is [string]) {
            [void]$sb.AppendLine('    <path'); [void]$sb.AppendLine($attrs + "`n        android:fillColor=`"$($s.fill)`" />")
        } elseif ($s.fill) {
            $q = $s.fill.g
            [void]$sb.AppendLine('    <path'); [void]$sb.AppendLine($attrs + '>')
            [void]$sb.AppendLine('        <aapt:attr name="android:fillColor">')
            [void]$sb.AppendLine("            <gradient android:type=`"linear`" android:startX=`"$(N $q[0])`" android:startY=`"$(N $q[1])`" android:endX=`"$(N $q[2])`" android:endY=`"$(N $q[3])`">")
            [void]$sb.AppendLine("                <item android:offset=`"0`" android:color=`"$($s.fill.c1)`" />")
            [void]$sb.AppendLine("                <item android:offset=`"1`" android:color=`"$($s.fill.c2)`" />")
            [void]$sb.AppendLine('            </gradient>'); [void]$sb.AppendLine('        </aapt:attr>'); [void]$sb.AppendLine('    </path>')
        } else {
            [void]$sb.AppendLine('    <path'); [void]$sb.AppendLine($attrs + ' />')
        }
    }
    [void]$sb.AppendLine('</vector>')
    $sb.ToString()
}
$AdaptiveXml = @'
<?xml version="1.0" encoding="utf-8"?>
<!-- Adaptive launcher icon (Android 8+). Generated by v2/tools/android/make-icons.ps1. The monochrome layer is the
     Android 13+ themed icon. Important artwork stays inside the 66 dp safe zone of the 108 dp canvas. -->
<adaptive-icon xmlns:android="http://schemas.android.com/apk/res/android">
    <background android:drawable="@drawable/ic_launcher_background" />
    <foreground android:drawable="@drawable/ic_launcher_foreground" />
    <monochrome android:drawable="@drawable/ic_launcher_monochrome" />
</adaptive-icon>
'@

$Densities = [ordered]@{ 'mdpi' = 48; 'hdpi' = 72; 'xhdpi' = 96; 'xxhdpi' = 144; 'xxxhdpi' = 192 }
function Emit-Set($set, [string]$resDir, [bool]$withBackgroundAndXml) {
    $dv = Join-Path $resDir 'drawable-v26'
    if ($withBackgroundAndXml) {
        Write-Text (Join-Path $dv 'ic_launcher_background.xml') (Vector-Xml $set.bg "Adaptive icon background: $($set.name).")
        Write-Text (Join-Path $resDir 'mipmap-anydpi-v26\ic_launcher.xml') $AdaptiveXml
        Write-Text (Join-Path $resDir 'mipmap-anydpi-v26\ic_launcher_round.xml') $AdaptiveXml
    }
    Write-Text (Join-Path $dv 'ic_launcher_foreground.xml') (Vector-Xml $set.fg "Adaptive icon foreground: $($set.name).")
    Write-Text (Join-Path $dv 'ic_launcher_monochrome.xml') (Vector-Xml $set.mono "Themed (monochrome) icon layer: $($set.name).")
    foreach ($e in $Densities.GetEnumerator()) {
        $md = Join-Path $resDir ('mipmap-' + $e.Key)
        if (-not (Test-Path $md)) { New-Item -ItemType Directory -Force $md | Out-Null }
        $b = Render-Masked $set 'legacy-rsq' $e.Value
        $b.Save((Join-Path $md 'ic_launcher.png'), [Drawing.Imaging.ImageFormat]::Png); $b.Dispose()
        $b = Render-Masked $set 'legacy-circle' $e.Value
        $b.Save((Join-Path $md 'ic_launcher_round.png'), [Drawing.Imaging.ImageFormat]::Png); $b.Dispose()
    }
    Write-Host "wrote $($set.name) -> $resDir"
}

$sets = [ordered]@{
    player   = PlayerSet '#12307A' '#04102E' $null 'Player (modern)'
    android6 = PlayerSet '#12307A' '#04102E' 'six' 'Player (Android 6+)'
    selftest = PlayerSet '#0F6B4F' '#04241B' 'check' 'Self-test'
    synth    = SynthSet 'MIDIBottleneck Synth'
}

# A source tree without the companion app (no companion-bass folder, e.g. the public player-only tree): its icon set and its
# preview row are skipped; with the folder present nothing changes.
$hasSynth = Test-Path (Join-Path $Android 'companion-bass\src\main')
if (-not $PreviewOnly) {
    Emit-Set $sets.player (Join-Path $Android 'player\src\main\res') $true
    Emit-Set $sets.android6 (Join-Path $Android 'player\src\android6\res') $false
    Emit-Set $sets.selftest (Join-Path $Android 'selftest\src\main\res') $true
    if ($hasSynth) { Emit-Set $sets.synth (Join-Path $Android 'companion-bass\src\main\res') $true }
}

# ---------------------------------------------------------------- preview sheet
if (-not $NoPreview) {
    $rows = @($sets.player, $sets.android6, $sets.selftest, $sets.synth)
    $resOf = @('player\src\main\res', 'player\src\android6\res', 'selftest\src\main\res', 'companion-bass\src\main\res')
    if (-not $hasSynth) { $rows = @($rows[0..2]); $resOf = @($resOf[0..2]) }
    $cols = @('legacy PNG', 'circle', 'squircle', 'rounded square', 'themed (Android 13)')
    $cell = 176; $labelW = 190; $head = 56; $half = $cell * $cols.Count
    $W = $labelW + 2 * $half; $H = $head + $cell * $rows.Count + 10
    $sheet = New-Object Drawing.Bitmap $W, $H, ([Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [Drawing.Graphics]::FromImage($sheet)
    $g.SmoothingMode = 'AntiAlias'; $g.TextRenderingHint = 'AntiAlias'; $g.InterpolationMode = 'HighQualityBicubic'
    $font = New-Object Drawing.Font 'Segoe UI', 11; $fontB = New-Object Drawing.Font 'Segoe UI', 13, ([Drawing.FontStyle]::Bold)
    $walls = @(
        @{ x = $labelW; name = 'light wallpaper'; c1 = '#EAF0FA'; c2 = '#C4D2EC'; txt = '#1B2333'; mbg = '#D3E3FD'; mfg = '#041E49' },
        @{ x = $labelW + $half; name = 'dark wallpaper'; c1 = '#12151C'; c2 = '#2B3142'; txt = '#E6EAF2'; mbg = '#34425E'; mfg = '#D3E3FD' })
    $g.Clear((ToColor '#EAF0FA'))
    foreach ($w in $walls) {
        $rect = New-Object Drawing.RectangleF ([float]$w.x), 0, ([float]$half), ([float]$H)
        $br = New-Object Drawing.Drawing2D.LinearGradientBrush $rect, (ToColor $w.c1), (ToColor $w.c2), 60
        $g.FillRectangle($br, $rect); $br.Dispose()
        $tb = New-Object Drawing.SolidBrush (ToColor $w.txt)
        $g.DrawString($w.name, $fontB, $tb, ($w.x + 10), 6)
        for ($c = 0; $c -lt $cols.Count; $c++) { $g.DrawString($cols[$c], $font, $tb, ($w.x + $c * $cell + 14), 32) }
        $tb.Dispose()
        for ($r = 0; $r -lt $rows.Count; $r++) {
            $set = $rows[$r]; $y = $head + $r * $cell + 16
            for ($c = 0; $c -lt $cols.Count; $c++) {
                $x = $w.x + $c * $cell + 16
                switch ($c) {
                    0 { $b = New-Object Drawing.Bitmap (Join-Path (Join-Path $Android $resOf[$r]) 'mipmap-xxxhdpi\ic_launcher.png') }
                    1 { $b = Render-Masked $set 'circle' 144 }
                    2 { $b = Render-Masked $set 'squircle' 144 }
                    3 { $b = Render-Masked $set 'rsq' 144 }
                    4 { $b = Render-Masked $set 'circle' 144 $true $w.mbg $w.mfg }
                }
                $g.DrawImage($b, $x, $y, 144, 144); $b.Dispose()
            }
        }
    }
    $lb = New-Object Drawing.SolidBrush (ToColor '#1B2333')
    for ($r = 0; $r -lt $rows.Count; $r++) { $g.DrawString($rows[$r].name, $fontB, $lb, 10, ($head + $r * $cell + 70)) }
    $g.Dispose()
    New-Item -ItemType Directory -Force (Split-Path $PreviewPath -Parent) | Out-Null
    $sheet.Save($PreviewPath, [Drawing.Imaging.ImageFormat]::Png); $sheet.Dispose()
    Write-Host "preview: $PreviewPath"
}
