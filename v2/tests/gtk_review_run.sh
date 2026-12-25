#!/bin/bash
# Builds the GTK player from source archives and runs the review's checks (gtk_review_check, gtk_review2_check, gtk_review4_check, gtk_review5_check) under Xvfb. No MIDI port, no sound device.
# Use (WSL): gtk_review_run.sh WORK_FOLDER "before after" ["label"]   WORK_FOLDER holds before.tar and after.tar (git archive of v2, LF line ends).
# Build folder: /root/build/linpatch, or GTK_BUILD (yours to delete). Every part is about 5 minutes at the first build.
# Exit code: 0 every check as wanted (the ones without a MIDI file must say NOT RUN), 1 a check failed, 2 something could not run or no check has
# that label. The part named "before" is the old program, where failures are expected: its lines are shown and not counted.
set -u
here=${1:-}; parts=${2:-before after}; only=${3:-}; tests=$(cd "$(dirname "$0")" && pwd); b=${GTK_BUILD:-/root/build/linpatch}; failed=0; stuck=0; ran=0
[ -d "$here" ] || { echo "ERROR: no work folder"; exit 2; }
for part in $parts; do [ -f "$here/$part.tar" ] || { echo "ERROR: no source archive $here/$part.tar"; exit 2; }; done
[ -f "$tests/gtk_review2_check.cpp" ] || { echo "ERROR: no check source in $tests"; exit 2; }
exec > >(tee -a "$here/run.log") 2>&1
stop() { echo "ERROR: $1"; sleep 1; exit 2; }
mkdir -p $b/src $b/loc $b/new $b/bin
[ -d $b/loc/de_DE.UTF-8 ] || localedef -i de_DE -f UTF-8 $b/loc/de_DE.UTF-8 || stop "no German locale"
build() {   # only files whose content changed get a new time, so make rebuilds only those
  rm -rf "$b/new" && mkdir -p $b/new && tar -xf "$here/$1.tar" -C $b/new || stop archive
  mkdir -p $b/new/v2/out; cp "$tests"/gtk_review*_check.cpp $b/new/v2/tests/ && sed -i 's/\r$//' $b/new/v2/tests/gtk_review*_check.cpp
  rsync -rc --delete $b/new/ $b/src/ || stop copy
  [ -f $b/obj/Makefile ] || cmake -S $b/src/v2 -B $b/obj -DCMAKE_BUILD_TYPE=Release > $b/cmake.log 2>&1 || { grep -vE "^-- " $b/cmake.log | head -12; stop cmake; }
  timeout 500 taskset -c 0-7 nice -n 19 cmake --build $b/obj --target midibn-gtk -- -j"${GTK_JOBS:-4}" > $b/build.log 2>&1 || { grep -E "error|Error" $b/build.log | head -15 | cut -c1-300; stop "build $1 (run again to carry on)"; }
  echo "built $1: $(grep -c 'Building' $b/build.log) files, $(grep -c 'warning:' $b/build.log) warnings"; grep 'warning:' $b/build.log | head -5
  mkdir -p "$b/bin/$1"
  local flags t; flags=$(grep -hE '^CXX_(FLAGS|DEFINES|INCLUDES)' $b/obj/CMakeFiles/midibn-gtk.dir/flags.make | sed 's/^[A-Z_]* = //' | tr '\n' ' ')
  for t in gtk_review_check gtk_review2_check gtk_review4_check gtk_review5_check; do
    eval nice -n 19 g++ $flags -I$b/src/v2/platform/android/synth -c $b/src/v2/tests/$t.cpp -o $b/$t.o 2> $b/compile.txt || { grep error $b/compile.txt | head -12 | cut -c1-300; stop "compile $t"; }
    (cd $b/obj && eval "$(sed -e "s# CMakeFiles/midibn-gtk.dir/frontends/gtk/main.cpp.o# $b/$t.o#" -e "s# -o midibn-gtk # -o $b/bin/$1/$t.new #" CMakeFiles/midibn-gtk.dir/link.txt) -Wl,--no-as-needed -lX11 -ldl") || stop "link $t"
    mv "$b/bin/$1/$t.new" "$b/bin/$1/$t" || stop "no $t for $1"
  done
}
run() {   # label, part, program, environment, check, file, screen
  [ -z "$only" ] || [[ "$1" == $only* ]] || return 0
  local o rc pics; pics=$here/pictures-$2/$(echo "$1" | tr -c 'a-zA-Z0-9\n' '-'); mkdir -p "$pics"
  o=$(env NO_AT_BRIDGE=1 GDK_BACKEND=x11 REVGTK_PICTURES="$pics" MIDIBN_SYNTHS_INI=$b/synths.ini $4 timeout 60 xvfb-run -a -s "-screen 0 ${7:-1920x1080}x24" $b/bin/$2/$3 $5 $6 2>$b/err.txt); rc=$?
  local want=0 note=; [[ "${6:-}" != /nofile.mid ]] || want=2
  ran=$((ran + 1))
  if [ $rc != $want ]; then
    case $rc in 2|3|124|126|127|137) note=" COULD NOT RUN";; *) note=" FAILED";; esac   # (3: xvfb-run without its screen)
    [ $want = 0 ] || note=" FAILED (wanted $want)"
    if [ "$2" = before ]; then note="$note, not counted"; elif [ "$note" = " COULD NOT RUN" ]; then stuck=$((stuck + 1)); else failed=$((failed + 1)); fi
  fi
  echo "[$1] $2 rc=$rc$note $(echo "$o" | grep -E 'REVGTK|tint')"
  grep -E "Theme parsing|Gtk-|terminate|assert" $b/err.txt | cut -c1-200 | sed -E 's/\(?[a-z0-9_-]+:[0-9]+\)?:? *//; s/[0-9:.]{8,}//' | sort | uniq -c | head -3
  rmdir "$pics" 2>/dev/null
}
f=$b/src/v2/harness/fixtures/models-dense.mid; one=gtk_review_check; two=gtk_review2_check; four=gtk_review4_check; five=gtk_review5_check; de="LOCPATH=$b/loc LC_ALL=de_DE.UTF-8"; dark="GTK_THEME=Adwaita:dark"; light="GTK_THEME=Adwaita"
checks() {
  run "colours light" $1 $two "$light" colours $f
  run "colours dark" $1 $two "$dark" colours $f
  run "FM fit low screen" $1 $two "$light" fit "" 1366x768
  run "FM fit tall light" $1 $two "$light" fit ""
  run "FM fit tall dark" $1 $two "$dark" fit ""
  run "Analysis second monitor" $1 $two "A=1" place $f 4480x1080
  run "Analysis no primary" $1 $two "A=1" nomon $f
  run "timeline page step" $1 $two "A=1" trough $f
  run "box Up key" $1 $two "A=1" boxkeys ""
  run "Channels close" $1 $two "A=1" chanclose $f
  run "REV4 double click" $1 $two "$light" chanclick $f
  run "REV4 select" $1 $two "$light" chanselect $f
  run "REV4 select dark" $1 $two "$dark" chanselect $f
  run "REV5 range" $1 $two "$light" chanrange $f
  run "REV5 graph font" $1 $two "$light" graphfont ""
  run "REV5 graph font 200" $1 $two "GDK_SCALE=2" graphfont ""
  run "REV5 graph" $1 $two "$light" sharp $f
  run "REV5 no file" $1 $two "A=1" chanrange /nofile.mid
  run "REV4 heading" $1 $two "$light" chanhead $f 1366x768
  run "REV4 size kept" $1 $two "$light" chansize $f
  run "REV4 file name" $1 $two "A=1" badname $f
  run "REV4 help size" $1 $two "A=1" helpsize "" 1366x768
  run "REV4 no file" $1 $two "A=1" chanclick /nofile.mid
  run "REV6 limit" $1 $two "$light" limit ""
  run "REV6 tips" $1 $two "A=1" tips ""
  run "REV6 bank name" $1 $two "A=1" badbank ""
  run "REV6 number pad" $1 $two "A=1" numpad $f
  run "REV7 reset without sound" $1 $two "A=1" reset $f
  run "REV7 digits only" $1 $two "A=1" digits ""
  run "REV7 delay 40 ms" $1 $two "A=1" delay ""
  run "REV7 two Players synth" $1 $two "A=1" twosynth ""
  run "REV7 two Players settings" $1 $two "A=1" twosettings ""
  run "LINWIN refused synth save" $1 $two "A=1" stallsynth ""
  run "REV7 no file" $1 $two "A=1" reset /nofile.mid
  run "REV6 no file" $1 $two "A=1" numpad /nofile.mid
  run "queue row" $1 $one "A=1" rows $f
  run "pressure text" $1 $one "A=1" pressure $f
  run "width shadows" $1 $one "GTK_CSD=1 REVGTK_COMPOSITE=1" width ""
  run "width normal" $1 $one "GTK_CSD=0" width ""
  run "note light" $1 $two "$light" note $f
  run "graph 100" $1 $two "GDK_SCALE=1" sharp $f
  run "graph 200" $1 $two "GDK_SCALE=2" sharp $f
  run "touchpad" $1 $two "A=1" swipe $f
  run "routing light" $1 $two "$light" routing $f
  run "routing dark" $1 $two "$dark" routing $f
  run "FM texts" $1 $two "A=1" fmtexts ""
  run "FM height" $1 $two "A=1" height ""
  run "scale 1,5" $1 $one "$de" scale ""
  run "speed menu" $1 $one "A=1" speed $f
  run "step 1,5" $1 $two "$de" step ""
  run "sfz 1,5" $1 $two "$de" sfz ""
  run "custom limit" $1 $two "A=1" custom ""
  run "untick limits" $1 $two "A=1" untick ""
  run "slow soundfont" $1 $two "A=1" slowbank $f
  run "CLIP light" $1 $two "$light" dark ""
  run "CLIP dark" $1 $two "$dark" dark ""
  run "FM Escape" $1 $two "A=1" escape ""
  run "drop in question" $1 $two "A=1" drop $f
  for c in drops custom divider typing details windows export small; do run "LINREST $c" $1 $four "$light" $c $f; done   # real drags, clicks and keys (XTest)
  run "LINREST FM 640x480" $1 $four "$light" fmtabs $f 640x480
  run "LINREST FM 150 % on 800x600" $1 $four "$light REVGTK_SCALE=150" fmtabs $f 800x600
  run "LINREST Analysis 640x480" $1 $four "$light" small $f 640x480
  run "LINREST Analysis 150 % on 800x600" $1 $four "$light REVGTK_SCALE=150" small $f 800x600
  run "LINREST small screen" $1 $four "$light" look $f 640x480
  run "LINREST no file" $1 $four "A=1" fmtabs /nofile.mid
  for c in stats order setkeys boxes songvalues; do run "LINREST5 $c" $1 $five "$light" $c $f; done
  run "LINREST5 boxes dark" $1 $five "$dark" boxes $f
  run "LINREST5 order 640x480" $1 $five "$light" order $f 640x480
  run "LINREST5 tabs dark" $1 $four "$dark" small $f 640x480
  run "LINREST5 tabs 50 %" $1 $four "$light REVGTK_SCALE=50" small $f 640x480
  run "LINREST5 tabs 200 %" $1 $four "$light REVGTK_SCALE=200" small $f 1024x768
  for c in cancel first; do run "LINANA $c" $1 $five "$light" $c $f; done
  run "LINANA cancel 200 %" $1 $five "$light REVGTK_SCALE=200" cancel $f
  run "LINANA boxes 200 %" $1 $five "$light REVGTK_SCALE=200" boxes $f
  run "LINANA no file" $1 $five "A=1" cancel /nofile.mid
  run "LINREST5 no file" $1 $five "A=1" stats /nofile.mid
  run "missing file" $1 $two "A=1" colours /nofile.mid
}
for part in $parts; do echo "== $part $(date +%H:%M)"; build $part; checks $part; done
[ $ran -gt 0 ] || stop "no check has a label that begins with '$only'"
echo "DONE $(date +%H:%M): $ran run, $failed failed, $stuck could not run"; sleep 1
[ $failed = 0 ] || exit 1
[ $stuck = 0 ] || exit 2
