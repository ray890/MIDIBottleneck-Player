#!/bin/bash
# Linux check (Milestone 8, stage 2): runs every portable test program and the v2 parity check against the committed
# data, from the repository root. Usage: v2/tools/linux-check.sh BUILD_DIR [quick] [gtk]
#   BUILD_DIR  the CMake build directory (see v2/BUILDING.md, "Linux")
#   quick      skips the 3,956 engine runs of the parity check (every other part still runs)
# The v1 drift check (regenerating v1's traces with the .NET harness) is Windows-only: tools/parity.ps1. This script
# checks tier 1 (v2 against the committed v1 traces and engine digests, every difference explained by a rule) and
# tier 2 (v2 against its own recorded baseline, exactly) with the same program the Windows builds use (midibn-parity).
#   bank=FILE  a sound bank (.sf2 or .dls; read only, never changed) for midibn-sv-bankload-ui, which checks that the window's thread
#              does not stand still while a bank loads. Without it that one check prints SKIP (it needs a bank; none is committed)
# Ends with "LINUX-CHECK: PASS", "LINUX-CHECK: FAIL" or "LINUX-CHECK: ERROR" (exit code 0 / 1 / 2). Nothing here opens a MIDI device.
# A program that is not in BUILD_DIR could not run: it is listed as NOT RUN, never as FAIL (core.md: a run that could not start
# reports ERROR or NOT RUN). FAIL wins when something also failed; ERROR when nothing failed but something did not run.
#   gtk        also runs the GTK player's scripted check (needs midibn-gtk built and xvfb-run; the player runs only under a
#              virtual X server, never on a real screen, and only on output None: no MIDI port is opened, no sound)
build=${1:?usage: linux-check.sh BUILD_DIR [quick] [gtk]}
quick=
gtk=
bank=
for argument in "${@:2}"; do
  case $argument in
    quick) quick=quick ;;
    gtk) gtk=gtk ;;
    bank=*) bank=${argument#bank=} ;;
    *) echo "unknown argument: $argument"; exit 2 ;;
  esac
