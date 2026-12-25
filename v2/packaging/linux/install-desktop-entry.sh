#!/bin/bash
# Adds "MIDIBottleneck Player" to the application menu for the current user only (nothing outside your home folder is touched).
#   bash install-desktop-entry.sh            add the menu entry and the icons
#   bash install-desktop-entry.sh --remove   take them away again
# The program stays where it is: if you move or delete this folder, run this script again from the new place (or with --remove).
set -u
here=$(dirname "$(readlink -f "$0")")
data=${XDG_DATA_HOME:-$HOME/.local/share}
apps=$data/applications
icons=$data/icons/hicolor
entry=$apps/midibn-gtk.desktop
sizes="48 128 256"

refresh_caches() {
  command -v update-desktop-database > /dev/null 2>&1 && update-desktop-database "$apps" 2>/dev/null
  command -v gtk-update-icon-cache > /dev/null 2>&1 && gtk-update-icon-cache -q -t "$icons" 2>/dev/null
  return 0
}

if [ "${1:-}" = "--remove" ]; then
  rm -f "$entry"
  for s in $sizes; do
    rm -f "$icons/${s}x${s}/apps/midibottleneck-player.png"
    rmdir "$icons/${s}x${s}/apps" "$icons/${s}x${s}" 2>/dev/null   # only if empty
  done
  refresh_caches
  # Nothing of ours left in the icon folder: remove the cache file this script's refresh made, and the folders if empty.
  if [ -d "$icons" ] && [ -z "$(find "$icons" -mindepth 1 -type f ! -name icon-theme.cache 2>/dev/null | head -n 1)" ]; then
    rm -f "$icons/icon-theme.cache"
    rmdir "$icons" 2>/dev/null
  fi
  echo "The menu entry and the icons were removed. The program folder itself was not touched."
  exit 0
fi
if [ -n "${1:-}" ]; then echo "Unknown option: $1 (use no option to install, or --remove)" >&2; exit 2; fi

start="$here/start-player.sh"
if [ ! -f "$start" ] || [ ! -f "$here/midibn-gtk.desktop.in" ]; then
  echo "This script must stay in the unpacked program folder, next to start-player.sh." >&2
  exit 1
fi
case $start in
  *[\"\`\$\\%]*)
    echo "The folder name contains a character that menu entries cannot hold (one of: \" \` \$ \\ %)." >&2
    echo "Move the program folder to a place without those characters, then run this script again." >&2
    exit 1 ;;
esac
chmod +x "$start" "$here/bin/midibn-gtk" 2>/dev/null
mkdir -p "$apps" || exit 1
# The path is quoted so that spaces in the folder name work; "&" and "|" mean something to sed, so they are escaped for it.
safe=$(printf '%s' "$start" | sed 's/[&|]/\\&/g')
sed "s|@START_SCRIPT@|\"$safe\"|" "$here/midibn-gtk.desktop.in" > "$entry" || exit 1
for s in $sizes; do
  mkdir -p "$icons/${s}x${s}/apps" || exit 1
  cp "$here/icons/midibottleneck-player-$s.png" "$icons/${s}x${s}/apps/midibottleneck-player.png" || exit 1
done
refresh_caches
echo "Done. \"MIDIBottleneck Player\" is now in your application menu (under Sound & Video or Multimedia)."
echo "It may take a moment, or a new login, before the menu shows it."
echo "To remove it again: bash install-desktop-entry.sh --remove"
