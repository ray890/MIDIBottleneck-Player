# nofocus.ps1 (12-05): shared launcher for host tools that start a program with a window (dot-source it).
# Windows started by the host tools and by test launches of the player and the synth must not take the keyboard focus from the
# program the person at the PC is using.
#
# Start-Process gives the program SW_SHOWNORMAL, so its first window takes the focus. Start-ProcessNoFocus starts it with
# STARTUPINFO.wShowWindow = SW_SHOWNOACTIVATE (default: shown, not activated) or SW_SHOWMINNOACTIVE (minimized, not activated) or SW_HIDE,
# which a program that passes its wWinMain nCmdShow to its first ShowWindow call (the player and the synth do) honours.
# Same idea as v2/tools/visual/VisualCapture.cs StartShow (used by the visual and device tools); this file has its own small type so a script can
# dot-source it before or after adding VisualCapture.cs without a type clash.
#
# Start-ProcessNoFocus -FilePath <exe> [-ArgumentList <array or string>] [-WorkingDirectory <dir>] [-Show NoActivate|MinNoActivate|Hide] [-PassThru]
#   Arguments are joined with a space and not quoted (as Start-Process does): quote items with spaces yourself.
#   Returns the [Diagnostics.Process] (its handle is opened at once, so ExitCode stays readable after it exits); always returns it, -PassThru is accepted
#   only so a Start-Process call line can be switched by renaming the command.
# Not for programs whose output is redirected or console programs (-NoNewWindow): they open no window and Start-Process is fine.
if (-not ('NoFocusLaunch' -as [type])) {
Add-Type -TypeDefinition @'
using System; using System.Runtime.InteropServices; using System.Text;
public static class NoFocusLaunch {
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    struct STARTUPINFO { public int cb; public string lpReserved, lpDesktop, lpTitle; public int dwX, dwY, dwXSize, dwYSize, dwXCountChars, dwYCountChars, dwFillAttribute, dwFlags;
        public short wShowWindow, cbReserved2; public IntPtr lpReserved2, hStdInput, hStdOutput, hStdError; }
    [StructLayout(LayoutKind.Sequential)] struct PROCESS_INFORMATION { public IntPtr hProcess, hThread; public int dwProcessId, dwThreadId; }
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern bool CreateProcess(string app, StringBuilder cmd, IntPtr pa, IntPtr ta, bool inherit, int flags, IntPtr env, string dir, ref STARTUPINFO si, out PROCESS_INFORMATION pi);
    [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr h);
    // showCommand: 4 = SW_SHOWNOACTIVATE, 7 = SW_SHOWMINNOACTIVE, 0 = SW_HIDE
    public static int Start(string exe, string args, string dir, int showCommand) {
        var si = new STARTUPINFO(); si.cb = Marshal.SizeOf(typeof(STARTUPINFO)); si.dwFlags = 1; si.wShowWindow = (short)showCommand;   // STARTF_USESHOWWINDOW
        PROCESS_INFORMATION pi;
        var cmd = new StringBuilder("\"" + exe + "\" " + (args ?? ""));
        if (!CreateProcess(exe, cmd, IntPtr.Zero, IntPtr.Zero, false, 0, IntPtr.Zero, string.IsNullOrEmpty(dir) ? null : dir, ref si, out pi))
            throw new Exception("CreateProcess failed (" + Marshal.GetLastWin32Error() + "): " + exe);
        CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
        return pi.dwProcessId;
    }
}
'@
}

function Start-ProcessNoFocus {
    [CmdletBinding()]
    param(
        [Parameter(Mandatory, Position = 0)] [string] $FilePath,
        [Parameter(Position = 1)] $ArgumentList = '',
        [string] $WorkingDirectory = '',
        [ValidateSet('NoActivate', 'MinNoActivate', 'Hide')] [string] $Show = 'NoActivate',
        [switch] $PassThru
    )
    $exe = $FilePath
    if (-not [IO.Path]::IsPathRooted($exe)) { $c = Get-Command $FilePath -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1; if ($c) { $exe = $c.Source } }
    $argText = if ($ArgumentList -is [array]) { ($ArgumentList | ForEach-Object { [string]$_ }) -join ' ' } else { [string]$ArgumentList }
    $cmdShow = switch ($Show) { 'NoActivate' { 4 } 'MinNoActivate' { 7 } 'Hide' { 0 } }
    $dir = if ($WorkingDirectory) { $WorkingDirectory } else { (Get-Location).ProviderPath }
    $procId = [NoFocusLaunch]::Start($exe, $argText, $dir, $cmdShow)
    $p = Get-Process -Id $procId
    $null = $p.Handle   # opens the handle now: ExitCode stays readable after the process ends (the same quirk Start-Process -PassThru has)
    return $p
}
