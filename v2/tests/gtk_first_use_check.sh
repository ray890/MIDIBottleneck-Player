#!/bin/bash
# the first line of the GTK player's window at its usual size, started as a user starts it (settings on, no switches).
# Use (WSL): NO_AT_BRIDGE=1 GDK_BACKEND=x11 xvfb-run -a -s "-screen 0 1366x768x24" bash gtk_first_use_check.sh PROGRAM [PICTURE_FOLDER]
# It refuses to run outside xvfb-run. Needs xdotool and ImageMagick. No sound, no MIDI port, a HOME of its own.
# A settings note or a list of repairs must not make the window wider than it is without one, and nothing is printed to the terminal.
# Exit code: 0 all as wanted, 1 a check failed, 2 something could not run.
P=${1:-}; O=${2:-}
[ -x "$P" ] || { echo "ERROR: no program at '$P'"; exit 2; }
case ${XAUTHORITY:-} in */xvfb-run.*) ;; *) echo "ERROR: start it with xvfb-run"; exit 2 ;; esac
for t in xdotool import; do command -v "$t" > /dev/null || { echo "ERROR: $t is missing"; exit 2; }; done
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
unset WAYLAND_DISPLAY; export GDK_BACKEND=x11 NO_AT_BRIDGE=1 PULSE_SERVER=unix:/nonexistent
failed=0; base=
hex() { printf "$(printf '%s' "$1" | sed 's/ //g; s/../\\x&/g')"; }
look() {   # name [song]: starts the player, reads the window's size and what was printed, closes it
  local name=$1 pid win size printed; shift
  HOME="$T/$name" XDG_CONFIG_HOME="$T/$name/config" timeout --kill-after=5 60 "$P" "$@" > "$T/$name.log" 2>&1 & pid=$!
  sleep 4; win=$(xdotool search --onlyvisible --name '^MIDIBottleneck Player$' 2> /dev/null | head -1)
  [ -n "$win" ] || { echo "ERROR: $name: no window"; head -3 "$T/$name.log"; kill $pid; exit 2; }
  size=$(xdotool getwindowgeometry "$win" | sed -n 's/.*Geometry: //p')
  [ -n "$O" ] && mkdir -p "$O" && import -window root "$O/$name.png"
  kill $pid; wait $pid; printed=$(grep -c . "$T/$name.log")
  [ -n "$base" ] || base=${size%x*}
  local word=PASS; { [ "${size%x*}" -le "$base" ] && [ "$printed" = 0 ]; } || { word=FAIL; failed=1; }
  echo "$word $name: window $size (without a note $base wide), $printed lines printed"
}
mkdir -p "$T/fresh" "$T/damaged-settings/config/midibottleneck" "$T/newer-settings/config/midibottleneck" "$T/repaired-song"
echo 'only some text' > "$T/damaged-settings/config/midibottleneck/settings.ini"
echo 'format=99' > "$T/newer-settings/config/midibottleneck/settings.ini"
# format 1, 4 tracks announced: one with a value above 127, one without its end, an unknown section; the last is cut short, one is missing
hex '4d54686400000006 0001 0004 01e0  4d54726b 0000000c 00903c50 81703cff 00ff2f00  4d54726b 00000008 00913c50 81703c00  58585858 00000002 0000  4d54726b 00000040 00923c50 8170' > "$T/repaired-song-with-a-name.mid"
look fresh; look damaged-settings; look newer-settings; look repaired-song "$T/repaired-song-with-a-name.mid"
[ $failed = 0 ] && echo "RESULT PASS" || echo "RESULT FAIL"
exit $failed
