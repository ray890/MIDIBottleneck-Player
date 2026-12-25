#!/bin/bash
# SVXRATE.md recommendation 1: "timing on the ... phone no worse"): builds the measurement tool midibn-sv-bench
# (v2/synths/win-integrated/tests/sv_bench.cpp of THIS tree) for an arm64 Android phone with the NDK's clang, linked against the Sonivox
# of a given tree (this one, or a git archive of an older commit). Run in Git Bash on Windows.
#   bash v2/tools/sv-bench-android.sh <v2 folder of the Sonivox to measure> <output folder>
# Sonivox is compiled as v2/android/native/CMakeLists.txt of THAT tree compiles it: its definitions are read from that file (the
# midibn_sonivox blocks, and either the ASVV_<copy> lines and the foreach list or the midibn_sonivox_m1 copy), with its options -O2 -w, -ffp-contract=off and position-independent
# code, for Android 10 (API 29, the "modern" flavour's minSdk). The bench's own C++ files (sv_bench.cpp, sf2_to_dls.cpp, sfz_to_sf2.cpp)
# come from this tree; the Sonivox table header (sv_lib_table.h) from the measured tree, so the struct matches its library.
# Prints the definitions it used; last line "SV-BENCH-ANDROID: BUILT <file>" (exit 0) or "SV-BENCH-ANDROID: ERROR <why>" (exit 2).
set -u
SELF="$(cd "$(dirname "$0")/.." && pwd)"
T="${1:-}"; OUT="${2:-}"
[ -n "$T" ] && [ -n "$OUT" ] || { echo "usage: sv-bench-android.sh <v2 folder> <output folder>"; echo "SV-BENCH-ANDROID: ERROR missing argument"; exit 2; }
CM="$T/android/native/CMakeLists.txt"
[ -f "$CM" ] || { echo "SV-BENCH-ANDROID: ERROR no $CM"; exit 2; }
NDK="${NDK:-D:/Android/Sdk/ndk/27.3.13750724}"   # the NDK of v2/android/player/build.gradle (ndkVersion)
BIN="$NDK/toolchains/llvm/prebuilt/windows-x86_64/bin"
[ -x "$BIN/clang.exe" ] || { echo "SV-BENCH-ANDROID: ERROR no NDK clang at $BIN"; exit 2; }
SON="$T/android/third_party/sonivox"; SYN="$T/platform/android/synth"
mkdir -p "$OUT/obj" "$OUT/benchinc" || { echo "SV-BENCH-ANDROID: ERROR cannot make $OUT"; exit 2; }
rm -f "$OUT"/obj/*.o "$OUT"/*.err "$OUT/sv-bench"
# the definitions, from the measured tree's CMakeLists.txt (read without its CRLF line ends: a "\r" spoils the last name of a line)
tr -d '\r' < "$CM" > "$OUT/CMakeLists.lf.txt" || { echo "SV-BENCH-ANDROID: ERROR cannot read $CM"; exit 2; }
CM="$OUT/CMakeLists.lf.txt"
# blk "<head>": the items of EVERY block that starts with <head> at the start of a line (on that line or the next ones, up to the first
# ")"), joined by spaces. every block, not the first only (the one-library tree adds MIDIBN_SV_MONO_PATH in a second one).
blk() { awk -v h="$1" '{ l = $0 } !on { if (index(l, h " ") == 1 || l == h) { l = substr(l, length(h) + 1); on = 1 } else next }
  on { i = index(l, ")"); if (i) { print substr(l, 1, i - 1); on = 0 } else print l }' "$CM" | tr -s ' \n' ' '; }
STD=$(blk "target_compile_definitions(midibn_sonivox PRIVATE")
# Two layouts: trees up to an earlier change build each variant as a separate copy (foreach(v ...), names prefixed through sv_variant_names.h);
# from an earlier change the mono path is a second copy of four files inside the standard build (midibn_sonivox_m1, eas_monopath.h).
VLIST=$(sed -n 's/^foreach(v \(.*\))$/\1/p' "$CM" | head -1)
VBASE=$(awk '/target_compile_definitions\(midibn_sonivox_\$\{v\} PRIVATE/{on=1;next} on{ if ($0 ~ /\)/) { sub(/\)[^}]*$/,""); print; exit } print }' "$CM" | tr -s ' \n' ' ')
M1SRC=$(blk "add_library(midibn_sonivox_m1 STATIC")
M1DEF=$(blk "target_compile_definitions(midibn_sonivox_m1 PRIVATE")
M1OPT=$(blk "target_compile_options(midibn_sonivox_m1 PRIVATE")
if [ -n "$VLIST" ] && [ -n "$M1SRC" ]; then echo "SV-BENCH-ANDROID: ERROR $CM has both a foreach(v ...) list and midibn_sonivox_m1"; exit 2; fi
[ -n "$STD" ] && { { [ -n "$VLIST" ] && [ -n "$VBASE" ]; } || { [ -n "$M1SRC" ] && [ -n "$M1DEF" ] && [ -n "$M1OPT" ]; }; } \
  || { echo "SV-BENCH-ANDROID: ERROR could not read the Sonivox definitions from $CM"; exit 2; }
echo "std: $STD"
# a CMake list (no spaces inside an item) into an array, quotes dropped, ${SONIVOX_DIR} and ${V2} replaced by this tree's folders
cm_items() { local w; for w in $1; do w=${w//\"/}; w=${w//\$\{SONIVOX_DIR\}/$SON}; w=${w//\$\{V2\}/$T}; printf '%s\n' "$w"; done; }   # scriptcheck-ok: SH-UNQUOTED-PATH (a CMake list, split on purpose; the folders are put in after the split)
COMMON=(--target=aarch64-linux-android29 -fPIC -ffp-contract=off -O2 -w)
defs() { local d; for d in $1; do printf -- '-D%s\n' "$d"; done; }
mapfile -t STDD < <(defs "$STD")
LIBSRC=("$SON"/lib_src/*.c "$SON"/host_src/*.c "$SYN/sonivox_midi_stream.c" "$SYN/sv_lib_table.c")
jobs_wait() { while [ "$(jobs -rp | wc -l)" -ge 6 ]; do wait -n; done; }   # at most 6 compilers at once (half of the 12 cores)
for f in "${LIBSRC[@]}"; do
  jobs_wait
  "$BIN/clang.exe" "${COMMON[@]}" "${STDD[@]}" -I"$SON/host_src" -I"$SON/lib_src" -I"$SON/stubs" -I"$SYN" -c "$f" -o "$OUT/obj/std_$(basename "$f").o" 2>> "$OUT/compile.err" &
done
for v in $VLIST; do   # scriptcheck-ok: SH-UNQUOTED-PATH (a list of copy names such as "mono r16k", split on purpose)
  asvv=$(sed -n "s/^set(ASVV_$v \(.*\))\$/\1/p" "$CM" | head -1)
  [ -n "$asvv" ] || { wait; echo "SV-BENCH-ANDROID: ERROR no ASVV_$v line in $CM"; exit 2; }
  vb=${VBASE//\$\{ASVV_\$\{v\}\}/$asvv}; vb=${vb//\$\{v\}/$v}
  echo "$v: $vb"
  mapfile -t VD < <(defs "$vb")
  for f in "${LIBSRC[@]}"; do
    [ "$(basename "$f")" = wt_22khz.c ] && continue   # the bank's data: once, in the standard build
    jobs_wait
    "$BIN/clang.exe" "${COMMON[@]}" "${VD[@]}" -include "$SYN/sv_variant_names.h" -I"$SON/host_src" -I"$SON/lib_src" -I"$SON/stubs" -I"$SYN" -c "$f" -o "$OUT/obj/${v}_$(basename "$f").o" 2>> "$OUT/compile.err" &
  done
done
NM1=0
if [ -n "$M1SRC" ]; then   # the mono path: the four files again with midibn_sonivox_m1's definitions and options (-include eas_monopath.h)
  mapfile -t M1F < <(cm_items "$M1SRC"); mapfile -t M1O < <(cm_items "$M1OPT"); mapfile -t M1D < <(defs "$M1DEF")
  echo "m1: $M1DEF | ${M1O[*]}"
  for f in "${M1F[@]}"; do
    [ -f "$f" ] || { wait; echo "SV-BENCH-ANDROID: ERROR no $f (midibn_sonivox_m1)"; exit 2; }
    jobs_wait
    "$BIN/clang.exe" "${COMMON[@]}" "${M1D[@]}" "${M1O[@]}" -I"$SON/host_src" -I"$SON/lib_src" -I"$SON/stubs" -c "$f" -o "$OUT/obj/m1_$(basename "$f").o" 2>> "$OUT/compile.err" &
  done
  NM1=${#M1F[@]}
fi
# the bench: its own headers first, then the measured tree's table header
cp "$SELF/platform/android/synth/sf2_to_dls.h" "$SELF/platform/android/synth/sfz_to_sf2.h" "$OUT/benchinc/" || { wait; echo "SV-BENCH-ANDROID: ERROR bench headers"; exit 2; }
BXX=("$BIN/clang++.exe" --target=aarch64-linux-android29 -std=c++17 -fPIC -ffp-contract=off -O2 -w)
jobs_wait; "${BXX[@]}" -I"$OUT/benchinc" -I"$SYN" -I"$SON/host_src" -I"$SELF/tools" -c "$SELF/synths/win-integrated/tests/sv_bench.cpp" -o "$OUT/obj/bench_sv_bench.o" 2>> "$OUT/compile.err" &
jobs_wait; "${BXX[@]}" -c "$SELF/platform/android/synth/sf2_to_dls.cpp" -o "$OUT/obj/bench_sf2_to_dls.o" 2>> "$OUT/compile.err" &
jobs_wait; "${BXX[@]}" -c "$SELF/platform/android/synth/sfz_to_sf2.cpp" -o "$OUT/obj/bench_sfz_to_sf2.o" 2>> "$OUT/compile.err" &
wait
nsrc=$(( ${#LIBSRC[@]} + ($(echo $VLIST | wc -w)) * (${#LIBSRC[@]} - 1) + NM1 + 3 ))
nobj=$(ls "$OUT"/obj/*.o 2>/dev/null | wc -l)
if [ "$nobj" != "$nsrc" ]; then echo "compiled $nobj of $nsrc files:"; grep -m 8 "error" "$OUT/compile.err"; echo "SV-BENCH-ANDROID: ERROR compile failed (log $OUT/compile.err)"; exit 2; fi
"$BIN/clang++.exe" --target=aarch64-linux-android29 -fPIC -pie -static-libstdc++ "$OUT"/obj/*.o -llog -lm -Wl,-z,max-page-size=16384 -o "$OUT/sv-bench" 2> "$OUT/link.err" \
  || { head -8 "$OUT/link.err"; echo "SV-BENCH-ANDROID: ERROR link failed (log $OUT/link.err)"; exit 2; }
echo "SV-BENCH-ANDROID: BUILT $OUT/sv-bench"
