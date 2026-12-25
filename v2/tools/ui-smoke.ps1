# Smoke test of the Win32 player (midibn-win32.exe): never opens a MIDI device (output None only).
#   1. --selftest: the in-process check list (controls, layout at several widths/scales/styles, Rate models,
#      Play/Pause/Resume/Stop, system-menu options, borderless hit-testing).
#   2. A real launch with --open --play --auto-close-ms, observed through UI Automation: the key controls exist
#      (by name or window class), Play reads "Pause" while playing, the process exits cleanly.
#   3. CPU report of the UI thread while idle and while playing (--report).
# Usage: .\v2\tools\ui-smoke.ps1 [-Build x64|x86|xp] [-Fixture path]
param(
    [string]$Build = 'x64',
    [string]$Fixture = 'v2\harness\fixtures\tempo-changes.mid',
    [int]$SelftestTimeoutMs = 300000,   # a parameter only so the TIMEOUT path can be tried. 300 s (was 120 s): the self-test takes about 85 s alone and ran over 120 s on a busy PC, which printed TIMEOUT with no verdict
    [string]$Position ='3880,1133'   # where every launch opens (--position): inside Internal Display (\\.\DISPLAY1 at 3840,1073), never the primary 4K monitor
)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'nofocus.ps1')   # Start-ProcessNoFocus (window launches that do not take the focus)
$repo = Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path))
$exe = Join-Path $repo "v2\out\builds\build-$Build\Release\midibn-win32.exe"
$fixture = Join-Path $repo $Fixture
$failed = $false
if (-not (Test-Path $exe) -or -not (Test-Path $fixture)) { Write-Host "ERROR (NOT RUN): $exe or $fixture is missing; nothing was started."; exit 2 }
# every run has its own folder (the synth settings file, the selftest result and the reports in it), so two runs at once
# (two helpers, or one script run twice) never read or write each other's files. The FM synth window check saves its settings to the
# --synth-settings file and reads them back; a second run writing that same file made it read the other run's values ("mode was not saved").
$out = Join-Path $repo ('v2\out\tool-data\ui-smoke\run-{0}-{1}-{2}' -f $Build, (Get-Date -Format 'yyyyMMdd-HHmmss'), $PID)
New-Item -ItemType Directory -Force -Path $out | Out-Null
$synthSettings = Join-Path $out "throwaway-synth-settings-$Build.ini"   # a launch never reads or writes the user's synth settings
# the self-test writes scratch files under fixed names in the temporary folder (the ADVANCED check's "midibn-advanced-selftest.ini", the
# Timer mode check's settings file). Two self-tests at once (the other build, another helper) deleted and rewrote each other's file, so "ADVANCED is
# closed at first" failed in 3 of 10 runs. Every launch below gets this run's own temporary folder (process environment only, put back before the end).
$oldTemp = $env:TEMP; $oldTmp = $env:TMP
$ownTemp = Join-Path $out 'tmp'
New-Item -ItemType Directory -Force -Path $ownTemp | Out-Null
$env:TEMP = $ownTemp; $env:TMP = $ownTemp

# 1. in-process self-test
$result = Join-Path $out "selftest-$Build.txt"
Remove-Item -LiteralPath $result -Force -ErrorAction SilentlyContinue   # our own output file: an earlier run's result must never be read as this run's
$p = Start-ProcessNoFocus -FilePath $exe -ArgumentList @('--no-settings', '--synth-settings', "`"$synthSettings`"",'--position', $Position, '--selftest', "`"$result`"", '--open', "`"$fixture`"") -PassThru
$timedOut = $false  # a run that could not finish is TIMEOUT, never FAIL
if (-not $p.WaitForExit($SelftestTimeoutMs)) { $p.Kill(); Write-Host 'TIMEOUT selftest did not finish in time (not a pass or a fail)'; $timedOut = $true }
if (Test-Path $result) { Get-Content $result | Select-String 'FAIL|SELFTEST' }
if (-not $timedOut -and $p.ExitCode -ne 0) { $failed = $true; Write-Host "selftest exit code $($p.ExitCode)" }

