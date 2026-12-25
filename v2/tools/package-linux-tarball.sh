#!/bin/bash
# Linux user tarball (Milestone 8, "Packaging for users"): the GTK player, a start script, the menu entry file, the icons,
# a short README, the licence and the third-party notices, packed as MIDIBottleneck-Player-<version>-linux-x86_64.tar.gz.
# Only standard tools (cmake, ninja, g++, tar, sha256sum, objdump). No synthesizer, no soundfont, no AppImage tool.
#
# One command, from Windows:  wsl -d Ubuntu-22.04 -u root -- bash /mnt/<drive>/<path of your checkout>/v2/tools/package-linux-tarball.sh [VERSION]
# VERSION defaults to 3.0.0 (the version of the Windows release, 3.0.0.0 in midibn-win32.rc and its About box).
#
# Output (default: v2/out/packages/linux-player in the checkout, folder clean-up; MIDIBN_PKG_OUT overrides): the .tar.gz and a .sha256 file.
# The build tree goes in the Linux file system: $MIDIBN_PKG_BUILD (default /root/build/linux-tarball/build when /root is
# writable, else ~/.cache/midibn-tarball-build). The source files of the package are in v2/packaging/linux/.
set -u
repo=$(cd "$(dirname "$0")/../.." && pwd)
version=${1:-${MIDIBN_VERSION:-3.0.0}}
build=${MIDIBN_PKG_BUILD:-$([ -d /root ] && [ -w /root ] && echo /root/build/linux-tarball/build || echo "$HOME/.cache/midibn-tarball-build")}
outdir=${MIDIBN_PKG_OUT:-$repo/v2/out/packages/linux-player}
name=MIDIBottleneck-Player-$version-linux-x86_64
stage=$(dirname "$build")/stage
top=$stage/$name
src=$repo/v2/packaging/linux
log=$(dirname "$build")/tarball.log
fail() { echo "TARBALL FAILED: $*" >&2; exit 1; }
mkdir -p "$build" "$outdir" "$stage" || exit 2
when=$(bash "$src/commit-time.sh" "$repo") || fail "no time for the files of the package"
rm -rf "$top"; mkdir -p "$top/bin" "$top/icons" || exit 2

echo "[1/4] configure + build the player (Release, static libstdc++/libgcc) in $build"
cmake -S "$repo/v2" -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=g++ -DMIDIBN_PORTABLE_LINUX=ON > "$log" 2>&1 || { tail -20 "$log"; fail "cmake"; }
cmake --build "$build" --target midibn-gtk >> "$log" 2>&1 || { tail -30 "$log"; fail "build (is libgtk-3-dev and libasound2-dev installed?)"; }
[ -x "$build/midibn-gtk" ] || fail "midibn-gtk was not built"

echo "[2/4] collect files"
cp "$build/midibn-gtk" "$top/bin/midibn-gtk" || fail "copy program"
strip "$top/bin/midibn-gtk" || fail "strip"
for f in start-player.sh install-desktop-entry.sh midibn-gtk.desktop.in THIRD-PARTY-NOTICES.txt; do
  [ -f "$src/$f" ] || fail "missing $src/$f"
  tr -d '\r' < "$src/$f" > "$top/$f" || fail "copy $f"     # the sources are LF; this guards against a CRLF checkout
