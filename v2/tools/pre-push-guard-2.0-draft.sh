#!/bin/sh
# DRAFT of the push guard for the 2.0 publication. NOT INSTALLED. Do not copy it into .git/hooks until the user says so
# (see v2/docs/archive/PUBLICATION_PLAN.md, publication step 3). The test is v2/tools/test-pre-push-guard-draft.sh.
#
# It replaces the v1-era guard (which refuses every ref whose name contains "v2"). Default is REFUSE. It allows exactly:
#   - refs/heads/main            plain fast-forward of the remote's main (or the first push to an empty remote)
#   - refs/heads/v1-maintenance  the old v1 line; its tree must not contain v2/
#   - refs/tags/v2.0.0           a NEW annotated tag (never moved), made by the noreply identity, on a commit of local main
# with the same name locally and remotely (no "a:b" renames). Everything else is refused: any other branch or tag
# (v2-rewrite, helper branches, refs/codex*, ...), every deletion, every forced or non-fast-forward update of main,
# every wildcard push (--all, --mirror, --tags show up as refs that are not on the list).
# For each allowed ref, every commit that is new to the remote (history, not only the latest files) is also checked:
#   - author, committer (and tagger) address must be the GitHub noreply address;
#   - no path in a new commit or in the pushed tree: under any diagnostics/ folder (except the small public v1 set), in a folder
#     named unpublishables, a file named winmm.dll, any .dll .exe .lib .pdb .zip .log, or a MIDI file (.mid .midi .rmi)
#     outside v2/harness/fixtures/ and archive/v1/;
#   - no private text marker in any added or removed line (.gitignore is exempt: it must name the private folders);
#   - no file whose SHA-256 is listed in the local fingerprint file.
# Local, untracked helper files (kept next to the hook, never pushed; both optional):
#   pre-push-private-markers.txt   one private text per line (for example the user's e-mail address)
#   pre-push-fingerprints.txt      one SHA-256 (lower case hex) per line, the fingerprints of files that must never go out
# Never use --no-verify, and never disable this hook to get a push through.

z40=0000000000000000000000000000000000000000
remote_name="$1"
NOREPLY='11812575+Ray890@users.noreply.github.com'
ALLOWED_BRANCHES="refs/heads/main refs/heads/v1-maintenance"
ALLOWED_NEW_TAGS="refs/tags/v2.0.0 refs/tags/v2.1.0 refs/tags/android-v2.1.0 refs/tags/v3.0.0 refs/tags/android-v3.0.0"     # add later tags (v3.0.1 ...) here only when publishing them (3.0.0 replaces the earlier plan name 2.5.0; the user decided the name 11:34 PM 12-17)

# The built-in private markers are assembled from pieces so that this file does not contain them itself.
BS='\'
M1="C:${BS}Users${BS}"
M2="Documents${BS}ChatGPT"
M3="unpublishables${BS}"
M4="G:${BS}"

LOCAL_DIR="${MIDIBN_GUARD_LOCAL:-$(git rev-parse --git-dir 2>/dev/null)/hooks}"
blocked=0
fail() { echo "pre-push guard: refusing '$1': $2" >&2; blocked=1; }
in_list() { for _x in $2; do [ "$_x" = "$1" ] && return 0; done; return 1; }

