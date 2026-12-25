#!/bin/bash
# Linux self-test package (Milestone 8, stage 6): builds the portable programs for distribution and packs them with the
# committed test data, two launchers and a one-page README for a tester who runs a real Linux PC.
#
# One command, from Windows:  wsl -d Ubuntu-22.04 -u root -- bash /mnt/<drive>/<path of your checkout>/v2/tools/package-linux-selftest.sh
# (also fine on any Linux with CMake 3.20+, Ninja, g++ and libasound2-dev; libgtk-3-dev adds the GTK player when it exists)
#
# Output (default: in the checkout this script lives in; MIDIBN_PKG_OUT overrides): v2/out/packages/linux-selftest/MIDIBottleneck-linux-selftest.tar.gz and .sha256
# The build tree goes in the Linux file system: $MIDIBN_PKG_BUILD (default /root/build/P11-LPKG/pkg-build when /root exists,
# else ~/.cache/midibn-pkg-build). The GTK player (target midibn-gtk) is included automatically when the build makes it.
# MIDIBN_BASS_DIR (optional): a folder with the unpacked BASS/BASSMIDI developer kits (bass/ and bassmidi/); when set, the separate
# BASSMIDI synth app is built too and added as "MIDIBottleneck Synth/" WITH BASS and BASSMIDI (libbass.so, libbassmidi.so) beside it, never as a separate download.
set -u
repo=$(cd "$(dirname "$0")/../.." && pwd)
build=${MIDIBN_PKG_BUILD:-$([ -d /root ] && [ -w /root ] && echo /root/build/linux-selftest-pkg/pkg-build || echo "$HOME/.cache/midibn-pkg-build")}
outdir=${MIDIBN_PKG_OUT:-$repo/v2/out/packages/linux-selftest}   # MIDIBN_PKG_OUT: write the package somewhere else (a shared folder)
name=MIDIBottleneck-linux-selftest
# The commit this package was built from: MIDIBN_COMMIT (a Windows-made worktree cannot be read by the Linux git), else the checkout's own, else unknown.
commit=${MIDIBN_COMMIT:-$(git -C "$repo" rev-parse --short HEAD 2>/dev/null || echo unknown)}
stage=$(dirname "$build")/stage
top=$stage/$name                 # the package: README.txt, start-player.sh, "MIDIBottleneck Player/", "self-test/"
pkg=$top/self-test               # the checks and measurements (no sound)
log=$(dirname "$build")/package.log
mkdir -p "$build" "$outdir" "$stage" || exit 2
rm -rf "$top"; mkdir -p "$pkg" "$top/MIDIBottleneck Player" || exit 2
# Where a program ends up in the package: the player has its own folder and name, the tools are in self-test/.
bp() {
  case "$1" in
    midibn-gtk) echo "$top/MIDIBottleneck Player/MIDIBottleneck Player" ;;
    midibn-bassmidi-synth) echo "$top/MIDIBottleneck Synth/midibn-bassmidi-synth" ;;
    *) echo "$pkg/$1" ;;
  esac
}
# The separate Linux BASSMIDI synth app (product (b), v2/synths/linux-bassmidi) is added only when MIDIBN_BASS_DIR names a folder
# holding the unpacked BASS/BASSMIDI developer kits (bass/ and bassmidi/, from un4seen.com; needed at BUILD time for the headers and the
# link). The synth package carries libbass.so and libbassmidi.so (from the kit, unchanged) and un4seen's notice; the program finds them
# beside itself ($ORIGIN). No BASS file is ever committed to git.
bassdir=${MIDIBN_BASS_DIR:-}
extra=
fail() { echo "PACKAGE FAILED: $*" >&2; exit 1; }

echo "[1/5] configure + build (Release, static libstdc++/libgcc) in $build"
cmake -S "$repo/v2" -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=g++ -DMIDIBN_PORTABLE_LINUX=ON > "$log" 2>&1 || { tail -20 "$log"; fail "cmake"; }
cmake --build "$build" >> "$log" 2>&1 || { tail -30 "$log"; fail "build"; }

