# Builds the v2 player (midibn-win32.exe) for x64 (default), x86 or a Windows XP variant and prints the exe path.
# xp-ia32 is THE 32-bit release build (XP toolset, plain x86 code with SSE2 copies chosen at run time, runs on every processor
# and every Windows from XP SP3); xp (SSE2) is kept only as a test comparison. x86 (Visual Studio 2022, needs Windows 7) is NO LONGER a release
# build: it stays only as a test target (parity, engine-properties, throughput, visual gate, device measurements). The 32-bit Windows MIDI
# device driver file (mbsynthdrv.dll) now comes from the XP build too.
#   .\v2\tools\build-player.ps1            # x64
#   .\v2\tools\build-player.ps1 -Build x86
#   .\v2\tools\build-player.ps1 -Build xp-ia32   # the XP release build
#   .\v2\tools\build-player.ps1 -Build xp        # SSE2, test comparison only
param([ValidateSet('x64', 'x86', 'xp', 'xp-ia32')][string]$Build = 'x64', [switch]$PublicRelease, [int]$Compilers = 0)   # -Compilers N: at most N projects side by side; -PublicRelease: the release build (see MIDIBN_PUBLIC_RELEASE in v2/CMakeLists.txt)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path))
$vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -products * -property installationPath
$cmake = Join-Path $vs 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
$dir = Join-Path $repo "v2\out\builds\build-$Build"
$publicFlag = if ($PublicRelease) { '-DMIDIBN_PUBLIC_RELEASE=ON' } else { '-DMIDIBN_PUBLIC_RELEASE=OFF' }   # always explicit, so a cached ON never leaks into a private build
Push-Location $repo
try {
    switch ($Build) {
        'x64' { & $cmake -S v2 -B $dir -G 'Visual Studio 17 2022' -A x64 -T v143 $publicFlag }
        'x86' { & $cmake -S v2 -B $dir -G 'Visual Studio 17 2022' -A Win32 -T v143 $publicFlag }
        'xp'  { & $cmake -S v2 -B $dir -G 'Visual Studio 17 2022' -A Win32 -T v141_xp -DMIDIBN_XP=ON $publicFlag }
        'xp-ia32' { & $cmake -S v2 -B $dir -G 'Visual Studio 17 2022' -A Win32 -T v141_xp -DMIDIBN_XP=ON -DMIDIBN_XP_IA32=ON $publicFlag }
    }
    if ($LASTEXITCODE -ne 0) { throw 'configure failed' }
    & $cmake --build $dir --config Release --target midibn-win32 -- $(if ($Compilers -gt 0) { "/m:$Compilers" } else { '/m' }) /v:m
    if ($LASTEXITCODE -ne 0) { throw 'build failed' }
} finally { Pop-Location }
. (Join-Path $PSScriptRoot 'whole-program.ps1')
$x = Get-ProgramFault (Join-Path $dir 'Release\midibn-win32.exe'); if ($x) { throw "$dir\Release\midibn-win32.exe $x (an earlier build was stopped? delete it and build again)" }
Write-Host ("Built: " + (Join-Path $dir 'Release\midibn-win32.exe'))
