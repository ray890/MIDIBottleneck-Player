#!/bin/bash
# Stage B: build "MIDIBottleneck Player 9x" (the real main window) with the project's own i586 toolchain, in WSL.
# Usage: bash v2/tools/win9x/build-port-b-i586.sh <outdir> <build-id text>
# Reuses the stage A flags exactly; adds the front-end files, the stand-ins (platform/win9x/standin) and the UI text layer.
D="$(cd "$(dirname "$0")" && pwd)"
V2="$(cd "$D/../.." && pwd)"
OUT="${1:-/root/build/P19-W98B/out}"
BUILD_ID="${2:-port B}"
P="${W98_PREFIX:-/root/build/P15-W98TC/prefix}"
CXX="$P/bin/i586-w64-mingw32-g++"; STRIP="$P/bin/i586-w64-mingw32-strip"; WINDRES="$P/bin/i586-w64-mingw32-windres"
mkdir -p "$OUT/bin" "$OUT/obj"
grep -E "^  core/src/.*\.cpp" "$V2/CMakeLists.txt" | grep -v -E "core/src/output/synth_event_buffer.cpp" | tr -d ' )\r' | sort -u > "$OUT/sources.txt"
tr -d '\r' < "$D/port-b-sources.txt" | grep -v '^#' | grep . >> "$OUT/sources.txt"
# P21-9XSSE2 (project decision of 12-13): the SSE2 copies of the Analysis projections (core/src/sse2, as the XP build), compiled with -msse2 on top of the
# usual flags (x87 floating point stays: no -mfpmath=sse, so results are bit for bit the same); everything else stays plain.
# Chosen once at start (sse2_bridge.cpp: CPUID SSE2 + Windows 98/2000 or later + a trial instruction). check-9x-no-sse.sh
# checks every program before strip.
SSE2_COPY_FLAGS="${W98_SSE2_COPY_FLAGS:--msse2}"
ls "$V2"/core/src/sse2/*.cpp | sed "s|^$V2/||" >> "$OUT/sources.txt"
FLAGS="-std=c++17 -O2 -march=i486 -mtune=pentium -fno-tree-vectorize -fno-threadsafe-statics -DNOMINMAX -DMIDIBN_WIN98_BUILD=1 -DMIDIBN_XP_BUILD=1 -D_WIN32_WINNT=0x0400 -DWINVER=0x0410 -D_WIN32_WINDOWS=0x0410 -DWIN32_LEAN_AND_MEAN"
# P21-9XFM: "Built-in synth (FM)" is part of the public 9x player (project decision). Public sound sets only (MIDIBN_FM_PUBLIC_BANKS_ONLY; build-fm-i586.sh with W98_FM_PUBLIC_ONLY=1 never reads v2/private-banks); start rate 22,050 Hz; engine pool 254 voices (no MIDIBN_FM_WIDE_POOL), as the earlier 9x FM test program.
FLAGS="$FLAGS -DMIDIBN_FM_OUTPUT=1 -DFMSYNTH_PC_PROFILE=1 -DMIDIBN_FM_PUBLIC_BANKS_ONLY=1 -DMIDIBN_FM_DEFAULT_RATE_HZ=${FM_RATE_HZ:-22050}"
# P21-9XREL3: W98_PUBLIC_RELEASE=1 (build-release-9x.sh) builds the public player as tools/build-player.ps1 -PublicRelease does
# (MIDIBN_PUBLIC_RELEASE): no private set or output names in window text or self-test messages. The 12-14 release build from a
# plain git archive shipped a private sound set's name in the FM self-test's texts (package-private-check FAIL); the 12-13 one, from the filtered
# public tree, had none.
[ "${W98_PUBLIC_RELEASE:-0}" = 1 ] && FLAGS="$FLAGS -DMIDIBN_PUBLIC_RELEASE=1"
# (project decision of 12-18: the friend should not have to fetch MSVCRT.DLL, 8:09 PM: "you are free to
# update the package with the fix"): the programs import CRTDLL.DLL, part of every Windows 95 release, instead of MSVCRT.DLL,
# which Windows 95 has only with Internet Explorer 4 or other software (so it refused to start them; W95RTM.md).
# crtdll.specs is the toolchain's own "*libgcc:" spec (i586 and i386 toolchains, read with -dumpspecs 12-18) with -lcrtdll in
# place of -lmsvcrt (GCC specs files take no comments, so the reason is here); MIDIBN_W9X_CRTDLL turns on the stand-ins for what
# CRTDLL lacks (w98_kernel32_stubs.cpp: _beginthreadex, _endthreadex, _setjmp3). W98_CRT=msvcrt builds the old way.
CRTSPEC=(); [ "${W98_CRT:-crtdll}" = crtdll ] && { FLAGS="$FLAGS -DMIDIBN_W9X_CRTDLL=1"; CRTSPEC=("-specs=$D/crtdll.specs"); }   # path lists are arrays, so a space in the folder name stays inside one argument
# standin first: its headers shadow the left-out outputs (KDMAPI, Direct WinMM, built-in synth)
INC=(-include "$V2/platform/win9x/w98_wapi.h" -I"$V2/platform/win9x/standin" -I"$V2/platform/win9x" -I"$V2/core/include" -I"$V2/platform/win32" -I"$V2/frontends/win32" -I"$V2/synths/win-integrated" -I"$V2/synths/fm-common" -I"$V2/third_party/fm-engine/port" -I"$V2/platform/android/synth" -I"$V2/android/third_party/sonivox/host_src" -I"$V2" -idirafter "$V2/synths/win-integrated/shim")
UIINC=(); [ -f "$V2/platform/win9x/w98_wapi_ui.h" ] && UIINC=(-include "$V2/platform/win9x/w98_wapi_ui.h")
one() {
  src="$1"; o="$OUT/obj/$(echo "$src" | tr / _).o"; extra=()
  case "$src" in frontends/*) extra=(-DUNICODE -D_UNICODE "${UIINC[@]}");; esac
  case "$src" in platform/android/synth/dls_bank.cpp) extra=(-include "$V2/platform/win9x/w98_pread.h");; esac
  case "$src" in frontends/win32/main.cpp) extra+=(-DwWinMain=midibn_shared_wWinMain);; esac
  case "$src" in core/src/sse2/*_sse2.cpp) extra+=($SSE2_COPY_FLAGS);; core/src/analysis/workload_analysis.cpp) extra+=(-DMIDIBN_IA32_SSE2_COPIES=1);; esac
  "$CXX" $FLAGS "${extra[@]}" -DMIDIBN_W98_BUILD_ID="\"$BUILD_ID\"" "${INC[@]}" -c "$V2/$src" -o "$o" 2> "$o.log" || { echo "FAIL $src"; return 1; }
}
rm -f "$OUT"/obj/*.o "$OUT"/obj/*.log
n=0
while IFS= read -r f || [ -n "$f" ]; do [ -n "$f" ] || continue; one "$f" & n=$((n+1)); [ $((n % ${MIDIBN_JOBS:-4})) -eq 0 ] && wait; done < "$OUT/sources.txt"   # one source path per line, so a space in a path stays in one argument
wait
if grep -l ": error" "$OUT"/obj/*.log 2>/dev/null; then echo "COMPILE ERRORS"; grep -h ": error" "$OUT"/obj/*.log | head -20; exit 1; fi
# Sonivox step S2: the Sonivox library (step S1 script), linked into the player
bash "$D/build-sonivox-i586.sh" "$OUT/sonivox" | tail -2
[ -f "$OUT/sonivox/libsonivox9x.a" ] || { echo "SONIVOX FAILED"; exit 1; }
# Trial 13 (answer 2 "C"): the lean Sonivox (per-voice low-pass filter off, MIDIBN_SONIVOX_NO_FILTER) for the second
# program "MIDIBottleneck Player 9x lean"; the same player objects, only the Sonivox library differs.
W98_SONIVOX_EXTRA_FLAGS="-DMIDIBN_SONIVOX_NO_FILTER=1" bash "$D/build-sonivox-i586.sh" "$OUT/sonivox-lean" | tail -2
[ -f "$OUT/sonivox-lean/libsonivox9x.a" ] || { echo "LEAN SONIVOX FAILED"; exit 1; }
# lean 2 = lean 1 + the exact final-mix savings (MIDIBN_SONIVOX_LEAN2_MIX) for "MIDIBottleneck Player 9x lean 2".
W98_SONIVOX_EXTRA_FLAGS="-DMIDIBN_SONIVOX_NO_FILTER=1 -DMIDIBN_SONIVOX_LEAN2_MIX=1" bash "$D/build-sonivox-i586.sh" "$OUT/sonivox-lean2" | tail -2
[ -f "$OUT/sonivox-lean2/libsonivox9x.a" ] || { echo "LEAN 2 SONIVOX FAILED"; exit 1; }
# P21-9XFM: the FM engine library (public sound sets, 486 instructions, LTO), linked into all three programs.
W98_FM_PUBLIC_ONLY=1 W98_FM_MARCH=i486 bash "$D/build-fm-i586.sh" "$OUT/fm" | tail -2
[ -f "$OUT/fm/libfm9x.a" ] || { echo "FM FAILED"; exit 1; }
echo "compile done: $(ls "$OUT"/obj/*.o | wc -l) objects"
( cd "$V2/frontends/win32" && "$WINDRES" -DMIDIBN_WIN98_BUILD=1 -O coff midibn-win32.rc -o "$OUT/obj/zz_res.o" ) || { echo "WINDRES FAILED"; exit 1; }
LTOL=""; [ "${W98_FM_LTO:-1}" = 1 ] && LTOL="-flto=4 -O2 -mtune=pentium -fno-tree-vectorize"   # P21-9XFM: the FM library holds LTO code (build-fm-i586.sh)
LFLAGS=($LTOL "${CRTSPEC[@]}" -static -static-libgcc -static-libstdc++ -mwindows -march=i486 -Wl,--major-subsystem-version=4,--minor-subsystem-version=0,--major-os-version=4,--minor-os-version=0)
EXE="$OUT/bin/MIDIBottleneck Player 9x.exe"
"$CXX" "${LFLAGS[@]}" -Wl,--wrap=pthread_create -Wl,--wrap=__cxa_throw -Wl,--gc-sections -Wl,-Map="$EXE.map" -Wl,--cref -Wl,--file-alignment=512 "$OUT"/obj/*.o "$OUT/sonivox/libsonivox9x.a" "$OUT/fm/libfm9x.a" \
  -lwinmm -lcomdlg32 -lcomctl32 -lshell32 -lole32 -loleaut32 -luser32 -lgdi32 -lkernel32 -o "$EXE" 2> "$OUT/bin/link.log" \
  || { echo LINK FAILED; grep -o "undefined reference to .*" "$OUT/bin/link.log" | sort | uniq -c | sort -rn | head -60; exit 1; }
GUARD=(bash "$D/check-9x-no-sse.sh" "$P/bin/i586-w64-mingw32-objdump")
"${GUARD[@]}" "$EXE" | tail -3; [ "${PIPESTATUS[0]}" = 0 ] || { echo "SSE GUARD FAILED"; exit 1; }
# P21-9XREL2: keep the checked, unstripped program in <out>/unstripped, so build-release-9x.sh can check it again and prove the
# shipped (stripped) program is the same code (the check needs the function names that strip removes).
mkdir -p "$OUT/unstripped"; cp "$EXE" "$OUT/unstripped/"
"$STRIP" "$EXE"
LEAN="$OUT/bin/MIDIBottleneck Player 9x lean.exe"
"$CXX" "${LFLAGS[@]}" -Wl,--wrap=pthread_create -Wl,--wrap=__cxa_throw -Wl,--gc-sections -Wl,-Map="$LEAN.map" -Wl,--file-alignment=512 "$OUT"/obj/*.o "$OUT/sonivox-lean/libsonivox9x.a" "$OUT/fm/libfm9x.a" \
  -lwinmm -lcomdlg32 -lcomctl32 -lshell32 -lole32 -loleaut32 -luser32 -lgdi32 -lkernel32 -o "$LEAN" 2> "$OUT/bin/link-lean.log" \
  || { echo LEAN LINK FAILED; grep -o "undefined reference to .*" "$OUT/bin/link-lean.log" | sort | uniq -c | sort -rn | head -20; exit 1; }
"${GUARD[@]}" "$LEAN" | tail -3; [ "${PIPESTATUS[0]}" = 0 ] || { echo "SSE GUARD FAILED"; exit 1; }
cp "$LEAN" "$OUT/unstripped/"
"$STRIP" "$LEAN"
ls -l "$OUT/bin/"*.exe
LEAN2="$OUT/bin/MIDIBottleneck Player 9x lean 2.exe"
"$CXX" "${LFLAGS[@]}" -Wl,--wrap=pthread_create -Wl,--wrap=__cxa_throw -Wl,--gc-sections -Wl,-Map="$LEAN2.map" -Wl,--file-alignment=512 "$OUT"/obj/*.o "$OUT/sonivox-lean2/libsonivox9x.a" "$OUT/fm/libfm9x.a" \
  -lwinmm -lcomdlg32 -lcomctl32 -lshell32 -lole32 -loleaut32 -luser32 -lgdi32 -lkernel32 -o "$LEAN2" 2> "$OUT/bin/link-lean2.log" \
  || { echo LEAN2 LINK FAILED; grep -o "undefined reference to .*" "$OUT/bin/link-lean2.log" | sort | uniq -c | sort -rn | head -20; exit 1; }
"${GUARD[@]}" "$LEAN2" | tail -3; [ "${PIPESTATUS[0]}" = 0 ] || { echo "SSE GUARD FAILED"; exit 1; }
cp "$LEAN2" "$OUT/unstripped/"
"$STRIP" "$LEAN2"
ls -l "$OUT/bin/"*.exe