done
# the build folder as a full path before the cd below (a relative one named from another folder would point elsewhere)
if [ ! -d "$build" ]; then echo "LINUX-CHECK: ERROR (no build folder: $build)"; exit 2; fi
build=$(cd "$build" && pwd) || { echo "LINUX-CHECK: ERROR (cannot enter the build folder: $1)"; exit 2; }
cd "$(dirname "$0")/../.." || { echo "LINUX-CHECK: ERROR (cannot enter the repository root)"; exit 2; }
# Window tests belong on the virtual screen of xvfb-run: with WSL's Wayland screen in reach GTK would open them on the real one
unset WAYLAND_DISPLAY
export GDK_BACKEND=x11
failures=0
notrun=0
not_run() {   # name why
  printf '%-28s %s  %s\n' "$1" "NOT RUN" "$2"
  notrun=$((notrun + 1))
}
run() {   # name args...
  local name=$1; shift
  if [ ! -x "$build/$name" ]; then not_run "$name" "(not built: $build/$name is missing)"; return; fi
  local start=$SECONDS
  local log
  log=$(mktemp)
  "$build/$name" "$@" > "$log" 2>&1
  local rc=$?
  local word=FAIL; [ $rc -eq 0 ] && word=PASS
  [ $rc -eq 2 ] && grep -q '^RESULT ERROR' "$log" && word=ERROR   # a program that could not run (missing input) says so: ERROR, not FAIL (still counted as not passed)
  printf '%-28s %s  %4d s  %s\n' "$name" "$word" $((SECONDS - start)) "$(grep -E '^(RESULT|PASS:|FAIL:|UI TESTS|CHANNELS APP TESTS|midibn-analysis-app-tests:|common-values tests:|[0-9]+ checks, )' "$log" | tail -n 1 | cut -c1-110)"
  # The count of FAIL lines comes first, so five shown lines cannot hide thousands (12-11: 3956 failed harness runs showed as 5 lines).
  if [ $rc -ne 0 ]; then failures=$((failures + 1)); echo "  $(grep -cE '^FAIL' "$log") FAIL lines; the first 5:"; grep -E '^FAIL' "$log" | head -5 | cut -c1-200; fi
  rm -f "$log"
}
run midibn-tests
run midibn-ui-tests v2/harness/expected/ui v2/android/words/src/main/java/org/midibottleneck/words/UiWords.java   # (path given: the word-table drift check must run here)
run midibn-channels-app-tests v2/harness/expected/channels-ui
run midibn-app-tests v2/harness/fixtures
run midibn-analysis-app-tests v2/harness/fixtures v2/harness/expected/analysis-ui
run midibn-routing-app-tests v2/harness/fixtures v2/harness/expected/routing-ui v2/harness/expected-v2-ui/routing-ui/explained-states.txt
run midibn-engine-tests
run midibn-settings-tests
[ -x "$build/midibn-format2-tests" ] && run midibn-format2-tests   # files that hold several songs
# (post-merge review P3-4(a)): the shared extreme-values rule (with the Android copy, so the two cannot drift apart) and
# the common-values lists.
run midibn-extreme-values-tests v2/android/words/src/main/java/org/midibottleneck/words/ExtremeValues.java
run midibn-common-values-tests
run midibn-auto-voice-tests   # the automatic voice limit's rule (table shared with the companion's Java twin)
[ -x "$build/midibn-linux-platform-tests" ] && run midibn-linux-platform-tests
[ -x "$build/midibn-alsa-output-tests" ] && run midibn-alsa-output-tests
[ -x "$build/midibn-sfz-flac-tests" ] && run midibn-sfz-flac-tests   # FLAC samples in SFZ instruments (generated audio, no input files)
# S2: the FM engine's offline tests (public sound sets; the engine fingerprint must be debc8bdfee02ada4 at 44,100 Hz)
# FM1, 10 Dec 2026 (mailbox 5:35 PM): 0795322d497ab2cc became 094a54c96c308de2 of the FM1 project as it was that day because "GM System On" now acts when any channel is on a General MIDI set (firmware/src/gm/gm.c:470); that became debc8bdfee02ada4 on 25 Dec 2026 because reverb and delay start off
for fm_test in midibn-fm-engine-test midibn-fm-loadclk-test midibn-fm-reset-test midibn-fm-prograce-test midibn-fm-pcq-test midibn-fm-opl-test midibn-fm-oplimit-test midibn-fm-voices-test midibn-fm-bigpool-test midibn-fm-shadow-test; do
  [ -x "$build/$fm_test" ] && run "$fm_test"
done
# the FM output's send group against one message at a time (the Windows test, built against the Linux output; no sound card)
[ -x "$build/midibn-fm-group-tests" ] && run midibn-fm-group-tests
[ -x "$build/midibn-fm-simpler-notes-tests" ] && run midibn-fm-simpler-notes-tests   # simpler new notes only under load with the automatic voice limit on
[ -x "$build/midibn-fm-first-notes-test" ] && run midibn-fm-first-notes-test   # a song's first notes, instruments and volumes sound
[ -x "$build/midibn-fm-bank-file-test" ] && run midibn-fm-bank-file-test v2/synths/fm-common/tests/data/dmxopl.op2   # FM sounds from a file
if [ -x "$build/midibn-fm-engine-test" ]; then   # the fingerprint itself (the test only fails on silence): equal on every platform and compiler
  fm_h32=$("$build/midibn-fm-engine-test" | grep -o 'h32=[0-9a-f]*')
  if [ "$fm_h32" = "h32=debc8bdfee02ada4" ]; then echo "midibn-fm-engine-test h32   PASS  $fm_h32"; else echo "midibn-fm-engine-test h32   FAIL  $fm_h32 (expected h32=debc8bdfee02ada4)"; failures=$((failures + 1)); fi
