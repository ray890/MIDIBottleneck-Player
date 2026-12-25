#!/bin/bash
# Prints the time (seconds since 1970) that every file in a Linux package gets, so that two packages of one commit are the same file.
#   bash commit-time.sh SOURCE_FOLDER
# SOURCE_DATE_EPOCH when it is set; else the time of the commit; else (a source archive without git) the time of its LICENSE file.
repo=${1:?usage: commit-time.sh SOURCE_FOLDER}
number() { case $1 in ""|*[!0-9]*) return 1 ;; esac; echo "$1"; exit 0; }
number "${SOURCE_DATE_EPOCH:-}"
if [ -e "$repo/.git" ]; then
  # safe.directory: the folder may belong to another user (Windows files seen from Linux)
  number "$(GIT_CONFIG_COUNT=1 GIT_CONFIG_KEY_0=safe.directory GIT_CONFIG_VALUE_0='*' git -C "$repo" log -1 --format=%ct 2>/dev/null)"
  # a second working folder made by git for Windows names its .git with a Windows path, which only git for Windows can follow
  if command -v git.exe > /dev/null && command -v wslpath > /dev/null; then number "$(git.exe -C "$(wslpath -w "$repo")" log -1 --format=%ct 2>/dev/null < /dev/null | tr -d '\r')"; fi
fi
number "$(stat -c %Y "$repo/LICENSE" 2>/dev/null)"
echo "commit-time.sh: no time found for $repo" >&2
exit 1
