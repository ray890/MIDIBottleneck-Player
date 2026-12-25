#!/bin/sh
# Test of v2/tools/pre-push-guard-2.0-draft.sh. Never pushes: it feeds the guard the lines git would give a pre-push hook
# ("local_ref local_sha remote_ref remote_sha") inside a throw-away repository and checks allow (exit 0) or block (exit 1).
# Usage: sh v2/tools/test-pre-push-guard-draft.sh       (use `timeout 300 sh ...` in Git Bash)
here=$(cd "$(dirname "$0")" && pwd)
GUARD="$here/pre-push-guard-2.0-draft.sh"
T=$(mktemp -d "${TMPDIR:-/tmp}/guardtest.XXXXXX") || exit 2
trap 'rm -rf "$T"' EXIT
Z=0000000000000000000000000000000000000000
OK='11812575+Ray890@users.noreply.github.com'
BS='\'
mkdir "$T/local" "$T/work" && cd "$T/work" || exit 2
git init -q . && git config user.name Ray890 && git config user.email "$OK" && git config core.autocrlf false
export MIDIBN_GUARD_LOCAL="$T/local"
export GIT_AUTHOR_NAME=Ray890 GIT_AUTHOR_EMAIL="$OK" GIT_COMMITTER_NAME=Ray890 GIT_COMMITTER_EMAIL="$OK"

commit() { git add -A && git commit -q -m "$1"; }
sha() { git rev-parse "$1"; }
# B1: an old "v1" commit. C2: main with v2 content (allowed fixtures, .gitignore naming the private folder).
echo v1 > a.txt; mkdir src; echo code > src/a.cs; commit "v1 base"; git branch -M main; B1=$(sha HEAD); git branch v1m
mkdir -p v2/core v2/harness/fixtures; echo c > v2/core/x.cpp; printf 'MThd' > v2/harness/fixtures/t.mid
printf 'unpublishables/\nv2/diagnostics/\n' > .gitignore; commit "v2 content"; C2=$(sha HEAD)
git tag -a v2.0.0 -m "2.0.0"; TAG=$(sha v2.0.0)

# bad variants: each one commit on top of C2
variant() {   # name, then shell commands that create the bad content
  name="$1"; shift; git checkout -q -B "bad-$name" "$C2"; eval "$@"; commit "$name"; sha HEAD; git checkout -q main
}
V_DIAG=$(variant diag 'mkdir -p v2/diagnostics; echo x > v2/diagnostics/x.md')
V_WINMM=$(variant winmm 'mkdir -p Sub; echo x > Sub/Winmm.DLL')
V_EXE=$(variant exe 'echo x > tool.exe')
V_LOG=$(variant log 'echo x > run.log')
V_MID=$(variant mid 'echo MThd > song.mid')
V_USERS=$(variant users "printf '%s\n' 'see C:${BS}Users${BS}Someone' > notes.txt")
V_CHAT=$(variant chat "printf '%s\n' 'Documents${BS}ChatGPT' > n2.txt")
V_EMAIL=$(variant email 'echo "write to me at secret.person@example.invalid" > n3.txt')
V_FP=$(variant fp 'echo "innocent looking bytes 12345" > renamed.bin')
V_NOTREM=$(variant removedlater "printf '%s\n' 'C:${BS}Users${BS}x' > t.txt")   # marker added in one commit...
git checkout -q -B bad-removedlater2 "$V_NOTREM"; git rm -q t.txt; commit "remove it again"; V_REMOVED=$(sha HEAD); git checkout -q main
git checkout -q -B bad-author "$C2"; echo q > q.txt; git add -A; GIT_AUTHOR_EMAIL=someone@example.invalid git commit -q -m "other author"; V_AUTH=$(sha HEAD); git checkout -q main
git checkout -q -B bad-v2in-v1m "$B1"; mkdir -p v2; echo y > v2/z; commit "v2 in v1 branch"; V_V1V2=$(sha HEAD); git checkout -q main
git checkout -q -B side "$B1"; echo s > s.txt; commit "diverged"; V_DIVERGED=$(sha HEAD); git checkout -q main
git checkout -q -B sidetag "$B1"; echo t > t2.txt; commit "off main"; SIDE=$(sha HEAD); git checkout -q main
git tag -a tagside "$SIDE" -m "side"; TAG_SIDE=$(sha tagside)
git tag light "$C2"; LIGHT=$(sha light)
GIT_COMMITTER_EMAIL=someone@example.invalid git tag -a tagother -m "other" "$C2"; TAG_OTHER=$(sha tagother)
# a fingerprint file for case "fp": the SHA-256 of the file renamed.bin
git cat-file blob "$V_FP:renamed.bin" | sha256sum | awk '{print $1}' > "$T/local/pre-push-fingerprints.txt"

pass=0; failn=0
check() {   # name, expected (allow|block), then stdin lines
  name="$1"; want="$2"; input=$(cat)
  out=$(printf '%s\n' "$input" | timeout 120 sh "$GUARD" origin 2>&1); rc=$?
  if { [ "$want" = allow ] && [ $rc -eq 0 ]; } || { [ "$want" = block ] && [ $rc -eq 1 ]; }; then
    pass=$((pass+1)); echo "ok    $want  $name"
  else
    failn=$((failn+1)); echo "FAIL  expected $want, exit $rc  $name"; printf '%s\n' "$out" | sed 's/^/      | /'
  fi
}
M=refs/heads/main