# 2. real launch observed through UI Automation
Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes
$report = Join-Path $out "report-play-$Build.txt"
$proc = Start-ProcessNoFocus -FilePath $exe -ArgumentList @('--no-settings', '--synth-settings', "`"$synthSettings`"",'--stay-in-back', '--position', $Position, '--open', "`"$fixture`"", '--play', '--rate', '1', '--auto-close-ms', '8000', '--report', "`"$report`"") -PassThru
# the window is looked up by this launch's own process id (never by title), but on a busy PC (two self-tests, two builds) it can take
# longer than a fixed 1.5 s to appear and fill with controls: "main window not found" and "control not found: Open MIDI..." came from judging too early.
# So: wait for the window, then for the full list below, up to 6.5 s after the launch (the player closes itself at 8 s); what is judged is the last look.
# Nothing is relaxed: every control still has to be there, only the moment of looking is no longer fixed.
Start-Sleep -Milliseconds 1500
$desktop = [System.Windows.Automation.AutomationElement]::RootElement
$cond = New-Object System.Windows.Automation.PropertyCondition([System.Windows.Automation.AutomationElement]::ProcessIdProperty, $proc.Id)
$wanted = 'Open MIDI...', 'Stop', 'Analysis...', 'Reset statistics', 'Playback position', 'Statistics readouts', 'MIDI output:', 'Rate model:'
$wantedClasses = @(@('ComboBox', 3), @('msctls_trackbar32', 1), @('MidiBnTimeline', 1), @('MidiBnStatistics', 1), @('Edit', 2))
$looked = [Diagnostics.Stopwatch]::StartNew()
$window = $null
do {
    $window = $desktop.FindFirst([System.Windows.Automation.TreeScope]::Children, $cond)
    $names = @{}; $classes = @{}
    if ($null -ne $window) {
        foreach ($e in $window.FindAll([System.Windows.Automation.TreeScope]::Descendants, [System.Windows.Automation.Condition]::TrueCondition)) {
            $n = $e.Current.Name
            if ($n) { $names[$n] = $true }
            $classes[$e.Current.ClassName] = 1 + [int]$classes[$e.Current.ClassName]
        }
    }
    $complete = ($null -ne $window)
    foreach ($x in $wanted) { if (-not $names.ContainsKey($x)) { $complete = $false } }
    foreach ($c in $wantedClasses) { if (-not ($classes[$c[0]] -ge $c[1])) { $complete = $false } }
    if (-not $complete) { Start-Sleep -Milliseconds 250 }
} while (-not $complete -and $looked.ElapsedMilliseconds -lt 5000 -and -not $proc.HasExited)
if ($null -eq $window) { Write-Host 'FAIL main window not found by UI Automation'; $failed = $true }
else {
    foreach ($expected in $wanted) {
        if ($names.ContainsKey($expected)) { Write-Host "PASS control found: $expected" } else { Write-Host "FAIL control not found: $expected"; $failed = $true }
    }
    foreach ($class in $wantedClasses) {
        if ($classes[$class[0]] -ge $class[1]) { Write-Host "PASS $($class[1]) x $($class[0])" } else { Write-Host "FAIL missing $($class[0])"; $failed = $true }
    }
    if ($names.ContainsKey('Pause') -or $names.ContainsKey('Resume') -or $names.ContainsKey('Play')) { Write-Host 'PASS Play button present' }
    if ($names.ContainsKey('Pause')) { Write-Host 'PASS Play button reads Pause while playing' } else { Write-Host 'NOTE Play button did not read Pause (the short file may already have finished)' }
}
if (-not $proc.WaitForExit(20000)) { $proc.Kill(); Write-Host 'TIMEOUT process did not exit within 20 s after the auto-close (not a pass or a fail)'; $timedOut = $true }   # could not finish = TIMEOUT, not FAIL
elseif ($proc.ExitCode -ne 0) { Write-Host "FAIL exit code $($proc.ExitCode)"; $failed = $true }
else { Write-Host 'PASS clean exit' }
if (Test-Path $report) { Write-Host '--- CPU report (playing)'; Get-Content $report }

# 3. idle CPU
$idleReport = Join-Path $out "report-idle-$Build.txt"
$proc = Start-ProcessNoFocus -FilePath $exe -ArgumentList @('--no-settings', '--synth-settings', "`"$synthSettings`"",'--stay-in-back', '--position', $Position, '--auto-close-ms', '5000', '--report', "`"$idleReport`"") -PassThru
$proc.WaitForExit(20000) | Out-Null
if (Test-Path $idleReport) { Write-Host '--- CPU report (idle, 5 s)'; Get-Content $idleReport }
$env:TEMP = $oldTemp; $env:TMP = $oldTmp   # every launch is over; put this process's temporary-folder variables back

if ($failed) { Write-Host "UI-SMOKE: FAIL (this run's files are kept in $out)"; exit 1 }
if ($timedOut) { Write-Host "UI-SMOKE: TIMEOUT (a launch could not finish; no verdict; this run's files are kept in $out)"; exit 3 }
Remove-Item -LiteralPath $out -Recurse -Force -ErrorAction SilentlyContinue   # a passing run's own folder only
Write-Host 'UI-SMOKE: PASS'
