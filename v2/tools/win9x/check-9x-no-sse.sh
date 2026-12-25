#!/bin/bash
# P21-9XSSE2 guard (project decision of 12-13), the 9x twin of v2/tools/check-ia32-no-sse.ps1: a 9x program may hold SSE/SSE2 instructions only in the
# SSE2 copies (core/src/sse2/*_sse2.cpp, namespace midibn_sse2, used only after the start check in sse2_bridge.cpp) and in the
# start check's one trial instruction. Anything else would stop a 386, a 486, a Pentium or Windows 95.
#
# Checked against, per function (objdump -d of the UNSTRIPPED program; run it before strip):
#   - every instruction with an xmm or mm register operand (SSE, SSE2 and later, MMX, 3DNow!);
#   - the SSE/SSE2/MMX instructions that name no such register (ldmxcsr, stmxcsr, fences, movnti, clflush, prefetch*, emms...);
#   - the Pentium Pro instructions GCC also allows once -msse2 is on (cmov*, fcmov*, fcomi, fucomi): a shared template
#     compiled in a copy could otherwise be the one the linker keeps for the plain code.
# Allowed by function NAME (not by object: the linker may keep a copy's instance of a shared template for everyone):
# names containing midibn_sse2, project_configured_sse2 and midibn_sse2_trial_instruction.
# Not code (skipped): the i586 toolchain's PE linker script puts .gcc_except_table (C++ exception tables) and the
# .ctors/.dtors pointer lists inside .text under their section-name labels, so objdump -d "decodes" that data as
# instructions (P21-9XSSE2B: 16 false hits such as "maxps <.gcc_except_table>" in midibn-tests-9x.exe). Only those exact
# data labels are skipped; every function label, including <.text> and <.weak.*>, is still checked.
# Usage: check-9x-no-sse.sh <objdump> <program.exe>...   exit 1 = an instruction outside the allowed functions
OD="$1"; shift
[ -x "$OD" ] || { echo "ERROR: objdump $OD not found"; exit 1; }
failed=0
for exe in "$@"; do
  name=$(basename "$exe")
  "$OD" -d --no-show-raw-insn "$exe" > "$exe.guard.dis" 2>/dev/null || { echo "ERROR $name: objdump failed"; failed=1; continue; }
  # P21-9XREL2: a stripped program still shows its section label "<.text>:", so look for a label that is not a section name;
  # without one the whole program reads as one unnamed function (data decoded as code, the SSE2 copies unnamed): a false FAIL.
  if ! grep -q "^[0-9a-f]* <[^.].*>:$" "$exe.guard.dis"; then echo "FAIL $name: no function names (stripped? check the program before strip)"; failed=1; rm -f "$exe.guard.dis"; continue; fi
  awk -v name="$name" '
    /^[0-9a-f]+ <.*>:$/ { fn = $2; data = (fn ~ /^<\.(gcc_except_table|ctors|dtors)(\.[0-9]+)?>:$/); if (data) skipped++; next }
    data { next }
    /^[ ]*[0-9a-f]+:\t/ {
      n = split($0, a, "\t"); ins = a[2]; for (i = 3; i <= n; i++) ins = ins " " a[i]
      split(ins, w, " "); m = w[1]; if (m == "lock" || m == "rep" || m == "repz" || m == "repnz") m = w[2]
      hit = 0
      if (ins ~ /%x?mm[0-9]/) hit = 1
      else if (m ~ /^(ldmxcsr|stmxcsr|lfence|sfence|mfence|movnti|maskmovq|clflush|prefetch|pshufw|pavg|pextrw|pinsrw|pmaxsw|pmaxub|pminsw|pminub|pmovmskb|pmulhuw|psadbw|movntq|emms|femms|fxsave|fxrstor)/) hit = 1
      else if (m ~ /^(cmov|fcmov|fcomi|fucomi)/) hit = 2
      if (!hit) next
      total++
      if (fn ~ /midibn_sse2|project_configured_sse2|midibn_sse2_trial_instruction/) { allowed++; next }
      key = (hit == 2 ? "P6 " : "SSE ") m " " fn; bad[key]++; nbad++
    }
    END {
      if (nbad > 0) {
        printf "FAIL %s: %d instruction(s) outside the SSE2 copies:\n", name, nbad
        c = 0; for (k in bad) { if (c++ < 25) printf "  %d x %s\n", bad[k], k }
        exit 1
      }
      printf "OK %s: %d SSE/SSE2/MMX/P6 instructions, all %d in the SSE2 copies or the start check (%d data labels skipped)\n", name, total + 0, allowed + 0, skipped + 0
    }' "$exe.guard.dis" || failed=1
  rm -f "$exe.guard.dis"
done
[ $failed = 0 ] && echo "9x-sse-guard: OK" || echo "9x-sse-guard: FAILED"
exit $failed
