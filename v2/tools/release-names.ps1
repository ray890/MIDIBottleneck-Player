# The release names of the player (project decision of 2026-10-17), shared by package-release.ps1 and refresh-test-kit.ps1
# (dot-source: . "$PSScriptRoot\release-names.ps1").
#
# The build always produces "midibn-win32.exe" (CMake target midibn-win32): the program does not depend on its own file
# name anywhere (no window class, mutex or path is derived from it), but about 30 test scripts look for midibn-win32.exe
# in the build folders. So the names below are given only when files are packaged or copied into a test kit; the build
# output and the tools keep the old name.
#
#   Key       build folder (v2\out\builds\build-<Build>\Release)   file name given to the copy         kit folder    kind
#   x64       build-x64                                     MIDIBottleneck Player x64.exe       x64           release
#   x86       build-xp-ia32 (XP toolset, any processor)     <Win32PlayerExe below>              x86           release
#   xp-sse2   build-xp (needs SSE2)                         MIDIBottleneck Player XP SSE2 test.exe  xp-sse2-test  test only
#
# (project decision 3:39 PM and "yes" 10:43 PM 12-17): the XP build (toolset v141_xp, plain x86 code with SSE2 copies chosen at
# run time) is the ONLY 32-bit Windows player and the only 32-bit MIDIBottleneck Synth. The modern VS 2022 build-x86 is no longer a release
# build; it stays only as a build target for tests (parity, engine-properties, throughput, visual gate, device measurements). The 32-bit
# Windows MIDI device driver file (mbsynthdrv.dll) now comes from the XP build too.
#
# THE 32-BIT FILE NAMES ARE HERE, IN ONE PLACE. The user has not chosen the name yet (XPX86-RESULTS.md "What you can decide" 2):
# (a) keep the x86 name [provisional, the lead's recommendation], (b) the XP name "MIDIBottleneck Player XP.exe", (c) a new name.
# To change the answer, change only the values in $script:Win32Names.
$script:Win32Names = [pscustomobject]@{
    PlayerExe      = 'MIDIBottleneck Player x86.exe'   # the 32-bit player file (release package and test kit)
    PlayerFolder   = 'x86'                             # its folder in the test kit
    SynthExe       = 'MIDIBottleneckSynth.exe'         # the 32-bit MIDIBottleneck Synth program inside its package
    SynthPackage   = 'x86'                             # its package folder / zip suffix: MIDIBottleneck-Synth-windows-<this>
}

$script:BuiltPlayerName = 'midibn-win32.exe'
$script:ReleaseVariants = @(
    [pscustomobject]@{ Key = 'x64';     Build = 'x64';     Exe = 'MIDIBottleneck Player x64.exe';          Folder = 'x64';          Kind = 'release'; What = 'the normal 64-bit player' }
    [pscustomobject]@{ Key = 'x86';     Build = 'xp-ia32'; Exe = $script:Win32Names.PlayerExe;             Folder = $script:Win32Names.PlayerFolder; Kind = 'release'; What = 'the 32-bit player (runs on any processor, no SSE2 needed, and on every Windows from XP SP3 to 11)' }
    [pscustomobject]@{ Key = 'xp-sse2'; Build = 'xp';      Exe = 'MIDIBottleneck Player XP SSE2 test.exe'; Folder = 'xp-sse2-test'; Kind = 'test';    What = 'the XP build that uses SSE2 (test comparison only, never released)' }
)

function Get-BuiltPlayerPath([string]$BuildRoot, [string]$Build) {
    $p = Join-Path $BuildRoot "build-$Build\Release\$($script:BuiltPlayerName)"
    # Until a build is redone, the old trees (the layout before prompt 013, v2\out\build-<name>, moved in prompt 015 to
    # v2\out\builds\old-top-level-2026-10\build-<name>) are still used when they exist.
    if (-not (Test-Path -LiteralPath $p) -and (Split-Path -Leaf $BuildRoot) -eq 'builds') {
        $old = Join-Path $BuildRoot "old-top-level-2026-10\build-$Build\Release\$($script:BuiltPlayerName)"
        if (Test-Path -LiteralPath $old) { return $old }
    }
    return $p
}

# Safety net for every script that copies or deletes files: a file is never touched when its name is a DLL at all
# (winmm.dll above all). Returns $true when the path is allowed to be copied, moved or deleted.
function Test-NotADll([string]$Path) {
    $name = [System.IO.Path]::GetFileName($Path)
    return ($name -notmatch '\.dll$')
}