echo "[2/5] collect programs and data"
tools="midibn-tests midibn-ui-tests midibn-channels-app-tests midibn-app-tests midibn-analysis-app-tests midibn-routing-app-tests
midibn-engine-tests midibn-linux-platform-tests midibn-alsa-output-tests midibn-parity midibn-engine-harness
midibn-linux-capability midibn-alsa-ports midibn-alsa-send-check"
gtk=midibn-gtk   # the player is required: the package is for testing it
for t in $tools $gtk; do
  [ -x "$build/$t" ] || fail "missing program $t (is libasound2-dev / libgtk-3-dev installed?)"
  cp "$build/$t" "$(bp "$t")" || fail "copy $t"
  strip "$(bp "$t")" || fail "strip $t"
done
h=$repo/v2/harness
d=$pkg/v2/harness
mkdir -p "$d" "$pkg/v2/harness/expected-v2-ui/routing-ui" || exit 2
cp -r "$h/fixtures" "$h/expected" "$h/expected-v2" "$d/" || fail "copy data"
cp "$h/engine-scenarios.txt" "$d/" || fail "copy scenarios"
cp "$h/expected-v2-ui/routing-ui/explained-states.txt" "$d/expected-v2-ui/routing-ui/" || fail "copy explained states"
# the 3 files under expected\ that no Linux program reads (the Windows-only capability probe data) stay; everything else is needed.

# Licence texts of the built-in synth (Sonivox, Apache 2.0) next to the player.
mkdir -p "$top/MIDIBottleneck Player/licences" || exit 2
fe="$repo/v2/third_party/fm-engine"; ld="$top/MIDIBottleneck Player/licences"
cp "$repo/LICENSE" "$ld/COPYING.txt" \
  && cp "$fe/THIRD-PARTY-LICENSES.md" "$ld/FM-engine-THIRD-PARTY-LICENSES.md" \
  && cp "$repo/v2/android/third_party/sonivox/NOTICE" "$ld/Sonivox-NOTICE.txt" \
  && cp "$repo/v2/android/third_party/sonivox/LICENSE-Apache-2.0.txt" "$ld/Apache-2.0.txt" \
  && cp "$fe/LICENSE-DMXOPL.txt" "$ld/DMXOPL-MIT.txt" \
  && cp "$fe/LICENSE-Apogee-GPL-2.0.txt" "$ld/Apogee-Sound-System-GPL-2.0.txt" \
  && cp "$fe/LICENSE-M-VAVE-FM1-Open.md" "$ld/M-VAVE-FM1-Open-licence.md" \
  && cp "$fe/engine-gen/CREDITS-DMXOPL.md" "$ld/DMXOPL-credits.md" \
  || fail "copy FM licence files"

