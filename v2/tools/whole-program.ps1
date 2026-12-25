# Is a Windows program (.exe, .dll) whole? A build that is stopped while the linker writes can leave a file of the right size full of
# zeros, and the next build takes it as finished ("up to date", exit 0). The scripts that build or package ask here first.
#   as functions:  . .\v2\tools\whole-program.ps1
#                  Get-ProgramFault <file>                      '' = whole, otherwise what is wrong with it
#                  Remove-HalfMadePrograms <build folder> [since] deletes damaged programs, and with a time every program written since
#                                                               then; returns their names
#   as a command:  powershell -NoProfile -File v2\tools\whole-program.ps1 -WholeFiles <file>[,<file>...] | -WholeDir <folder>
#                  exit 0 all whole, 1 one is damaged, 2 nothing could be checked
# What it reads: the program header, that every section lies inside the file, that the code is there (no 4096 bytes of zeros in a row at a page
# start inside a code section, and something at the place where the program starts). It cannot see damage outside the code; that is why
# the scripts also delete what a stopped build wrote.
param([string[]]$WholeFiles = @(), [string]$WholeDir = '')

function Get-ProgramFault([string]$Path) {
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) { return 'missing' }
    try { $b = [IO.File]::ReadAllBytes((Resolve-Path -LiteralPath $Path).ProviderPath) } catch { return "cannot be read: $($_.Exception.InnerException.Message)" }
    if ($b.Length -lt 256) { return 'too short for a program' }
    if ($b[0] -ne 0x4D -or $b[1] -ne 0x5A) { return 'does not begin like a program (MZ)' }
    $pe = [BitConverter]::ToInt32($b, 0x3C)
    if ($pe -lt 64 -or $pe + 264 -gt $b.Length -or [BitConverter]::ToUInt32($b, $pe) -ne 0x4550) { return 'has no Windows program header (PE)' }
    $n = [BitConverter]::ToUInt16($b, $pe + 6); $opt = [BitConverter]::ToUInt16($b, $pe + 20)
    $entry = [long][BitConverter]::ToUInt32($b, $pe + 40); $code = 0; $entryOk = ($entry -eq 0)
    $zero = [Convert]::ToBase64String((New-Object byte[] 4096))
    for ($i = 0; $i -lt $n; $i++) {
        $s = $pe + 24 + $opt + 40 * $i
        if ($s + 40 -gt $b.Length) { return 'its list of sections is cut off' }
        $name = [Text.Encoding]::ASCII.GetString($b, $s, 8).TrimEnd([char]0)
        $vsize = [long][BitConverter]::ToUInt32($b, $s + 8); $va = [long][BitConverter]::ToUInt32($b, $s + 12)
        $size = [long][BitConverter]::ToUInt32($b, $s + 16); $at = [long][BitConverter]::ToUInt32($b, $s + 20)
        if ($size -gt 0 -and $at + $size -gt $b.Length) { return "is cut off: section $name ends after the end of the file" }
        if (([BitConverter]::ToUInt32($b, $s + 36) -band 0x20) -eq 0 -or $size -eq 0) { continue }   # 0x20 = code
        $code++; $used = [Math]::Min($size, $vsize)
        for ($o = 0; $o + 4096 -le $used; $o += 4096) {
            if ($b[$at + $o] -eq 0 -and $b[$at + $o + 2048] -eq 0 -and [Convert]::ToBase64String($b, $at + $o, 4096) -eq $zero) { return "has a hole of zeros in its code (section $name)" }
        }
        if ($entry -ge $va -and $entry -lt $va + $used) {
            $e = $at + $entry - $va; for ($k = 0; $k -lt 16 -and $e + $k -lt $b.Length; $k++) { if ($b[$e + $k] -ne 0) { $entryOk = $true } }
        }
    }
    if ($code -eq 0 -and $entry -ne 0) { return 'has no code' }
    if (-not $entryOk) { return 'has nothing at the place where it starts' }
    return ''
}

function Remove-HalfMadePrograms([string]$BuildDir, $Since = $null) {
    foreach ($f in @(Get-ChildItem -LiteralPath $BuildDir -Recurse -File -ErrorAction SilentlyContinue | Where-Object { $_.Extension -in '.exe', '.dll' })) {
        if (($null -ne $Since -and $f.LastWriteTime -ge $Since) -or (Get-ProgramFault $f.FullName)) {
            for ($t = 0; $t -lt 20; $t++) { try { Remove-Item -LiteralPath $f.FullName -Force -ErrorAction Stop; break } catch { Start-Sleep -Milliseconds 500 } }   # a stopped linker lets go of it a moment later
            if (Test-Path -LiteralPath $f.FullName) { "$($f.Name) (COULD NOT BE DELETED)" } else { $f.Name }
        }
    }
}

if ($MyInvocation.InvocationName -ne '.') {
    $list = @($WholeFiles | ForEach-Object { $_ -split ',' } | Where-Object { $_ })
    if ($WholeDir) {
        if (-not (Test-Path -LiteralPath $WholeDir -PathType Container)) { Write-Host "ERROR (not checked): no folder $WholeDir"; exit 2 }
        $list += @(Get-ChildItem -LiteralPath $WholeDir -Recurse -File | Where-Object { $_.Extension -in '.exe', '.dll' } | ForEach-Object { $_.FullName })
    }
    if ($list.Count -eq 0) { Write-Host 'ERROR (not checked): no program given (-WholeFiles or -WholeDir) or none in the folder'; exit 2 }
    $bad = 0; $gone = 0
    foreach ($f in $list) { $x = Get-ProgramFault $f; if ($x -eq 'missing') { Write-Host "ERROR (not checked): missing $f"; $gone++ } elseif ($x) { Write-Host "DAMAGED $f $x"; $bad++ } }
    Write-Host "WHOLE-PROGRAM: $($list.Count - $bad - $gone) whole, $bad damaged, $gone missing"
    if ($bad) { exit 1 }; if ($gone) { exit 2 }; exit 0
}
