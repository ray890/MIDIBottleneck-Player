# player-run.ps1: starts midibn-win32.exe once, hidden, with the given arguments; waits at most -TimeoutSec;
# prints exit code, elapsed seconds and the peak working set (MiB) of the player. Never plays (the player's own test switches use output None).
# Usage (repository root): powershell -File v2\tools\partmidi\player-run.ps1 -Exe <midibn-win32.exe> -ArgLine '--no-settings --open C:\x.mid' -TimeoutSec 600
# Ends with RESULT: OK (exit 0), RESULT: EXIT <n> (the player's own exit code) or RESULT: ERROR <why> (could not start or timed out).
param(
    [Parameter(Mandatory)] [string] $Exe,
    [string] $ArgLine = "",   # the player's arguments as one string, quoted by the caller (powershell -File cannot take an array)
    [int] $TimeoutSec = 600,
    [string] $BoxTitle = "",   # title of one of the player's own message boxes to picture (PNG of that window) when it appears
    [string] $BoxPicture = "",
    [switch] $ConfirmLargeWarning,   # answer Continue in the player's large-file warning box (only the player's own, by process id)
    [ValidateSet("NoActivate", "MinNoActivate", "Hide")] [string] $Show = "Hide"   # the player's own self-test needs its window shown (not activated)
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
if ((Get-Location).Path -ne $root) { Write-Host "RESULT: ERROR run from the repository root ($root)"; exit 2 }
if (-not (Test-Path -LiteralPath $Exe)) { Write-Host "RESULT: ERROR no such program: $Exe"; exit 2 }
. (Join-Path $root 'v2\tools\nofocus.ps1')
if ($ConfirmLargeWarning -or $BoxTitle) {   # answers Continue (OK) in the player's own "Large MIDI memory warning" box, as the player's --selftest does; only that box of this player
    Add-Type -AssemblyName System.Drawing
    Add-Type -Namespace PmRun -Name U -MemberDefinition '[DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr FindWindow(string c, string t); [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint m, IntPtr w, IntPtr l); [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid); [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; } [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r); [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr dc, uint flags);'
}
function Save-OwnWindow($h, $path) {   # the box's own picture (PrintWindow of that one window; never the screen)
    $r = New-Object PmRun.U+RECT
    [void][PmRun.U]::GetWindowRect($h, [ref]$r)
    $bmp = New-Object Drawing.Bitmap ($r.R - $r.L), ($r.B - $r.T)
    $g = [Drawing.Graphics]::FromImage($bmp); $dc = $g.GetHdc()
    [void][PmRun.U]::PrintWindow($h, $dc, 2); $g.ReleaseHdc($dc); $g.Dispose()
    $bmp.Save($path, [Drawing.Imaging.ImageFormat]::Png); $bmp.Dispose()
}
$sw = [Diagnostics.Stopwatch]::StartNew()
$p = Start-ProcessNoFocus -FilePath $Exe -ArgumentList $ArgLine -Show $Show -PassThru
$peak = 0
$done = $false
$answered = 0
$boxSaved = $false
while (-not $done -and $sw.Elapsed.TotalSeconds -lt $TimeoutSec) {
    $done = $p.WaitForExit(250)
    if ($ConfirmLargeWarning -and -not $done -and $answered -eq 0) {
        $h = [PmRun.U]::FindWindow('MidiBnDialog', 'Large MIDI memory warning')
        $owner = [uint32]0
        if ($h -ne [IntPtr]::Zero) { [void][PmRun.U]::GetWindowThreadProcessId($h, [ref]$owner) }
        if ($h -ne [IntPtr]::Zero -and $owner -eq $p.Id) { [void][PmRun.U]::PostMessage($h, 0x111, [IntPtr]1, [IntPtr]::Zero); $answered = 1; Write-Host ("warning box answered at {0:N1} s" -f $sw.Elapsed.TotalSeconds) }
    }
    if ($BoxTitle -and -not $done -and -not $boxSaved) {
        $h = [PmRun.U]::FindWindow([NullString]::Value, $BoxTitle)
        $owner = [uint32]0
        if ($h -ne [IntPtr]::Zero) { [void][PmRun.U]::GetWindowThreadProcessId($h, [ref]$owner) }
        if ($h -ne [IntPtr]::Zero -and $owner -eq $p.Id) { Start-Sleep -Milliseconds 500; Save-OwnWindow $h $BoxPicture; $boxSaved = $true; Write-Host ("box '$BoxTitle' saved at {0:N1} s: $BoxPicture" -f $sw.Elapsed.TotalSeconds) }
    }
    try { $p.Refresh(); if ($p.PeakWorkingSet64 -gt $peak) { $peak = $p.PeakWorkingSet64 } } catch { }   # scriptcheck-ok: the process may end between the test and the read
}
if (-not $done) {
    & taskkill.exe /T /F /PID $p.Id | Out-Null
    Write-Host ("elapsed_s={0:N1} peak_mib={1:N0}" -f $sw.Elapsed.TotalSeconds, ($peak / 1MB))
    Write-Host "RESULT: ERROR timed out after $TimeoutSec s (the player was stopped by its process id)"; exit 2
}
$code = $p.ExitCode   # the loop above ended with the process gone
Write-Host ("exit={0} elapsed_s={1:N1} peak_mib={2:N0}" -f $code, $sw.Elapsed.TotalSeconds, ($peak / 1MB))
if ($code -eq 0) { Write-Host 'RESULT: OK'; exit 0 }
Write-Host "RESULT: EXIT $code"; exit 1
