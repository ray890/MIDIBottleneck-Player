#!/bin/bash
# FM engine (v2/third_party/fm-engine) for the Windows 98 player: one library, libfm9x.a, with the project's own i586 toolchain.
# Usage: bash v2/tools/win9x/build-fm-i586.sh <outdir>
# the rate can be changed while it plays: the engine is built in its "any rate" mode
# (FMX_RUNTIME_RATE, port/fmx_rate.c): fmsynth_init takes the rate; FM_RATE_HZ no longer applies.
# gcc has real weak symbols, so the engine's ML_WEAK hooks work as they are (fm.cmake's MSVC emulation and fm_msvc_compat.h are not used).
D="$(cd "$(dirname "$0")" && pwd)"
V2="$(cd "$D/../.." && pwd)"
OUT="${1:-/root/build/P19-FMOUT98/fm}"
P="${W98_PREFIX:-/root/build/P15-W98TC/prefix}"
LTO="${W98_FM_LTO:-1}"   # whole-program optimisation (gcc -flto); W98_FM_LTO=0 for the old plain build
CC="$P/bin/i586-w64-mingw32-gcc"; AR="$P/bin/i586-w64-mingw32-ar"; [ "$LTO" = 1 ] && AR="$P/bin/i586-w64-mingw32-gcc-ar"; OBJDUMP="$P/bin/i586-w64-mingw32-objdump"
FM="$V2/third_party/fm-engine"
# Extra banks that are not published come from build-fm-private-i586.sh beside this script; without it, or with W98_FM_PUBLIC_ONLY=1
# (the public 9x player), the published banks are built.
HYB="$FM/engine-gen/hyb_banks_public.c"; APG="$FM/engine-gen/hyb_banks_apogee.c"; PRIVDEF=""; PRIVSRC=(); UNSET=0; PINC=()   # FLAGS, PINC and INC are arrays, so a space in the folder name stays inside one argument
if [ "${W98_FM_PUBLIC_ONLY:-0}" != 1 ] && [ -f "$D/build-fm-private-i586.sh" ]; then source "$D/build-fm-private-i586.sh"; fi
echo "bank file: $HYB"
PFILE="$V2/synths/fm-common/fm_preset_factory_file.c"   # the same round presets/preset_factory.c: the DX7 voices of a file
GMHYB="$V2/synths/win-integrated/fm_gm_hyb_private.c"   # our wrapper round the engine's gm/gm_hyb.c, compiled unchanged inside it
mkdir -p "$OUT/obj"; rm -f "$OUT"/obj/*.o "$OUT"/obj/*.log "$OUT/libfm9x.a"
# Measured (16,000 messages a second, block time -4.6 % on 386, -2.9 % on 486, -3.0 % on Pentium): the 9x player leaves the engine queue barriers out (one engine call at a time); other builds keep them.
FLAGS=($([ "$LTO" = 1 ] && echo "-flto -ffat-lto-objects") -O2 -march=${W98_FM_MARCH:-i586} -mtune=pentium -fno-tree-vectorize -w -include "$FM/port/fmx_port.h" -DFMX_RUNTIME_RATE=1 -DFMSYNTH_UNSETTLED_BANKS=$UNSET -DFMSYNTH_PC_PROFILE=1 -DMIDIBN_WIN98_BUILD=1 -DFMSYNTH_QUEUE_ONE_THREAD=1 -DVOICE_MAX=254u -DFMX_VOICE_CAP_MAX=254$PRIVDEF)   # the 254-voice pool, as on the desktop
INC=("${PINC[@]}" -I"$FM/port" -I"$FM/engine/src" -I"$FM/engine/src/core" -I"$FM/engine/src/gm/bank" -I"$FM/engine/src/gm/hyb")
{ tr -d '\r' < "$FM/sources.txt" | grep -v -E '^\s*(#|unsettled:|$)' | sed "s|^|$FM/engine/|" | sed "s|^$FM/engine/src/gm/gm_hyb.c\$|$GMHYB|; s|^$FM/engine/src/presets/preset_factory.c\$|$PFILE|"
  echo "$HYB"; echo "$APG"; [ ${#PRIVSRC[@]} -gt 0 ] && printf "%s\n" "${PRIVSRC[@]}"; echo "$FM/port/fmx_rate.c"; echo "$FM/port/port_stubs.c"; echo "$FM/port/fmsynth.c"; } > "$OUT/sources.txt"
n=0
while IFS= read -r f; do   # one source path per line (the list holds full paths, which may hold a space)
  o="$OUT/obj/$(echo "${f#$FM/}" | tr / _).o"
  ( "$CC" "${FLAGS[@]}" "${INC[@]}" -c "$f" -o "$o" 2> "$o.log" || echo "FAIL $f" ) &
  n=$((n+1)); [ $((n % ${MIDIBN_JOBS:-4})) -eq 0 ] && wait
done < "$OUT/sources.txt"
wait
if grep -l "error" "$OUT"/obj/*.log 2>/dev/null; then echo "COMPILE ERRORS"; grep -h "error" "$OUT"/obj/*.log | head -20; exit 1; fi
"$AR" rcs "$OUT/libfm9x.a" "$OUT"/obj/*.o || { echo "AR FAILED"; exit 1; }
echo "fm objects: $(ls "$OUT"/obj/*.o | wc -l); $(ls -l "$OUT/libfm9x.a" | awk '{print $5}') bytes"
if [ "$LTO" = 1 ]; then echo "C2 library scan: skipped (LTO objects hold compiler bytecode; scan the linked exe instead)"; exit 0; fi
bad=$("$OBJDUMP" -d "$OUT/libfm9x.a" | grep -E -c "\s(cmov[a-z]*|fcmov[a-z]*|cpuid|ud2a?)\s|%xmm|%mm[0-7]|%ymm")
echo "C2 library scan: $bad instructions newer than the Pentium"
[ "$bad" = "0" ]