done
# The 50 % pixel font, added to this program only at start (gtk_util.cpp); made by v2/tools/make-pixel-font-ttf.py.
mkdir -p "$top/fonts" || fail "fonts folder"
for f in midibn-pixel.ttf midibn-pixel-mono.ttf; do cp "$repo/v2/assets/pixel-font/$f" "$top/fonts/$f" || fail "copy font $f"; done
for s in 48 128 256; do cp "$src/icons/midibottleneck-player-$s.png" "$top/icons/" || fail "copy icon $s"; done
cp "$repo/LICENSE" "$top/LICENSE" || fail "copy LICENSE"
# Licence texts of the built-in synth (Sonivox, Apache 2.0), compiled into the player.
mkdir -p "$top/licences" || fail "licences folder"
fe="$repo/v2/third_party/fm-engine"
cp "$repo/LICENSE" "$top/licences/COPYING.txt" \
  && cp "$fe/THIRD-PARTY-LICENSES.md" "$top/licences/FM-engine-THIRD-PARTY-LICENSES.md" \
  && cp "$repo/v2/android/third_party/sonivox/NOTICE" "$top/licences/Sonivox-NOTICE.txt" \
  && cp "$repo/v2/android/third_party/sonivox/LICENSE-Apache-2.0.txt" "$top/licences/Apache-2.0.txt" \
  && cp "$repo/v2/third_party/dr_libs/LICENSE-dr_flac.txt" "$top/licences/dr_flac-licence.txt" \
  && cp "$fe/LICENSE-DMXOPL.txt" "$top/licences/DMXOPL-MIT.txt" \
  && cp "$fe/LICENSE-Apogee-GPL-2.0.txt" "$top/licences/Apogee-Sound-System-GPL-2.0.txt" \
  && cp "$fe/LICENSE-M-VAVE-FM1-Open.md" "$top/licences/M-VAVE-FM1-Open-licence.md" \
  && cp "$fe/engine-gen/CREDITS-DMXOPL.md" "$top/licences/DMXOPL-credits.md" \
  || fail "copy FM licence files"
chmod 644 "$top/licences/"*
chmod 755 "$top/bin/midibn-gtk" "$top/start-player.sh" "$top/install-desktop-entry.sh"
chmod 644 "$top/fonts/"*.ttf "$top/midibn-gtk.desktop.in" "$top/THIRD-PARTY-NOTICES.txt" "$top/LICENSE" "$top/icons/"*.png

