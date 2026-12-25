# DeskView - read-only viewer for hidden desktops

Our test scripts start programs (players, 86Box VMs) on hidden Windows desktops, which cannot be shown on a monitor.
DeskView shows them for you.

## Start
Double-click `v2\tools\deskview\DeskView.cmd`. The first time it builds `DeskView.exe` next to itself with the .NET
compiler already in Windows (nothing to install; the exe is not committed). After that it just starts.

## What you see
- Left: every hidden desktop (all except Default and Winlogon) and its visible windows (title, program, process number).
  The list refreshes every 3 seconds.
- Right: the chosen window's live picture, about 4 per second, scaled to fit. "Show at 1:1 size" shows real pixels with scroll bars.
- Bottom line: what you are watching, or a plain message such as "That window or its desktop is gone."

## Read-only
It never sends mouse or keyboard input, never switches to a hidden desktop (no SwitchDesktop), and never moves,
resizes, closes or changes any window. It only asks Windows for a picture (PrintWindow) of the window.
Picture-taking uses a short-lived helper thread attached to that desktop (needed by Windows to read another desktop's window); this does not change what is on your screen.

## Test
`test-deskview.ps1` starts Character Map on a hidden desktop named `deskview-test` for 15 s, then closes it and the desktop.
`DeskView.exe --shot <file.png> --select <title part>` saves a picture of the viewer itself and exits (used for the test screenshot).
