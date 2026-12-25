# one GS reset in two buffers through the finished Synth app in BASSMIDI mode. Start it with v2/tools/visual/run-hidden.ps1.
#   finished_app_parts.ps1 -App <MIDIBottleneckSynth.exe> -Sender <synth_send_parts.exe> -Bass <folder with bass.dll and bassmidi.dll>
# The app is copied to a folder of its own (own settings, nothing saved, volume 0; no note is sent). exit 0 = BASSMIDI got one whole
# message, 1 = it got something else, 2 = not run.
param([string]$App, [string]$Sender, [string]$Bass)
foreach ($p in $App, $Sender, "$Bass\bassmidi.dll") { if (-not $p -or -not (Test-Path -LiteralPath $p)) { "NOT RUN: missing '$p'"; exit 2 } }
if (Get-Process MIDIBottleneckSynth -ErrorAction SilentlyContinue) { "NOT RUN: a Synth is running already"; exit 2 }
$dir = Join-Path $env:TEMP ("synthparts-" + $PID)
New-Item -ItemType Directory -Path $dir | Out-Null
$code = 2
$proc = $null
try {
    Copy-Item -LiteralPath $App -Destination $dir
    [IO.File]::WriteAllText("$dir\MIDIBottleneckSynth.ini", "volume=0`r`n")
    $stats = "$dir\stats.txt"
    $proc = Start-Process -FilePath "$dir\MIDIBottleneckSynth.exe" -PassThru -ArgumentList "--mode bassmidi --bass-folder `"$Bass`" --no-save --stay-in-back --exit-after-ms 7000 --stats-out `"$stats`""
    Start-Sleep -Milliseconds 2500
    & $Sender $proc.Id
    $sent = $LASTEXITCODE
    if (-not $proc.WaitForExit(20000)) { "ERROR: the app did not end by itself"; }
    elseif ($sent -ne 0 -or -not (Test-Path -LiteralPath $stats)) { "NOT RUN: sender $sent, figures written: $(Test-Path -LiteralPath $stats)" }
    else {
        $v = @{}
        foreach ($m in [regex]::Matches([IO.File]::ReadAllText($stats), '(\w+)=([^\s]*)')) { $v[$m.Groups[1].Value] = $m.Groups[2].Value }
        "mode $($v.mode), handed over by the program $($v.attempts), System Exclusive $($v.sysex), given to BASSMIDI $($v.bass_applied), lost $($v.synth_lost), BASSMIDI $($v.bassmidi_version)"
        if (-not $v.bass_applied -or $v.clients_seen -ne '1') { "NOT RUN: figures missing or no program seen ($($v.bass_error))" }
        elseif ($v.sysex -eq '1' -and $v.bass_applied -eq '1' -and $v.synth_lost -eq '0') { "PASS: one whole message"; $code = 0 }
        else { "FAIL: not one whole message"; $code = 1 }
    }
}
finally {
    if ($proc -and -not $proc.HasExited) { Stop-Process -Id $proc.Id -Force }
    Start-Sleep -Milliseconds 300
    Remove-Item -LiteralPath $dir -Recurse -Force -ErrorAction SilentlyContinue
}
exit $code
