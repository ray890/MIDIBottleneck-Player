# Test helper for DeskView: starts a harmless program on a hidden desktop named 'deskview-test',
# keeps it for -Seconds, then closes the program and the desktop. Touches nothing else.
param([string]$Exe = "$env:windir\System32\charmap.exe", [int]$Seconds = 15)
Add-Type @"
using System; using System.Runtime.InteropServices;
public static class DT {
  [StructLayout(LayoutKind.Sequential, CharSet=CharSet.Unicode)] public struct SI { public int cb; public string r, d, t; public int x,y,w,h,xc,yc,fa,fl; public short sw, cb2; public IntPtr p,i,o,e; }
  [StructLayout(LayoutKind.Sequential)] public struct PI { public IntPtr hp, ht; public int pid, tid; }
  [DllImport("user32.dll", CharSet=CharSet.Unicode, SetLastError=true)] public static extern IntPtr CreateDesktopW(string n, IntPtr d, IntPtr dv, int f, uint a, IntPtr s);
  [DllImport("user32.dll")] public static extern bool CloseDesktop(IntPtr h);
  [DllImport("kernel32.dll")] public static extern bool GetExitCodeProcess(IntPtr h, out uint c);
  [DllImport("kernel32.dll")] public static extern bool TerminateProcess(IntPtr h, uint c);
  [DllImport("kernel32.dll", CharSet=CharSet.Unicode, SetLastError=true)] public static extern bool CreateProcessW(string a, System.Text.StringBuilder c, IntPtr pa, IntPtr ta, bool i, uint f, IntPtr e, string d, ref SI si, out PI pi);
}
"@
$h = [DT]::CreateDesktopW('deskview-test', [IntPtr]::Zero, [IntPtr]::Zero, 0, 0x10000000, [IntPtr]::Zero)
$si = New-Object DT+SI; $si.cb = [Runtime.InteropServices.Marshal]::SizeOf($si); $si.d = 'deskview-test'
$pi = New-Object DT+PI
$cmd = New-Object System.Text.StringBuilder ('"' + $Exe + '"')
$ok = [DT]::CreateProcessW([NullString]::Value, $cmd, [IntPtr]::Zero, [IntPtr]::Zero, $false, 0, [IntPtr]::Zero, [NullString]::Value, [ref]$si, [ref]$pi)
"started ok=$ok pid=$($pi.pid) err=$([Runtime.InteropServices.Marshal]::GetLastWin32Error())"
Start-Sleep 3
[uint32]$ec = 0; [void][DT]::GetExitCodeProcess($pi.hp, [ref]$ec); "exit code (259 = still running) = $ec"
Start-Sleep $Seconds
[void][DT]::TerminateProcess($pi.hp, 0)   # only our own test process
[void][DT]::CloseDesktop($h)
'closed'
