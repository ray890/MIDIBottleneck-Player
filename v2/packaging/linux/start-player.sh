#!/bin/bash
# Starts the MIDIBottleneck Player. A MIDI file given on the command line is loaded (for example from the file manager).
# Run it from anywhere; it finds the program next to itself.
here=$(dirname "$(readlink -f "$0")")
player="$here/bin/midibn-gtk"
# The folder is on a drive that cannot run programs: offer to copy it to the home folder and start the copy from there.
# Returns (status 1) when no copy was made, so the caller shows the plain message; an existing folder is never overwritten.
offer_copy_and_start() {
  [ -z "${MIDIBN_COPIED:-}" ] || return 1
  [ -n "${HOME:-}" ] && [ -d "$HOME" ] || return 1
  local name target n note need free ans q gui=""
  name=$(basename "$here"); target="$HOME/$name"; n=2
  while [ -e "$target" ]; do target="$HOME/$name-$n"; n=$((n + 1)); done
  note=""
  [ "$target" = "$HOME/$name" ] || note=" (A folder named \"$HOME/$name\" already exists; it is left as it is.)"
  if [ -n "${DISPLAY:-}${WAYLAND_DISPLAY:-}" ]; then
    if command -v zenity > /dev/null 2>&1; then gui=zenity; elif command -v kdialog > /dev/null 2>&1; then gui=kdialog; fi
  fi
  need=$(du -sk "$here" 2>/dev/null | cut -f1)
  free=$(df -Pk "$HOME" 2>/dev/null | awk 'NR==2 {print $4}')
  case "$need$free" in *[!0-9]*|"") need=""; free="" ;; esac
  if [ -n "$need" ] && [ "$free" -lt $((need + need / 10 + 1024)) ]; then
    echo "There is not enough free space in your home folder to copy this folder: it needs about $((need / 1024 + 1)) MB and $((free / 1024)) MB are free. Free some space, or copy the folder to another drive that can run programs, and start it again." >&2
    return 1
  fi
  q="This folder is on a drive that cannot run programs (for example a USB stick). Copy the whole folder (about $((${need:-0} / 1024 + 1)) MB) to $target and start it from there? The original is not changed.$note"
  if [ -t 0 ]; then
    printf '%s [y/n] ' "$q" >&2
    read -r ans || ans=n
  elif [ "$gui" = zenity ]; then
    zenity --question --no-wrap --text="$q" 2>/dev/null && ans=y || ans=n
  elif [ "$gui" = kdialog ]; then
    kdialog --yesno "$q" 2>/dev/null && ans=y || ans=n
  else
    return 1
  fi
  case "$ans" in y|Y|yes|Yes|YES) ;; *) echo "Nothing was copied." >&2; return 1 ;; esac
  # mkdir fails if the folder appeared meanwhile: then it is not ours and must not be removed
  if ! mkdir "$target" 2>/dev/null; then
    echo "Could not make $target; nothing was copied. Copy the folder yourself and start it from there." >&2
    return 1
  fi
  if ! cp -R "$here/." "$target/"; then
    rm -rf "$target"
    echo "Copying to $target failed and nothing was left behind. Copy the folder yourself and start it from there." >&2
    return 1
  fi
  chmod +x "$target/bin/midibn-gtk" "$target"/*.sh 2>/dev/null
  echo "Copied the whole folder from $here to $target. The original was not changed. Starting the copy now; next time start it from $target." >&2
  MIDIBN_COPIED=1 exec bash "$target/$(basename "$(readlink -f "$0")")" "$@"
}
if [ ! -f "$player" ]; then
  echo "The program was not found at: $player" >&2
  echo "Unpack the whole .tar.gz again and run this script from the unpacked folder." >&2
  exit 1
fi
[ -x "$player" ] || chmod +x "$player" 2>/dev/null
# A USB stick formatted for Windows (FAT32/exFAT) cannot mark a file as a program: the chmod above then does nothing.
if [ ! -x "$player" ]; then
  offer_copy_and_start "$@"
  echo "This folder is on a drive that cannot run programs (for example a USB stick)." >&2
  echo "Copy the whole folder to your home folder (for example Documents) and start it from there." >&2
  exit 1
fi
if [ -z "${DISPLAY:-}" ] && [ -z "${WAYLAND_DISPLAY:-}" ]; then
  echo "There is no desktop to open the window on (neither DISPLAY nor WAYLAND_DISPLAY is set)." >&2
  echo "Start this script from a terminal inside your desktop session." >&2
  exit 1
fi
# A library the player needs but the computer lacks shows up as "not found" here; say so in plain words.
if command -v ldd > /dev/null 2>&1; then
  missing=$(ldd "$player" 2>/dev/null | sed -n 's/^[[:space:]]*\(.*\) => not found.*/\1/p' | tr '\n' ' ')
  if [ -n "$missing" ]; then
    echo "The player cannot start because this computer lacks: $missing" >&2
    echo "The player needs GTK 3 and the ALSA library; normal desktop installs have both." >&2
    echo "Details: install the packages that provide the libraries named above (on Debian/Ubuntu: libgtk-3-0 and libasound2)." >&2
    exit 1
  fi
fi
echo "The player is starting. This terminal stays busy until you close the player; open a new terminal window for other commands."
exec "$player" "$@"
