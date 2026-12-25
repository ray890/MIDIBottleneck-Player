#!/bin/bash
# SVXRATE.md recommendation 1: timing "on the ... phone no worse"): times two arm64 builds of midibn-sv-bench
# (made with v2/tools/sv-bench-android.sh) on the G6 (InForce "Method: Android devices": long tests on the G6), in alternating turns,
# with SVXRATE.md's yardstick: v2/harness/fixtures/models-dense.mid, 10 seconds, fastest of 25 plays per round. Run from the repository
# root in Git Bash. Nothing is installed: the two programs and the song go to /data/local/tmp/svbench on the phone (removed at the end).
# The tool plays nothing aloud (it renders into memory), and the phone's volume is never touched.
#   bash v2/tools/sv-bench-phone.sh <new sv-bench> <old sv-bench> [rounds, default 4] [plays per round, default 25]
# First the fingerprints of the four copies (std, mono, r16k, mono_r16k) on the phone, new against old (SAME or DIFFER), then the rounds.
# Last line: "SV-BENCH-PHONE: DONE" (fingerprints SAME, timings printed), "SV-BENCH-PHONE: FINGERPRINTS DIFFER" (exit 1) or
# "SV-BENCH-PHONE: ERROR <why>" (exit 2; a run that could not start or finish).
set -u
export MSYS_NO_PATHCONV=1   # keep /data/local/tmp as it is for adb
NEW="${1:-}"; OLD="${2:-}"; ROUNDS="${3:-4}"; REPS="${4:-25}"
ADB="${ADB:-D:/Android/Sdk/platform-tools/adb.exe}"   # the path of v2/tools' Android scripts
SER="${SER:-VS9884522ea44}"
SONG="$(cd "$(dirname "$0")/.." && pwd -W)/harness/fixtures/models-dense.mid"   # pwd -W: D:/... form; adb (with MSYS_NO_PATHCONV=1) cannot read /d/... (the lead, 4:47 PM 12-20: push failed)
D=/data/local/tmp/svbench
[ -n "$NEW" ] && [ -n "$OLD" ] || { echo "SV-BENCH-PHONE: ERROR usage: sv-bench-phone.sh <new> <old> [rounds] [plays]"; exit 2; }
for f in "$NEW" "$OLD" "$SONG"; do [ -f "$f" ] || { echo "SV-BENCH-PHONE: ERROR missing $f"; exit 2; }; done
[ -x "$ADB" ] || [ -f "$ADB" ] || { echo "SV-BENCH-PHONE: ERROR no adb at $ADB"; exit 2; }
state=$(timeout 20 "$ADB" -s "$SER" get-state 2>&1)
[ "$state" = device ] || { echo "SV-BENCH-PHONE: ERROR phone $SER not ready ($state)"; exit 2; }
sh_() { timeout 900 "$ADB" -s "$SER" shell "$@"; }
sh_ "rm -rf $D; mkdir -p $D" || { echo "SV-BENCH-PHONE: ERROR cannot make $D"; exit 2; }
timeout 120 "$ADB" -s "$SER" push "$NEW" "$D/new" > /dev/null && timeout 120 "$ADB" -s "$SER" push "$OLD" "$D/old" > /dev/null \
  && timeout 120 "$ADB" -s "$SER" push "$SONG" "$D/song.mid" > /dev/null && sh_ "chmod 755 $D/new $D/old" \
  || { echo "SV-BENCH-PHONE: ERROR push failed"; exit 2; }
echo "phone: $(sh_ getprop ro.product.model | tr -d '\r'), Android $(sh_ getprop ro.build.version.release | tr -d '\r')"
differ=0
for v in std mono r16k mono_r16k; do
  a=$(sh_ "$D/new $D/song.mid --variant $v --reps 1 --length-ms 10000" 2>&1 | tr -d '\r')
  b=$(sh_ "$D/old $D/song.mid --variant $v --reps 1 --length-ms 10000" 2>&1 | tr -d '\r')
  ca=$(printf '%s\n' "$a" | grep "^engine: $v," > /dev/null && printf '%s\n' "$a" | grep -o "audio checksum [0-9a-f]\{16\}" | tail -1 | awk '{print $3}')
  cb=$(printf '%s\n' "$b" | grep "^engine: $v," > /dev/null && printf '%s\n' "$b" | grep -o "audio checksum [0-9a-f]\{16\}" | tail -1 | awk '{print $3}')
  if [ -z "$ca" ] || [ -z "$cb" ]; then echo "fingerprint $v: ERROR (new '${ca:-none}', old '${cb:-none}')"; printf '%s\n' "$a" "$b" | tail -4; sh_ "rm -rf $D"; echo "SV-BENCH-PHONE: ERROR a fingerprint run failed"; exit 2; fi
  if [ "$ca" = "$cb" ]; then echo "fingerprint $v: SAME $ca"; else echo "fingerprint $v: DIFFER new $ca old $cb"; differ=1; fi
done
best() { # program -> the fastest play of this round, in seconds
  sh_ "$D/$1 $D/song.mid --reps $REPS --length-ms 10000" 2>&1 | tr -d '\r' | sed -n 's/^best hand-over + mixing: \([0-9.]*\) s$/\1/p'
}
NEWS=(); OLDS=()
for r in $(seq 1 "$ROUNDS"); do
  if [ $((r % 2)) = 1 ]; then n=$(best new); o=$(best old); else o=$(best old); n=$(best new); fi
  [ -n "$n" ] && [ -n "$o" ] || { sh_ "rm -rf $D"; echo "SV-BENCH-PHONE: ERROR round $r gave no time (new '${n:-none}', old '${o:-none}')"; exit 2; }
  echo "round $r: new $n s, old $o s"; NEWS+=("$n"); OLDS+=("$o")
done
echo "fastest overall: new $(printf '%s\n' "${NEWS[@]}" | sort -g | head -1) s, old $(printf '%s\n' "${OLDS[@]}" | sort -g | head -1) s (lower is better)"
sh_ "rm -rf $D"
[ $differ = 0 ] || { echo "SV-BENCH-PHONE: FINGERPRINTS DIFFER"; exit 1; }
echo "SV-BENCH-PHONE: DONE"
