#!/bin/bash
# Tests the "offer to copy to the home folder" in start-player.sh and start-synth.sh under WSL (root), on scratch tmpfs mounts.
# Usage: bash test-lxcopy.sh <worktree path as seen in WSL>   (prints PASS/FAIL per check, LXCOPY: PASS/FAIL/ERROR at the end)
wt="${1:-}"
[ -f "$wt/v2/packaging/linux/start-player.sh" ] && [ -f "$wt/v2/synths/linux-bassmidi/package/start-synth.sh" ] || { echo "LXCOPY: ERROR worktree not found: $wt"; exit 2; }
command -v script > /dev/null || { echo "LXCOPY: ERROR 'script' (for a terminal) is missing"; exit 2; }
root=$(mktemp -d /tmp/lxcopy.XXXXXX) || { echo "LXCOPY: ERROR no scratch folder"; exit 2; }
fails=0; total=0
cleanup() { cd /; for m in "$root"/mnt/*; do umount "$m" 2>/dev/null; done; rm -rf "$root"; }
trap cleanup EXIT
check() { total=$((total + 1)); if eval "$2"; then echo "PASS $1"; else echo "FAIL $1   [$2]"; fails=$((fails + 1)); fi; }
mkdir -p "$root/mnt/noexec" "$root/mnt/tinyhome" "$root/mnt/exec" "$root/stub"
mount -t tmpfs -o size=20m,noexec tmpfs "$root/mnt/noexec" || { echo "LXCOPY: ERROR mount failed"; exit 2; }
mount -t tmpfs -o size=20m tmpfs "$root/mnt/exec" || { echo "LXCOPY: ERROR mount failed"; exit 2; }
mount -t tmpfs -o size=1m tmpfs "$root/mnt/tinyhome" || { echo "LXCOPY: ERROR mount failed"; exit 2; }
# fake package contents (the real program is not needed: only the start script's behaviour is tested)
mkpkg() { # $1 = kind, $2 = destination folder
  mkdir -p "$2"
  if [ "$1" = player ]; then
    mkdir -p "$2/bin"; printf '#!/bin/sh\necho "PLAYER-RAN from $0 args: $*"\n' > "$2/bin/midibn-gtk"
    cp "$wt/v2/packaging/linux/start-player.sh" "$2/"
  else
    printf '#!/bin/sh\necho "SYNTH-RAN from $0 args: $*"\n' > "$2/midibn-bassmidi-synth"; : > "$2/libbass.so"; : > "$2/libbassmidi.so"
    cp "$wt/v2/synths/linux-bassmidi/package/start-synth.sh" "$2/"
  fi
  echo data > "$2/data.txt"; chmod -x "$2"/*.sh 2>/dev/null
}
printf '#!/bin/sh\nexit 0\n' > "$root/stub/zenity"; printf '#!/bin/sh\nexit 1\n' > "$root/stub/zenity-no"
chmod +x "$root/stub/zenity" "$root/stub/zenity-no"
export DISPLAY=:99
for kind in player synth; do
  s=start-$kind.sh; [ "$kind" = player ] && prog=bin/midibn-gtk || prog=midibn-bassmidi-synth
  ran="${kind^^}-RAN"
  src="$root/mnt/noexec/Pkg-1.0-$kind"; mkpkg $kind "$src"
  check "$kind: noexec mount really refuses the program (test setup)" '! [ -x "$src/$prog" ]'
  # A terminal, yes
  h="$root/home-a-$kind"; mkdir -p "$h"
  echo y | HOME="$h" script -qec "bash '$src/$s' song.mid" /dev/null > "$root/out-a-$kind" 2>&1
  check "$kind A yes: folder copied" '[ -f "$h/Pkg-1.0-$kind/data.txt" ]'
  check "$kind A yes: copy started with the argument" 'grep -q "$ran from $h/Pkg-1.0-$kind/.*args: song.mid" "$root/out-a-$kind"'
  check "$kind A yes: says what was copied where" 'grep -q "Copied the whole folder from $src to $h/Pkg-1.0-$kind" "$root/out-a-$kind"'
  check "$kind A yes: original unchanged" '[ -f "$src/data.txt" ] && [ -f "$src/$prog" ]'
  # B terminal, no
  h="$root/home-b-$kind"; mkdir -p "$h"
  echo n | HOME="$h" script -qec "bash '$src/$s'" /dev/null > "$root/out-b-$kind" 2>&1; 
  check "$kind B no: nothing copied" '[ -z "$(ls -A "$h")" ]'
  check "$kind B no: plain message shown" 'grep -q "cannot run programs" "$root/out-b-$kind" && ! grep -q "$ran" "$root/out-b-$kind"'
  # C target exists
  h="$root/home-c-$kind"; mkdir -p "$h/Pkg-1.0-$kind"; echo mine > "$h/Pkg-1.0-$kind/mine.txt"
  echo y | HOME="$h" script -qec "bash '$src/$s'" /dev/null > "$root/out-c-$kind" 2>&1
  check "$kind C exists: old folder untouched" '[ "$(cat "$h/Pkg-1.0-$kind/mine.txt")" = mine ] && [ ! -e "$h/Pkg-1.0-$kind/data.txt" ]'
  check "$kind C exists: copy went to -2 and ran" '[ -f "$h/Pkg-1.0-$kind-2/data.txt" ] && grep -q "$ran from $h/Pkg-1.0-$kind-2/" "$root/out-c-$kind"'
  check "$kind C exists: the question named the existing folder" 'grep -q "already exists" "$root/out-c-$kind"'
  # D too little space
  h="$root/mnt/tinyhome"; dd if=/dev/zero of="$src/big.bin" bs=1M count=3 2> /dev/null
  echo y | HOME="$h" script -qec "bash '$src/$s'" /dev/null > "$root/out-d-$kind" 2>&1
  check "$kind D no space: nothing copied" '[ -z "$(ls -A "$h")" ]'
  check "$kind D no space: says so, then the plain message" 'grep -q "not enough free space" "$root/out-d-$kind" && grep -q "cannot run programs" "$root/out-d-$kind"'
  rm -f "$src/big.bin"
  # E normal executable folder: no offer
  ex="$root/mnt/exec/Pkg-1.0-$kind"; mkpkg $kind "$ex"; h="$root/home-e-$kind"; mkdir -p "$h"
  echo y | HOME="$h" script -qec "bash '$ex/$s' x.mid" /dev/null > "$root/out-e-$kind" 2>&1
  check "$kind E executable folder: runs in place, no offer, no copy" 'grep -q "$ran from $ex/.*args: x.mid" "$root/out-e-$kind" && ! grep -q "Copy the whole" "$root/out-e-$kind" && [ -z "$(ls -A "$h")" ]'
  # F no terminal, dialog tool present: yes and no
  h="$root/home-f-$kind"; mkdir -p "$h"
  HOME="$h" PATH="$root/stub:$PATH" bash "$src/$s" a.mid < /dev/null > "$root/out-f-$kind" 2>&1
  check "$kind F dialog yes: copied and started" '[ -f "$h/Pkg-1.0-$kind/data.txt" ] && grep -q "$ran from $h/" "$root/out-f-$kind"'
  h="$root/home-g-$kind"; mkdir -p "$h"; mkdir "$root/stub2"; cp "$root/stub/zenity-no" "$root/stub2/zenity"
  HOME="$h" PATH="$root/stub2:$PATH" bash "$src/$s" < /dev/null > "$root/out-g-$kind" 2>&1
  check "$kind G dialog no: nothing copied, plain message" '[ -z "$(ls -A "$h")" ] && grep -q "cannot run programs" "$root/out-g-$kind"'
  rm -rf "$root/stub2"
  # H no terminal, no dialog tool: plain message only (hide zenity/kdialog by a PATH with only the basics)
  h="$root/home-h-$kind"; mkdir -p "$h"; mkdir -p "$root/bin-min"; for c in bash dirname basename readlink du df awk cut sed tr cp mkdir rm chmod ldd; do ln -sf "$(command -v $c)" "$root/bin-min/$c" 2>/dev/null; done
  HOME="$h" PATH="$root/bin-min" bash "$src/$s" < /dev/null > "$root/out-h-$kind" 2>&1
  check "$kind H no terminal, no dialog tool: plain message, nothing copied" '[ -z "$(ls -A "$h")" ] && grep -q "cannot run programs" "$root/out-h-$kind"'
done
# must-fail self-test: a deliberately wrong expectation must be reported as FAIL
saved=$fails; check "SELFTEST (must show FAIL below)" '[ -f "$root/does-not-exist" ]' > "$root/self.out"; sed 's/^/   /' "$root/self.out"; total=$((total - 1))
if [ "$fails" -eq "$saved" ]; then echo "LXCOPY: ERROR the must-fail check did not count as a failure"; exit 2; fi
fails=$saved
echo "checks: $total, failures: $fails"
[ "$fails" -eq 0 ] && echo "LXCOPY: PASS" || echo "LXCOPY: FAIL"
