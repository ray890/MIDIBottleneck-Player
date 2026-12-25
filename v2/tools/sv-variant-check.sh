#!/bin/bash
# SVXRATE.md recommendations 1 and 3): builds the Sonivox library with gcc
# (WSL/Linux) as the players build it: one standard build (stereo, reverb, the sample rate as a setting: MIDIBN_SV_MULTI_RATE) whose
# mono path is the four channel-dependent files compiled a second time with the mono defines and eas_monopath.h (names sv_m1_). Its
# sv_lib_table.c fills all four tables: midibn_sv_lib_std, _r16k, _mono, _mono_r16k. Then:
#   1. the mono copy defines no global name without the sv_m1_ prefix (otherwise the two paths would share or clash);
#   2. a prefixed copy of the whole library (the model of the measurement-only copies, such as sv_bench's r44k: sv_variant_names.h with
#      MIDIBN_SV_PREFIX) defines no global name without its prefix, so sv_variant_names.h lists every external name;
#   3. links sv_variant_test.c with the standard build and runs it over the four tables (checksums, clipping, limiter; exit 0 = PASS).
# Usage: bash v2/tools/sv-variant-check.sh [build folder]   (default /root/build/P21-SVL/check)
#        bash v2/tools/sv-variant-check.sh --names [build folder]   regenerate sv_variant_names.h from the standard build's names
# Last line: "SV-VARIANT-CHECK: PASS" (exit 0), "... FAIL <why>" (exit 1) or "... ERROR <why>" (exit 2); --names: "sv_variant_names.h
# rewritten: N names".
set -u
D="$(cd "$(dirname "$0")" && pwd)"; V2="$(cd "$D/.." && pwd)"; SON="$V2/android/third_party/sonivox"; SYN="$V2/platform/android/synth"
NAMES=0; [ "${1:-}" = "--names" ] && { NAMES=1; shift; }
B="${1:-/root/build/P21-SVL/check}"
[ -f "$SON/lib_src/eas_monopath.h" ] || { echo "SV-VARIANT-CHECK: ERROR no $SON/lib_src/eas_monopath.h (a tree before the mono path)"; exit 2; }
command -v gcc > /dev/null && command -v nm > /dev/null || { echo "SV-VARIANT-CHECK: ERROR gcc or nm missing"; exit 2; }
BASE=(-DUNIFIED_DEBUG_MESSAGES -DEAS_WT_SYNTH -DMAX_SYNTH_VOICES=65535 -D_16_BIT_SAMPLES -D_FILTER_ENABLED -DDLS_SYNTHESIZER -DMIDIBN_SV_MULTI_RATE)
INC=(-I"$SON/host_src" -I"$SON/lib_src" -I"$SON/stubs" -I"$SYN")   # arrays, so a space in the source path stays inside one argument
LIB=("$SON"/lib_src/*.c "$SON"/host_src/*.c "$SYN/sonivox_midi_stream.c" "$SYN/sv_lib_table.c")
M1=("$SON"/lib_src/eas_wtsynth.c "$SON"/lib_src/eas_wtengine.c "$SON"/lib_src/eas_dlssynth.c "$SON"/lib_src/eas_mixer.c)
PX=(); for f in "${LIB[@]}"; do [ "$(basename "$f")" = wt_22khz.c ] || PX+=("$f"); done   # the bank's data: only in the standard build
# build <dir> <name of the file list> <flags...>: compiles each file of the list into <dir>; fails unless every file made an object
build() {
  local d="$1" l="$2"; shift 2
  local -n files="$l"
  rm -rf "$B/$d"; mkdir -p "$B/$d" || return 1
  local n=0 f
  for f in "${files[@]}"; do
    nice -n 10 gcc "$@" "${INC[@]}" -O2 -w -c "$f" -o "$B/$d/$(basename "$f" .c).o" 2>> "$B/$d.err" &
    n=$((n+1)); [ $((n % 6)) -eq 0 ] && wait
  done
  wait
  [ "$(ls "$B/$d"/*.o 2>/dev/null | wc -l)" -eq "${#files[@]}" ]
}
mkdir -p "$B" && rm -f "$B"/*.err || { echo "SV-VARIANT-CHECK: ERROR cannot make $B"; exit 2; }
build std LIB "${BASE[@]}" -DNUM_OUTPUT_CHANNELS=2 -D_REVERB_ENABLED -DMIDIBN_SV_MONO_PATH \
  || { head -5 "$B/std.err"; echo "SV-VARIANT-CHECK: ERROR the standard build did not compile"; exit 2; }
build m1 M1 "${BASE[@]}" -DNUM_OUTPUT_CHANNELS=1 -DMIDIBN_SV_MONO_COPY -include "$SON/lib_src/eas_monopath.h" \
  || { head -5 "$B/m1.err"; echo "SV-VARIANT-CHECK: ERROR the mono copy did not compile"; exit 2; }
# the built-in bank's data (wt_22khz.c) is shared by every copy, never renamed; the tables keep their own names
SHARED="easSoundLib|eas_(articulations|banks|programs|regions|sampleLengths|sampleOffsets|samples)|midibn_sv_lib_.*"
if [ $NAMES = 1 ]; then
  # plus the names only other builds define, which this gcc build cannot see: midibn_sonivox_lean_build (Windows 98 only)
  { nm -g --defined-only "$B"/std/*.o | awk 'NF==3{print $3}'; echo midibn_sonivox_lean_build; } | sort -u | grep -v -x -E "$SHARED" > "$B/rename.syms"
  [ -s "$B/rename.syms" ] || { echo "SV-VARIANT-CHECK: ERROR no names read"; exit 2; }
  { sed -n "1,/^#define MIDIBN_SV_NAME/p" "$SYN/sv_variant_names.h"; while read -r s; do echo "#define $s MIDIBN_SV_NAME($s)"; done < "$B/rename.syms"; echo "#endif"; echo "#endif"; } > "$B/names.h" && mv "$B/names.h" "$SYN/sv_variant_names.h"
  echo "sv_variant_names.h rewritten: $(wc -l < "$B/rename.syms") names"
  exit 0
fi
bad=""
n=$(nm -g --defined-only "$B"/m1/*.o | awk 'NF==3{print $3}' | grep -c -v -E "^sv_m1_" || true)
echo "mono copy: $n global names without sv_m1_"
[ "$n" = 0 ] || { bad="mono copy names"; nm -g --defined-only "$B"/m1/*.o | awk 'NF==3{print $3}' | grep -v -E "^sv_m1_" | head -5; }
build px PX "${BASE[@]}" -DNUM_OUTPUT_CHANNELS=2 -D_REVERB_ENABLED -include "$SYN/sv_variant_names.h" -DMIDIBN_SV_PREFIX=sv_px \
  -DMIDIBN_SV_TABLE=midibn_sv_lib_px -DMIDIBN_SV_TABLE_R16K=midibn_sv_lib_px_r16k \
  || { head -5 "$B/px.err"; echo "SV-VARIANT-CHECK: ERROR the prefixed copy did not compile"; exit 2; }
n=$(nm -g --defined-only "$B"/px/*.o | awk 'NF==3{print $3}' | grep -c -v -E "^(sv_px_|midibn_sv_lib_px\$|midibn_sv_lib_px_r16k\$)" || true)
echo "prefixed copy: $n global names without sv_px_ (sv_variant_names.h is incomplete if not 0; --names regenerates it)"
[ "$n" = 0 ] || { bad="$bad prefixed-copy-names"; nm -g --defined-only "$B"/px/*.o | awk 'NF==3{print $3}' | grep -v -E "^(sv_px_|midibn_sv_lib_px)" | head -5; }
gcc -O2 -I"$SON/host_src" -I"$SYN" "$SYN/tests/sv_variant_test.c" "$B"/std/*.o "$B"/m1/*.o -lm -o "$B/sv-variant-test" 2> "$B/link.err" \
  || { head -5 "$B/link.err"; echo "SV-VARIANT-CHECK: ERROR link"; exit 2; }
"$B/sv-variant-test" || bad="$bad sv-variant-test"
[ -z "$bad" ] && { echo "SV-VARIANT-CHECK: PASS"; exit 0; }
echo "SV-VARIANT-CHECK: FAIL $bad"; exit 1
