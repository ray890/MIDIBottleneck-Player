# Starts the headless Android emulator (AVD midibn-api36), installs the player and self-test APKs, runs the self-test in the app
# and prints its result lines. Bounded by -TotalMinutes: every wait has its own limit, the emulator is stopped by the PIDs this
# script started, and the outcome is reported instead of waiting forever. Written by an earlier change (12-11).
#
#   powershell -NoProfile -File v2\tools\android\emulator-selftest.ps1 -ApkDir <folder with the 4 APKs> -OutDir <results folder>
#       [-Flavors modern,android6] [-Quick] [-TotalMinutes 30] [-KeepEmulator]
#
# Only an adb serial "emulator-*" is ever used (every adb call has -s). A phone on USB is never touched, never listed as a target.
# The APKs: player-modern-debug.apk, selftest-modern-debug.apk, player-android6-debug.apk, selftest-android6-debug.apk (any
# folder tree under -ApkDir is searched by file name). Installs use "install -r" (never uninstall).
# Known start failure (12-11): a stale  <avd>\hardware-qemu.ini.lock\pid  naming a dead emulator process made the new emulator
# hang before its first lines of output (never "offline" in adb: no device at all). The script moves such a lock aside first.
param(
    [Parameter(Mandatory)][string]$ApkDir,
    [Parameter(Mandatory)][string]$OutDir,
    [string[]]$Flavors = @('modern', 'android6'),
    [switch]$Quick,
    [int]$TotalMinutes = 30,
    [int]$BootMinutes = 4,
    [int]$SelfTestMinutes = 15,   # per flavor; the quick run is shorter (not measured yet)
    [switch]$KeepEmulator,
    [string]$Kit = $(if ($env:ANDROID_KIT) { $env:ANDROID_KIT } else { 'D:\Android' }),
    [string]$Avd = 'midibn-api36'
)
$ErrorActionPreference = 'Stop'
$Flavors = @($Flavors | ForEach-Object { $_ -split ',' } | Where-Object { $_ })
$env:ANDROID_HOME = Join-Path $Kit 'Sdk'; $env:ANDROID_SDK_ROOT = $env:ANDROID_HOME
$env:ANDROID_USER_HOME = Join-Path $Kit 'user-home'; $env:ANDROID_AVD_HOME = Join-Path $Kit 'avd'
$adb = Join-Path $env:ANDROID_HOME 'platform-tools\adb.exe'
$emu = Join-Path $env:ANDROID_HOME 'emulator\emulator.exe'
New-Item -ItemType Directory -Force $OutDir | Out-Null
$report = Join-Path $OutDir 'report.txt'
$overall = Get-Date
$deadline = $overall.AddMinutes($TotalMinutes)
$script:emuProc = $null
$script:serial = $null
function Write-Report([string]$s) { $l = ('{0:HH:mm:ss} {1}' -f (Get-Date), $s); Write-Host $l; Add-Content -Path $report -Value $l }
function Test-Time { return ((Get-Date) -lt $deadline) }
function Invoke-Adb([string[]]$a) { $ErrorActionPreference = 'Continue'; & $adb -s $script:serial @a 2>&1 }   # function-local: adb's stderr text is data, not a script failure

function Stop-OwnEmulator {
    if ($KeepEmulator) { Write-Report "emulator left running (-KeepEmulator): serial $script:serial, PID $($script:emuProc.Id)"; return }
    if ($script:serial) { try { $ErrorActionPreference = 'Continue'; & $adb -s $script:serial emu kill 2>&1 | Out-Null; $ErrorActionPreference = 'Stop' } catch { } }
    if ($script:emuProc) {
        Start-Sleep -Seconds 5
        $kids = @(Get-CimInstance Win32_Process -Filter "ParentProcessId=$($script:emuProc.Id)" -ErrorAction SilentlyContinue)
        foreach ($k in $kids) { try { Stop-Process -Id $k.ProcessId -Force -ErrorAction SilentlyContinue } catch { } }
        try { Stop-Process -Id $script:emuProc.Id -Force -ErrorAction SilentlyContinue } catch { }
        Write-Report "emulator stopped (own PID $($script:emuProc.Id) and its $($kids.Count) child process(es))"
    }
}

