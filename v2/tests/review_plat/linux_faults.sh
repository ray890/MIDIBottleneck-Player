#!/bin/bash
# builds and runs linux_faults_test.cpp in Linux.
#   linux_faults.sh <platform/linux folder under test> <folder with a built libmidibn_core.a>      exit 0 pass, 1 fail, 2 could not run
here=$(cd "$(dirname "$0")" && pwd)
[ -f "$1/alsa_midi_output.cpp" ] || { echo "COULD NOT RUN: no alsa_midi_output.cpp in '$1'"; exit 2; }
[ -f "$2/libmidibn_core.a" ] || { echo "COULD NOT RUN: no libmidibn_core.a in '$2'"; exit 2; }
out=$(mktemp -d) || exit 2
timeout 300 g++ -std=c++17 -O1 -g -I"$1" -I"$here/../../core/include" "$here/linux_faults_test.cpp" "$1/alsa_midi_output.cpp" "$1/alsa_midi_input.cpp" \
  "$1/alsa_seq.cpp" "$1/linux_platform.cpp" "$2/libmidibn_core.a" -lasound -lpthread -ldl -o "$out/t" > "$out/log" 2>&1 || { grep -m8 error "$out/log"; rm -rf "$out"; echo "COULD NOT RUN: build failed"; exit 2; }
timeout 60 "$out/t"; rc=$?
rm -rf "$out"
[ $rc -le 1 ] || { echo "COULD NOT RUN: ended with $rc"; exit 2; }
exit $rc
