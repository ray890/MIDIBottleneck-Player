#!/bin/bash
# same-code.sh <ninja build folder>: compiles every C++ object again without the check and compares it with the one the build made
# known cases: an altered flag set (SAMEFLAGS="-O1") must report differences
d=$(realpath "$1") || exit 2; o=$(mktemp -d); cd "$d" || exit 2
/d/Android/Sdk/cmake/3.22.1/bin/ninja.exe -t commands | tr -d '\r' | grep -E 'clang\+\+\.exe .* -c ' > $o/c.txt
one(){ o=$1; l=$2; f=$(sed -E 's/.* -o ([^ ]+\.o) -c .*/\1/' <<<"$l"); g=$o/$(md5sum <<<"$f" | cut -c1-12).o
 [ -f "$f" ] || { echo "ERROR no $f"; return; }
 [[ $l == *"-mllvm -verify-machineinstrs"* ]] || { echo "ERROR no check in $f"; return; }
 c=$(sed -E "s/-mllvm -verify-machineinstrs/$SAMEFLAGS/; s# -MD -MT [^ ]+ -MF [^ ]+##; s# -o [^ ]+\.o -c # -o $(cygpath -m $g | sed 's/[&#]/\\&/g') -c #" <<<"$l" | tr '\\' '/')
 eval "$c" >/dev/null 2>&1 || { echo "ERROR compile $f"; return; }
 cmp -s "$f" "$g" && echo SAME || echo "DIFFERENT $f"; rm -f "$g"; }
export -f one; export SAMEFLAGS
tr '\n' '\0' < $o/c.txt | xargs -0 -P 6 -I{} bash -c 'one "$0" "$1"' $o {} > $o/r.txt
echo "$1: $(wc -l < $o/c.txt) commands; $(sort $o/r.txt | cut -d' ' -f1 | uniq -c | tr '\n' ' ')"; grep -v SAME $o/r.txt | head -3; [ "$(grep -c SAME $o/r.txt)" = "$(wc -l < $o/c.txt)" ]
