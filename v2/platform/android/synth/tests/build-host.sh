#!/bin/bash
# Builds the synth tests for a Linux host with g++ (WSL Ubuntu), from the vendored Sonivox sources (see README-dev.md).
#   build-host.sh <v2 folder> <build folder> [extra compiler flags, for example -DMIDIBN_FULL_VOICE_SCAN or -fsanitize=thread]
# Output: <build>/synth-tests (unit tests) and <build>/timing-test (the note timing measurement). Objects are cached per source
# file and rebuilt when the source is newer than the object or any header of the synth, the route, the core or the platform folders changed (cached objects of the library C
# files are kept; delete the build folder to rebuild everything).
set -e
V2="$1"; B="$2"; shift 2
EXTRA="$*"
mkdir -p "$B/obj"
SON="$V2/android/third_party/sonivox"
CDEF="-DUNIFIED_DEBUG_MESSAGES -DEAS_WT_SYNTH -DNUM_OUTPUT_CHANNELS=2 -DMIDIBN_SV_MULTI_RATE -DMAX_SYNTH_VOICES=65535 -D_16_BIT_SAMPLES -D_FILTER_ENABLED -DDLS_SYNTHESIZER -D_REVERB_ENABLED -DMIDIBN_SV_MONO_PATH"
# the include folders in single quotes, because these strings become job lines run by bash -c and the repository path has
# a space ("MIDI Player"); the header and object lists are arrays for the same reason
CINC="-I'$SON/host_src' -I'$SON/lib_src' -I'$SON/stubs'"
CXXINC="-I'$V2/core/include' -I'$V2/platform/linux' -I'$V2/platform/android' -I'$V2/platform/android/route' -I'$V2/platform/android/synth' -I'$V2/tools' -I'$SON/host_src'"
# every header folder the objects include from (synth, Sonivox, route, core, platform), so a changed struct layout rebuilds the objects that use it
mapfile -t HEADERS < <(ls "$V2"/platform/android/synth/*.h "$V2"/platform/android/route/*.h "$V2"/platform/android/*.h "$V2"/platform/linux/*.h "$SON"/lib_src/*.h "$SON"/host_src/*.h 2>/dev/null; find "$V2/core/include" -name "*.h" 2>/dev/null)
JOBS="$B/jobs.txt"
: > "$JOBS"
LIBOBJS=(); PLATOBJS=()
need() { # source object
  local src="$1" obj="$2"
  [ ! -f "$obj" ] && return 0
  [ "$src" -nt "$obj" ] && return 0
  for h in "${HEADERS[@]}"; do [ "$h" -nt "$obj" ] && return 0; done
  return 1
}
for f in "$SON"/lib_src/*.c "$SON"/host_src/*.c "$V2/platform/android/synth/sonivox_midi_stream.c" "$V2/platform/android/synth/sv_lib_table.c"; do
  o="$B/obj/lib_$(basename "$f").o"
  need "$f" "$o" && echo "gcc $CDEF $CINC -O2 -w $EXTRA -c '$f' -o '$o'" >> "$JOBS"
  LIBOBJS+=("$o")
done
# SVXRATE.md recommendation 3): mono is a second mixing path inside the standard build (eas_monopath.h): the four
# channel-dependent files compiled again with the mono build's defines and their names prefixed sv_m1_ (replaces the separate mono build)
MBASE="-DUNIFIED_DEBUG_MESSAGES -DEAS_WT_SYNTH -DMAX_SYNTH_VOICES=65535 -D_16_BIT_SAMPLES -D_FILTER_ENABLED -DDLS_SYNTHESIZER -DNUM_OUTPUT_CHANNELS=1 -DMIDIBN_SV_MULTI_RATE -DMIDIBN_SV_MONO_COPY"
for f in "$SON"/lib_src/eas_wtsynth.c "$SON"/lib_src/eas_wtengine.c "$SON"/lib_src/eas_dlssynth.c "$SON"/lib_src/eas_mixer.c; do
  o="$B/obj/lib_m1_$(basename "$f").o"
  need "$f" "$o" && echo "gcc $MBASE -include '$SON/lib_src/eas_monopath.h' $CINC -O2 -w $EXTRA -c '$f' -o '$o'" >> "$JOBS"
  LIBOBJS+=("$o")
done
# fm_route_target.cpp is left out: it needs the FM engine library (v2/third_party/fm-engine, built by CMake), and these
# tests do not use the FM route (its tests are midibn-fm-route-tests in v2/android/native/CMakeLists.txt).
for f in "$V2/core/src/output/midi_output.cpp" "$V2/core/src/output/sysex_assembler.cpp" "$V2/core/src/output/synth_event_buffer.cpp" "$V2/platform/android/route/route_output.cpp" \
         "$V2"/platform/android/synth/*.cpp; do
  case "$(basename "$f")" in *opensles*|*aaudio*|*fm_route_target*) continue ;; esac
  o="$B/obj/plat_$(basename "$f").o"
  need "$f" "$o" && echo "g++ -std=c++17 -O2 $CXXINC $CDEF $EXTRA -c '$f' -o '$o'" >> "$JOBS"
  PLATOBJS+=("$o")
done
for t in synth_tests synth_timing_test p15_measure; do
  f="$V2/platform/android/synth/tests/$t.cpp"
  o="$B/obj/test_$t.o"
  [ -f "$f" ] || continue
  need "$f" "$o" && echo "g++ -std=c++17 -O2 $CXXINC $CDEF $EXTRA -c '$f' -o '$o'" >> "$JOBS"
done
if [ -s "$JOBS" ]; then xargs -d '\n' -P 6 -I{} bash -c {} < "$JOBS"; fi
g++ -pthread $EXTRA "${LIBOBJS[@]}" "${PLATOBJS[@]}" "$B/obj/test_synth_tests.o" -o "$B/synth-tests"
[ -f "$B/obj/test_synth_timing_test.o" ] && g++ -pthread $EXTRA "${LIBOBJS[@]}" "${PLATOBJS[@]}" "$B/obj/test_synth_timing_test.o" -o "$B/timing-test"
[ -f "$B/obj/test_p15_measure.o" ] && g++ -pthread $EXTRA "${LIBOBJS[@]}" "${PLATOBJS[@]}" "$B/obj/test_p15_measure.o" -o "$B/p15-measure"
echo "built in $B"