# Prints one line per path that must never go out (reads lower-cased paths on stdin).
bad_paths() {
  awk '
    { p = $0 }
    p ~ /(^|\/)unpublishables(\/|$)/ { print "private folder: " p; next }
    p ~ /(^|\/)winmm\.dll$/ { print "winmm.dll: " p; next }
    p ~ /\.(dll|exe|lib|pdb|zip|log)$/ { print "binary or log file: " p; next }
    p ~ /\.(mid|midi|rmi)$/ { if (p !~ /^v2\/harness\/fixtures\// && p !~ /^archive\/v1\//) print "MIDI file outside the allowed folders: " p; next }
    p ~ /(^|\/)diagnostics\// {
      ok = (p ~ /^diagnostics\/(buildindex\.md|publiccommitmapping\.csv|shared\/[^\/]+)$/ || p ~ /^archive\/v1\/diagnostics\//)
      if (!ok) print "private diagnostics folder: " p
      next
    }'
}

check_content() {   # $1 ref name, $2 tip commit, $3... the rev-list arguments for "new to the remote"
  ref="$1"; tip="$2"; shift 2
  # 1. identities
  bad_id=$(git log --format='%H %ae %ce' "$@" 2>/dev/null | awk -v ok="$NOREPLY" '$2 != ok || $3 != ok { print $1 }' | head -3)
  [ -n "$bad_id" ] && { fail "$ref" "commit(s) not by the GitHub noreply address: $bad_id"; return; }
  # 2. paths: the pushed tree and every path touched by a new commit
  paths=$( { git ls-tree -r --name-only "$tip"; git -c core.quotepath=off log --format= --name-only -m --root "$@"; } 2>/dev/null | tr 'A-Z' 'a-z' | sort -u )
  hits=$(printf '%s\n' "$paths" | bad_paths | head -5)
  [ -n "$hits" ] && { fail "$ref" "forbidden path(s): $(printf '%s' "$hits" | tr '\n' ';')"; return; }
  # 3. private text, in added or removed lines of every new commit (pickaxe over the whole history that is new)
  markers=$(printf '%s\n%s\n%s\n%s\n' "$M1" "$M2" "$M3" "$M4"; [ -f "$LOCAL_DIR/pre-push-private-markers.txt" ] && cat "$LOCAL_DIR/pre-push-private-markers.txt")
  OLDIFS=$IFS; IFS='
'
  for m in $markers; do
    [ -z "$m" ] && continue
    c=$(git log -m --format='%h' -S"$m" "$@" -- . ':(exclude).gitignore' 2>/dev/null | head -1)
    if [ -n "$c" ]; then IFS=$OLDIFS; fail "$ref" "a private text marker appears in commit $c"; return; fi
  done
  IFS=$OLDIFS
  # 4. fingerprints
  if [ -s "$LOCAL_DIR/pre-push-fingerprints.txt" ]; then
    git rev-list --objects "$@" 2>/dev/null | awk '{print $1}' | git cat-file --batch-check='%(objecttype) %(objectname)' 2>/dev/null |
      awk '$1 == "blob" { print $2 }' | while read -r b; do
        h=$(git cat-file blob "$b" | sha256sum | awk '{print $1}')
        awk -v h="$h" 'tolower($1) == h { f = 1 } END { exit !f }' "$LOCAL_DIR/pre-push-fingerprints.txt" && echo "$b"
      done | head -1 > "${TMPDIR:-/tmp}/.midibn-guard-fp.$$"
    if [ -s "${TMPDIR:-/tmp}/.midibn-guard-fp.$$" ]; then fail "$ref" "a file matches a listed fingerprint"; fi
    rm -f "${TMPDIR:-/tmp}/.midibn-guard-fp.$$"
  fi
}

while read -r local_ref local_sha remote_ref remote_sha; do
  [ -z "$local_ref$remote_ref" ] && continue
  if [ "$local_sha" = "$z40" ]; then fail "$remote_ref" "deleting a remote ref is never allowed"; continue; fi
  if [ "$local_ref" != "$remote_ref" ]; then fail "$remote_ref" "local name '$local_ref' differs from the remote name; push explicit identical names"; continue; fi
  tip=$(git rev-parse -q --verify "$local_sha^{commit}" 2>/dev/null) || { fail "$remote_ref" "not a commit"; continue; }

  if in_list "$remote_ref" "$ALLOWED_BRANCHES"; then
    if [ "$remote_sha" != "$z40" ]; then
      git merge-base --is-ancestor "$remote_sha" "$local_sha" 2>/dev/null || { fail "$remote_ref" "not a plain fast-forward of the remote branch (history would be rewritten)"; continue; }
    fi
    if [ "$remote_ref" = "refs/heads/v1-maintenance" ] && git cat-file -e "$tip:v2" 2>/dev/null; then
      fail "$remote_ref" "v1-maintenance must not contain the v2/ folder"; continue
    fi
    if [ "$remote_sha" != "$z40" ] && git cat-file -e "$remote_sha^{commit}" 2>/dev/null; then
      check_content "$remote_ref" "$tip" "$tip" "^$remote_sha" "--not" "--remotes=$remote_name"
    else
      check_content "$remote_ref" "$tip" "$tip" "--not" "--remotes=$remote_name"
    fi
  elif in_list "$remote_ref" "$ALLOWED_NEW_TAGS"; then
    [ "$remote_sha" != "$z40" ] && { fail "$remote_ref" "an existing remote tag must never be moved"; continue; }
    [ "$(git cat-file -t "$local_sha" 2>/dev/null)" = "tag" ] || { fail "$remote_ref" "the release tag must be an annotated tag"; continue; }
    tagger=$(git cat-file tag "$local_sha" | awk '/^tagger /{ sub(/^[^<]*</, ""); sub(/>.*$/, ""); print; exit }')
    [ "$tagger" = "$NOREPLY" ] || { fail "$remote_ref" "the tagger address is not the GitHub noreply address"; continue; }
    git merge-base --is-ancestor "$tip" refs/heads/main 2>/dev/null || { fail "$remote_ref" "the tag must point at a commit of local main"; continue; }
    check_content "$remote_ref" "$tip" "$tip" "--not" "--remotes=$remote_name"
  else
    fail "$remote_ref" "not on the allowed list ($ALLOWED_BRANCHES $ALLOWED_NEW_TAGS)"
  fi
done

if [ "$blocked" -ne 0 ]; then
  echo "pre-push guard: push to '$remote_name' blocked." >&2
  exit 1
fi
exit 0
