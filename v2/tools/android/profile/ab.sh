#!/bin/bash
# ab.sh <serial> <song on the phone> <folder with base/ and new/ packages> <output folder> <round> "<outputs, | between>" [seconds of play, default 18]
# One round of an old/new comparison: installs base, profiles, installs new, profiles (even rounds: new first). See README.md.
# An install can stop at Google Play Protect's "Send app for a security check?": it is answered with "Don't send" (nothing is uploaded, no setting
# changes); any other dialog is left alone and the install fails at its limit. After the installs the player is opened once: twice, the first output
# measured right after an install did not run (12-22; cause not known). An output that did not run is measured once more; the first try is kept as try1-<run>.
# Exit 0 both measured, 1 one of them not, 2 ERROR (usage, no phone, an install failed).
export MSYS_NO_PATHCONV=1
S=$1; SONG=$2; P=$3; O=$4; R=$5; OUTS=$6; PLAY=${7:-18}
[ -n "$OUTS" ] || { echo "ERROR usage: ab.sh <serial> <song> <packages> <output folder> <round> <outputs>"; exit 2; }
ADB=${MBPROF_ADB:-D:/Android/Sdk/platform-tools/adb.exe}
HERE=$(cd "$(dirname "$0")" && pwd -W)
order="base new"; [ $((R % 2)) = 0 ] && order="new base"
for v in $order; do
  set -- "$P/$v"/*.apk; [ -f "$1" ] || { echo "ERROR no packages in $P/$v"; exit 2; }
done
timeout 20 "$ADB" -s "$S" get-state 2> /dev/null | grep -q device || { echo "ERROR the phone $S is not connected"; exit 2; }
mkdir -p "$O" || { echo "ERROR cannot make $O"; exit 2; }
answer() {   # taps "Don't send" only when the dialog has exactly the expected question, our app's name and that button
  timeout 10 "$ADB" -s "$S" shell dumpsys window windows | grep mCurrentFocus | grep -q PlayProtectDialogsActivity || return 1
  timeout 20 "$ADB" -s "$S" shell uiautomator dump /data/local/tmp/pp.xml > /dev/null 2>&1
  timeout 10 "$ADB" -s "$S" exec-out cat /data/local/tmp/pp.xml > "$O/pp.xml"; timeout 10 "$ADB" -s "$S" shell rm -f /data/local/tmp/pp.xml
  local at; at=$(node -e '
    const x = require("fs").readFileSync(process.argv[1], "utf8").replace(/&apos;|&#39;|\u2019/g, "\u0027");
    if (!x.includes("text=\"Send app for a security check?\"") || !x.includes("text=\"MIDIBottleneck")) process.exit(1);
    const n = (x.match(/<node[^>]*>/g) || []).filter(s => s.includes("text=\"Don\u0027t send\""));
    const b = n.length === 1 && /bounds="\[(\d+),(\d+)\]\[(\d+),(\d+)\]"/.exec(n[0]); if (!b) process.exit(1);
    console.log(((+b[1] + +b[3]) >> 1) + " " + ((+b[2] + +b[4]) >> 1));' "$O/pp.xml") || { echo "another Play Protect dialog, left alone"; return 1; }
  timeout 10 "$ADB" -s "$S" shell input tap $at; echo "answered Don't send at $at"
}
inst() {
  local o=$O/inst.txt pid rc
  timeout --kill-after=5 120 "$ADB" -s "$S" install -r "$1" > "$o" 2>&1 & pid=$!
  while kill -0 $pid 2> /dev/null; do sleep 4; kill -0 $pid 2> /dev/null && answer; done   # scriptcheck-ok: LOOP-NO-LIMIT ends with the install, whose own limit is 120 s
  wait $pid; rc=$?; [ $rc = 0 ] && grep -q '^Success' "$o"
}
bad=0
for v in $order; do
  for a in "$P/$v"/*.apk; do inst "$a" || { echo "ERROR install of $a failed"; exit 2; }; done
  for i in 1 2 3 4 5; do sleep 4; answer; done   # a question can come late
  timeout 20 "$ADB" -s "$S" shell am start -n org.midibottleneck.player.android6/org.midibottleneck.player.MainActivity > /dev/null; sleep 15; answer
  d="$O/$v$R"
  for try in 1 2; do
    mkdir -p "$d"
    timeout --kill-after=10 500 node "$HERE/profile.js" "$S" "$SONG" "$d" "--outputs=$OUTS" "--play=$PLAY" > "$d/run.log" 2>&1; rc=$?
    echo "$v round $R try $try exit $rc: $(grep -m1 'NOT RUN' "$d/run.log" || tail -1 "$d/run.log" | cut -c1-120)"
    [ $rc = 0 ] && break
    [ $try = 1 ] && mv "$d" "$O/try1-$v$R"
  done
  [ $rc = 0 ] || bad=1
done
exit $bad
