# guard (project decision of 12-10: one XP build whose "non-SSE instructions are a fallback for processors that
# don't have SSE2"): the XP build (/arch:IA32) may hold SSE/SSE2 instructions only in the SSE2 copies chosen at run time
# (core/src/sse2/*.cpp, namespace midibn_sse2, used only when Windows reports SSE2) and in Microsoft's run-time library (which
# checks the processor itself). Anything else would crash a processor without SSE.
#
# For each .exe/.dll given (or every one in -Dir), this disassembles the program (dumpbin /disasm) and looks each SSE instruction
# up in the linker map (<name>.map beside it; the IA32 build links with /MAP). It fails (exit 1) when an SSE instruction lies in a
# function of our own objects other than the SSE2 copies, or when an address cannot be placed. Exit 2: a program could not be
# checked (no map, no program, dumpbin failed) and none failed.
#
# A lambda of an SSE2 copy (12-23): the compiler names it ??R<lambda_...> without the namespace of its function,
# so the name cannot show where it belongs. It is allowed only when EVERY reference to its address, read from the program's own
# bytes (calls and jumps in the code, the address stored anywhere in the file), lies in a function that is allowed already: then
# only the SSE2 copies can reach it. A call from other code, the address in a data table, or no reference found at all: FAIL.
# Trial with known cases: v2\tools\ia32guard\trial.ps1.
#   powershell -File v2\tools\check-ia32-no-sse.ps1 -Dir <build-xp-ia32>\Release
param([string[]]$Files = @(), [string]$Dir = '', [switch]$Quiet)
$ErrorActionPreference = 'Stop'
if ($Dir) { $Files += @(Get-ChildItem -Path $Dir -File | Where-Object { $_.Extension -in '.exe', '.dll' } | ForEach-Object FullName) }
if ($Files.Count -eq 0) { throw 'No program given (-Files or -Dir).' }
$vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -products * -latest -property installationPath
# The newest toolset's dumpbin: the v141_xp toolset's own (14.16) cannot load mspdbcore.dll when run on its own.
$dumpbin = Get-ChildItem -Path (Join-Path $vs 'VC\Tools\MSVC') -Recurse -Filter dumpbin.exe | Where-Object { $_.FullName -match 'Hostx64\\x86' } |
    Sort-Object { [version]($_.FullName -replace '^.*\\MSVC\\([0-9.]+)\\.*$', '$1') } -Descending | Select-Object -First 1
