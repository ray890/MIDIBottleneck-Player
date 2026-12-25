#!/bin/bash
# Sonivox for the Windows 98 player (design note sonivox98-design.md, step S1): the vendored Sonivox C files plus the phone player's
# sonivox_midi_stream.c, built with the project's own i586 toolchain into one library, libsonivox9x.a.
# Usage: bash v2/tools/win9x/build-sonivox-i586.sh <outdir>
# Same defines as v2/synths/win-integrated/sonivox.cmake (stereo, 22,050 Hz, 16-bit, filter, DLS, reverb), two 98-only choices:
# MAX_SYNTH_VOICES=1024 (the Windows builds use 65535; a 98 PC cannot play more than about 120 voices, and the smaller tables save
# memory and start-up time), and gcc's own __builtin_*_overflow / __attribute__ instead of the MSVC shim (shim/c_compat.h).
# 32-bit x86 is ILP32 like a 32-bit phone, so the vendored files compile unchanged (as for the XP x86 build; the x64 patch is not used).
# Check (C2 for the library): objdump finds no instruction a Pentium cannot run (cmov/fcmov, cpuid, MMX/SSE registers).
D="$(cd "$(dirname "$0")" && pwd)"
V2="$(cd "$D/../.." && pwd)"
OUT="${1:-/root/build/P19-W98SV/sonivox}"
P="${W98_PREFIX:-/root/build/P15-W98TC/prefix}"
CC="$P/bin/i586-w64-mingw32-gcc"; AR="$P/bin/i586-w64-mingw32-ar"; OBJDUMP="$P/bin/i586-w64-mingw32-objdump"
SV="$V2/android/third_party/sonivox"
mkdir -p "$OUT/obj"; rm -f "$OUT"/obj/*.o "$OUT"/obj/*.log "$OUT/libsonivox9x.a"
FLAGS="-O2 -march=i586 -mtune=pentium -fno-tree-vectorize -w -DUNIFIED_DEBUG_MESSAGES -DEAS_WT_SYNTH -DNUM_OUTPUT_CHANNELS=2 -DMIDIBN_SV_MULTI_RATE \
 -DMAX_SYNTH_VOICES=${W98_SONIVOX_MAX_VOICES:-1024} -D_16_BIT_SAMPLES -D_FILTER_ENABLED -DDLS_SYNTHESIZER -D_REVERB_ENABLED -DMIDIBN_SV_MONO_PATH -DMIDIBN_WIN98_BUILD=1 ${W98_SONIVOX_EXTRA_FLAGS:-}"
# the MSVC shim folder only as a last resort (-idirafter): MinGW's own pthread.h/unistd.h win; sys/mman.h comes from the shim
INC=(-I"$SV/host_src" -I"$SV/lib_src" -I"$SV/stubs" -idirafter "$V2/synths/win-integrated/shim")   # an array, so a space in the folder name stays inside one argument
n=0
for f in "$SV"/lib_src/*.c "$SV"/host_src/*.c "$V2/platform/android/synth/sonivox_midi_stream.c" "$V2/platform/android/synth/sv_lib_table.c"; do
  o="$OUT/obj/$(basename "$f" .c).o"
  ( "$CC" $FLAGS "${INC[@]}" -c "$f" -o "$o" 2> "$o.log" || echo "FAIL $f" ) &
  n=$((n+1)); [ $((n % ${MIDIBN_JOBS:-4})) -eq 0 ] && wait
done
wait
# SVXRATE.md recommendation 3): mono is a second mixing path inside this library (eas_monopath.h): the four
# channel-dependent files compiled again with the mono build's defines (one channel, no reverb) and their names prefixed sv_m1_. This
# replaces the separate mono build; this library's sv_lib_table.c fills all four tables.
MFLAGS="$(echo "$FLAGS" | sed 's/-DNUM_OUTPUT_CHANNELS=2/-DNUM_OUTPUT_CHANNELS=1/; s/-D_REVERB_ENABLED//; s/-DMIDIBN_SV_MONO_PATH/-DMIDIBN_SV_MONO_COPY/')"
for f in "$SV"/lib_src/eas_wtsynth.c "$SV"/lib_src/eas_wtengine.c "$SV"/lib_src/eas_dlssynth.c "$SV"/lib_src/eas_mixer.c; do
  o="$OUT/obj/m1_$(basename "$f" .c).o"
  ( "$CC" $MFLAGS -include "$SV/lib_src/eas_monopath.h" "${INC[@]}" -c "$f" -o "$o" 2> "$o.log" || echo "FAIL $f" ) &
done
wait
if grep -l "error" "$OUT"/obj/*.log 2>/dev/null; then echo "COMPILE ERRORS"; grep -h "error" "$OUT"/obj/*.log | head -20; exit 1; fi
"$AR" rcs "$OUT/libsonivox9x.a" "$OUT"/obj/*.o || { echo "AR FAILED"; exit 1; }
echo "sonivox objects: $(ls "$OUT"/obj/*.o | wc -l); $(ls -l "$OUT/libsonivox9x.a" | awk '{print $5}') bytes"
# C2 on the library: instructions newer than the Pentium (P5)
bad=$("$OBJDUMP" -d "$OUT/libsonivox9x.a" | grep -E -c "\s(cmov[a-z]*|fcmov[a-z]*|cpuid|ud2a?)\s|%xmm|%mm[0-7]|%ymm")
echo "C2 library scan: $bad instructions newer than the Pentium"
[ "$bad" = "0" ]
