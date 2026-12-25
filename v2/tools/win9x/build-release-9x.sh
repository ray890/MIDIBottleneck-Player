#!/bin/bash
# P21-9XREL (12-14): builds every Windows 9x program of a release from an exported source tree (git archive of one commit, made by
# build-release-9x.ps1), in WSL as root, the same three builds as the 12-13 test runs (386frz-9xbuild3.sh): the normal player with
# its lean twins, the console tests, the 386-compatible programs; then check-9x-no-sse.sh on every program.
# P21-9XONE4: build-386compat.sh builds its own winpthreads (with w386_force.h) into <out>/c/winpthreads/inst for every release
# and links that copy; the 386-compatible player's link map is checked for it below.
# The public FM sound sets only: build-port-b-i586.sh builds the FM library with W98_FM_PUBLIC_ONLY=1, and an exported tree has no
# v2/private-banks folder anyway (git-ignored; project decision of 11-28 and an earlier change: "minus the private sound banks").
# Usage: bash build-release-9x.sh <tree with v2/ inside> <out folder> <build-id text>
# Out: <out>/p/bin (MIDIBottleneck Player 9x, 9x lean, 9x lean 2), <out>/t/bin (console tests), <out>/c/player/bin and
#      <out>/c/tests/bin (the 386-compatible ones), logs, nosse.log. Exit 0 only when every build and the check passed.
set -u
S="$1"; R="$2"; ID="$3"; W="$S/v2/tools/win9x"
[ -f "$W/build-port-b-i586.sh" ] || { echo "no $W/build-port-b-i586.sh"; exit 2; }
rm -rf "$R"; mkdir -p "$R"
# P21-9XREL3: both players are the public build (W98_PUBLIC_RELEASE=1: MIDIBN_PUBLIC_RELEASE, see build-port-b-i586.sh)
W98_PUBLIC_RELEASE=1 nice -n 10 bash "$W/build-port-b-i586.sh" "$R/p" "$ID" > "$R/p.log" 2>&1; e1=$?; echo "player build exit $e1"; tail -2 "$R/p.log"
nice -n 10 bash "$W/build-tests-port-b-i586.sh" "$R/t" > "$R/t.log" 2>&1; e2=$?; echo "tests build exit $e2"; tail -2 "$R/t.log"
W98_PUBLIC_RELEASE=1 nice -n 10 bash "$W/build-386compat.sh" "$R/c" "$ID 386" > "$R/c.log" 2>&1; e3=$?; echo "386compat exit $e3"; tail -4 "$R/c.log"
OD=/root/build/P15-W98TC/prefix/bin/i586-w64-mingw32-objdump
# P21-9XREL2: the players are stripped, and check-9x-no-sse.sh needs function names, so it checks the unstripped copies that
# build-port-b-i586.sh keeps (<out>/unstripped; the 12-13 and 12-14 after-strip checks failed every player falsely: one
# "<.text>" label, data read as code, while the same build's before-strip checks passed 213 of 213). The console tests are
# never stripped and are checked as built. Then each shipped player is re-made by stripping its checked copy with the same
# strip and compared byte for byte, except the PE time stamp and header checksum that strip rewrites (PE header +8 and +88).
bash "$W/check-9x-no-sse.sh" "$OD" "$R"/p/unstripped/*.exe "$R"/t/bin/*.exe "$R"/c/player/unstripped/*.exe "$R"/c/tests/bin/*.exe > "$R/nosse.log" 2>&1; e4=$?
# P21-9XONE4: the 386-compatible player must be linked with build-386compat.sh's own winpthreads (its locks behind the way test)
if grep -q "^$R/c/winpthreads/inst/lib/libpthread\.a(\|[ (]$R/c/winpthreads/inst/lib/libpthread\.a(" "$R/c/player/bin/MIDIBottleneck Player 9x.exe.map"; then
  echo "PTHREAD-OK the 386-compatible player links $R/c/winpthreads/inst/lib/libpthread.a" >> "$R/nosse.log"
else echo "WRONG-PTHREAD the 386-compatible player does not link its own winpthreads" >> "$R/nosse.log"; e4=1; fi
same_after_strip() {  # <strip> <unstripped> <shipped>
  local t="$R/restrip.tmp.exe" L; "$1" -o "$t" "$2" || return 1
  [ "$(stat -c %s "$t")" = "$(stat -c %s "$3")" ] || { rm -f "$t"; return 1; }
  L=$(od -An -tu4 -j60 -N4 "$t" | tr -d ' ')
  cmp -l "$t" "$3" | awk -v L="$L" '{ p = $1 - 1; if (!((p >= L+8 && p < L+12) || (p >= L+88 && p < L+92))) bad++ } END { exit bad > 0 }'
  local r=$?; rm -f "$t"; return $r
}
n=0
for pair in "p:/root/build/P15-W98TC/prefix/bin/i586-w64-mingw32-strip" "c/player:$R/c/prefix386/bin/i586-w64-mingw32-strip"; do
  d="${pair%%:*}"; st="${pair#*:}"
  for x in "$R/$d"/bin/*.exe; do
    u="$R/$d/unstripped/$(basename "$x")"
    if [ -f "$u" ] && same_after_strip "$st" "$u" "$x"; then echo "SAME $d/$(basename "$x"): the checked program, stripped" >> "$R/nosse.log"; n=$((n+1))
    else echo "DIFFERENT $d/$(basename "$x"): not the checked program stripped" >> "$R/nosse.log"; e4=1; fi
  done
done
[ $n = 6 ] || { echo "expected 6 players compared, got $n" >> "$R/nosse.log"; e4=1; }
echo "check-9x-no-sse exit $e4"; grep -c "^OK" "$R/nosse.log"; tail -8 "$R/nosse.log"
ls -l "$R"/p/bin/*.exe "$R"/t/bin/*.exe "$R"/c/player/bin/*.exe "$R"/c/tests/bin/*.exe 2>&1 | sed 's/^.* root root //'
[ $e1 = 0 ] && [ $e2 = 0 ] && [ $e3 = 0 ] && [ $e4 = 0 ] && echo BUILD-RELEASE-9X: BUILT