if (-not $dumpbin) { throw 'dumpbin.exe (Hostx64\x86) not found.' }
# Microsoft's libraries: their SSE code paths check the processor at run time.
$msLib = '^(libcmt|libcmtd|libvcruntime|libvcruntimed|libucrt|libucrtd|libcpmt|libcpmtd|msvcrt|vcruntime|ucrt|oldnames|kernel32|user32|gdi32|LIBCMT|LIBVCRUNTIME|LIBUCRT|LIBCPMT|<common>|<linker-defined>)'
# SSE/SSE2 instructions that need not name an xmm register.
$sseNoXmm = '^\s*(ldmxcsr|stmxcsr|lfence|sfence|mfence|movnti|maskmovq|clflush|prefetchnta|prefetcht0|prefetcht1|prefetcht2|pshufw|pavgb|pavgw|pextrw|pinsrw|pmaxsw|pmaxub|pminsw|pminub|pmovmskb|pmulhuw|psadbw|movntq)\b'
# The copies' own functions, by name.
$ownName = 'midibn_sse2|project_configured_sse2@midibn_ia32_bridge'
if (-not ('MidibnIa32Refs' -as [type])) { Add-Type -TypeDefinition @'
using System; using System.Collections.Generic;
public static class MidibnIa32Refs {
    // Every place that refers to one of the addresses: a call, jump or branch with a 32-bit distance (any byte position in the
    // code whose distance leads there) or the address itself (any byte position in any section). Returned as threes: target, place,
    // 1 when the place is in the code or 0 when it is in another section.
    public static List<ulong[]> Find(byte[] b, uint[] targets) {
        var want = new HashSet<uint>(targets); var r = new List<ulong[]>();
        int pe = BitConverter.ToInt32(b, 0x3c);
        if (b[pe] != 'P' || b[pe + 1] != 'E' || BitConverter.ToUInt16(b, pe + 24) != 0x10b) throw new Exception("not a 32-bit program");
        int n = BitConverter.ToUInt16(b, pe + 6), o = pe + 24 + BitConverter.ToUInt16(b, pe + 20);
        uint image = BitConverter.ToUInt32(b, pe + 24 + 28);
        for (int s = 0; s < n; s++, o += 40) {
            uint va = image + BitConverter.ToUInt32(b, o + 12); int size = BitConverter.ToInt32(b, o + 16), raw = BitConverter.ToInt32(b, o + 20);
            bool code = (BitConverter.ToUInt32(b, o + 36) & 0x20000000) != 0;
            for (int i = 0; i + 4 <= size; i++) {
                uint v = BitConverter.ToUInt32(b, raw + i), here = va + (uint)i;
                if (want.Contains(v)) r.Add(new ulong[] { v, here, code ? 1UL : 0UL });
                if (code) { uint t = unchecked(v + here + 4); if (want.Contains(t)) r.Add(new ulong[] { t, here, 1UL }); }
            }
        }
        return r;
    }
}
'@ }
$failed = 0; $errors = 0; $checked = 0
foreach ($f in $Files) {
    $map = [IO.Path]::ChangeExtension($f, '.map')
    if (-not (Test-Path $map)) { "ERROR $([IO.Path]::GetFileName($f)): no linker map $map (the IA32 build links with /MAP)"; $errors++; continue }
    if (-not (Test-Path $f -PathType Leaf)) { "ERROR $([IO.Path]::GetFileName($f)): no such program: $f"; $errors++; continue }
    $syms = New-Object 'System.Collections.Generic.List[object]'
    $dataAt = New-Object 'System.Collections.Generic.List[uint64]'   # named data, so that a table inside the code is not taken for the function before it
    $base = $null
    foreach ($l in [IO.File]::ReadLines($map)) {
        if ($l -match 'Preferred load address is ([0-9a-fA-F]+)') { $base = [Convert]::ToUInt64($Matches[1], 16) }
        # " 0001:00000000       ?name@@...           00401000 f   obj:file.obj"
        if ($l -match '^\s+[0-9a-fA-F]{4}:[0-9a-fA-F]{8}\s+(\S+)\s+([0-9a-fA-F]{8})\s+(f\s+)?(i\s+)?(\S+)\s*$') {
            if ($Matches[3]) { $syms.Add([pscustomobject]@{ A = [Convert]::ToUInt64($Matches[2], 16); N = $Matches[1]; O = $Matches[5] }) }
            else { $dataAt.Add([Convert]::ToUInt64($Matches[2], 16)) }
        }
    }
    if ($syms.Count -eq 0) { "ERROR $([IO.Path]::GetFileName($f)): the linker map $map names no function"; $errors++; continue }
    # One entry per address: the linker folds functions with identical code, and one address then carries several names.
    $names = @{}
    foreach ($s in $syms) { if ($names.ContainsKey($s.A)) { $names[$s.A].Add($s) } else { $l1 = New-Object 'System.Collections.Generic.List[object]'; $l1.Add($s); $names[$s.A] = $l1 } }
    $addrs = [uint64[]]@($names.Keys); [Array]::Sort($addrs)
    $dataAt.Sort()
    $bad = @{}; $allowed = 0; $ms = 0; $n = 0
    $lines = & $dumpbin.FullName /nologo /disasm:nobytes $f
    if ($LASTEXITCODE -ne 0) { "ERROR $([IO.Path]::GetFileName($f)): dumpbin failed (exit $LASTEXITCODE): $($lines | Select-Object -Last 1)"; $errors++; continue }
    # MSVC puts a switch's jump table (jmp dword ptr [eax*4+T]) and its byte index table (movzx eax,byte ptr [eax+T]) after
    # the function's code, and dumpbin disassembles those bytes too. From the lowest table address a function's code uses up
    # to the next function, the "instructions" are data and are not counted (found 12-11: movups in such a table of part_cc).
    $tableStart = @{}
    foreach ($l in $lines) {
        if ($l -notmatch '^\s+[0-9A-F]{8}: (jmp|movzx|mov)\s.*\[\w+(\*4)?\+([0-9A-F]{8})h\]') { continue }
        $t = [Convert]::ToUInt64($Matches[3], 16)
        $j = [Array]::BinarySearch($addrs, $t); if ($j -lt 0) { $j = (-bnot $j) - 1 }
        if ($j -ge 0 -and (-not $tableStart.ContainsKey($j) -or $t -lt $tableStart[$j])) { $tableStart[$j] = $t }
    }
    $data = 0; $read = 0; $lambdas = @{}
    foreach ($l in $lines) {
        if ($l -notmatch '^\s+([0-9A-F]{8}): (.*)$') { continue }
        $read++; $ins = $Matches[2]; $hex = $Matches[1]   # read both before the next -match replaces $Matches
        if ($ins -notmatch 'xmm' -and $ins -notmatch $sseNoXmm) { continue }
        $n++
        $a = [Convert]::ToUInt64($hex, 16)
        $i = [Array]::BinarySearch($addrs, $a); if ($i -lt 0) { $i = (-bnot $i) - 1 }
        if ($i -lt 0) { $key = "(before the first function)"; $bad[$key] = 1 + [int]$bad[$key]; continue }
        if ($tableStart.ContainsKey($i) -and $a -ge $tableStart[$i]) { $data++; continue }
        # Allowed by name, not by object: a shared template (std::vector<int>::...) compiled in an SSE2 copy may be the one
        # the linker keeps for the plain code too, so an SSE2 object's function counts only if it is the copies' own.
        # Every name at the address must pass: such a shared template can be folded with one of the copies' own functions.
        $own = 0; $lib = 0; $other = $null; $lambda = $false
        foreach ($s in $names[$addrs[$i]]) {
            if ($s.N -match $ownName) { $own++ }
            elseif ($s.O -match ':' -and ($s.O -split ':')[0] -match $msLib) { $lib++ }
            elseif ($s.O -notmatch ':' -and $s.O -match '^(<|.*\.lib$)') { $lib++ }
            elseif ($s.N -match '^\?\?R<lambda_[0-9a-f]+>@@' -and $s.O -match '_sse2\.obj$') { $lambda = $true }
            elseif (-not $other) { $other = $s }
        }
        if ($other) { $key = "$($other.N) [$($other.O)]"; $bad[$key] = 1 + [int]$bad[$key] }
        elseif ($lambda) { $lambdas[$addrs[$i]] = 1 + [int]$lambdas[$addrs[$i]] }
        elseif ($own) { $allowed++ }
        else { $ms++ }
    }
    # dumpbin answers a file that is no program (a stopped link leaves one full of zeros) with a warning and exit 0 (12-23).
    if ($read -eq 0) { "ERROR $([IO.Path]::GetFileName($f)): no instruction could be read from it (a damaged or unfinished program?)"; $errors++; continue }
    $lambdaCount = 0
    if ($lambdas.Count -gt 0) {
        try { $refs = [MidibnIa32Refs]::Find([IO.File]::ReadAllBytes((Resolve-Path -LiteralPath $f).ProviderPath), [uint32[]]@($lambdas.Keys)) }
        catch { "ERROR $([IO.Path]::GetFileName($f)): the program could not be read for the lambdas' references: $($_.Exception.Message)"; $errors++; continue }
        # Where each reference lies: the address of its function, or a text for a place that is no function.
        $from = @{}; foreach ($a in $lambdas.Keys) { $from[$a] = @{} }
        foreach ($r in $refs) {
            $place = $r[1]
            if ($r[2] -eq 0) { $from[$r[0]]['data at {0:x8}' -f $place] = $null; continue }
            $i = [Array]::BinarySearch($addrs, $place); if ($i -lt 0) { $i = (-bnot $i) - 1 }
            $d = $dataAt.BinarySearch($place); if ($d -lt 0) { $d = (-bnot $d) - 1 }
            if ($i -lt 0 -or ($d -ge 0 -and $dataAt[$d] -gt $addrs[$i])) { $from[$r[0]]['data in the code at {0:x8}' -f $place] = $null }
            elseif ($tableStart.ContainsKey($i) -and $place -ge $tableStart[$i]) { $from[$r[0]]['a switch table at {0:x8}' -f $place] = $null }
            else { $from[$r[0]]["f$($addrs[$i])"] = $addrs[$i] }
        }
        # A lambda inside a lambda: its caller may be one that has just been allowed, so repeat until nothing changes.
        $good = @{}
        do {
            $before = $good.Count
            foreach ($a in $lambdas.Keys) {
                if ($good.ContainsKey($a)) { continue }
                $callers = 0; $foreign = $false
                foreach ($c in $from[$a].Values) {
                    if ($null -eq $c) { $foreign = $true; break }
                    if ($c -eq $a) { continue }   # calls itself
                    if ($good.ContainsKey($c) -or @($names[$c] | Where-Object { $_.N -notmatch $ownName }).Count -eq 0) { $callers++ } else { $foreign = $true; break }
                }
                if ($callers -gt 0 -and -not $foreign) { $good[$a] = $true }
            }
        } while ($good.Count -gt $before)
        foreach ($a in $lambdas.Keys) {
            if ($good.ContainsKey($a)) { $allowed += $lambdas[$a]; $lambdaCount++; continue }
            $s = $names[$a] | Where-Object { $_.N -match '^\?\?R<lambda_' } | Select-Object -First 1
            $why = @(foreach ($k in $from[$a].Keys) {
                $c = $from[$a][$k]
                if ($null -eq $c) { $k } elseif ($c -ne $a -and -not $good.ContainsKey($c)) { @($names[$c] | Where-Object { $_.N -notmatch $ownName } | Select-Object -First 1 | ForEach-Object { "$($_.N) [$($_.O)]" }) }
            }) | Select-Object -First 3
            if (-not $why) { $why = 'no reference to it found' }
            $bad["$($s.N) [$($s.O)], reached from: $($why -join '; ')"] = $lambdas[$a]
        }
    }
    $checked++
    $name = [IO.Path]::GetFileName($f)
    if ($bad.Count -gt 0) {
        "FAIL ${name}: SSE instructions outside the SSE2 copies in $($bad.Count) function(s):"
        $bad.GetEnumerator() | Sort-Object Value -Descending | Select-Object -First 25 | ForEach-Object { "  $($_.Value) x $($_.Key)" }
        $failed++
    } elseif (-not $Quiet) { "OK ${name}: $n SSE instructions, $allowed in the SSE2 copies$(if ($lambdaCount) { " ($lambdaCount lambda(s) only they reach)" }), $ms in Microsoft's run-time library, $data in switch tables (data)" }
}
"ia32-sse-guard: $checked checked, $failed failed$(if ($errors) { ", $errors NOT CHECKED" })"
if ($failed -gt 0) { exit 1 }
if ($errors -gt 0) { exit 2 }
exit 0