# The BASSMIDI synth app (optional, see above). A separate build tree; libbass.so / libbassmidi.so are linked by name only.
synthnote="not included (MIDIBN_BASS_DIR not set)"; synthreadme="   This package does not hold it."; synthhead=""
if [ -n "$bassdir" ]; then
  [ -f "$bassdir/bass/c/bass.h" ] && [ -f "$bassdir/bass/libs/x86_64/libbass.so" ] && [ -f "$bassdir/bassmidi/libs/x86_64/libbassmidi.so" ] || fail "MIDIBN_BASS_DIR=$bassdir does not hold bass/ and bassmidi/ (x86_64)"
  [ -f "$repo/v2/synths/linux-bassmidi/CMakeLists.txt" ] || fail "MIDIBN_BASS_DIR is set, but this source tree does not hold the synth app (v2/synths/linux-bassmidi); unset it to package the player alone"
  sbuild=$(dirname "$build")/synth-build
  mkdir -p "$sbuild" "$top/MIDIBottleneck Synth" || exit 2
  echo "      configure + build the BASSMIDI synth app in $sbuild (BASS kit: headers and link at build time; the libraries are copied into the package folder)"
  # SYNTH_PACKAGE_RPATH: only $ORIGIN inside the program; it finds the BASS libraries in the folder it sits in.
  cmake -S "$repo/v2/synths/linux-bassmidi" -B "$sbuild" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=g++ -DBASS_DIR="$bassdir" -DSYNTH_PACKAGE_RPATH=ON > "$log.synth" 2>&1 || { tail -20 "$log.synth"; fail "synth cmake"; }
  cmake --build "$sbuild" >> "$log.synth" 2>&1 || { tail -30 "$log.synth"; fail "synth build"; }
  [ -x "$sbuild/midibn-bassmidi-synth" ] || fail "midibn-bassmidi-synth was not built (is libgtk-3-dev installed?)"
  cp "$sbuild/midibn-bassmidi-synth" "$(bp midibn-bassmidi-synth)" || fail "copy synth"
  strip "$(bp midibn-bassmidi-synth)" || fail "strip synth"
  extra=midibn-bassmidi-synth
  sd=$repo/v2/synths/linux-bassmidi/package
  cp "$sd/self-check.sh" "$top/MIDIBottleneck Synth/self-check.sh" || fail "copy self-check"
  # The synth's own start script and README (the same files as in the synth's own package); BASS and BASSMIDI go in beside the program.
  cp "$sd/start-synth.sh" "$top/MIDIBottleneck Synth/start-synth.sh" || fail "copy start-synth"
  tr -d '\r' < "$sd/README.txt" > "$top/MIDIBottleneck Synth/README-synth.txt" || fail "copy synth README"
  chmod +x "$top/MIDIBottleneck Synth/start-synth.sh" "$top/MIDIBottleneck Synth/self-check.sh"
  bash "$repo/v2/synths/linux-bassmidi/tools/add-bass.sh" "$bassdir" "$top/MIDIBottleneck Synth" x86_64 || fail "add BASS to the synth folder"
  synthnote="included, with BASS and BASSMIDI (un4seen.com) beside it and un4seen's notice (BASS-NOTICE.txt)"
  synthhead="(needs a soundfont: any .sf2 or .sfz file)"
  synthreadme="   a) Check:   bash 'MIDIBottleneck Synth/self-check.sh'
      It prints the MIDI port and plays a short test tone. Wait until it
      prints \"exit code\".
   b) Start:   bash 'MIDIBottleneck Synth/start-synth.sh'
      In its window click \"Add...\" and pick your soundfont; it stays where it
      is. Then click \"Play a test note\". Without a soundfont there is only a
      plain test tone. That terminal stays busy until you close the synth.
   More about it: README-synth.txt in its folder. It uses BASS and BASSMIDI by
   Un4seen Developments, which are included and free for non-commercial use."
else
  echo "      BASSMIDI synth app: skipped (MIDIBN_BASS_DIR not set)"
fi

echo "[3/5] scan symbol versions and libraries"
# Highest GLIBC_ version required by any program, the C++ runtime symbol check (must be none: statically linked),
# and the union of the shared libraries (NEEDED).
maxglibc=0.0
: > "$stage/glibc-by-program.txt"
for t in $tools $gtk $extra; do
  v=$(objdump -T "$(bp "$t")" | grep -o 'GLIBC_[0-9.]*' | sed 's/GLIBC_//' | sort -uV | tail -n 1)
  [ -z "$v" ] && v=none
  printf '  %-30s %s\n' "$t" "$v" >> "$stage/glibc-by-program.txt"
  if [ "$v" != none ] && [ "$(printf '%s\n%s\n' "$maxglibc" "$v" | sort -V | tail -n 1)" = "$v" ]; then maxglibc=$v; fi
