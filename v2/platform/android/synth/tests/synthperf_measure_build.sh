#!/bin/bash
# builds the measurement program synthperf-measure (synthperf_measure.cpp) from the objects build-host.sh made.
#   synthperf_measure_build.sh <v2 folder> <build folder>      (run build-host.sh <v2 folder> <build folder> first)
set -e
V2="$1"; B="$2"
SON="$V2/android/third_party/sonivox"
CDEF="-DUNIFIED_DEBUG_MESSAGES -DEAS_WT_SYNTH -DNUM_OUTPUT_CHANNELS=2 -D_SAMPLE_RATE_22050 -DMAX_SYNTH_VOICES=65535 -D_16_BIT_SAMPLES -D_FILTER_ENABLED -DDLS_SYNTHESIZER -D_REVERB_ENABLED"
CXXINC="-I$SON/lib_src -I$V2/core/include -I$V2/platform/linux -I$V2/platform/android -I$V2/platform/android/route -I$V2/platform/android/synth -I$V2/tools -I$SON/host_src"
g++ -std=c++17 -O2 $CXXINC $CDEF -c "$V2/platform/android/synth/tests/synthperf_measure.cpp" -o "$B/obj/test_synthperf_measure.o"
g++ -pthread "$B"/obj/lib_*.o "$B"/obj/plat_*.o "$B/obj/test_synthperf_measure.o" -o "$B/synthperf-measure"
echo "built $B/synthperf-measure"
