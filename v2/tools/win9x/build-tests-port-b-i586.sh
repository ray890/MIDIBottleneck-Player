#!/bin/bash
# Stage C1x: builds the console test programs (unit, engine, parity) with the i586 toolchain, -mconsole. parity needs -municode and -mxsave for capability_probe; scenario_binder is built without the forced w98_wapi.h (mingw defines "pascal" as a macro).
D="$(cd "$(dirname "$0")" && pwd)"; V2="$(cd "$D/../.." && pwd)"; OUT="${1:-/root/build/P19-W98C}"; P="${W98_PREFIX:-/root/build/P15-W98TC/prefix}"
CXX="$P/bin/i586-w64-mingw32-g++"
mkdir -p "$OUT/obj" "$OUT/bin"; rm -f "$OUT"/obj/* "$OUT/failed.txt"
# A failed compile or link is noted in failed.txt (the compiles run in the background, so a variable would be lost) and the script
# then exits 1; before 12-23 its status was that of the last ls, so a test program that did not compile read as a pass.
fail() { echo FAIL "$@"; echo "$*" >> "$OUT/failed.txt"; }
FLAGS="-std=c++17 -O2 -march=i486 -mtune=pentium -fno-tree-vectorize -fno-threadsafe-statics -DNOMINMAX -DMIDIBN_WIN98_BUILD=1 -DMIDIBN_XP_BUILD=1 -D_WIN32_WINNT=0x0400 -DWINVER=0x0410 -D_WIN32_WINDOWS=0x0410 -DWIN32_LEAN_AND_MEAN"
# CRTDLL.DLL instead of MSVCRT.DLL, as build-port-b-i586.sh (reason and user requests there); W98_CRT=msvcrt = old way.
CRTSPEC=(); [ "${W98_CRT:-crtdll}" = crtdll ] && { FLAGS="$FLAGS -DMIDIBN_W9X_CRTDLL=1"; CRTSPEC=("-specs=$D/crtdll.specs"); }   # path lists are arrays and every $V2/$D path is quoted, so a space in the folder name stays inside one argument
INC0=(-I"$V2/platform/win9x/standin" -I"$V2/platform/win9x" -I"$V2/core/include" -I"$V2/platform/win32" -I"$V2/platform/virtual" -I"$V2/harness/engine" -I"$V2/tools" -I"$V2/frontends/win32" -I"$V2")
INC=(-include "$V2/platform/win9x/w98_wapi.h" -I"$V2/platform/win9x/standin" -I"$V2/platform/win9x" -I"$V2/core/include" -I"$V2/platform/win32" -I"$V2/platform/virtual" -I"$V2/harness/engine" -I"$V2/tools" -I"$V2/frontends/win32" -I"$V2")
grep -E "^  core/src/.*\.cpp" "$V2/CMakeLists.txt" | tr -d ' )\r' | sort -u > "$OUT/src.txt"
cat >> "$OUT/src.txt" <<L
core/src/net_decimal.cpp
platform/virtual/lockstep_services.cpp
harness/engine/lockstep_scheduler.cpp
harness/engine/scenario_binder.cpp
harness/engine/scenario_file.cpp
harness/engine/scenario_runner.cpp
platform/win9x/win98_platform.cpp
platform/win9x/w98_kernel32_stubs.cpp
platform/win9x/w98_crash_log.cpp
platform/win9x/w98_clock.cpp
platform/win9x/w98_throw_log.cpp
platform/win9x/w98_random_stub.cpp
platform/win9x/w98_fpu.cpp
platform/win9x/w98_atomic64.cpp
platform/win9x/w98_atomic64_probe.cpp
platform/win9x/w98_pthread_cond.cpp
platform/win9x/w98_console_unbuffered.cpp
platform/win9x/w98_steady_clock.cpp
platform/win32/win32_timing.cpp
platform/win32/winmm_midi_output.cpp
platform/win32/winmm_midi_input.cpp
tests/unit_tests.cpp
tests/engine_tests.cpp
tests/live_input_tests.cpp
tools/parity_main.cpp
tools/capability_probe.cpp
tools/engine_compare.cpp
tools/difference_rules.cpp
L
# P21-9XSSE2: the SSE2 copies of the Analysis projections with -msse2 (as build-port-b-i586.sh), chosen at start.
ls "$V2"/core/src/sse2/*.cpp | sed "s|^$V2/||" >> "$OUT/src.txt"
SSE2_COPY_FLAGS="${W98_SSE2_COPY_FLAGS:--msse2}"
n=0
while IFS= read -r f || [ -n "$f" ]; do  # one source path per line, so a space in a path stays in one argument
 [ -n "$f" ] || continue
 ( EX=(); I=("${INC[@]}"); case $f in *capability_probe*) EX=(-mxsave);; *scenario_binder*) I=("${INC0[@]}");; core/src/sse2/*_sse2.cpp) EX=($SSE2_COPY_FLAGS);; core/src/analysis/workload_analysis.cpp) EX=(-DMIDIBN_IA32_SSE2_COPIES=1);; esac; "$CXX" $FLAGS "${EX[@]}" "${I[@]}" -c "$V2/$f" -o "$OUT/obj/$(echo "$f" | tr / _).o" 2> "$OUT/obj/$(echo "$f" | tr / _).log" || fail "$f" ) &
 n=$((n+1)); [ $((n % ${MIDIBN_JOBS:-4})) -eq 0 ] && wait
done < "$OUT/src.txt"; wait
grep -h ": error" "$OUT"/obj/*.log | head -15
O=$OUT/obj
mapfile -t CORE < <(ls "$O"/core_src_*.o); mapfile -t PLAT < <(ls "$O"/platform_win9x_*.o "$O"/platform_win32_*.o | grep -v winmm_midi_input)   # object lists are arrays, one path per element
"$CXX" $FLAGS -c "$V2/tools/win9x/parity_ilf_i586.cpp" -o "$OUT/obj/parity_ilf_i586.o" || fail parity_ilf
# test-program-only import replacements (W functions, functions Windows 95/98 lack) and the parity program main shim
"$CXX" $FLAGS -c "$V2/tools/win9x/test_imports_9x.cpp" -o "$OUT/obj/zz_test_imports_9x.o" || fail test_imports
"$CXX" $FLAGS -c "$V2/tools/win9x/parity_wmain_shim_i586.cpp" -o "$OUT/obj/zz_parity_wmain_shim.o" || fail parity_shim
TI=$O/zz_test_imports_9x.o
ILF=("$O/parity_ilf_i586.o"); [ -n "$W98_PREFIX" ] && ILF=()   # the 386 build (W98_PREFIX set by build-386compat.sh) has the real __atomic_is_lock_free in w386_atomic.cpp: no second definition
mapfile -t HARN < <(ls "$O"/harness_engine_*.o "$O"/platform_virtual_*.o)
LF=("${CRTSPEC[@]}" -static -static-libgcc -static-libstdc++ -mconsole -march=i486 -Wl,--major-subsystem-version=4,--minor-subsystem-version=0,--major-os-version=4,--minor-os-version=0 -Wl,--gc-sections -Wl,--wrap=pthread_create -Wl,--wrap=__cxa_throw)
LIBS="-lwinmm -lversion -ladvapi32 -lcomdlg32 -lshell32 -luser32 -lgdi32 -lkernel32"
"$CXX" "${LF[@]}" "$O/tests_unit_tests.cpp.o" "$TI" "${CORE[@]}" "${PLAT[@]}" $LIBS -o "$OUT/bin/midibn-tests-9x.exe" 2>"$OUT/l1.log" || { fail link l1; tail -8 "$OUT/l1.log"; }
"$CXX" "${LF[@]}" "$O/tests_engine_tests.cpp.o" "$TI" "${CORE[@]}" "${HARN[@]}" "${PLAT[@]}" $LIBS -o "$OUT/bin/midibn-engine-tests-9x.exe" 2>"$OUT/l2.log" || { fail link l2; tail -8 "$OUT/l2.log"; }
"$CXX" "${LF[@]}" "$O/tests_live_input_tests.cpp.o" "$O/platform_win32_winmm_midi_input.cpp.o" "$TI" "${CORE[@]}" "${HARN[@]}" "${PLAT[@]}" $LIBS -o "$OUT/bin/midibn-live-input-tests-9x.exe" 2>"$OUT/l4.log" || { fail link l4; tail -8 "$OUT/l4.log"; }   
"$CXX" "${LF[@]}" "$O/zz_parity_wmain_shim.o" "$TI" "$O"/tools_*.o "${ILF[@]}" "${CORE[@]}" "${HARN[@]}" "${PLAT[@]}" $LIBS -o "$OUT/bin/midibn-parity-9x.exe" 2>"$OUT/l3.log" || { fail link l3; tail -8 "$OUT/l3.log"; }   # parity_ilf_i586.o supplies __atomic_is_lock_free
# P21-9XSSE2: the SSE2 start check and plain/SSE2 comparison (tools/win9x/sse2_check_9x.cpp; not a tools_*.o, so parity skips it)
"$CXX" $FLAGS "${INC[@]}" -c "$V2/tools/win9x/sse2_check_9x.cpp" -o "$OUT/obj/zz_sse2_check_9x.o" || fail sse2_check
"$CXX" "${LF[@]}" "$O/zz_sse2_check_9x.o" "$TI" "${CORE[@]}" "${PLAT[@]}" $LIBS -o "$OUT/bin/midibn-sse2check-9x.exe" 2>"$OUT/l5.log" || { fail link l5; tail -8 "$OUT/l5.log"; }
# P21-9XREL: the ZIP decoder's unit tests (tests/zip_tests.cpp, present once the ZIP support is in the tree), for the 9x machines' zip test
if [ -f "$V2/tests/zip_tests.cpp" ]; then
  "$CXX" $FLAGS "${INC[@]}" -c "$V2/tests/zip_tests.cpp" -o "$OUT/obj/zz_zip_tests.o" 2>"$OUT/zipc.log" || { fail zip_tests; tail -8 "$OUT/zipc.log"; }
  "$CXX" "${LF[@]}" "$O/zz_zip_tests.o" "$TI" "${CORE[@]}" "${PLAT[@]}" $LIBS -o "$OUT/bin/midibn-zip-tests-9x.exe" 2>"$OUT/l6.log" || { fail link l6; tail -8 "$OUT/l6.log"; }
fi
for x in "$OUT"/bin/*.exe; do bash "$D/check-9x-no-sse.sh" "$P/bin/i586-w64-mingw32-objdump" "$x" | tail -2; done
ls -l "$OUT/bin"
if [ -s "$OUT/failed.txt" ]; then echo "BUILD-TESTS: FAILED ($(wc -l < "$OUT/failed.txt") compile or link steps)"; cat "$OUT/failed.txt"; exit 1; fi
