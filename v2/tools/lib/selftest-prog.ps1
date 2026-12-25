# Tiny test program for the launcher self-tests (Test-TestLauncher.ps1). Not used for anything else.
# modes: pass | fail | echo <text> | cwd | error | notrun | notrun0 | sleep (spawns a child that also sleeps) | silent
param([string]$Mode = 'pass', [string]$Text = '')
switch ($Mode) {
    'pass'   { 'RESULT ok'; exit 0 }
    'fail'   { 'RESULT bad'; exit 3 }
    'echo'   { "ARG=[$Text]"; exit 0 }
    'cwd'    { "CWD=[$((Get-Location).ProviderPath)]"; exit 0 }
    'silent' { exit 0 }
    'error'  { 'ERROR cannot open tables: nothing was tested'; exit 2 }
    'notrun' { 'NOT RUN: unknown option: --x'; exit 2 }
    'notrun0' { 'RESULT: NOT RUN (0 checks, 0 failed)'; exit 0 }
    'sleep'  {
        $child = Start-Process -FilePath "$env:SystemRoot\System32\WindowsPowerShell\v1.0\powershell.exe" -ArgumentList '-NoProfile', '-Command', 'Start-Sleep 60' -PassThru -WindowStyle Hidden
        [IO.File]::WriteAllText($Text, [string]$child.Id)   # $Text = a file for the child's process ID (stdout is not flushed before a kill)
        Start-Sleep 60
        exit 0
    }
}
