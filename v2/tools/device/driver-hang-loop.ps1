# Repeats the real-driver Short e2e run (player-e2e.ps1 -Scenario Short) N times, optionally under CPU load, and takes the call
# stacks of a player that stops answering (the "second Play stays Stopped" freeze of prompt 014).
#
#   .\v2\tools\device\driver-hang-loop.ps1 -Exe <player> -Runs 30 -Load 12 -Device OmniMIDI -AllowSound
#   .\v2\tools\device\driver-hang-loop.ps1 -Exe <player> -Runs 5 -Kdmapi -AllowSound
#   .\v2\tools\device\driver-hang-loop.ps1 -Exe <player> -Runs 5 -Device OmniMIDI -Direct -AllowSound
#   -Load N            N busy-loop processes (one per logical processor is a full load) for the whole series
#   -LoadPriority      BelowNormal (default) or Normal (closer to a parallel build)
#   -StackDump <exe>   stackdump.exe (v2\tools\device\stackdump.cpp built for the player's architecture); when the e2e log
#                      shows a FAIL, the player's thread stacks are written next to that run's log, three times 2 s apart
#   -OutDir            folder for the per-run e2e folders and the summary (default v2\out\tool-data\windows-driver-bugs\loop-<stamp>)
# Same rules as player-e2e.ps1: hidden desktop, real output only with -AllowSound, one program on the driver at a time.
# Ends with HANG-LOOP: <passed>/<runs> passed, <hangs> hangs.
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$Exe,
    [int]$Runs = 10,
    [int]$Load = 0,
    [ValidateSet('BelowNormal', 'Normal')][string]$LoadPriority = 'BelowNormal',
    [string]$Device = '',
    [switch]$Kdmapi,
    [switch]$Direct,
    [switch]$AllowSound,
    [string]$StackDump = '',
    [string]$OutDir = ''
)
$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot
$repo = (Resolve-Path (Join-Path $here '..\..\..')).Path
if (-not $OutDir) { $OutDir = Join-Path $repo ("v2\out\tool-data\windows-driver-bugs\loop-{0}" -f (Get-Date -Format 'yyyyMMdd-HHmmss')) }
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$Exe = (Resolve-Path -LiteralPath $Exe).Path
$exeName = [IO.Path]::GetFileNameWithoutExtension($Exe)
$summary = Join-Path $OutDir 'summary.txt'

$loaders = @()
try {
    for ($i = 0; $i -lt $Load; $i++) {
        $p = Start-Process powershell.exe -ArgumentList '-NoProfile', '-Command', 'while ($true) { $x = 1; for ($k = 0; $k -lt 100000; $k++) { $x = $x * 3 % 7 } }' -WindowStyle Hidden -PassThru
        try { $p.PriorityClass = $LoadPriority } catch {}
        $loaders += $p
    }
    if ($Load -gt 0) { Start-Sleep -Milliseconds 1500 }
    $pass = 0; $hangs = 0; $other = 0
    for ($r = 1; $r -le $Runs; $r++) {
        $runDir = Join-Path $OutDir ("run{0:D2}" -f $r)
        $ea = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', (Join-Path $here 'player-e2e.ps1'), '-Exe', $Exe, '-Scenario', 'Short', '-OutDir', $runDir)
        if ($Kdmapi) { $ea += '-Kdmapi' } else { $ea += @('-Device', $Device) }
        if ($Direct) { $ea += '-Direct' }
        if ($AllowSound) { $ea += '-AllowSound' }
        $logOut = Join-Path $OutDir ("run{0:D2}.txt" -f $r)
        $e2e = Start-Process powershell.exe -ArgumentList (($ea | ForEach-Object { if ($_ -match '\s') { '"' + $_ + '"' } else { $_ } }) -join ' ') -RedirectStandardOutput $logOut -RedirectStandardError ($logOut + '.err') -WindowStyle Hidden -PassThru
        $dumped = $false
        $deadline = (Get-Date).AddMinutes(6)
        while (-not $e2e.HasExited -and (Get-Date) -lt $deadline) {
            Start-Sleep -Milliseconds 500
            if (-not $dumped -and $StackDump) {
                $log = Join-Path $runDir 'e2e.log'
                $text = ''
                try { $fs = New-Object IO.FileStream($log, 'Open', 'Read', 'ReadWrite'); $sr = New-Object IO.StreamReader($fs); $text = $sr.ReadToEnd(); $sr.Close() } catch {}
                if ($text -match 'FAIL ') {
                    $dumped = $true
                    $players = @(Get-Process -Name $exeName -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $Exe })
                    foreach ($pl in $players) {
                        for ($k = 1; $k -le 3; $k++) {
                            & $StackDump $pl.Id (Join-Path $runDir ("stacks-{0}-{1}.txt" -f $pl.Id, $k)) | Out-Null
                            Start-Sleep -Seconds 2
                        }
                    }
                }
            }
        }
        if (-not $e2e.HasExited) { $e2e.Kill() }
        $text = if (Test-Path $logOut) { Get-Content $logOut -Raw } else { '' }
        $verdict = if ($text -match 'PLAYER-E2E: PASS') { $pass++; 'PASS' }
                   elseif ($text -match 'FAIL [^\r\n]*(did not answer|still running 25 s|second Play)') { $hangs++; 'HANG' }
                   elseif ($text -match 'FAIL player exit code 0: player exit code 2') { $hangs++; 'HANG-AT-EXIT (driver close timed out; process ended by the player)' }
                   else { $other++; 'FAIL' }
        $line = "{0} run{1:D2} {2}{3}" -f (Get-Date -Format 'hh:mm:ss tt'), $r, $verdict, $(if ($dumped) { ' (stacks taken)' } else { '' })
        Add-Content -Path $summary -Value $line
        Write-Host $line
    }
    $final = "HANG-LOOP: $pass/$Runs passed, $hangs hangs, $other other failures (load $Load x $LoadPriority)"
    Add-Content -Path $summary -Value $final
    Write-Host $final
}
finally {
    foreach ($p in $loaders) { try { if (-not $p.HasExited) { $p.Kill() } } catch {} }
}
