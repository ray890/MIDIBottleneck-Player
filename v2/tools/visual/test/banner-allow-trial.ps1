# Trial of the Track routing banner allowance in visual-gate.ps1 (item 1; project decision).
# Takes the real 'bg|^MidiBnRoutingDialog$|...' entries out of visual-gate.ps1 (so it tests what the gate uses) and runs
# PixelCheck on a synthetic picture: a face-coloured window with one button and one full-width 380x40 band.
# Cases: band colour x window class -> expected PASS or FAIL. Ends TRIAL: PASS / TRIAL: FAIL / TRIAL: ERROR.
# Run from the repository root:  powershell -NoProfile -File v2\tools\visual\test\banner-allow-trial.ps1
$ErrorActionPreference = 'Stop'
try {
    $here = Join-Path (Get-Location) 'v2\tools\visual'
    $gate = Join-Path $here 'visual-gate.ps1'
    if (-not (Test-Path -LiteralPath $gate)) { throw "not run from the repository root: $gate missing" }
    Add-Type -Path (Join-Path $here 'PixelCheck.cs') -ReferencedAssemblies System.Drawing
    Add-Type -AssemblyName System.Drawing
    $allow = [string[]]@(Select-String -LiteralPath $gate -Pattern "^\s*'bg\|\^MidiBnRoutingDialog\$\|" | ForEach-Object { $_.Line.Trim().Trim(',').Trim("'") })
    if ($allow.Count -ne 5) { throw "expected 5 banner allowances in visual-gate.ps1, found $($allow.Count)" }
    $bgc = 0xF0F0F0
    function Run-Case([string]$cls, [int[]]$rgb) {
        $png = Join-Path $env:TEMP ("banner-trial-{0}.png" -f [guid]::NewGuid())
        $b = New-Object System.Drawing.Bitmap 400, 300
        $g = [System.Drawing.Graphics]::FromImage($b)
        $g.Clear([System.Drawing.Color]::FromArgb(240, 240, 240))
        $g.FillRectangle((New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::FromArgb($rgb[0], $rgb[1], $rgb[2]))), 10, 20, 380, 40)
        $g.DrawRectangle([System.Drawing.Pens]::Black, 300, 250, 79, 29)   # the fake button gets a visible frame
        $g.Dispose(); $b.Save($png, [System.Drawing.Imaging.ImageFormat]::Png); $b.Dispose()
        $top = "1`t0`t$cls`t0`t0`t0`t400`t300`t0`t0`t400`t300`t10CF0000`t00000000`tTrack routing"
        $btn = "2`t1`tButton`t5`t300`t250`t380`t280`t300`t250`t380`t280`t50010000`t00000000`tOK"
        $res = [PixelCheck]::Run($png, [string[]]@($top, $btn), $allow, $bgc)
        Remove-Item -LiteralPath $png -Force
        return $res
    }
    $banner = @(@(227,244,230), @(255,244,214), @(255,232,217), @(253,227,227), @(236,238,241))
    $cases = @()
    foreach ($c in $banner) { $cases += ,@('MidiBnRoutingDialog', $c, 'PASS') }                    # each banner colour in the routing window: allowed
    $cases += ,@('MidiBnRoutingDialog', @(253,227,228), 'FAIL')                                    # one step off a banner colour, routing window: still fails
    $cases += ,@('MidiBnRoutingDialog', @(255,255,255), 'FAIL')                                    # white, routing window: still fails
    $cases += ,@('MidiBnRoutingDialog', @(200,200,200), 'FAIL')                                    # another wrong colour: still fails
    foreach ($c in $banner) { $cases += ,@('MidiBnMainWindow', $c, 'FAIL') }                       # banner colours in another window: fail
    $cases += ,@('MidiBnRoutingDialogX', @(253,227,227), 'FAIL')                                   # class only by exact name
    $bad = 0
    foreach ($c in $cases) {
        $r = Run-Case $c[0] $c[1]
        foreach ($l in $r.Lines) { Write-Output ("       " + $l) }
        $got = if ($r.Fails -eq 0) { 'PASS' } else { 'FAIL' }
        $ok = ($got -eq $c[2])
        if (-not $ok) { $bad++ }
        Write-Output ("{0} {1} {2} -> gate says {3}, expected {4} (allowed={5} fails={6})" -f $(if ($ok) { 'ok  ' } else { 'WRONG' }), $c[0], ($c[1] -join ','), $got, $c[2], $r.Allowed, $r.Fails)
    }
    if ($bad -eq 0) { Write-Output "TRIAL: PASS ($($cases.Count) cases)"; exit 0 } else { Write-Output "TRIAL: FAIL ($bad of $($cases.Count) cases wrong)"; exit 1 }
} catch { Write-Output "TRIAL: ERROR $($_.Exception.Message)"; exit 1 }
