# Builds the Windows 9x part of a release from one commit (P21-9XREL, 12-14). One player for every 9x PC
# (P21-9XREL2): the 386-compatible build, which picks the faster ways at start. Publishes, tags and uploads nothing.
#   powershell -NoProfile -File v2\tools\win9x\build-release-9x.ps1 -Commit <commit> [-Version 3.0.0] [-Work C:\rel9x-work]
#       [-OutDir <folder>] [-VmPackage <folder>] [-SkipBuild] [-BuildLimitMin 60]
# Steps (each limit is inside this script; a limit that fires stops the whole WSL build):
#   1. git archive of the commit (v2 and LICENSE) into <Work>, unpacked in WSL ($WslDir/src): the build sees only
#      committed files, so the git-ignored private sound banks (v2/private-banks) can never be built in.
#   2. build-release-9x.sh of that same commit: normal player + lean + lean 2, console tests, the 386-compatible programs,
#      check-9x-no-sse.sh. The programs are copied back to <Work>\bin.
#   3. <OutDir>\windows-9x: the one player (the 386-compatible build), README.txt, licences\ (the Windows set's texts plus mingw-w64's two), SHA256SUMS.txt;
#      check-package-9x.ps1 (Windows 95 imports, no DLL, 386 instruction scan) must pass; no .dll anywhere.
#   4. The zip MIDIBottleneck-Player-9x-<Version>-windows.zip (entries at the top level) and its .sha256 in <OutDir>; then
#      package-private-check.sh (WSL) on it. <OutDir>\windows-9x-test-only gets the console tests (never in the zip).
#   5. With -VmPackage: the test package for the three 9x test machines (386auto.ps1 -Mode sse2, as the 12-13 run 386frzvm3):
#      the normal and 386 players, the SSE2 check and unit test programs of both, SSE2CHK.BAT, test-song.mid, and when the commit
#      has the ZIP support: the ZIP unit tests of both (midibn-zip-tests-9x*.exe), their archives (ZIPFIX\, made by
#      v2/tests/make-zip-fixtures.py with a 2 MB big song, small enough for the 386) and test-song.zip for the player's own open.
# Hard rule 7: no winmm.dll, no other DLL, no BASS, no signing key; the folder is checked for DLLs before the zip is made.
param(
    [Parameter(Mandatory)][string]$Commit,
    [string]$Version = '3.0.0',
    [string]$Work = 'C:\rel9x-work',
    [string]$OutDir = '',
    [string]$VmPackage = '',
    [int]$BuildLimitMin = 60,
    [switch]$SkipBuild,           # reuse <Work>\bin from an earlier run of the same commit
    [string]$Wsl = 'Ubuntu-22.04',
    [string]$WslDir = '/root/build/rel9x'   # the WSL build folder (emptied first), so two helpers can build at once in their own folders
)
if ($WslDir -notmatch '^/root/build/[A-Za-z0-9._-]+$') { Write-Host "ERROR: -WslDir '$WslDir' must be one folder under /root/build (it is emptied first)"; exit 2 }
$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot
$repo = (git -C $here rev-parse --show-toplevel).Trim().Replace('/', '\')
if (-not $OutDir) { $OutDir = Join-Path $repo "v2\out\packages\release-$Version" }
$sha = (git -C $repo rev-parse --verify "$Commit^{commit}").Trim()
$short = $sha.Substring(0, 8)
New-Item -ItemType Directory -Force -Path $Work | Out-Null
$bin = Join-Path $Work 'bin'
$wslPath = { param($p) (& wsl.exe -d $Wsl -u root -- wslpath -a ($p.Replace('\', '/'))).Trim() }
Write-Host "9x release of $sha, version $Version, work $Work, out $OutDir"

# 1-2. export and build
$mark = Join-Path $Work 'bin-finished.txt'   # written when the build and the copy into bin are done; -SkipBuild takes nothing else
if ($SkipBuild) { if ("$(Get-Content -LiteralPath $mark -TotalCount 1 -ErrorAction SilentlyContinue)" -ne $sha) { throw "-SkipBuild needs $bin finished by an earlier run of this commit (no $mark that names it)" } }
else {
    $tar = Join-Path $Work "src-$short.tar"
    & git -C $repo archive --format=tar -o $tar $sha v2 LICENSE
    if ($LASTEXITCODE -ne 0) { throw 'git archive failed' }
    $wt = & $wslPath $tar; $wb = & $wslPath $bin
    $cmd = "set -e; rm -rf $WslDir; mkdir -p $WslDir/src; tar -xf '$wt' -C $WslDir/src; " +
           "timeout --kill-after=60 $($BuildLimitMin)m bash $WslDir/src/v2/tools/win9x/build-release-9x.sh $WslDir/src $WslDir/out '$Version $short' > $WslDir/build.log 2>&1 || true; " +
           "tail -25 $WslDir/build.log; grep -q 'BUILD-RELEASE-9X: BUILT' $WslDir/build.log; " +
           "rm -rf '$wb'; mkdir -p '$wb/p' '$wb/t' '$wb/c386' '$wb/t386'; cp $WslDir/out/p/bin/*.exe '$wb/p/'; cp $WslDir/out/t/bin/*.exe '$wb/t/'; " +
           "cp $WslDir/out/c/player/bin/*.exe '$wb/c386/'; cp $WslDir/out/c/tests/bin/*.exe '$wb/t386/'"
    if (Test-Path -LiteralPath $mark) { Clear-Content -LiteralPath $mark }
    & wsl.exe -d $Wsl -u root -- bash -c $cmd | Out-Host
    if ($LASTEXITCODE -ne 0) { throw "the WSL build failed or its limit fired (log: $WslDir/build.log in WSL)" }
    Set-Content -LiteralPath $mark -Value $sha -Encoding ASCII
}
$src = Join-Path $Work 'src-files'   # the licence texts come from the same commit
if (Test-Path $src) { Remove-Item -Recurse -Force $src }
New-Item -ItemType Directory -Force -Path $src | Out-Null

# 3. the release folder
$players = @(
    ,@('c386\MIDIBottleneck Player 9x.exe', 'MIDIBottleneck Player 9x.exe')   # P21-9XREL2 (project decision of 12-14): one program
)
$licFiles = @(   # the Windows set's texts (package-release.ps1) plus mingw-w64's (runtime and winpthreads are linked statically)
    @('LICENSE', 'COPYING.txt'),
    @('v2/third_party/fm-engine/THIRD-PARTY-LICENSES.md', 'FM-engine-THIRD-PARTY-LICENSES.md'),
    @('v2/android/third_party/sonivox/NOTICE', 'Sonivox-NOTICE.txt'),
    @('v2/android/third_party/sonivox/LICENSE-Apache-2.0.txt', 'Apache-2.0.txt'),
    @('v2/third_party/dr_libs/LICENSE-dr_flac.txt', 'dr_flac-licence.txt'),   #
    @('v2/third_party/fm-engine/LICENSE-DMXOPL.txt', 'DMXOPL-MIT.txt'),
    @('v2/third_party/fm-engine/LICENSE-Apogee-GPL-2.0.txt', 'Apogee-Sound-System-GPL-2.0.txt'),
    @('v2/third_party/fm-engine/LICENSE-M-VAVE-FM1-Open.md', 'M-VAVE-FM1-Open-licence.md'),
    @('v2/third_party/fm-engine/engine-gen/CREDITS-DMXOPL.md', 'DMXOPL-credits.md'),
    @('v2/third_party/mingw-w64/COPYING.MinGW-w64-runtime.txt', 'mingw-w64-runtime.txt'),
    @('v2/third_party/mingw-w64/COPYING.winpthreads.txt', 'mingw-w64-winpthreads.txt')
)
. (Join-Path $here '..\whole-program.ps1')
foreach ($f in Get-ChildItem $bin -Recurse -File -Filter '*.exe') { $x = Get-ProgramFault $f.FullName; if ($x) { throw "$($f.FullName) $x" } }
$win = Join-Path $OutDir 'windows-9x'
if (Test-Path $win) { throw "$win exists already: move it away first (this script never overwrites a candidate)" }
New-Item -ItemType Directory -Force -Path (Join-Path $win 'licences') | Out-Null
foreach ($p in $players) { Copy-Item -LiteralPath (Join-Path $bin $p[0]) (Join-Path $win $p[1]) }
Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
# byte-exact copies of the commit's files (as package-release.ps1 copies them), through a zip made by git archive
$lz = Join-Path $Work "files-$short.zip"; Remove-Item $lz -ErrorAction SilentlyContinue
& git -C $repo archive --format=zip -o $lz $sha @($licFiles | ForEach-Object { $_[0] }) 'v2/tools/win9x/SSE2CHK.BAT' 'v2/tools/win9x/SPEEDCMP.BAT' 'v2/harness/fixtures/models-notes.mid'
if ($LASTEXITCODE -ne 0) { throw "git archive of the licence files failed (a file missing in $short?)" }
function Save-Entry([string]$Path, [string]$Dest) {
    $zr = [System.IO.Compression.ZipFile]::OpenRead($lz)
    try { $e = $zr.GetEntry($Path); if (-not $e) { throw "not in $short : $Path" }; [System.IO.Compression.ZipFileExtensions]::ExtractToFile($e, $Dest) } finally { $zr.Dispose() }
}
foreach ($l in $licFiles) { Save-Entry $l[0] (Join-Path $win "licences\$($l[1])") }
$readme = @(
    "MIDIBottleneck Player 9x $Version - Windows 95, 98 and ME",
    '',
    'Files',
    '  MIDIBottleneck Player 9x.exe          the player: one program for every PC from a 386 to today''s. When it starts it',
    '                                        picks the fastest way the processor allows (486 and Pentium instructions, SSE2).',
    '  licences\                             the licence texts: GPL version 3 (COPYING.txt), the FM synthesizer''s parts, Sonivox,',
    '                                        DMXOPL, Apogee, the reader for FLAC samples in SFZ soundfonts (dr_flac), and the',
    '                                        mingw-w64 runtime the program is built with.',
    '  SHA256SUMS.txt                        the SHA-256 checksum of each file.',
    '',
    'Notes',
    '  - The player is a single program with nothing to install: start it with a double-click or drop a .mid file on it.',
    '  - For sound, choose Built-in synth (Sonivox), Built-in synth (FM) or a MIDI device of the PC in the Output list.',
    '    Output None is silent.',
    '  - If you use it on a newer Windows, the built-in synths keep at least 60 ms of sound ready on Windows 7 and 200 ms on',
    '    Windows Vista, also when Sound buffer is set lower.',
    '  - No winmm.dll and no other DLL is included or needed.',
    '  - Tested on Windows 95 and Windows 98 SE test machines with a 386, a 486 and a Pentium processor.'
)
[System.IO.File]::WriteAllText((Join-Path $win 'README.txt'), (($readme -join "`r`n") + "`r`n"))
$sums = foreach ($f in Get-ChildItem $win -Recurse -File | Where-Object { $_.Name -ne 'README.txt' -and $_.Name -ne 'SHA256SUMS.txt' } | Sort-Object FullName) {
    "{0} *{1}" -f (Get-FileHash $f.FullName -Algorithm SHA256).Hash.ToLowerInvariant(), $f.FullName.Substring($win.Length + 1)
}
[System.IO.File]::WriteAllText((Join-Path $win 'SHA256SUMS.txt'), (($sums -join "`r`n") + "`r`n"))
if (Get-ChildItem $win -Recurse -File -Filter '*.dll') { throw 'a DLL is in the release folder' }
# P21-9XREL3: every failing line is shown (the last 8 alone had hidden two of four failures), and the shipped player is named as
# the 386-compatible build it is (check-package-9x.ps1 -Build386).
function Show-Check9x([string[]]$o) { $last = @($o | Select-Object -Last 8); @($o | Where-Object { $_ -match 'PROBLEM|FAIL' -and $last -notcontains $_ }) + $last | Out-Host }
$o9 = & powershell.exe -NoProfile -File (Join-Path $here 'check-package-9x.ps1') -Package $win -Build386 'MIDIBottleneck Player 9x.exe'; $c9 = $LASTEXITCODE
Show-Check9x $o9
if ($c9 -ne 0) { throw 'check-package-9x.ps1 failed on the release folder' }
$testOnly = Join-Path $OutDir 'windows-9x-test-only'
New-Item -ItemType Directory -Force -Path $testOnly | Out-Null
foreach ($f in Get-ChildItem (Join-Path $bin 't') -Filter '*.exe') { Copy-Item $f.FullName $testOnly }
foreach ($f in Get-ChildItem (Join-Path $bin 't386') -Filter '*.exe') { Copy-Item $f.FullName (Join-Path $testOnly ($f.BaseName + '-386.exe')) }

# 4. the zip and the private check
Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
$zip = Join-Path $OutDir "MIDIBottleneck-Player-9x-$Version-windows.zip"
if (Test-Path $zip) { throw "$zip exists already" }
$za = [System.IO.Compression.ZipFile]::Open($zip, 'Create')
try {
    foreach ($f in Get-ChildItem $win -Recurse -File | Sort-Object FullName) {
        [void][System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile($za, $f.FullName, $f.FullName.Substring($win.Length + 1).Replace('\', '/'), 'Optimal')
    }
} finally { $za.Dispose() }
$zh = (Get-FileHash $zip -Algorithm SHA256).Hash.ToLowerInvariant()
[System.IO.File]::WriteAllText("$zip.sha256", "$zh *$(Split-Path -Leaf $zip)`n")
Write-Host "zip: $zip $((Get-Item $zip).Length) bytes sha256 $zh"
$wz = & $wslPath $zip; $ws = & $wslPath (Join-Path $here '..\package-private-check.sh')
& wsl.exe -d $Wsl -u root -- bash $ws $wz public | Select-Object -Last 12 | Out-Host
$pc = $LASTEXITCODE
Write-Host "package-private-check exit $pc"
@{ commit = $sha; zip = $zip; zipSha256 = $zh; privateCheckExit = $pc } | ConvertTo-Json | Set-Content (Join-Path $OutDir 'windows-9x-set.json') -Encoding ASCII

# 5. the test package for the three 9x test machines
if ($VmPackage) {
    if (Test-Path $VmPackage) { throw "$VmPackage exists already" }
    New-Item -ItemType Directory -Force -Path $VmPackage | Out-Null
    # P21-9XREL2: the one program under both names the batch files use; the earlier 486 build only for SPEEDCMP.BAT's comparison
    Copy-Item -LiteralPath (Join-Path $bin 'c386\MIDIBottleneck Player 9x.exe') $VmPackage
    Copy-Item -LiteralPath (Join-Path $bin 'c386\MIDIBottleneck Player 9x.exe') (Join-Path $VmPackage 'MIDIBottleneck Player 9x 386.exe')
    Copy-Item -LiteralPath (Join-Path $bin 'p\MIDIBottleneck Player 9x.exe') (Join-Path $VmPackage 'MIDIBottleneck Player 9x i486.exe')
    $tests = @('midibn-sse2check-9x', 'midibn-tests-9x', 'midibn-zip-tests-9x')
    foreach ($t in $tests) {
        $a = Join-Path $bin "t\$t.exe"; $b = Join-Path $bin "t386\$t.exe"
        if (Test-Path $a) { Copy-Item $a $VmPackage; Copy-Item $b (Join-Path $VmPackage "$t-386.exe") }
        elseif ($t -ne 'midibn-zip-tests-9x') { throw "missing $a" }
    }
    foreach ($bn in 'SSE2CHK.BAT', 'SPEEDCMP.BAT') {
        $vb = Join-Path $VmPackage $bn; Save-Entry "v2/tools/win9x/$bn" $vb
        $bt = [System.IO.File]::ReadAllText($vb) -replace "`r`n", "`n" -replace "`n", "`r`n"   # COMMAND.COM needs CRLF; git keeps LF
        [System.IO.File]::WriteAllText($vb, $bt, [System.Text.Encoding]::ASCII)
    }
    $wt = & $wslPath (Join-Path $VmPackage 'timing-song-60s.mid')   # SPEEDCMP.BAT's song, made by our own script
    & wsl.exe -d $Wsl -u root -- python3 -I $WslDir/src/v2/tools/win9x/make-timing-song.py $wt | Select-Object -Last 2 | Out-Host
    if ($LASTEXITCODE -ne 0 -or -not (Test-Path (Join-Path $VmPackage 'timing-song-60s.mid'))) { throw 'make-timing-song.py failed' }
    Save-Entry 'v2/harness/fixtures/models-notes.mid' (Join-Path $VmPackage 'test-song.mid')   # the 12-13 runs' test-song.mid (same SHA-256)
    if (Test-Path (Join-Path $VmPackage 'midibn-zip-tests-9x.exe')) {
        $zs = [System.IO.Compression.ZipFile]::Open((Join-Path $VmPackage 'test-song.zip'), 'Create')
        try { [void][System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile($zs, (Join-Path $VmPackage 'test-song.mid'), 'test-song.mid', 'Optimal') } finally { $zs.Dispose() }
        $wf = & $wslPath (Join-Path $VmPackage 'ZIPFIX')
        & wsl.exe -d $Wsl -u root -- bash -c "mkdir -p '$wf' && python3 -I $WslDir/src/v2/tests/make-zip-fixtures.py '$wf' 2" | Select-Object -Last 3 | Out-Host
        if ($LASTEXITCODE -ne 0) { throw 'make-zip-fixtures.py failed' }
    }
    Push-Location $VmPackage
    $vs = foreach ($f in Get-ChildItem -Recurse -File | Where-Object { $_.Name -ne 'sha256.txt' } | Sort-Object FullName) {
        "{0} *{1}" -f (Get-FileHash $f.FullName -Algorithm SHA256).Hash.ToLowerInvariant(), $f.FullName.Substring($VmPackage.Length + 1)
    }
    Pop-Location
    [System.IO.File]::WriteAllText((Join-Path $VmPackage 'sha256.txt'), (($vs -join "`n") + "`n"))
    $o9 = & powershell.exe -NoProfile -File (Join-Path $here 'check-package-9x.ps1') -Package $VmPackage -Build386 'MIDIBottleneck Player 9x.exe'; $c9 = $LASTEXITCODE
    Show-Check9x $o9
    if ($c9 -ne 0) { throw 'check-package-9x.ps1 failed on the VM test package' }
    Write-Host "VM test package: $VmPackage ($((Get-ChildItem $VmPackage -Recurse -File).Count) files)"
}
if ($pc -ne 0) { exit 1 }
Write-Host 'BUILD-RELEASE-9X: DONE'
