#!/bin/bash
# builds and runs sv_limiter_wrap_test.c twice on a Linux host (WSL): with EAS_I32 as 32 bits (as on Windows, where
# long is 32-bit; a copy of eas_types.h in the build folder) and with the host's own types (64-bit long, as on Android arm64).
#   sv_limiter_wrap_test.sh <v2 folder> <build folder>
set -e
V="$1"; B="$2"
SON="$V/android/third_party/sonivox"
DEF="-DUNIFIED_DEBUG_MESSAGES -DEAS_WT_SYNTH -DNUM_OUTPUT_CHANNELS=2 -D_SAMPLE_RATE_22050 -DMAX_SYNTH_VOICES=65535 -D_16_BIT_SAMPLES -D_FILTER_ENABLED -DDLS_SYNTHESIZER"
mkdir -p "$B/types32"
sed 's/^typedef unsigned long /typedef unsigned int /; s/^typedef long /typedef int /' "$SON/host_src/eas_types.h" > "$B/types32/eas_types.h"
rc=0
for t in types32 host; do
  INC="-I$SON/host_src"; [ "$t" = types32 ] && INC="-I$B/types32 -I$SON/host_src"
  gcc -O2 -w $DEF $INC -I"$SON/lib_src" "$V/platform/android/synth/tests/sv_limiter_wrap_test.c" "$SON/lib_src/eas_mixer.c" -lm -o "$B/sv-limiter-wrap-$t"
  "$B/sv-limiter-wrap-$t" || rc=1
done
exit $rc
