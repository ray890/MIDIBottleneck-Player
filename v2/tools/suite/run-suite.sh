#!/bin/bash
# Kept test-suite runner, bash version (twin of run-suite.ps1; README.md in this folder). For Linux (WSL, from the repository
# root) and Git Bash. Every test program goes through the shared starter v2/tools/lib/run-test.sh.
# Why: the lead's desktop audit of 12-19 (direction 2): 23 scratch runners, 7 of the 17 script faults of 12-12..12-17.
#
# Start (from the repository root):
#   v2/tools/suite/run-suite.sh --suite linux --exe-dir /root/build/NAME [--out DIR]
#   v2/tools/suite/run-suite.sh --tests midibn-tests,midibn-ui-tests --exe-dir DIR
# Options: --repo DIR (default: the repository this file is in; the tests run there), --suite-file FILE (default suites.txt
# here), --timeout N (for --tests; default 300), --list (print the plan, run nothing). --exe-dir defaults to
# <repo>/v2/out/builds/build-x64/Release (Windows); on Linux give the CMake build folder.
# Writes <out>/summary.txt: one line per test, "PASS | FAIL | ERROR | NOT RUN  name (seconds) | detail", then one OVERALL
# line. Exit code 0 PASS, 1 FAIL, 2 ERROR (something did not run). Same verdicts as run-suite.ps1:
#   PASS ran, exited 0, printed something; FAIL ran and failed; ERROR could not start, printed nothing, said it could not
#   test, or ran past its time limit (stopped); NOT RUN the program is not in the output folder (not built).
# Window programs on Linux run only under xvfb: the linux-full suite runs linux-check.sh, whose GTK checks use xvfb-run.

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
source "$here/../lib/run-test.sh"          # run_test; RT_ROOT = the repository root
suite="" tests="" exedir="" repo="$RT_ROOT" out="" suitefile="$here/suites.txt" deflimit=300 list=0
while [ $# -gt 0 ]; do
  case "$1" in
    --suite) suite="$2"; shift 2 ;;
    --tests) tests="$2"; shift 2 ;;
    --exe-dir) exedir="$2"; shift 2 ;;
    --repo) repo="$2"; shift 2 ;;
    --out) out="$2"; shift 2 ;;
    --suite-file) suitefile="$2"; shift 2 ;;
    --timeout) deflimit="$2"; shift 2 ;;
    --list) list=1; shift ;;
    *) echo "OVERALL ERROR: unknown option: $1"; exit 2 ;;
  esac
done
[ -n "$out" ] || out="${TMPDIR:-/tmp}/run-suite-$(date +%Y%m%d-%H%M%S)"
mkdir -p "$out" || { echo "OVERALL ERROR: cannot create $out"; exit 2; }
sum="$out/summary.txt"; : > "$sum"
say() { printf '%s\n' "$1" >> "$sum"; printf '%s\n' "$1"; }
die() { say "OVERALL ERROR: $1"; exit 2; }

[ -n "$suite" ] || [ -n "$tests" ] || die "give --suite NAME or --tests a,b,c"
[ -n "$suite" ] && [ -n "$tests" ] && die "give --suite or --tests, not both"
[ -d "$repo" ] || die "repository folder not found: $repo"
repo="$(cd "$repo" && pwd)"
[ -n "$exedir" ] || exedir="$repo/v2/out/builds/build-x64/Release"
case "$deflimit" in ''|*[!0-9]*) die "--timeout must be whole seconds: $deflimit" ;; esac