done
cxxleft=$(for t in $tools $gtk $extra; do objdump -T "$(bp "$t")" | grep -E 'GLIBCXX_|CXXABI_|GCC_[0-9]' ; done | wc -l)
[ "$cxxleft" = 0 ] || fail "a program still needs libstdc++/libgcc symbols ($cxxleft), not statically linked"
for t in $tools $gtk $extra; do readelf -d "$(bp "$t")" | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p'; done | sort -u > "$stage/needed.txt"
# Library name -> which programs need it (the GTK list is long; the tools need only libc, libm, libasound and libpthread)
for t in $tools $gtk $extra; do readelf -d "$(bp "$t")" | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p' | sed "s|^|$t |"; done > "$stage/needed-by-program.txt"
toolneeded=$(for t in $tools; do readelf -d "$pkg/$t" | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p'; done | sort -u | tr '\n' ' ')
gtkneeded=
[ -n "$gtk" ] && gtkneeded=$(readelf -d "$(bp "$gtk")" | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p' | sort -u | tr '\n' ' ')
echo "      highest GLIBC symbol version: $maxglibc"

# Distributions whose C library is at least that new (glibc version of each release; the list is a reference table).
distros=$(cat <<'T'
2.28|Debian 10 "Buster", RHEL / AlmaLinux / Rocky 8
2.31|Ubuntu 20.04, Linux Mint 20, Debian 11 "Bullseye", openSUSE Leap 15.3-15.5
2.33|Fedora 34
2.34|RHEL / AlmaLinux / Rocky 9, Fedora 35
2.35|Ubuntu 22.04, Linux Mint 21, Fedora 36, Pop!_OS 22.04
2.36|Debian 12 "Bookworm"
2.37|Fedora 38, Ubuntu 23.04
2.38|Ubuntu 23.10, Fedora 39
2.39|Ubuntu 24.04, Linux Mint 22, Fedora 40
2.40|Fedora 41
2.41|Fedora 42, Debian 13 "Trixie"
T
)
okdistros=
firstok=
while IFS='|' read -r gv names; do
  if [ "$(printf '%s\n%s\n' "$maxglibc" "$gv" | sort -V | tail -n 1)" = "$gv" ]; then   # gv >= required
    [ -z "$firstok" ] && firstok=$gv
    okdistros="$okdistros  glibc $gv:  $names
"
  fi
done <<< "$distros"
olddistros=
while IFS='|' read -r gv names; do
  if [ "$(printf '%s\n%s\n' "$maxglibc" "$gv" | sort -V | tail -n 1)" != "$gv" ]; then olddistros="$olddistros$names; "; fi
done <<< "$distros"
olddistros=${olddistros%; }
[ -n "$okdistros" ] || fail "no distribution in the table has glibc $maxglibc; extend the table"

echo "[4/5] launchers and README"
cat > "$pkg/selftest-lib.sh" <<'LIB'
# Shared by run-selftest.sh and run-selftest-full.sh (do not run this file directly).
here=$(cd "$(dirname "$0")" && pwd)
cd "$here" || exit 2
if ! touch .write-test 2>/dev/null; then
  echo "This folder is not writable, so the result files cannot be saved."
  echo "Copy the whole folder somewhere you own (for example your home folder) and run it from there."
  exit 2
fi
rm -f .write-test
for p in midibn-*; do [ -f "$p" ] && chmod +x "$p" 2>/dev/null; done
H=v2/harness
RES=$RESULT_FILE
# The first real-Linux run lost the v2/harness folder (a partial unpack) and the checks failed one by one with "cannot open"
# and, in one program, a crash. Say so once, plainly, before anything runs.
if [ ! -d "$H/fixtures" ] || [ ! -d "$H/expected" ]; then
  {
    echo "THE TEST FILES ARE MISSING: the folder $PWD/$H (with fixtures and expected inside) was not found."
    echo "The package was not unpacked completely. Unpack the whole archive again into a new folder, for example:"
    echo "    tar xzf MIDIBottleneck-linux-selftest.tar.gz"
    echo "(do not move only the programs out of it), then run this script again from self-test/ in that folder."
    echo "OVERALL: FAIL (test files missing)"
  } | tee "$RES"
  exit 2
fi
mkdir -p logs
started=$(date '+%Y-%m-%d %H:%M:%S')
t0=$SECONDS
failures=0
{
  echo "MIDIBottleneck Player v2 - Linux self-test ($MODE run)"
  echo "Started: $started"
  echo "Computer: $(uname -srm)"
  . /etc/os-release 2>/dev/null && echo "Distribution: ${PRETTY_NAME:-unknown}"
  echo "Package: $(cat PACKAGE-INFO.txt 2>/dev/null | head -n 1)"
  echo
} > "$RES"

say() { echo "$*" | tee -a "$RES"; }

step() {   # step NAME PROGRAM ARGS...   (counts toward OVERALL)
  local name=$1 prog=$2; shift 2
  local s=$SECONDS rc
  if [ ! -x "./$prog" ]; then say "$(printf '%-34s FAIL  (program missing)' "$name")"; failures=$((failures + 1)); return; fi
  "./$prog" "$@" > "logs/$name.txt" 2>&1
  rc=$?
  local last
  last=$(grep -E '^(RESULT|PASS:|FAIL:|UI TESTS|CHANNELS APP TESTS|midibn-analysis-app-tests:|ALSA)' "logs/$name.txt" | tail -n 1 | cut -c1-100)
  if [ $rc -eq 0 ]; then
    say "$(printf '%-34s PASS  %4d s  %s' "$name" $((SECONDS - s)) "$last")"
  else
    say "$(printf '%-34s FAIL  %4d s  (exit code %d)' "$name" $((SECONDS - s)) $rc)"
    failures=$((failures + 1))
    { echo "--- first failing lines of $name ---"; grep -E 'FAIL|rror|mismatch' "logs/$name.txt" | head -n 15 | cut -c1-220; echo; } >> selftest-details.txt
  fi
}
: > selftest-details.txt

echo "MIDIBottleneck Player v2 - Linux self-test ($MODE run)"
echo "No sound is made and no MIDI device is used by these checks."
echo

step unit-tests-core midibn-tests
step unit-tests-display midibn-ui-tests $H/expected/ui
step unit-tests-channels midibn-channels-app-tests $H/expected/channels-ui
step unit-tests-main-window midibn-app-tests $H/fixtures
step unit-tests-analysis midibn-analysis-app-tests $H/fixtures $H/expected/analysis-ui
step unit-tests-routing midibn-routing-app-tests $H/fixtures $H/expected/routing-ui $H/expected-v2-ui/routing-ui/explained-states.txt
step unit-tests-engine midibn-engine-tests
step unit-tests-linux-platform midibn-linux-platform-tests
step unit-tests-alsa-output midibn-alsa-output-tests
parity_args="--fixtures $H/fixtures --expected $H/expected --baseline $H/expected-v2 --scenarios $H/engine-scenarios.txt"
if [ "$MODE" = quick ]; then
  step v2-baseline-and-v1-traces midibn-parity $parity_args --no-engine
else
  step v2-baseline-and-engine-runs midibn-parity $parity_args
  step engine-harness midibn-engine-harness --fixtures $H/fixtures --scenarios $H/engine-scenarios.txt --expected $H/expected/engine --rules $H/expected/differences-from-v1.txt --baseline $H/expected-v2/engine
fi

# Information about this computer (not part of OVERALL).
s=$SECONDS
if [ "$MODE" = quick ]; then ./midibn-linux-capability --quick > capability-report.txt 2>&1; else ./midibn-linux-capability > capability-report.txt 2>&1; fi
say "$(printf '%-34s done  %4d s  capability-report.txt (information, not part of OVERALL)' capability-report $((SECONDS - s)))"
s=$SECONDS
./midibn-alsa-ports > alsa-ports.txt 2>&1
say "$(printf '%-34s done  %4d s  alsa-ports.txt (information, not part of OVERALL)' port-list $((SECONDS - s)))"

if [ "$MODE" = quick ]; then
  echo
  echo "Optional: silent send check"
  echo "  This sends ONLY silent controller messages (no notes, so no sound) to one MIDI port you choose,"
  echo "  and measures how fast the port accepts them. Choose the Qsynth/FluidSynth port (README step 2), or Enter to skip."
  echo "  Safe choices: a software synthesizer you started yourself (FluidSynth, TiMidity++) or \"Midi Through\"."
  echo "  Do not choose a port of a hardware keyboard or synthesizer you do not want to touch."
  echo
  echo "Ports found:"
  sed 's/^/    /' alsa-ports.txt
  echo
  port=
  if ! grep -qE '^[0-9]+:[0-9]+ ' alsa-ports.txt; then
    echo "(No MIDI port is available, so the send check is skipped.)"
  elif [ -t 0 ]; then
    read -r -p "Type a port as shown on the left (for example 14:0), or just press Enter to skip: " port
  fi
  if [[ "$port" =~ ^[0-9]+:[0-9]+$ ]]; then
    s=$SECONDS
    ./midibn-alsa-send-check "$port" --seconds 3 > alsa-send-check.txt 2>&1
    rc=$?
    say "$(printf '%-34s %s  %4d s  alsa-send-check.txt (port %s; information, not part of OVERALL)' send-check "$([ $rc -eq 0 ] && echo done || echo FAIL)" $((SECONDS - s)) "$port")"
  else
    echo "Send check skipped." > alsa-send-check.txt
    say "$(printf '%-34s skipped (not run)' send-check)"
  fi
fi

echo | tee -a "$RES"
total=$((SECONDS - t0))
say "Elapsed: $total s"
if [ $failures -eq 0 ]; then overall=PASS; else overall=FAIL; fi
say "OVERALL: $overall"
echo
echo "Please send back these files from the folder $here:"
echo "  $RES"
echo "  capability-report.txt"
echo "  alsa-ports.txt"
[ "$MODE" = quick ] && echo "  alsa-send-check.txt   (only if you ran the send check)"
if [ "$overall" = FAIL ]; then echo "  selftest-details.txt  and the folder logs"; fi
[ "$overall" = PASS ]
LIB
cat > "$pkg/run-selftest.sh" <<'L'
#!/bin/bash
# Quick self-test: unit tests, v2 baseline and v1 trace comparison, capability report, MIDI port list. A few minutes.
MODE=quick
RESULT_FILE=selftest-result.txt
. "$(dirname "$0")/selftest-lib.sh"
L
cat > "$pkg/run-selftest-full.sh" <<'L'
#!/bin/bash
# Full self-test: everything in the quick run plus the full parity check (all engine runs) and the engine harness.
MODE=full
RESULT_FILE=selftest-result-full.txt
. "$(dirname "$0")/selftest-lib.sh"
L
chmod +x "$pkg/run-selftest.sh" "$pkg/run-selftest-full.sh"

cat > "$top/start-player.sh" <<'L'
#!/bin/bash
# Starts the MIDIBottleneck Player (the program is in the folder "MIDIBottleneck Player").
here=$(cd "$(dirname "$0")" && pwd)
chmod +x "$here/MIDIBottleneck Player/MIDIBottleneck Player" 2>/dev/null
exec "$here/MIDIBottleneck Player/MIDIBottleneck Player" "$@"
L
chmod +x "$top/start-player.sh"
cat > "$top/MIDIBottleneck Player/README-player.txt" <<'L'
This folder holds the MIDIBottleneck Player (early Linux test version).
Start it with:  bash start-player.sh  (one folder up), or run "MIDIBottleneck Player" here.
The steps are in README.txt at the top of the package.
L
cat > "$pkg/PACKAGE-INFO.txt" <<EOF
MIDIBottleneck Player v2 Linux self-test package, built $(date '+%Y-%m-%d %H:%M') from commit $commit on $(. /etc/os-release; echo "$PRETTY_NAME")
Highest glibc symbol version needed: $maxglibc
EOF
cat > "$pkg/TECHNICAL-DETAILS.txt" <<EOF
MIDIBottleneck Player v2 Linux package - technical details (for us; you do not need to read this)
$(head -n 1 "$pkg/PACKAGE-INFO.txt")
Highest glibc symbol version required: $maxglibc. Distributions with at least that glibc:
$okdistros  Older than that (not supported): ${olddistros:-none in the table}
  To see your glibc version: ldd --version
Highest glibc symbol version, per program:
$(cat "$stage/glibc-by-program.txt")
C++ runtime: linked statically (no libstdc++ or libgcc needed).
Shared libraries needed by the test programs: $toolneeded
Shared libraries needed by the player: ${gtkneeded}
BASSMIDI synth app: $synthnote
Programs in self-test/: midibn-tests, midibn-ui-tests, midibn-channels-app-tests, midibn-app-tests,
  midibn-analysis-app-tests, midibn-routing-app-tests, midibn-engine-tests, midibn-linux-platform-tests,
  midibn-alsa-output-tests, midibn-parity, midibn-engine-harness, midibn-linux-capability, midibn-alsa-ports,
  midibn-alsa-send-check
EOF
cat > "$top/README.txt" <<EOF
MIDIBOTTLENECK FOR LINUX - TEST PACKAGE
=======================================
Built $(date '+%Y-%m-%d %H:%M') from commit $commit

What is in this folder:
   MIDIBottleneck Player   plays MIDI files; it has two synths built in
   MIDIBottleneck Synth    a separate synth that uses your own soundfont and
                           works with any MIDI program
   self-test               checks that everything works on this computer
Nothing is installed. Run everything as your normal user, not as root.
To remove it all, delete this folder.

1. UNPACK
      tar -xzf MIDIBottleneck-linux-selftest.tar.gz
      cd MIDIBottleneck-linux-selftest
   Unpack the whole archive and keep its folders together. The commands below
   are typed in this folder.

2. THE PLAYER (no setup needed)
      bash start-player.sh
   a) Click "Open MIDI..." and pick any MIDI file.
   b) In the output list choose "Built-in synth (Sonivox)" or
      "Built-in synth (FM)". The sound goes to your normal sound output.
   c) Click Play. Try Pause, Stop, the +5 sec button and dragging the position.
      The button "Synth..." opens the synth's settings and level meter.
   F1 opens the Help.

