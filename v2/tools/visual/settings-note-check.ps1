# Is a message about the settings file on screen at the normal window size (not only in a tooltip)? Run through run-hidden.ps1:
#   run-hidden.ps1 -TimeoutMinutes 2 -File v2\tools\visual\settings-note-check.ps1 -Arguments "-Exe '<player>' -Folder '<own test folder>'"
# Exit: 0 = PASS, 1 = FAIL, 2 = ERROR (could not be tried).
param([string]$Exe, [string]$Folder)
if (-not $Exe -or -not (Test-Path -LiteralPath $Exe) -or -not $Folder) { Write-Output 'ERROR: give -Exe <player> and -Folder <own test folder>'; exit 2 }
$bad = 0
$files = [ordered]@{ damaged = "format=1`nkdmapi=maybe`n"; newer = "format=99`n"; good = "format=1`n" }
foreach ($name in $files.Keys) {
    $data = Join-Path $Folder "note-$name"; $out = Join-Path $Folder "note-$name.txt"
    New-Item -ItemType Directory -Force "$data\MIDIBottleneck Player" | Out-Null
    [IO.File]::WriteAllText("$data\MIDIBottleneck Player\settings.ini", $files[$name])
    if (Test-Path -LiteralPath $out) { Remove-Item -LiteralPath $out }
    $p = Start-Process -FilePath $Exe -ArgumentList "--settings-appdata `"$data`" --selftest `"$out`"" -PassThru; $null = $p.Handle
    if (-not $p.WaitForExit(40000)) { $p.Kill(); Write-Output "ERROR: ${name}: the player did not end in 40 s"; exit 2 }
    $lines = @(if (Test-Path -LiteralPath $out) { Get-Content -LiteralPath $out })
    $note = $lines | Where-Object { $_ -like 'note=*' } | Select-Object -First 1; $seen = $lines | Where-Object { $_ -like 'note_on_screen=*' } | Select-Object -First 1
    if ($null -eq $note -or $null -eq $seen) { Write-Output "ERROR: ${name}: no note lines in $out"; exit 2 }
    $ok = if ($name -eq 'good') { $note -eq 'note=' } else { $note.Length -gt 5 -and $seen -eq 'note_on_screen=1' }
    if (-not $ok) { $bad++ }
    Write-Output ("{0} {1}: {2} {3}" -f $(if ($ok) { 'PASS' } else { 'FAIL' }), $name, $note, $seen)
}
exit $(if ($bad) { 1 } else { 0 })
