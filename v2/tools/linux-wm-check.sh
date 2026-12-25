#!/bin/bash
# Window-manager check for the GTK player (project decision of 11-28).
# Runs the player under the real Xfce (xfwm4) and MATE (marco) window managers on an INVISIBLE X server (xvfb-run;
# nothing ever appears on a real screen), opens the main window and each window the player can show, and checks
# frame, size, minimum size, stacking and the player's own --smoke self-test; saves a screenshot of every step.
# Usage: v2/tools/linux-wm-check.sh [BUILD_DIR] [OUT_DIR] [xfwm4|marco]...
#   BUILD_DIR  CMake build directory holding midibn-gtk (default /root/build/midibn-wm/gcc; built there when missing)
#   OUT_DIR    where screenshots and the log go (default v2/out/linux-wm-check)
#   WMs        default both. Needs xvfb-run, dbus-run-session, xdotool, xwininfo, xprop, import (ImageMagick) and the
#              window-manager programs themselves; nothing is installed by this script.
# Ends with "LINUX-WM-CHECK: PASS", "FAIL" (it ran and found faults) or "ERROR" (a program or the build was missing) (exit 0 / 1 / 1). Output None, no MIDI port, no sound. Optional: run before
# Linux releases and after window changes; not part of linux-check.sh.
here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/../.." && pwd)
fixture=$repo/v2/harness/fixtures/routing-lanes.mid