3. THE SYNTH $synthhead
$synthreadme

4. BOTH TOGETHER
   a) Start the synth first (step 3) and leave its window open.
   b) Start the player in a second terminal window (step 2).
   c) In the player's output list choose the entry with
      "MIDIBottleneck BASSMIDI Synth", then click Play.
   Any other MIDI synth with an ALSA port, for example Qsynth or FluidSynth,
   can be chosen in the same way. For Qsynth: Setup > MIDI, tick "Enable MIDI
   input", driver "alsa_seq", and load a soundfont.

5. THE SELF-TEST (1 to 3 minutes, silent)
      bash self-test/run-selftest.sh
   At the end it lists the MIDI ports and asks for one, for a silent test of
   how fast it takes messages. Press Enter alone to skip that.
   A longer test (8 to 20 minutes): bash self-test/run-selftest-full.sh

WHAT HELPS US
   - From the folder self-test: selftest-result.txt, capability-report.txt,
     alsa-ports.txt (after the longer test also selftest-result-full.txt; after
     the port test also alsa-send-check.txt). If it says FAIL, also
     selftest-details.txt and the folder logs.
   - A few words: was there sound, any crackling, notes that kept sounding after
     Stop, error messages, anything slow, strange or hard to understand? A
     picture of any window that looks wrong.

NEEDS: 64-bit Linux, a desktop with GTK 3 and the ALSA library (normal desktop
installs have both), glibc $maxglibc or newer (Ubuntu 22.04, Debian 12,
Fedora 36 and newer). If a program says that something is missing, send us the
exact message. Licences: the folder "licences" beside the player, LICENSE.txt
and BASS-LICENCE.txt beside the synth. Technical details for us:
self-test/TECHNICAL-DETAILS.txt
EOF

echo "[5/5] pack"
mkdir -p "$outdir"
rm -f "$outdir/$name.tar.gz" "$outdir/$name.tar.gz.sha256"
tar -C "$stage" --owner=0 --group=0 --sort=name -czf "$outdir/$name.tar.gz" "$name" || fail "tar"
( cd "$outdir" && sha256sum "$name.tar.gz" > "$name.tar.gz.sha256" )
size=$(du -h "$outdir/$name.tar.gz" | cut -f1)
unpacked=$(du -sh "$top" | cut -f1)
echo "PACKAGE OK: $outdir/$name.tar.gz  ($size packed, $unpacked unpacked)"
cat "$outdir/$name.tar.gz.sha256"
echo "highest GLIBC: $maxglibc; GTK player included: ${gtk:-no}"