# The plan: parallel arrays; each test's arguments are kept in one array per test (args_N), never split again.
names=() progs=() limits=()
expand() { local w="$1"; w="${w//\{root\}/$repo}"; w="${w//\{exedir\}/$exedir}"; w="${w//\{suitedir\}/$suitedir}"; printf '%s' "$w"; }
if [ -n "$suite" ]; then
  [ -f "$suitefile" ] || die "suite file not found: $suitefile"
  suitedir="$(cd "$(dirname "$suitefile")" && pwd)"
  n=0
  while IFS= read -r line || [ -n "$line" ]; do
    n=$((n + 1)); line="${line%%#*}"; line="${line%$'\r'}"
    read -r -a f <<< "$line"
    [ ${#f[@]} -gt 0 ] || continue
    [ "${f[0]}" = "$suite" ] || continue
    if [ ${#f[@]} -lt 3 ] || ! [[ "${f[2]}" =~ ^[0-9]+$ ]]; then die "suite file line $n: expected SUITE PROGRAM LIMIT-SECONDS [ARGUMENT ...]: $line"; fi
    i=${#progs[@]}; progs+=("$(expand "${f[1]}")"); limits+=("${f[2]}")
    declare -a "args_$i=()"
    for w in "${f[@]:3}"; do eval "args_$i+=(\"\$(expand \"\$w\")\")"; done
  done < "$suitefile"
  [ ${#progs[@]} -gt 0 ] || die "no tests named '$suite' in $suitefile"
else
  suitedir="$here"
  IFS=',' read -r -a tl <<< "$tests"
  for t in "${tl[@]}"; do t="${t// /}"; [ -n "$t" ] || continue; i=${#progs[@]}; progs+=("$t"); limits+=("$deflimit"); declare -a "args_$i=()"; done
fi

# Find each program: a path (from the repository root unless absolute), or a name in the output folder (also NAME.exe,
# NAME-xp.exe, NAME-xp-ia32.exe: the XP builds' endings).
paths=()
for i in "${!progs[@]}"; do
  p="${progs[$i]}"
  case "$p" in
    */*|*\\*) case "$p" in /*|[A-Za-z]:*) ;; *) p="$repo/$p" ;; esac; nm="$(basename "$p")"; nm="${nm%.*}" ;;
    *) nm="${p%.exe}"; p="$exedir/$nm"
       for c in "$exedir/$nm" "$exedir/$nm.exe" "$exedir/$nm-xp.exe" "$exedir/$nm-xp-ia32.exe"; do [ -f "$c" ] && { p="$c"; break; }; done ;;
  esac
  k="$nm"; j=2; while printf '%s\n' "${names[@]}" | grep -qxF "$nm"; do nm="$k-$j"; j=$((j + 1)); done
  names+=("$nm"); paths+=("$p")
done

say "START $(date '+%-I:%M:%S %p %m-%d') | $([ -n "$suite" ] && echo "suite $suite" || echo "tests $tests") | repo $repo | programs $exedir"
if [ "$list" = 1 ]; then
  for i in "${!paths[@]}"; do eval "a=(\"\${args_$i[@]}\")"; say "PLAN    ${names[$i]} | limit ${limits[$i]} s | ${paths[$i]} ${a[*]}"; done
  say "OVERALL NOT RUN: --list printed the plan only"; exit 2
fi

# Read-back after a time limit: the processes of this shell's process group (a test inherits it, and so do its children even
# after their parent is stopped). run_test stops the test's whole tree itself and reads it back (fixed 12-19 after a script's
# grandchild, sleep, was left running under Git Bash); this is a second, independent read-back: the members that are new since
# just before the test are listed and reported if any remain; nothing is stopped here.
# ps writes to a file and bash reads it, so the check itself starts no shell that would show up as new.
psf="$out/.group.tmp" mf="$out/.members.tmp"
trap 'rm -f "$psf" "$mf"' EXIT
if ps -o pgid= -p $$ > "$psf" 2>/dev/null; then pslinux=1; mypg="$(tr -d ' \n' < "$psf")"; else pslinux=0; mypg=""; fi
group_members() {   # prints "PID COMMAND" for each member of our process group other than this shell and the ps just started
  if [ "$pslinux" = 1 ]; then
    ps -e -o pid=,pgid=,args= > "$psf"
    while read -r pid g cmd; do [ "$g" = "$mypg" ] && [ "$pid" != "$$" ] && [[ "$cmd" != "ps -e -o"* ]] && echo "$pid $cmd"; done < "$psf"
  else
    ps > "$psf"   # Git Bash: PID PPID PGID WINPID TTY UID STIME COMMAND (a status letter may come first)
    local pg_me="" f
    while read -r -a f; do [[ "${f[0]}" =~ ^[0-9]+$ ]] || f=("${f[@]:1}"); [ "${f[0]}" = "$$" ] && pg_me="${f[2]}"; done < "$psf"
    while read -r -a f; do [[ "${f[0]}" =~ ^[0-9]+$ ]] || f=("${f[@]:1}")
      [ "${f[2]}" = "$pg_me" ] && [ "${f[0]}" != "$$" ] && [ "${f[7]}" != "/usr/bin/ps" ] && echo "${f[0]} ${f[7]}"; done < "$psf"
  fi
}

np=0 nf=0 ne=0 nn=0
for i in "${!paths[@]}"; do
  eval "a=(\"\${args_$i[@]}\")"
  p="${paths[$i]}"; nm="${names[$i]}"
  if [ ! -f "$p" ]; then
    v="NOT RUN"; d="program not found: $p"; RT_SECONDS=0
  else
    group_members > "$mf"; before=" "; while read -r pid _; do before="$before$pid "; done < "$mf"
    run_test --timeout "${limits[$i]}" --out "$out" --name "$nm" --cwd "$repo" -- "$p" "${a[@]}" > /dev/null
    d="$RT_DETAIL"
    case "$RT_STATUS" in
      PASS) v=PASS ;;
      FAIL) v=FAIL ;;
      TIMEOUT) v=ERROR
        sleep 1
        group_members > "$mf"; left=""; while read -r pid cmd; do [ -n "$pid" ] || continue; [[ "$before" == *" $pid "* ]] || left="$left $pid($cmd)"; done < "$mf"
        if [ -z "$left" ]; then d="time limit ${limits[$i]} s passed; stopped, and read back: nothing of it left running"
        else
          d="time limit ${limits[$i]} s passed; STILL RUNNING after the starter's stop (not stopped here):$left"
        fi ;;
      *) v=ERROR ;;
    esac
  fi
  case "$v" in PASS) np=$((np + 1)) ;; FAIL) nf=$((nf + 1)) ;; ERROR) ne=$((ne + 1)) ;; *) nn=$((nn + 1)) ;; esac
  say "$(printf '%-7s %s (%s s) | %s' "$v" "$nm" "$RT_SECONDS" "$d")"
done

parts=""; for kv in "$np PASS" "$nf FAIL" "$ne ERROR" "$nn NOT RUN"; do [ "${kv%% *}" = 0 ] || parts="${parts:+$parts, }$kv"; done
end=" | END $(date '+%-I:%M:%S %p %m-%d')"
if [ "$nf" -gt 0 ]; then extra=""; [ $((ne + nn)) -gt 0 ] && extra="; not everything ran"; say "OVERALL FAIL ($parts$extra)$end"; exit 1; fi
if [ $((ne + nn)) -gt 0 ]; then say "OVERALL ERROR ($parts; not everything ran)$end"; exit 2; fi
say "OVERALL PASS ($parts)$end"; exit 0