echo "[3/4] scan symbol versions and libraries"
glibc=$(objdump -T "$top/bin/midibn-gtk" | grep -o 'GLIBC_[0-9.]*' | sed 's/GLIBC_//' | sort -uV | tail -n 1)
[ -n "$glibc" ] || fail "no GLIBC version found"
cxxleft=$(objdump -T "$top/bin/midibn-gtk" | grep -cE 'GLIBCXX_|CXXABI_|GCC_[0-9]')
[ "$cxxleft" = 0 ] || fail "the program still needs libstdc++/libgcc symbols ($cxxleft): not statically linked"
needed=$(readelf -d "$top/bin/midibn-gtk" | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p' | sort -u | tr '\n' ' ')
echo "      highest GLIBC symbol version: $glibc"
echo "      shared libraries needed: $needed"
[ "$(printf '%s\n%s\n' "$glibc" 2.34 | sort -V | tail -n 1)" = 2.34 ] || echo "      NOTE: the glibc floor is now $glibc (the README says it); the agreed floor was 2.34"

cat > "$top/README.txt" <<EOF
MIDIBOTTLENECK PLAYER $version - LINUX
==========================================
MIDIBottleneck Player plays MIDI files and shows what happens when a very dense file meets an
output that can only take so many messages per second. For sound, choose "Built-in synth (Sonivox)"
or "Built-in synth (FM)" in the player's output list (both play through your sound card), or start a
software synthesizer (for example Qsynth or FluidSynth) or connect a MIDI device and choose its port
in that list.

FIRST FIVE MINUTES
  1. Copy the whole folder to your home folder (for example Documents). A USB stick made for Windows
     does not let programs run; start-player.sh then offers to copy the folder to your home folder for you
     (answer y, or click Yes in the box) and starts the copy; an existing folder is never overwritten.
  2. Right-click inside the copied folder and choose "Open in Terminal"
     (or open a terminal and go there:  cd ~/Documents/$name).
  3. Type:   bash start-player.sh
  4. This terminal now belongs to the player until you close it. For anything else, open a new terminal window.
  5. The menu is the button with three bars at the top right of the window (About, Help, Application scale and
     the playback options). F1 opens the Help.
  6. For sound, choose "Built-in synth (Sonivox)" or "Built-in synth (FM)" in the MIDI output list.

START IT (the same, in short)
  1. Unpack:   tar -xzf $name.tar.gz
  2. Start:    bash $name/start-player.sh
     (or double-click start-player.sh in your file manager, if it offers "Run").
  A MIDI file can be given too:  bash start-player.sh "my song.mid"

IF IT DOES NOT START
  - "This folder is on a drive that cannot run programs": answer y when the script offers to copy the folder to your home folder
    (or copy it yourself) and start it from there.
  - "this computer lacks ...": install the library it names with your package manager.
  - "There is no desktop to open the window on": start the script from a terminal inside your desktop session.
  If you report a problem, please send the text the terminal showed, the output of  cat /etc/os-release
  and what you heard.

KEEP THE SETTINGS IN THE FOLDER (optional, for example on a USB stick)
  The program needs no installation. Normally it remembers its settings in ~/.config/midibottleneck.
  To keep them inside the program folder instead, create an empty file named
  "MIDIBottleneck Player.ini" in the main folder, next to start-player.sh
  (for example:  touch "$name/MIDIBottleneck Player.ini"). Next to the program file in the
  bin folder works too.
  Delete that file to go back to the normal place. The menu entry below is optional.

ADD IT TO THE APPLICATION MENU (optional, for your own user only)
  In the unpacked folder:   bash install-desktop-entry.sh
  This copies a menu entry into ~/.local/share/applications and the icons into
  ~/.local/share/icons. Afterwards "MIDIBottleneck Player" is in your menu, and a MIDI file
  can be opened with it from the file manager ("Open With"). Keep this program folder where it
  is: the menu entry points to it. If you move the folder, run the script again.

REMOVE IT AGAIN
  Menu entry and icons:   bash install-desktop-entry.sh --remove
  The program:            delete the unpacked folder.
  Remembered settings (if you want them gone too): delete the folder ~/.config/midibottleneck
  (or the file "MIDIBottleneck Player.ini", if you made one).
  Nothing else was installed, and nothing needs administrator rights.

WHAT YOUR COMPUTER NEEDS
  64-bit Linux (x86-64) with a desktop, GTK 3 and the ALSA library (normal desktop installs have
  both), and glibc $glibc or newer. glibc $glibc means roughly Ubuntu 22.04, Linux Mint 21,
  Debian 12, Fedora 35, RHEL/Alma/Rocky 9 or newer. Ubuntu 20.04 and Debian 11 are too old.
  To see your version:  ldd --version
  If the player says a library is missing, the message names it; install it with your package manager.

WHAT IS IN THIS FOLDER
  bin/midibn-gtk                the player
  start-player.sh               starts it
  install-desktop-entry.sh      adds / removes the menu entry for your user
  midibn-gtk.desktop.in         the menu entry (the script above fills in the folder)
  fonts/                        the small pixel font the player uses at the 50 % Application scale (used by the player only; nothing is installed)
  icons/                        the program icon in three sizes
  LICENSE                       GNU General Public License version 3 (the program is free software)
  licences/                     the licence texts of the built-in synths (Sonivox; dr_flac; the FM synth: its engine, DMXOPL, Apogee)
  THIRD-PARTY-NOTICES.txt       what else is included or used
  Source code: https://github.com/ray890/MIDIBottleneck-Player

INCLUDED: the built-in synths (Sonivox with its own small sound set, and the FM synthesizer with its public sound sets). NOT INCLUDED: no other
synthesizer, no soundfont and no MIDI driver; a soundfont or sound bank of your own (.sf2, .sfz or .dls) can be opened with the
"Open soundfont..." button on the Sonivox synth's page.
EOF

echo "[4/4] pack"
rm -f "$outdir/$name.tar.gz" "$outdir/$name.tar.gz.sha256"
# Fixed times and permissions, and no time in the gzip header: two packages of one commit are the same file.
( set -o pipefail; tar -C "$stage" --owner=0 --group=0 --numeric-owner --mode=u=rwX,go=rX --mtime="@$when" --sort=name --format=gnu -cf - "$name" | gzip -n > "$outdir/$name.tar.gz" ) || fail "tar"
( cd "$outdir" && sha256sum "$name.tar.gz" > "$name.tar.gz.sha256" )
echo "TARBALL OK: $outdir/$name.tar.gz  ($(du -h "$outdir/$name.tar.gz" | cut -f1) packed, $(du -sh "$top" | cut -f1) unpacked)"
cat "$outdir/$name.tar.gz.sha256"
echo "highest GLIBC: $glibc"
