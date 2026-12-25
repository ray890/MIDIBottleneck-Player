# No-phone test of the user-passages summary row with -UserRepeats > 1. Extracts the helper functions from
# run-device-measurements.ps1 (the script itself is not run) and feeds fake repeat rows.
$ErrorActionPreference = 'Stop'
$src = Join-Path $PSScriptRoot 'run-device-measurements.ps1'
$ast = [Management.Automation.Language.Parser]::ParseFile($src, [ref]$null, [ref]$null)
foreach ($n in 'Get-Median', 'Cell', 'Format-PassageSummaryRow') {
    $f = $ast.Find({ param($a) $a -is [Management.Automation.Language.FunctionDefinitionAst] -and $a.Name -eq $n }, $true)
    if (-not $f) { throw "function $n not found" }
    . ([scriptblock]::Create($f.Extent.Text))
}
function Row($instr, $ev, $late, $stall, $speed, $cap, $held, $result = 'ok', $chase = 'on') {
    [pscustomobject]@{ program = 'P'; path = 'direct'; instr = $instr; events_sent = $ev; throughput_over_ended_meps = '1.5'; max_lag_ms = '2'; max_lag_at_mark_ms = '1'
        a_late_us_p50 = $late; a_late_us_p99 = $late; a_late_us_max = $late; a_stall_count_gt_1ms = $stall; eff_speed_passage_overall_pct = $speed; eff_speed_passage_min_pct = $speed
        capped = $cap; wall_cap_s = '60'; held_at_start_voices = $held; chase = $chase; result = $result }
}
# repeat 1 has empty values and no cap, repeat 2/3 have values; repeat 2 hit the cap
$rows = @(
    (Row 'count' '1000' '' '' '' 'no' '0'), (Row 'count' '1200' '' '' '99.5' 'yes' '4'), (Row 'count' '1100' '' '' '98.0' 'no' '0'),
    (Row 'sample' '1000' '' '' '' 'no' '0'), (Row 'sample' '1200' '5.0' '3' '99.5' 'no' '0'), (Row 'sample' '1100' '7.0' '1' '98.0' 'no' '0'))
$new = Format-PassageSummaryRow $rows
# BEFORE: the old logic (decided from the first repeat only), copied from git 8afebac1 for the comparison
$cntAll = @($rows | ? { $_.instr -eq 'count' }); $smpAll = @($rows | ? { $_.instr -eq 'sample' }); $head = $cntAll[0]; $smp = $smpAll[0]
$oldLate = if ($smp -and $smp.a_late_us_p50) { 'value' } else { 'n/a' }
$oldStall = if ($smp -and $smp.a_stall_count_gt_1ms) { 'value' } else { 'n/a' }
$oldSpeed = if ($head.eff_speed_passage_overall_pct) { 'value' } else { 'n/a' }
$oldCap = if ($head.capped -eq 'yes') { 'YES' } else { 'no' }
"BEFORE: events=$($head.events_sent) late=$oldLate stall=$oldStall speed=$oldSpeed capped=$oldCap held=$($head.held_at_start_voices)"
"AFTER : $new"
$cells = $new.Trim('|').Split('|') | % { $_.Trim() }
$fail = @()
$fail = @()
# Expected text is built the same culture-aware way as Cell (ToString('N0') in the current culture)
$n0 = { param($v) ([double]$v).ToString('N0') }
$expEvents = '{0} ({1}-{2})' -f (& $n0 1100), (& $n0 1000), (& $n0 1200)
if ($cells[2] -ne $expEvents) { $fail += "events: '$($cells[2])' expected '$expEvents'" }
if ($cells[7] -eq 'n/a') { $fail += 'late n/a' }
if ($cells[8] -eq 'n/a') { $fail += 'stall n/a' }
if ($cells[9] -eq 'n/a') { $fail += 'speed n/a' }
if ($cells[10] -notmatch '^YES in 1 of 3') { $fail += "capped: $($cells[10])" }
if ($cells[11] -eq '0') { $fail += "held: $($cells[11])" }
# all repeats empty -> still n/a; single run -> plain value
$e = Format-PassageSummaryRow @((Row 'count' '5' '' '' '' 'no' '0'), (Row 'count' '6' '' '' '' 'no' '0'), (Row 'sample' '5' '' '' '' 'no' '0'))
if ((($e.Trim('|').Split('|') | % { $_.Trim() })[9]) -ne 'n/a') { $fail += 'all-empty speed should be n/a' }
# a NO-RESULT repeat (first, chase 'off', capped) is not a run: runs = 2, capped denominator 2, chase from the first real repeat
$nr = Format-PassageSummaryRow @((Row 'count' '' '' '' '' 'yes' '0' 'NO-RESULT' 'off'), (Row 'count' '1000' '' '' '' 'no' '0'), (Row 'count' '1200' '' '' '' 'no' '0'),
    (Row 'sample' '' '' '' '' 'no' '0' 'NO-RESULT' 'off'), (Row 'sample' '1000' '5.0' '3' '99' 'no' '0'), (Row 'sample' '1200' '7.0' '1' '98' 'no' '0'))
$nc = $nr.Trim('|').Split('|') | % { $_.Trim() }
if ($nc[13] -ne '2') { $fail += "NO-RESULT: runs '$($nc[13])' expected 2" }
if ($nc[12] -ne 'on') { $fail += "NO-RESULT: chase '$($nc[12])' expected on" }
if ($nc[10] -ne 'no') { $fail += "NO-RESULT: capped '$($nc[10])' expected no" }
if ($nc[2] -ne $expEvents) { $fail += "NO-RESULT: events '$($nc[2])'" }
# only the sample repeat 2 hit the cap (count repeats did not): capped in 1 of 2
$sc = Format-PassageSummaryRow @((Row 'count' '1000' '' '' '' 'no' '0'), (Row 'count' '1200' '' '' '' 'no' '0'), (Row 'sample' '1000' '5.0' '3' '99' 'no' '0'), (Row 'sample' '1200' '7.0' '1' '98' 'yes' '0'))
$scc = $sc.Trim('|').Split('|') | % { $_.Trim() }
if ($scc[10] -notmatch '^YES in 1 of 2') { $fail += "sample-capped: '$($scc[10])'" }
if ($fail.Count) { "FAIL: $($fail -join '; ')"; exit 1 } else { 'PASS' }
