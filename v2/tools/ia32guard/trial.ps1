# Trial of v2\tools\check-ia32-no-sse.ps1 with known cases: small 32-bit programs, built here, of which the guard must pass the
# right ones and fail the others. Exit 0: all as expected; 1: a case came out differently; 2: a program could not be built.
#   powershell -File v2\tools\ia32guard\trial.ps1 -Out <new folder> [-Guard <another copy of the guard>]
param([Parameter(Mandatory = $true)][string]$Out, [string]$Guard = '')
$ErrorActionPreference = 'Stop'
if (-not $Guard) { $Guard = Join-Path $PSScriptRoot '..\check-ia32-no-sse.ps1' }
if (-not (Test-Path $Guard)) { "ERROR: no guard $Guard"; exit 2 }
if (Test-Path $Out) { "ERROR: $Out exists already; give a new folder"; exit 2 }
$Out = (New-Item -ItemType Directory -Path $Out).FullName
$vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -products * -latest -property installationPath
$cases = @(
    @{ N = 1; Want = 0; Say = 'OK ';    What = 'lambdas (one inside another) that only the SSE2 copy calls' }
    @{ N = 2; Want = 1; Say = 'reached from: _?start'; What = 'a lambda the plain code calls too' }
    @{ N = 3; Want = 1; Say = 'reached from: data at'; What = 'a lambda whose address is stored in a data table' }
    @{ N = 4; Want = 1; Say = 'plain_with_sse'; What = 'an SSE instruction in a plain function' }
    @{ N = 5; Want = 1; Say = 'shared_scale'; What = 'a shared template folded with a function of the SSE2 copy' }
    @{ N = 6; Want = 0; Say = 'OK ';    What = 'a lambda whose address only the SSE2 copy takes' }
)
$wrong = 0
function Invoke-Guard([string]$Program) {
    $script:text = (& powershell -NoProfile -ExecutionPolicy Bypass -File $Guard -Files $Program | Out-String)
    $script:code = $LASTEXITCODE
}
function Write-Case([string]$Name, [int]$Want, [string]$Say) {
    if ($script:code -eq $Want -and $script:text -match $Say) { "as expected: $Name (exit $($script:code))" }
    else { "WRONG: $Name - exit $($script:code), wanted $Want and '$Say':"; $script:text; $script:wrong++ }
}
foreach ($c in $cases) {
    $p = Join-Path $Out "case$($c.N)"; New-Item -ItemType Directory -Path $p | Out-Null
    $cmd = Join-Path $p 'build.cmd'
    $common = "/nologo /c /O2 /Ob0 /Gy /GS- /Zl /std:c++17 /DCASE=$($c.N) /I`"$PSScriptRoot`""
    @('@echo off', "call `"$vs\VC\Auxiliary\Build\vcvars32.bat`" >nul || exit /b 1", "cd /d `"$p`" || exit /b 1",
      "cl $common /arch:SSE2 `"$PSScriptRoot\part_sse2.cpp`" || exit /b 1",
      "cl $common /arch:IA32 `"$PSScriptRoot\plain.cpp`" || exit /b 1",
      'link /nologo /MAP /OPT:REF,ICF /NODEFAULTLIB /ENTRY:start /SUBSYSTEM:CONSOLE /OUT:prog.exe part_sse2.obj plain.obj || exit /b 1') |
        Out-File -Encoding ascii $cmd
    $build = & cmd.exe /d /c "`"$cmd`""
    if ($LASTEXITCODE -ne 0 -or -not (Test-Path "$p\prog.exe")) { "ERROR: case $($c.N) could not be built:"; $build; exit 2 }
    Invoke-Guard "$p\prog.exe"
    Write-Case $c.What $c.Want $c.Say
}
Copy-Item "$Out\case1\prog.exe" "$Out\nomap.exe"; Invoke-Guard "$Out\nomap.exe"; Write-Case 'no map beside the program' 2 'ERROR nomap.exe: no linker map'
Copy-Item "$Out\case1\prog.map" "$Out\noprog.map"; Invoke-Guard "$Out\noprog.exe"; Write-Case 'the program is missing' 2 'ERROR noprog.exe: no such program'
"ia32guard trial: 8 cases, $wrong wrong"
if ($wrong) { exit 1 }
exit 0
