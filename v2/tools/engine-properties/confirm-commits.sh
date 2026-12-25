#!/bin/bash
# confirm the commits where the v2 engine changed the two behaviours that S01/X01 and O01 now accept.
# Builds midibn-engine-realtime (x64) in a detached scratch worktree at each commit and runs the CURRENT scenario
# file on the index-chase-rich fixture, then reports per commit:
#   dispose-pair: RESET lines between FINAL and END in rt-chase-mid (v1 behaviour 1, DD-601 behaviour 0)
#   forced-pan:   sends of the forced pan B20A0A in rt-controls-drop (v1 behaviour 1, DD-434 behaviour 2)
# Usage: confirm-commits.sh <current worktree> <scratch worktree> <out dir> <commit>...
# A build or run that fails prints ERROR for that commit (never a value).
set -u
cur="$1"; old="$2"; out="$3"; shift 3
if [ ! -f "$cur/v2/harness/engine-realtime-scenarios.txt" ] || [ ! -f "$cur/v2/harness/fixtures/index-chase-rich.mid" ]; then
    echo "ERROR: scenario file or fixture missing under $cur"; exit 2
fi
if [ "$#" -eq 0 ]; then echo "ERROR: no commit given"; exit 2; fi
mkdir -p "$out"
cp "$cur/v2/harness/engine-realtime-scenarios.txt" "$out/scenarios.txt"
cp "$cur/v2/harness/fixtures/index-chase-rich.mid" "$out/index-chase-rich.mid"
cp "$cur/v2/harness/fixtures/f0-all-message-types.mid" "$out/f0-all-message-types.mid"   # the warm-up song is looked up next to the fixture
if [ ! -d "$old" ]; then git -C "$cur" worktree add --detach "$old" "$1" >/dev/null 2>&1 || { echo "ERROR: worktree add failed"; exit 2; }; fi
vs=$("/c/Program Files (x86)/Microsoft Visual Studio/Installer/vswhere.exe" -products '*' -property installationPath | tr -d '\r')
cmake="$vs/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe"
build="$old/v2/out/builds/build-rt-x64"
for c in "$@"; do
    if ! git -C "$old" checkout -q --detach "$c" 2>/dev/null; then echo "$c ERROR checkout"; continue; fi
    if [ ! -f "$build/CMakeCache.txt" ]; then
        "$cmake" -S "$old/v2" -B "$build" -G 'Visual Studio 17 2022' -A x64 -T v143 >"$out/configure-$c.log" 2>&1 || { echo "$c ERROR configure"; continue; }
    fi
    if ! "$cmake" --build "$build" --config Release --target midibn-engine-realtime >"$out/build-$c.log" 2>&1; then echo "$c ERROR build (see $out/build-$c.log)"; continue; fi
    exe="$build/Release/midibn-engine-realtime.exe"
    a="$out/$c-chase-mid.log"; b="$out/$c-controls-drop.log"
    rm -f "$a" "$b"
    "$exe" run "$out/scenarios.txt" rt-chase-mid "$out/index-chase-rich.mid" "$a" warm >/dev/null 2>&1
    "$exe" run "$out/scenarios.txt" rt-controls-drop "$out/index-chase-rich.mid" "$b" warm >/dev/null 2>&1
    if ! grep -q " END" "$a" 2>/dev/null || ! grep -q " END" "$b" 2>/dev/null; then echo "$c ERROR run (no END line)"; continue; fi
    pair=$(awk '/ FINAL /{f=1; next} / END/{f=0} f && / RESET/{n++} END{print n+0}' "$a")
    pan=$(grep -c "SEND ControlChange src=0 B20A0A" "$b")
    echo "$c $(git -C "$old" log -1 --format=%ad --date=short) dispose-pair=$pair forced-pan=$pan"
done