if [ "$1" = --inner ]; then   # runs inside xvfb-run + dbus-run-session: DISPLAY is the invisible server
  wm=$2 build=$3 out=$4
  fails=0
  say() { echo "[$wm] $*"; }
  bad() { say "FAIL  $*"; fails=$((fails + 1)); }
  ok()  { say "ok    $*"; }
  mkdir -p "$out"
  if [ "$wm" = xfwm4 ]; then xfwm4 --compositor=off --replace > "$out/$wm-wm.log" 2>&1 &
  else "$wm" --replace > "$out/$wm-wm.log" 2>&1 &
  fi
  wmpid=$!
  sleep 2
  wid=$(xprop -root _NET_SUPPORTING_WM_CHECK | grep -o '0x[0-9a-f]*' | head -n 1)
  wmname=$(xprop -id "$wid" _NET_WM_NAME 2>/dev/null | cut -d'"' -f2)
  if [ -n "$wmname" ]; then ok "window manager is running: $wmname"; else bad "no window manager answered on the display"; fi
  shot() { import -window root "$out/$wm-$1.png" 2>/dev/null; }
  # scenario NAME [extra player arguments]
  scenario() {
    local name=$1; shift
    local log="$out/$wm-$name-player.log"
    NO_AT_BRIDGE=1 GDK_BACKEND=x11 "$build/midibn-gtk" --strict --open "$fixture" "$@" --auto-close-ms 25000 > "$log" 2>&1 &
    local pid=$!
    sleep 5
    if ! kill -0 $pid 2>/dev/null; then bad "$name: the player exited early (see $log)"; return; fi
    local n=0 id
    for id in $(xdotool search --pid $pid 2>/dev/null); do
      local map; map=$(xwininfo -id "$id" 2>/dev/null | awk '/Map State/{print $NF}')
      [ "$map" = IsViewable ] || continue
      local fe; fe=$(xprop -id "$id" _NET_FRAME_EXTENTS 2>/dev/null | grep -o '[0-9][0-9, ]*$' | tr -d ' ')
      [ -n "$fe" ] || continue   # child widgets have no frame extents
      n=$((n + 1))
      local title; title=$(xprop -id "$id" _NET_WM_NAME 2>/dev/null | cut -d'"' -f2)
      local x y w h
      read -r x y w h < <(xwininfo -id "$id" | awk '/Absolute upper-left X/{x=$NF}/Absolute upper-left Y/{y=$NF}/Width/{w=$NF}/Height/{h=$NF}END{print x,y,w,h}')
      local l r top bot
      IFS=, read -r l r top bot <<< "$fe"
      local mins mw mh
      mins=$(xprop -id "$id" WM_NORMAL_HINTS 2>/dev/null | grep -i 'program specified minimum size' | grep -o '[0-9]* by [0-9]*')
      mw=${mins%% by*}; mh=${mins##*by }
      say "      window '$title' client ${w}x${h} at $x,$y frame L/R/T/B=$fe min='${mins:-none}'"
      [ "${top:-0}" -gt 0 ] && ok "$name: '$title' has a title bar from the window manager" || bad "$name: '$title' has no title bar (frame extents '$fe')"
      if [ "$((x - l))" -ge 0 ] && [ "$((y - top))" -ge 0 ] && [ "$((x + w + r))" -le 1920 ] && [ "$((y + h + bot))" -le 1080 ]; then
        ok "$name: '$title' lies fully on the 1920x1080 screen"
      else bad "$name: '$title' reaches outside the screen ($x,$y ${w}x${h})"; fi
      if [ -n "$mins" ]; then
        if [ "$w" -ge "$mw" ] && [ "$h" -ge "$mh" ]; then ok "$name: '$title' is not below its minimum size $mins"; else bad "$name: '$title' ${w}x${h} is below its minimum $mins"; fi
      fi
      # ask for far less than any sensible size, then see what the window manager and the window keep
      xdotool windowsize "$id" 100 100 2>/dev/null; sleep 1
      local w2 h2
      read -r w2 h2 < <(xwininfo -id "$id" | awk '/Width/{w=$NF}/Height/{h=$NF}END{print w,h}')
      say "      asked for 100x100: kept ${w2}x${h2}"
      if [ -n "$mins" ] && { [ "$w2" -lt "$mw" ] || [ "$h2" -lt "$mh" ]; }; then bad "$name: '$title' shrank to ${w2}x${h2}, below its stated minimum $mins"; fi
      if [ -z "$mins" ] && [ "$w2" -lt 150 ]; then bad "$name: '$title' can be shrunk to ${w2}x${h2}: no minimum size is stated or kept"; fi
      if [ -n "$mins" ] && { [ "$mw" -lt 300 ] || [ "$mh" -lt 200 ]; }; then say "NOTE  $name: '$title' stated minimum $mins is very small; the content is clipped or squeezed at it (see $wm-$name-shrunk-$n.png); a layout question, not a failure"; fi
      shot "$name-shrunk-$n"
      xdotool windowsize "$id" "$w" "$h" 2>/dev/null; sleep 1
    done
    shot "$name"
    if [ $n -ge 1 ]; then ok "$name: $n framed window(s) seen"; else bad "$name: no framed window seen"; fi
    if [ $n -ge 2 ]; then   # a dialog or second window must be stacked above the others of this program, and nothing foreign above
      local stack top_pid
      stack=$(xprop -root _NET_CLIENT_LIST_STACKING | grep -o '0x[0-9a-f]*' | tail -n 1)
      top_pid=$(xprop -id "$stack" _NET_WM_PID 2>/dev/null | grep -o '[0-9]*$')
      if [ "$top_pid" = "$pid" ]; then ok "$name: the topmost window is the player's"; else bad "$name: another program's window is above the player's"; fi
    fi
    kill $pid 2>/dev/null; wait $pid 2>/dev/null
    if grep -qE 'CRITICAL|Gtk-WARNING|Gdk-WARNING' "$log"; then bad "$name: GTK warnings in the player log: $(grep -E 'CRITICAL|WARNING' "$log" | head -2 | cut -c1-120 | tr '\n' '|')"; fi
  }
  scenario main
  for s in about help analysis channels routing synth; do scenario "$s" --show "$s"; done
  # the player's own scripted self-test (it closes itself) under this window manager
  if NO_AT_BRIDGE=1 GDK_BACKEND=x11 timeout 120 "$build/midibn-gtk" --strict --smoke --open "$repo/v2/harness/fixtures/models-dense.mid" > "$out/$wm-smoke.log" 2>&1 && grep -q '^SMOKE PASS' "$out/$wm-smoke.log"; then
    ok "self-test (--smoke) passes under $wmname"
  else bad "self-test (--smoke) failed under $wmname (see $out/$wm-smoke.log)"; fi
  kill $wmpid 2>/dev/null
  say "RESULT $([ $fails -eq 0 ] && echo PASS || echo FAIL) ($fails failures)"
  [ $fails -eq 0 ]
  exit
fi

build=${1:-/root/build/midibn-wm/gcc}
out=${2:-$repo/v2/out/linux-wm-check}
shift 2 2>/dev/null
wms=("$@"); [ ${#wms[@]} -eq 0 ] && wms=(xfwm4 marco)
for tool in xvfb-run dbus-run-session xdotool xwininfo xprop import "${wms[@]}"; do
  command -v "$tool" > /dev/null || { echo "LINUX-WM-CHECK: ERROR (missing program: $tool)"; exit 1; }
done
if [ ! -x "$build/midibn-gtk" ]; then
  nice -n 19 cmake -S "$repo/v2" -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=g++ > /dev/null &&
  nice -n 19 cmake --build "$build" --target midibn-gtk > /dev/null || { echo "LINUX-WM-CHECK: ERROR (build)"; exit 1; }
fi
mkdir -p "$out"
status=0
for wm in "${wms[@]}"; do
  # the window manager and the player run only on the invisible server, inside one xvfb-run session
  NO_AT_BRIDGE=1 GDK_BACKEND=x11 timeout 300 xvfb-run -a -s "-screen 0 1920x1080x24" dbus-run-session -- bash "$here/linux-wm-check.sh" --inner "$wm" "$build" "$out" | tee -a "$out/log.txt"
  if [ "${PIPESTATUS[0]}" -eq 0 ]; then echo "$wm: PASS"; else echo "$wm: FAIL"; status=1; fi
done
if [ $status -eq 0 ]; then echo "LINUX-WM-CHECK: PASS"; else echo "LINUX-WM-CHECK: FAIL"; fi
exit $status