$result = 'UNKNOWN'
try {
    foreach ($n in @('player', 'selftest')) { foreach ($f in $Flavors) {
        $hit = Get-ChildItem -Path $ApkDir -Recurse -Filter "$n-$f-debug.apk" -ErrorAction SilentlyContinue | Select-Object -First 1
        if (-not $hit) { throw "APK not found: $n-$f-debug.apk under $ApkDir" }
    } }
    if (@(& $adb devices | Select-String -Pattern '^emulator-\d+\s+(device|offline)').Count -gt 0) {
        throw 'an emulator is already running; this script starts its own and will not touch another (stop it first, or run the steps by hand)'
    }

    # ---- stale lock check (the 12-11 failure) -------------------------------------------------------------------
    $lockDir = Join-Path $env:ANDROID_AVD_HOME "$Avd.avd\hardware-qemu.ini.lock"
    $pidFile = Join-Path $lockDir 'pid'
    if (Test-Path $pidFile) {
        $lockPid = [int]((Get-Content $pidFile -TotalCount 1) -replace '\D', '0')
        if ($lockPid -gt 0 -and -not (Get-Process -Id $lockPid -ErrorAction SilentlyContinue)) {
            $aside = $lockDir + '.stale-' + (Get-Date -Format 'MMdd-HHmmss')
            Rename-Item $lockDir (Split-Path $aside -Leaf)
            Write-Report "stale emulator lock (pid $lockPid is not running) moved to $aside"
        } elseif ($lockPid -gt 0) {
            Write-Report "NOTE: lock names a running process $lockPid; the start may wait for it"
        }
    }

    # ---- start --------------------------------------------------------------------------------------------------
    $outLog = Join-Path $OutDir 'emulator-out.log'; $errLog = Join-Path $OutDir 'emulator-err.log'
    $script:emuProc = Start-Process $emu -ArgumentList @('-avd', $Avd, '-no-window', '-no-audio', '-no-boot-anim', '-no-snapshot', '-gpu', 'swiftshader_indirect', '-verbose') `
        -PassThru -WindowStyle Hidden -RedirectStandardOutput $outLog -RedirectStandardError $errLog
    $null = $script:emuProc.Handle   # keeps hold of the process so ExitCode is not empty in Windows PowerShell 5.1
    Write-Report "emulator started: PID $($script:emuProc.Id), logs $outLog"
    $bootEnd = (Get-Date).AddMinutes($BootMinutes)
    $startedAt = Get-Date
    $booted = $false
    while ((Get-Date) -lt $bootEnd -and (Test-Time)) {
        Start-Sleep -Seconds 5
        if ($script:emuProc.HasExited) { throw "emulator process exited early (code $($script:emuProc.ExitCode)); see $outLog" }
        $line = @(& $adb devices | Select-String -Pattern '^(emulator-\d+)\s+device' | ForEach-Object { $_.Matches[0].Groups[1].Value })
        if ($line.Count -gt 0) {
            $script:serial = $line[0]
            if ((("" + (& $adb -s $script:serial shell getprop sys.boot_completed 2>$null)).Trim()) -eq '1') { $booted = $true; break }
        }
        # no output at all after 90 s: the hang seen on 12-11 (stale lock) or a hypervisor problem
        if (((Get-Date) - $startedAt).TotalSeconds -gt 90 -and (Get-Item $outLog).Length -lt 2000) {
            $tail = (Get-Content $outLog -Tail 3) -join ' | '
            throw "no start after 90 s: emulator output stopped at: $tail (compare: a good start prints 'Increasing RAM size' within seconds; 12-11 cause: stale hardware-qemu.ini.lock)"
        }
    }
    if (-not $booted) { throw "the emulator did not finish booting within $BootMinutes minutes (adb: $((& $adb devices | Select-Object -Skip 1) -join ' / ')); see $outLog" }
    Write-Report ("booted: {0}, {1:N0} s; API {2}, ABI {3}" -f $script:serial, ((Get-Date) - $startedAt).TotalSeconds,
        ("" + (Invoke-Adb @('shell', 'getprop', 'ro.build.version.sdk'))).Trim(), ("" + (Invoke-Adb @('shell', 'getprop', 'ro.product.cpu.abi'))).Trim())
    Invoke-Adb @('shell', 'settings', 'put', 'global', 'stay_on_while_plugged_in', '7') | Out-Null   # emulator setting only
    Invoke-Adb @('shell', 'input', 'keyevent', '82') | Out-Null

    $failures = 0
    foreach ($f in $Flavors) {
        if (-not (Test-Time)) { Write-Report "total time limit reached before flavor $f"; $failures++; break }
        $suffix = if ($f -eq 'android6') { '.android6' } else { '' }
        $playerApk = (Get-ChildItem -Path $ApkDir -Recurse -Filter "player-$f-debug.apk" | Select-Object -First 1).FullName
        $stApk = (Get-ChildItem -Path $ApkDir -Recurse -Filter "selftest-$f-debug.apk" | Select-Object -First 1).FullName
        foreach ($apk in @($playerApk, $stApk)) {
            $r = (Invoke-Adb @('install', '-r', $apk)) -join ' '
            Write-Report "install $(Split-Path $apk -Leaf): $r"
            if ($r -notmatch 'Success') { $failures++ }
        }
        # the player starts and stays alive for 8 s (its launcher activity is whatever the manifest says)
        $pkg = "org.midibottleneck.player$suffix"
        Invoke-Adb @('logcat', '-c') | Out-Null
        Invoke-Adb @('shell', 'monkey', '-p', $pkg, '-c', 'android.intent.category.LAUNCHER', '1') | Out-Null
        Start-Sleep -Seconds 8
        $alive = ("" + (Invoke-Adb @('shell', 'pidof', $pkg))).Trim()
        $crash = @(Invoke-Adb @('logcat', '-d', '-b', 'crash') | Select-Object -Last 5) -join ' | '
        if ($alive) { Write-Report "player ${f}: running (pid $alive)" } else { Write-Report "player ${f}: NOT running; crash log: $crash"; $failures++ }
        Invoke-Adb @('shell', 'am', 'force-stop', $pkg) | Out-Null

        # the self-test: open, tap the run button found by its text, wait for summary.txt to end with OVERALL
        $stPkg = "org.midibottleneck.selftest$suffix"
        Invoke-Adb @('shell', 'rm', '-rf', "/sdcard/Android/data/$stPkg/files/20*") | Out-Null
        Invoke-Adb @('shell', 'am', 'start', '-n', "$stPkg/org.midibottleneck.selftest.MainActivity") | Out-Null
        Start-Sleep -Seconds 4
        $label = if ($Quick) { 'quick self-test' } else { 'full self-test' }
        $tapped = $false
        for ($try = 0; $try -lt 5 -and -not $tapped; $try++) {
            Invoke-Adb @('shell', 'uiautomator', 'dump', '/sdcard/tipand-ui.xml') | Out-Null
            $xml = (Invoke-Adb @('exec-out', 'cat', '/sdcard/tipand-ui.xml')) -join "`n"
            if ($xml -match ('text="[^"]*' + $label + '[^"]*"[^>]*bounds="\[(\d+),(\d+)\]\[(\d+),(\d+)\]"')) {
                $x = [int](([int]$Matches[1] + [int]$Matches[3]) / 2); $y = [int](([int]$Matches[2] + [int]$Matches[4]) / 2)
                Invoke-Adb @('shell', 'input', 'tap', "$x", "$y") | Out-Null
                $tapped = $true; Write-Report "self-test ${f}: tapped '$label' at $x,$y"
            } else { Start-Sleep -Seconds 3 }
        }
        if (-not $tapped) { Write-Report "self-test ${f}: button '$label' not found on screen (a permission box?). Screen text: $((([regex]::Matches($xml,'text=\"([^\"]+)\"') | ForEach-Object { $_.Groups[1].Value }) | Select-Object -First 8) -join ' / ')"; $failures++; continue }
        $stEnd = (Get-Date).AddMinutes($SelfTestMinutes)
        $summary = $null
        while ((Get-Date) -lt $stEnd -and (Test-Time)) {
            Start-Sleep -Seconds 15
            $found = ("" + (Invoke-Adb @('shell', "ls /sdcard/Android/data/$stPkg/files/*/summary.txt 2>/dev/null"))).Trim() -split "`n" | Select-Object -Last 1
            if ($found -and $found -match 'summary\.txt') {
                $text = (Invoke-Adb @('exec-out', 'cat', $found.Trim())) -join "`n"
                if ($text -match 'OVERALL (PASS|FAIL)') { $summary = $text; $summaryPath = $found.Trim(); break }
            }
            $prog = ("" + (Invoke-Adb @('shell', "cat /sdcard/Android/data/$stPkg/files/*/progress.txt 2>/dev/null | tail -n 1"))).Trim()
            Write-Report "self-test ${f}: running... $prog"
        }
        if ($summary) {
            $dest = Join-Path $OutDir "selftest-$f"; New-Item -ItemType Directory -Force $dest | Out-Null
            & $adb -s $script:serial pull (Split-Path $summaryPath -Parent) $dest 2>&1 | Out-Null
            Set-Content -Path (Join-Path $dest 'summary-copy.txt') -Value $summary
            Write-Report "self-test ${f}: summary lines (full folder pulled to $dest):"
            ($summary -split "`n" | Where-Object { $_.Trim() } | Select-Object -Last 40) | ForEach-Object { Write-Report "    $_" }
            if ($summary -notmatch 'OVERALL PASS') { $failures++ }
        } else { Write-Report "self-test ${f}: NO RESULT within the limit (last progress line above); the app may still be running"; $failures++ }
    }
    $result = if ($failures -eq 0) { 'ALL PASS' } else { "$failures PROBLEM(S)" }
}
catch { Write-Report "STOPPED: $($_.Exception.Message)"; $result = 'ERROR' }
finally {
    Stop-OwnEmulator
    Write-Report "RESULT: $result (total $([int]((Get-Date) - $overall).TotalMinutes) min)"
}