check "main, first push to an empty remote"            allow <<EOF
$M $C2 $M $Z
EOF
check "main, plain fast-forward"                       allow <<EOF
$M $C2 $M $B1
EOF
check "v1-maintenance, new, no v2/ folder"             allow <<EOF
refs/heads/v1-maintenance $B1 refs/heads/v1-maintenance $Z
EOF
check "tag v2.0.0, new annotated, on main"             allow <<EOF
refs/tags/v2.0.0 $TAG refs/tags/v2.0.0 $Z
EOF
check "branch, tag and main together (the whole release)" allow <<EOF
refs/heads/v1-maintenance $B1 refs/heads/v1-maintenance $Z
$M $C2 $M $B1
refs/tags/v2.0.0 $TAG refs/tags/v2.0.0 $Z
EOF
check "v2-rewrite branch"                              block <<EOF
refs/heads/v2-rewrite $C2 refs/heads/v2-rewrite $Z
EOF
check "any other branch (helper worktree branch)"      block <<EOF
refs/heads/worktree-agent-x $C2 refs/heads/worktree-agent-x $Z
EOF
check "refs/codex-safety/..."                          block <<EOF
refs/codex-safety/s1 $C2 refs/codex-safety/s1 $Z
EOF
check "--tags style: an old v1 tag line"               block <<EOF
refs/tags/v1.0.5 $B1 refs/tags/v1.0.5 $Z
EOF
check "--all style: main plus another branch"          block <<EOF
$M $C2 $M $B1
refs/heads/v2-rewrite $C2 refs/heads/v2-rewrite $Z
EOF
check "--mirror style: main plus a deletion"           block <<EOF
$M $C2 $M $B1
(delete) $Z refs/heads/old $B1
EOF
check "deleting a remote branch (main)"                block <<EOF
(delete) $Z $M $B1
EOF
check "deleting a remote tag"                          block <<EOF
(delete) $Z refs/tags/v2.0.0 $TAG
EOF
check "rewrite of main (not a fast-forward)"           block <<EOF
$M $V_DIVERGED $M $C2
EOF
check "forced rewrite of main onto an unknown remote commit" block <<EOF
$M $C2 $M 1111111111111111111111111111111111111111
EOF
check "rename main:v1-maintenance"                     block <<EOF
$M $C2 refs/heads/v1-maintenance $Z
EOF
check "v1-maintenance carrying v2/"                    block <<EOF
refs/heads/v1-maintenance $V_V1V2 refs/heads/v1-maintenance $Z
EOF
check "main plus v2/diagnostics/x.md"                  block <<EOF
$M $V_DIAG $M $C2
EOF
check "main plus Sub/Winmm.DLL"                        block <<EOF
$M $V_WINMM $M $C2
EOF
check "main plus a .exe"                               block <<EOF
$M $V_EXE $M $C2
EOF
check "main plus a .log"                               block <<EOF
$M $V_LOG $M $C2
EOF
check "main plus a .mid outside the fixtures"          block <<EOF
$M $V_MID $M $C2
EOF
check "main plus a text file with a user-folder path"  block <<EOF
$M $V_USERS $M $C2
EOF
check "main plus a text file naming the private chat folder" block <<EOF
$M $V_CHAT $M $C2
EOF
check "private marker added then removed in a later commit (still in history)" block <<EOF
$M $V_REMOVED $M $C2
EOF
check "main plus a renamed file with a listed SHA-256" block <<EOF
$M $V_FP $M $C2
EOF
printf '%s\n' "secret.person@example.invalid" > "$T/local/pre-push-private-markers.txt"
check "main plus the e-mail from the local marker file" block <<EOF
$M $V_EMAIL $M $C2
EOF
check "commit by a different author address"           block <<EOF
$M $V_AUTH $M $C2
EOF
check "tag v2.0.0 already on the remote (would be moved)" block <<EOF
refs/tags/v2.0.0 $TAG refs/tags/v2.0.0 $B1
EOF
check "tag v2.0.0 lightweight"                         block <<EOF
refs/tags/v2.0.0 $LIGHT refs/tags/v2.0.0 $Z
EOF
check "tag v2.0.0 by a different address"              block <<EOF
refs/tags/v2.0.0 $TAG_OTHER refs/tags/v2.0.0 $Z
EOF
check "tag v2.0.0 on a commit that is not on main"     block <<EOF
refs/tags/v2.0.0 $TAG_SIDE refs/tags/v2.0.0 $Z
EOF
check "tag v2.0.1 (not on the list)"                   block <<EOF
refs/tags/v2.0.1 $TAG refs/tags/v2.0.1 $Z
EOF

echo "----"; echo "guard draft test: $pass passed, $failn failed"
[ "$failn" -eq 0 ] && echo "RESULT: PASS" || echo "RESULT: FAIL"
[ "$failn" -eq 0 ]