fi
parity_args=(--fixtures v2/harness/fixtures --expected v2/harness/expected --baseline v2/harness/expected-v2 --scenarios v2/harness/engine-scenarios.txt)
[ "$quick" = quick ] && parity_args+=(--no-engine)
run midibn-parity "${parity_args[@]}"
if [ "$quick" != quick ]; then
  run midibn-engine-harness --fixtures v2/harness/fixtures --scenarios v2/harness/engine-scenarios.txt --expected v2/harness/expected/engine --rules v2/harness/expected/differences-from-v1.txt --baseline v2/harness/expected-v2/engine --failures "$PWD/harness-failures"
  # A failing harness run keeps its files there (got .out/.sched, expected digests, first difference); collect the folder with the logs.
  if [ -d "$PWD/harness-failures" ]; then echo "  harness failures kept in $PWD/harness-failures (copy it with the logs)"; fi
fi
if [ "$quick" != quick ]; then
  # the integrated Sonivox synth's offline tests (about 50 s, so not in quick) and the bank-load window check; both exit codes are read by run().
  # (merge of p21-lxsvui: a program that is not built goes through run(), which lists it as NOT RUN; only a bank not given is a SKIP)
  run midibn-synths-tests
  if [ ! -x "$build/midibn-sv-bankload-ui" ]; then not_run midibn-sv-bankload-ui "(not built: $build/midibn-sv-bankload-ui is missing)"
  elif [ -z "$bank" ]; then echo "midibn-sv-bankload-ui       SKIP  (no bank given: add bank=FILE.sf2)"
  else run midibn-sv-bankload-ui "$bank"; fi
fi
if [ "$gtk" = gtk ]; then
  # The GTK player under Xvfb (xvfb-run -a picks a free display and sets DISPLAY for the program).
  gtk_run() {   # name args...
    local name=$1; shift
    local start=$SECONDS log
    log=$(mktemp)
    NO_AT_BRIDGE=1 GDK_BACKEND=x11 timeout 120 xvfb-run -a -s "-screen 0 1920x1080x24" "$build/midibn-gtk" --strict "$@" > "$log" 2>&1
    local rc=$?
    printf '%-28s %s  %4d s  %s\n' "$name" "$([ $rc -eq 0 ] && echo PASS || echo FAIL)" $((SECONDS - start)) "$(grep -E '^SMOKE (PASS|FAIL)' "$log" | tail -n 1)"
    if [ $rc -ne 0 ]; then failures=$((failures + 1)); grep -E 'SMOKE FAIL|midibn-gtk:|CRITICAL|WARNING' "$log" | head -8 | cut -c1-200; fi
    rm -f "$log"
  }
  if [ -x "$build/midibn-gtk" ] && command -v xvfb-run > /dev/null; then
    fixtures=v2/harness/fixtures
    gtk_run "midibn-gtk smoke" --smoke --open "$fixtures/models-dense.mid"
    gtk_run "midibn-gtk file argument" --smoke "$fixtures/models-dense.mid"   # a plain file name, as the menu entry's %f passes it
    gtk_run "midibn-gtk routing dialog" --open "$fixtures/routing-lanes.mid" --show routing --auto-close-ms 2500
    gtk_run "midibn-gtk routing F1 help" --open "$fixtures/routing-lanes.mid" --show routing --routing-f1-check --auto-close-ms 6000
    gtk_run "midibn-gtk about+large" --open "$fixtures/models-dense.mid" --force-large-warning --auto-close-ms 1500
    gtk_run "midibn-gtk synth advanced" --synth-advanced-check   # Keep up inside the closed ADVANCED expander
    # the song menu ("Songs in this zip" / "Songs in this file") on files the test program makes
    if [ -x "$build/midibn-format2-tests" ]; then
      songs=$(mktemp -d)
      if "$build/midibn-format2-tests" --write "$songs" > /dev/null; then
        gtk_run "midibn-gtk song menu none" --open "$songs/plain.mid" --songs-check ""
        gtk_run "midibn-gtk song menu file" --open "$songs/two.mid" --songs-check "Songs in this file|*Slow one|Fast one" \
          --songs-choose 1 --songs-then "Songs in this file|Slow one|*Fast one"
        gtk_run "midibn-gtk song menu names" --open "$songs/names.mid" \
          --songs-check "Songs in this file|*Song 1|Same (song 2)|Same (song 3)|Rock_& Roll|A song with a name as long as a whole li…ot fit in a narrow window or on a phone"
        gtk_run "midibn-gtk song menu zip" --open "$songs/two.zip" --songs-check "Songs in this zip|a.mid  (1 KB)|*folder/pair.mid: Slow one|folder/pair.mid: Fast one|z.mid  (1 KB)" \
          --songs-choose 3 --songs-then "Songs in this zip|a.mid  (1 KB)|folder/pair.mid  (1 KB)|*z.mid  (1 KB)"
      else not_run "midibn-gtk song menu" "(the test files could not be written)"; fi
      rm -rf "$songs"
    fi
    # the Synth and FM pages are updated at the screen's rate by the shared live display (project decision of 12-07,
    # "UI drawings are supposed to have the same high refresh rate everywhere on all platforms"). Xvfb's frame clock
    # gives about 60 updates a second (about 234 in 4 s on 12-11); at least 100 in 4 s fails the old 2-4 per second timers
    # (8-16) while leaving room for a loaded machine.
    for page in synth fm; do
      start=$SECONDS
      log=$(mktemp)
      NO_AT_BRIDGE=1 GDK_BACKEND=x11 MIDIBN_LIVE_PAGE_LOG=1 timeout 120 xvfb-run -a -s "-screen 0 1920x1080x24" "$build/midibn-gtk" --strict --no-settings --show "$page" --auto-close-ms 4000 > "$log" 2>&1
      rc=$?
      updates=$(grep -oE 'LIVE-PAGE closed after [0-9]+' "$log" | tail -n 1 | grep -oE '[0-9]+$')
      [ $rc -eq 0 ] && [ "${updates:-0}" -ge 100 ] && ok=1 || ok=0
      printf '%-28s %s  %4d s  %s\n' "midibn-gtk $page page rate" "$([ $ok -eq 1 ] && echo PASS || echo FAIL)" $((SECONDS - start)) "${updates:-no} page updates in 4 s (exit $rc)"
      if [ $ok -ne 1 ]; then failures=$((failures + 1)); grep -E 'midibn-gtk:|CRITICAL|WARNING' "$log" | head -5 | cut -c1-200; fi
      rm -f "$log"
    done
    for check in midibn-gtk-common-tests midibn-gtk-scrub-tests midibn-gtk-workload-tests; do   # the number box's list and its drag
      [ -x "$build/$check" ] || continue
      start=$SECONDS
      log=$(mktemp)
      NO_AT_BRIDGE=1 GDK_BACKEND=x11 timeout 120 xvfb-run -a -s "-screen 0 1920x1080x24" "$build/$check" > "$log" 2>&1
      rc=$?
      printf '%-28s %s  %4d s  %s\n' "$check" "$([ $rc -eq 0 ] && echo PASS || echo FAIL)" $((SECONDS - start)) "$(tail -n 1 "$log" | cut -c1-110)"
      if [ $rc -ne 0 ]; then failures=$((failures + 1)); grep -E '^FAIL' "$log" | head -5 | cut -c1-200; fi
      rm -f "$log"
    done
  else
    not_run "midibn-gtk" "(midibn-gtk is not built or xvfb-run is not available)"
  fi
fi
if [ $failures -gt 0 ]; then
  if [ $notrun -gt 0 ]; then echo "LINUX-CHECK: FAIL ($failures; also $notrun NOT RUN)"; else echo "LINUX-CHECK: FAIL ($failures)"; fi
  exit 1
fi
if [ $notrun -gt 0 ]; then echo "LINUX-CHECK: ERROR ($notrun NOT RUN, nothing failed)"; exit 2; fi
echo "LINUX-CHECK: PASS"
exit 0
